#include "network/lan/lan_web_viewer_assets.h"
#include "network/lan/lan_web_viewer_policy.h"

#include <iostream>
#include <string>

namespace {

bool Expect(bool cond, const char* msg) {
  if (cond) return true;
  std::cerr << "FAIL: " << msg << "\n";
  return false;
}

}  // namespace

int main() {
  using namespace crossdesk::lan;
  bool ok = true;

  // 1. Allow private LAN, Tailscale/CGNAT, link-local, ULA, and loopback
  ok &= Expect(IsAllowedWebViewerPeerIp("127.0.0.1"), "IPv4 loopback must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("::1"), "IPv6 loopback must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("::ffff:192.168.1.42"),
               "IPv4-mapped LAN IP must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("192.168.31.88"), "192.168/16 must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("10.0.0.15"), "10/8 must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("172.16.0.5"), "172.16/12 start must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("172.31.255.250"), "172.16/12 end must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("100.64.0.1"),
               "Tailscale/CGNAT 100.64.0.1 must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("100.127.255.254"),
               "Tailscale/CGNAT 100.127.255.254 must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("fd7a:115c:a1e0::1234"),
               "Tailscale IPv6 ULA must be allowed");
  ok &= Expect(IsAllowedWebViewerPeerIp("fe80::1%en0"),
               "Scoped IPv6 link-local must be allowed");

  // 2. Reject public internet IPs & malformed strings
  ok &= Expect(!IsAllowedWebViewerPeerIp("8.8.8.8"), "Public IPv4 8.8.8.8 must be rejected");
  ok &= Expect(!IsAllowedWebViewerPeerIp("172.32.0.1"),
               "Public IPv4 172.32.0.1 outside RFC1918 must be rejected");
  ok &= Expect(!IsAllowedWebViewerPeerIp("100.128.0.1"),
               "Public IPv4 100.128.0.1 outside CGNAT must be rejected");
  ok &= Expect(!IsAllowedWebViewerPeerIp("2001:4860:4860::8888"),
               "Public IPv6 must be rejected");
  ok &= Expect(!IsAllowedWebViewerPeerIp(""), "Empty IP must be rejected");

  // 3. Port derivation & embedded viewer HTML contract
  ok &= Expect(DefaultWebViewerPortForLanPort(52888) == 52889,
               "Default Web Viewer port should be 52889 for LAN port 52888");
  ok &= Expect(kYunDeskWebViewerHtml.find("RTCPeerConnection") != std::string_view::npos,
               "Embedded HTML viewer must initialize standard RTCPeerConnection");
  ok &= Expect(kYunDeskWebViewerHtml.find("/api/web/offer") != std::string_view::npos,
               "Embedded HTML viewer must target /api/web/offer");
  ok &= Expect(kYunDeskWebViewerHtml.find("web_qos_hello") != std::string_view::npos,
               "Embedded HTML viewer must speak MiniRTC web_qos_hello protocol");
  ok &= Expect(kYunDeskWebViewerHtml.find("Copy for AI") != std::string_view::npos,
               "Embedded HTML viewer must include zero-PII Copy for AI diagnostics");

  // 4. China PC virtual TUN / Clash / Sing-box IP filtering & physical NIC selection
  ok &= Expect(IsLikelyVirtualTunIpv4("172.19.0.1", 30, false),
               "Clash/Sing-box TUN 172.19.0.1/30 must be detected as virtual TUN");
  ok &= Expect(IsLikelyVirtualTunIpv4("172.19.0.1", 0, false),
               "Non-physical 172.19.0.1 must be detected as virtual TUN");
  ok &= Expect(IsLikelyVirtualTunIpv4("198.18.0.1", 15, true),
               "Clash Fake-IP 198.18.0.1 must always be detected as virtual TUN");
  ok &= Expect(!IsLikelyVirtualTunIpv4("192.168.31.88", 24, true),
               "Physical 192.168.31.88/24 must not be flagged as virtual TUN");
  ok &= Expect(!IsLikelyVirtualTunIpv4("172.20.10.2", 28, true),
               "Physical iPhone hotspot 172.20.10.2/28 must not be flagged as virtual TUN");

  {
    std::vector<WebDirectIpCandidate> china_pc_ifaces = {
        {"172.19.0.1", 30, false},     // Clash / Sing-box TUN (sorts first alphabetically!)
        {"198.18.0.1", 15, false},     // Fake-IP TUN
        {"172.17.0.1", 16, false},     // Docker bridge
        {"192.168.31.108", 24, true},  // Real physical Wi-Fi / Ethernet NIC
        {"100.88.12.34", 10, false},   // Tailscale overlay
    };
    const std::string chosen =
        SelectPreferredWebDirectIp(china_pc_ifaces, "192.168.31.108");
    ok &= Expect(chosen == "192.168.31.108",
                 "Must prefer physical 192.168.31.108 over Clash TUN 172.19.0.1");
  }
  {
    std::vector<WebDirectIpCandidate> tun_plus_tailscale = {
        {"172.19.0.1", 30, false},
        {"100.91.5.19", 10, false},
    };
    const std::string chosen = SelectPreferredWebDirectIp(tun_plus_tailscale);
    ok &= Expect(chosen == "100.91.5.19",
                 "When offline from LAN, must prefer Tailscale over Clash TUN 172.19.0.1");
  }
  {
    std::vector<WebDirectIpCandidate> only_tun = {
        {"172.19.0.1", 30, false},
        {"198.18.0.1", 15, false},
    };
    const std::string chosen = SelectPreferredWebDirectIp(only_tun);
    ok &= Expect(chosen == "127.0.0.1",
                 "When only virtual TUN exists, must fall back to 127.0.0.1 instead of 172.19.0.1");
  }

  // 5. Same-PC loopback / multi-NIC host ICE candidate synthesis
  {
    bool is_tun = false;
    const auto synth = SynthesizeLocalHostIceCandidate(
        "candidate:1 1 UDP 2130706431 172.19.0.1 54321 typ host",
        "127.0.0.1",
        &is_tun);
    ok &= Expect(is_tun, "172.19.0.1 host candidate must flag is_virtual_tun=true");
    ok &= Expect(synth.has_value() &&
                     synth->find(" 127.0.0.1 54321 typ host") != std::string::npos,
                 "Loopback host candidate must be synthesized on the exact gathered port");
  }

  // 6. Browser mDNS (.local) candidate unmasking via authenticated socket IP
  {
    const auto mdns_unmasked = SynthesizeRemoteMdnsIceCandidate(
        "candidate:4128391 1 udp 2113937151 9c1b8a4e-3f2a-4d1c-8e7b-1234567890ab.local 59812 typ host generation 0",
        "192.168.31.224");
    ok &= Expect(mdns_unmasked.has_value() &&
                     mdns_unmasked->find(" 192.168.31.224 59812 typ host generation 0") !=
                         std::string::npos,
                 "Browser mDNS .local candidate must synthesize direct LAN IP candidate");
    const auto non_mdns = SynthesizeRemoteMdnsIceCandidate(
        "candidate:1 1 udp 2113937151 192.168.31.45 59812 typ host",
        "192.168.31.45");
    ok &= Expect(!non_mdns.has_value(),
                 "Literal IP candidate must not synthesize redundant mDNS candidate");
  }

  if (!ok) return 1;
  std::cout << "lan_web_viewer_policy_test passed\n";
  return 0;
}

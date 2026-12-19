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

  if (!ok) return 1;
  std::cout << "lan_web_viewer_policy_test passed\n";
  return 0;
}

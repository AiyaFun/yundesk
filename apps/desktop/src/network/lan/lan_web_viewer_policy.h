/*
 * Clean-room Network Access Policy for YunDesk Embedded Browser WebRTC Viewer
 * Permits only private LAN, Tailscale/CGNAT overlay, link-local, ULA, and loopback peers.
 * Licensed under GPL-3.0-only.
 */

#ifndef _YUNDESK_LAN_WEB_VIEWER_POLICY_H_
#define _YUNDESK_LAN_WEB_VIEWER_POLICY_H_

#include <cctype>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace crossdesk::lan {

struct WebDirectIpCandidate {
  std::string address;
  unsigned prefix = 0;
  bool physical = false;
};

namespace web_policy_detail {

inline std::string_view TrimWs(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
    s.remove_prefix(1);
  }
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
    s.remove_suffix(1);
  }
  return s;
}

inline bool ParseIpv4Bytes(std::string_view s, uint8_t out[4]) {
  if (s.empty() || s.size() > 15) return false;
  int idx = 0;
  int acc = 0;
  int digits = 0;
  for (std::size_t i = 0; i <= s.size(); ++i) {
    if (i == s.size() || s[i] == '.') {
      if (digits == 0 || acc > 255 || idx >= 4) return false;
      out[idx++] = static_cast<uint8_t>(acc);
      acc = 0;
      digits = 0;
    } else if (s[i] >= '0' && s[i] <= '9') {
      acc = acc * 10 + (s[i] - '0');
      ++digits;
      if (digits > 3) return false;
    } else {
      return false;
    }
  }
  return idx == 4;
}

}  // namespace web_policy_detail

// Returns true iff remote_ip belongs to loopback, RFC1918 private LAN,
// RFC6598 CGNAT / Tailscale (100.64.0.0/10), IPv4 link-local (169.254.0.0/16),
// or IPv6 loopback / link-local (fe80::/10) / ULA + Tailscale (fc00::/7).
inline bool IsAllowedWebViewerPeerIp(std::string_view remote_ip) {
  using namespace web_policy_detail;
  remote_ip = TrimWs(remote_ip);
  if (remote_ip.empty()) return false;
  if (remote_ip.front() == '[' && remote_ip.back() == ']' &&
      remote_ip.size() > 2) {
    remote_ip = remote_ip.substr(1, remote_ip.size() - 2);
  }
  const auto zone = remote_ip.find('%');
  if (zone != std::string_view::npos) {
    remote_ip = remote_ip.substr(0, zone);
  }

  std::string lower;
  lower.reserve(remote_ip.size());
  for (char c : remote_ip) {
    lower.push_back(
        static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  if (lower.rfind("::ffff:", 0) == 0) {
    remote_ip = remote_ip.substr(7);
    lower = lower.substr(7);
  }

  uint8_t v4[4]{};
  if (ParseIpv4Bytes(remote_ip, v4)) {
    if (v4[0] == 127) return true;                                  // Loopback
    if (v4[0] == 10) return true;                                   // 10.0.0.0/8
    if (v4[0] == 172 && v4[1] >= 16 && v4[1] <= 31) return true;    // 172.16.0.0/12
    if (v4[0] == 192 && v4[1] == 168) return true;                  // 192.168.0.0/16
    if (v4[0] == 169 && v4[1] == 254) return true;                  // Link-local
    if (v4[0] == 100 && v4[1] >= 64 && v4[1] <= 127) return true;   // Tailscale / CGNAT
    return false;
  }

  if (lower == "::1") return true;
  if (lower.rfind("fe8", 0) == 0 || lower.rfind("fe9", 0) == 0 ||
      lower.rfind("fea", 0) == 0 || lower.rfind("feb", 0) == 0) {
    return true;  // fe80::/10 link-local
  }
  if (lower.rfind("fc", 0) == 0 || lower.rfind("fd", 0) == 0) {
    return true;  // fc00::/7 ULA (includes Tailscale fd7a:115c:a1e0::/48)
  }
  return false;
}

inline constexpr unsigned DefaultWebViewerPortForLanPort(unsigned lan_port) {
  if (lan_port == 0 || lan_port >= 65535) return 52889;
  return lan_port + 1;
}

// Detects virtual proxy TUN / container / WSL bridge addresses common on PCs
// (e.g., Sing-box / Clash Verge / Mihomo / FlClash TUN 172.19.0.1/30 or
// 198.18.0.1/15, Docker 172.17.0.1, WSL/Hyper-V 172.18-31.x.1) so YunDesk
// never advertises an unreachable virtual TUN gateway IP as its LAN Web URL.
inline bool IsLikelyVirtualTunIpv4(std::string_view ip,
                                   unsigned prefix,
                                   bool physical) {
  uint8_t v4[4]{};
  if (!web_policy_detail::ParseIpv4Bytes(web_policy_detail::TrimWs(ip), v4)) {
    return false;
  }
  if (v4[0] == 169 && v4[1] == 254) return true;  // APIPA link-local
  if (v4[0] == 198 && (v4[1] == 18 || v4[1] == 19)) {
    return true;  // RFC2544 / Clash & Sing-box Fake-IP TUN range
  }
  if (physical) return false;
  if (prefix >= 30) {
    return true;  // Point-to-point /30-/32 virtual TUN adapter
  }
  if (v4[0] == 172 && v4[1] >= 17 && v4[1] <= 31 && v4[3] == 1) {
    // Non-physical 172.17-31.*.1 adapters are almost universally Clash/Sing-box
    // TUN (172.19.0.1), Docker0 (172.17.0.1), or WSL/Hyper-V vEthernet (.1).
    return true;
  }
  return false;
}

inline std::string SelectPreferredWebDirectIp(
    const std::vector<WebDirectIpCandidate>& candidates,
    std::string_view primary_route_ipv4 = {}) {
  using namespace web_policy_detail;
  primary_route_ipv4 = TrimWs(primary_route_ipv4);

  auto score_candidate = [&](const WebDirectIpCandidate& c) -> int {
    const std::string_view ip = TrimWs(c.address);
    uint8_t v4[4]{};
    if (!ParseIpv4Bytes(ip, v4)) return -1;
    if (v4[0] == 0 || v4[0] == 127 || v4[0] >= 224) return -1;
    if (IsLikelyVirtualTunIpv4(ip, c.prefix, c.physical)) return -1;

    int score = 0;
    if (c.physical) {
      if (v4[0] == 192 && v4[1] == 168) {
        score = 160;
      } else if (v4[0] == 10) {
        score = 150;
      } else if (v4[0] == 172 && v4[1] >= 16 && v4[1] <= 31) {
        score = 140;
      } else if (v4[0] == 100 && v4[1] >= 64 && v4[1] <= 127) {
        score = 95;
      } else {
        return -1;
      }
    } else {
      if (v4[0] == 100 && v4[1] >= 64 && v4[1] <= 127) {
        score = 85;  // Tailscale / CGNAT overlay
      } else if (v4[0] == 192 && v4[1] == 168) {
        score = 65;
      } else if (v4[0] == 10) {
        score = 55;
      } else if (v4[0] == 172 && v4[1] >= 16 && v4[1] <= 31) {
        score = 35;
      } else {
        return -1;
      }
    }
    if (!primary_route_ipv4.empty() && ip == primary_route_ipv4) {
      score += 40;
    }
    return score;
  };

  int best_score = -1;
  std::string best_ip;
  for (const auto& c : candidates) {
    const int s = score_candidate(c);
    if (s > best_score) {
      best_score = s;
      best_ip = std::string(TrimWs(c.address));
    }
  }

  if (best_ip.empty() && !primary_route_ipv4.empty()) {
    WebDirectIpCandidate fallback{std::string(primary_route_ipv4), 24, false};
    if (score_candidate(fallback) > 0) {
      best_ip = fallback.address;
    }
  }

  return best_ip.empty() ? std::string("127.0.0.1") : best_ip;
}

// libjuice binds its host ICE UDP/TCP sockets to wildcard 0.0.0.0:<port> but
// skips 127.0.0.1 during interface enumeration (and on multi-NIC PCs with TUN
// adapters may enumerate a different NIC order). Given a gathered IPv4 host
// candidate and the exact local_ip that the browser's HTTPS socket reached,
// synthesize a companion host candidate pinned to target_local_ip:<port>.
inline std::optional<std::string> SynthesizeLocalHostIceCandidate(
    std::string_view raw_candidate,
    std::string_view target_local_ip,
    bool* out_is_virtual_tun = nullptr) {
  if (out_is_virtual_tun) *out_is_virtual_tun = false;
  raw_candidate = web_policy_detail::TrimWs(raw_candidate);
  target_local_ip = web_policy_detail::TrimWs(target_local_ip);
  if (raw_candidate.empty()) return std::nullopt;

  const bool had_attr_prefix = raw_candidate.rfind("a=", 0) == 0;
  const std::string body(had_attr_prefix ? raw_candidate.substr(2)
                                         : raw_candidate);
  std::istringstream iss(body);
  std::vector<std::string> tokens;
  std::string tok;
  while (iss >> tok) {
    tokens.push_back(std::move(tok));
  }
  // Standard ICE candidate format:
  // candidate:<foundation> <component> <transport> <priority> <ip> <port> typ host ...
  if (tokens.size() < 8 || tokens[0].rfind("candidate:", 0) != 0 ||
      tokens[6] != "typ" || tokens[7] != "host") {
    return std::nullopt;
  }

  uint8_t cand_v4[4]{};
  if (!web_policy_detail::ParseIpv4Bytes(tokens[4], cand_v4)) {
    return std::nullopt;
  }
  if (out_is_virtual_tun && IsLikelyVirtualTunIpv4(tokens[4], 0, false)) {
    *out_is_virtual_tun = true;
  }

  uint8_t target_v4[4]{};
  if (target_local_ip.empty() ||
      !web_policy_detail::ParseIpv4Bytes(target_local_ip, target_v4) ||
      target_v4[0] == 0 || target_v4[0] >= 224 ||
      tokens[4] == target_local_ip) {
    return std::nullopt;
  }

  tokens[0] = "candidate:ydlocal" + tokens[2];
  tokens[4] = std::string(target_local_ip);
  std::string out = had_attr_prefix ? "a=" : "";
  for (std::size_t i = 0; i < tokens.size(); ++i) {
    if (i > 0) out.push_back(' ');
    out += tokens[i];
  }
  return out;
}

// Modern browsers obfuscate host ICE candidates as "<uuid>.local" via mDNS.
// Under Clash/Sing-box TUN, Tailscale utun, or Wi-Fi AP multicast isolation,
// OS mDNS resolution for the browser's ephemeral .local name frequently times
// out even though WebViewerServer already sees the browser's exact IP on the
// authenticated /api/web/signal HTTPS socket. Synthesize a direct IP companion
// candidate pinned to remote_socket_ip:<port>.
inline std::optional<std::string> SynthesizeRemoteMdnsIceCandidate(
    std::string_view raw_candidate,
    std::string_view remote_socket_ip) {
  raw_candidate = web_policy_detail::TrimWs(raw_candidate);
  remote_socket_ip = web_policy_detail::TrimWs(remote_socket_ip);
  if (raw_candidate.empty() || remote_socket_ip.empty() ||
      !IsAllowedWebViewerPeerIp(remote_socket_ip)) {
    return std::nullopt;
  }
  if (remote_socket_ip.front() == '[' && remote_socket_ip.back() == ']' &&
      remote_socket_ip.size() > 2) {
    remote_socket_ip = remote_socket_ip.substr(1, remote_socket_ip.size() - 2);
  }
  if (remote_socket_ip.find('%') != std::string_view::npos ||
      remote_socket_ip.find(' ') != std::string_view::npos) {
    return std::nullopt;
  }

  const bool had_attr_prefix = raw_candidate.rfind("a=", 0) == 0;
  const std::string body(had_attr_prefix ? raw_candidate.substr(2)
                                         : raw_candidate);
  std::istringstream iss(body);
  std::vector<std::string> tokens;
  std::string tok;
  while (iss >> tok) {
    tokens.push_back(std::move(tok));
  }
  if (tokens.size() < 8 || tokens[0].rfind("candidate:", 0) != 0 ||
      tokens[6] != "typ" || tokens[7] != "host") {
    return std::nullopt;
  }

  std::string lower_addr;
  lower_addr.reserve(tokens[4].size());
  for (char c : tokens[4]) {
    lower_addr.push_back(
        static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  constexpr std::string_view kDotLocal = ".local";
  if (lower_addr.size() <= kDotLocal.size() ||
      lower_addr.compare(lower_addr.size() - kDotLocal.size(),
                         kDotLocal.size(), kDotLocal) != 0) {
    return std::nullopt;
  }

  tokens[0] = "candidate:ydpeer" + tokens[2];
  tokens[4] = std::string(remote_socket_ip);
  std::string out = had_attr_prefix ? "a=" : "";
  for (std::size_t i = 0; i < tokens.size(); ++i) {
    if (i > 0) out.push_back(' ');
    out += tokens[i];
  }
  return out;
}

}  // namespace crossdesk::lan

#endif

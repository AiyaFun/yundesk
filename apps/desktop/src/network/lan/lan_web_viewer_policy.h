/*
 * Clean-room Network Access Policy for YunDesk Embedded Browser WebRTC Viewer
 * Permits only private LAN, Tailscale/CGNAT overlay, link-local, ULA, and loopback peers.
 * Licensed under GPL-3.0-only.
 */

#ifndef _YUNDESK_LAN_WEB_VIEWER_POLICY_H_
#define _YUNDESK_LAN_WEB_VIEWER_POLICY_H_

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace crossdesk::lan {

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

}  // namespace crossdesk::lan

#endif

/*
 * Clean-room Zero-PII AI Diagnostics Report Builder for YunDesk
 * Licensed under GPL-3.0-only.
 */

#ifndef _YUNDESK_AI_DIAGNOSTICS_REPORT_H_
#define _YUNDESK_AI_DIAGNOSTICS_REPORT_H_

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "minirtc.h"

namespace crossdesk::gui_detail {

struct AiDiagnosticsSnapshot {
#ifdef CROSSDESK_VERSION
  std::string app_version = CROSSDESK_VERSION;
#else
  std::string app_version = "3.8.7";
#endif
  std::string local_platform;
  std::string remote_platform;
  bool connected = false;
  bool lan_session = false;
  bool relay = false;
  bool force_relay = false;
  bool srtp_active = false;
  uint32_t video_width = 0;
  uint32_t video_height = 0;
  int display_fps = 0;
  std::optional<int> decode_fps;
  std::optional<int> target_fps;
  std::optional<double> smoothed_rtt_ms;
  int raw_rtt_ms = -1;
  std::optional<double> video_latency_ms;
  std::string remote_encoder;
  std::string local_decoder;
  std::string hevc_timeout_stream;
  MiniRtcNetTrafficStats net_stats{};
};

namespace ai_diag_detail {

inline std::string_view TrimAscii(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
  return text;
}

inline std::string_view StripEndpointPort(std::string_view ep) {
  ep = TrimAscii(ep);
  if (ep.empty()) return ep;
  // Handle arrow chains like "hostname:52888 -> 192.168.1.5:52888" by taking the active socket address.
  const auto arrow = ep.rfind("->");
  if (arrow != std::string_view::npos) {
    ep = TrimAscii(ep.substr(arrow + 2));
  }
  const auto utf8_arrow = ep.rfind("\xE2\x86\x92");  // "→"
  if (utf8_arrow != std::string_view::npos) {
    ep = TrimAscii(ep.substr(utf8_arrow + 3));
  }
  if (ep.empty()) return ep;
  if (ep.front() == '[') {
    const auto close = ep.find(']');
    if (close != std::string_view::npos) {
      ep = ep.substr(1, close - 1);
    }
  } else {
    const auto first_colon = ep.find(':');
    const auto last_colon = ep.rfind(':');
    if (first_colon != std::string_view::npos && first_colon == last_colon) {
      ep = ep.substr(0, last_colon);
    }
  }
  const auto zone = ep.find('%');
  if (zone != std::string_view::npos) {
    ep = ep.substr(0, zone);
  }
  return TrimAscii(ep);
}

inline bool ParseIpv4Octets(std::string_view host, uint8_t out[4]) {
  if (host.empty() || host.size() > 15) return false;
  int part = 0;
  int accum = 0;
  int digits = 0;
  for (size_t i = 0; i <= host.size(); ++i) {
    if (i == host.size() || host[i] == '.') {
      if (digits == 0 || accum > 255 || part >= 4) return false;
      out[part++] = static_cast<uint8_t>(accum);
      accum = 0;
      digits = 0;
    } else if (host[i] >= '0' && host[i] <= '9') {
      accum = accum * 10 + (host[i] - '0');
      ++digits;
      if (digits > 3) return false;
    } else {
      return false;
    }
  }
  return part == 4;
}

inline std::string ToLowerAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return out;
}

inline bool IsWordChar(char c) {
  const auto uc = static_cast<unsigned char>(c);
  return std::isalnum(uc) != 0 || c == '_' || c == '-';
}

}  // namespace ai_diag_detail

// Classifies an endpoint into a topology bucket without revealing any IP, port, or hostname.
inline std::string ClassifyEndpointTopology(std::string_view raw_endpoint) {
  using namespace ai_diag_detail;
  std::string_view host = StripEndpointPort(raw_endpoint);
  if (host.empty()) return "none";

  std::string lower = ToLowerAscii(host);
  if (lower.rfind("::ffff:", 0) == 0) {
    host = host.substr(7);
    lower = lower.substr(7);
  }

  uint8_t v4[4]{};
  if (ParseIpv4Octets(host, v4)) {
    if (v4[0] == 127) return "ipv4-loopback";
    if (v4[0] == 100 && (v4[1] >= 64 && v4[1] <= 127)) return "ipv4-tailnet-cgnat";
    if (v4[0] == 10 ||
        (v4[0] == 172 && v4[1] >= 16 && v4[1] <= 31) ||
        (v4[0] == 192 && v4[1] == 168)) {
      return "ipv4-lan-private";
    }
    if (v4[0] == 169 && v4[1] == 254) return "ipv4-link-local";
    return "ipv4-public";
  }

  if (lower.find(':') != std::string::npos) {
    if (lower == "::1") return "ipv6-loopback";
    if (lower.rfind("fd7a:115c:a1e0:", 0) == 0) return "ipv6-tailnet-ula";
    if (lower.rfind("fe80:", 0) == 0) return "ipv6-link-local";
    if (lower.rfind("fc", 0) == 0 || lower.rfind("fd", 0) == 0) return "ipv6-lan-ula";
    return "ipv6-public";
  }

  return "hostname-redacted";
}

// Defensive zero-PII scrubber for free-form strings (codec labels, stream names, platform strings).
// Redacts IPv4/IPv6 literals, port suffixes, YDS-/YDM-/YD- tokens, and 9-digit device IDs.
inline std::string RedactSensitiveDiagnosticsText(std::string_view input) {
  using namespace ai_diag_detail;
  std::string out;
  out.reserve(input.size());

  size_t i = 0;
  while (i < input.size()) {
    // 1. Bracketed IPv6 literal: [2001:db8::1]:52888
    if (input[i] == '[') {
      const size_t close = input.find(']', i + 1);
      if (close != std::string_view::npos && close > i + 2) {
        const std::string_view inside = input.substr(i + 1, close - i - 1);
        if (inside.find(':') != std::string_view::npos) {
          size_t end = close + 1;
          if (end < input.size() && input[end] == ':') {
            ++end;
            while (end < input.size() && std::isdigit(static_cast<unsigned char>(input[end]))) {
              ++end;
            }
          }
          out += "<redacted-ipv6>";
          i = end;
          continue;
        }
      }
    }

    // 2. YunDesk tokens: YDS-..., YDM-..., YD-XXXX-XXXX
    if ((i == 0 || !IsWordChar(input[i - 1])) &&
        i + 3 < input.size() &&
        (input[i] == 'Y' || input[i] == 'y') &&
        (input[i + 1] == 'D' || input[i + 1] == 'd')) {
      const char third = input[i + 2];
      if (third == '-' ||
          ((third == 'S' || third == 's' || third == 'M' || third == 'm') &&
           i + 4 < input.size() && input[i + 3] == '-')) {
        size_t end = i + 3;
        while (end < input.size() &&
               (IsWordChar(input[end]) || input[end] == '+' ||
                input[end] == '/' || input[end] == '=')) {
          ++end;
        }
        out += "<redacted-token>";
        i = end;
        continue;
      }
    }

    // 3. IPv4 literal (with optional :port) or standalone 9-digit device ID
    if (std::isdigit(static_cast<unsigned char>(input[i])) &&
        (i == 0 || !std::isalnum(static_cast<unsigned char>(input[i - 1])))) {
      size_t j = i;
      int dots = 0;
      while (j < input.size() &&
             (std::isdigit(static_cast<unsigned char>(input[j])) || input[j] == '.')) {
        if (input[j] == '.') ++dots;
        ++j;
      }
      uint8_t octets[4]{};
      if (dots == 3 && ParseIpv4Octets(input.substr(i, j - i), octets)) {
        if (j < input.size() && input[j] == ':') {
          size_t k = j + 1;
          while (k < input.size() && std::isdigit(static_cast<unsigned char>(input[k]))) {
            ++k;
          }
          if (k > j + 1) j = k;
        }
        out += "<redacted-ip>";
        i = j;
        continue;
      }

      // Check standalone 9-digit device ID (e.g. "123456789" or "123 456 789")
      size_t d = i;
      while (d < input.size() && std::isdigit(static_cast<unsigned char>(input[d]))) {
        ++d;
      }
      if (d - i == 9 &&
          (d == input.size() || !std::isalnum(static_cast<unsigned char>(input[d])))) {
        out += "<redacted-id>";
        i = d;
        continue;
      }
    }

    // 4. Bare IPv6 address (2+ colons across hex/colon token)
    if (std::isxdigit(static_cast<unsigned char>(input[i])) || input[i] == ':') {
      if (i == 0 || (!std::isalnum(static_cast<unsigned char>(input[i - 1])) && input[i - 1] != ':')) {
        size_t j = i;
        int colons = 0;
        int hex_chars = 0;
        while (j < input.size() &&
               (std::isxdigit(static_cast<unsigned char>(input[j])) || input[j] == ':')) {
          if (input[j] == ':') ++colons;
          else ++hex_chars;
          ++j;
        }
        if (colons >= 2 && hex_chars >= 2) {
          out += "<redacted-ipv6>";
          i = j;
          continue;
        }
      }
    }

    out.push_back(input[i]);
    ++i;
  }
  return out;
}

inline std::string FormatCompactBitrateForAi(uint32_t bps) {
  char buf[32]{};
  if (bps >= 1000000) {
    std::snprintf(buf, sizeof(buf), "%.2f Mbps", static_cast<double>(bps) / 1000000.0);
  } else if (bps >= 1000) {
    std::snprintf(buf, sizeof(buf), "%.1f kbps", static_cast<double>(bps) / 1000.0);
  } else {
    std::snprintf(buf, sizeof(buf), "%u bps", bps);
  }
  return buf;
}

inline std::string FormatLossPctForAi(float loss_rate) {
  char buf[24]{};
  const double pct = std::clamp(static_cast<double>(loss_rate) * 100.0, 0.0, 100.0);
  std::snprintf(buf, sizeof(buf), "%.2f%%", pct);
  return buf;
}

inline std::string BuildAiDiagnosticsReport(const AiDiagnosticsSnapshot& snap) {
  const std::string local_topo = ClassifyEndpointTopology(snap.net_stats.local_endpoint);
  const std::string remote_topo = ClassifyEndpointTopology(snap.net_stats.remote_endpoint);

  std::string transport_mode = "disconnected";
  if (snap.connected) {
    if (snap.lan_session) {
      transport_mode = "lan-direct";
    } else if (snap.relay) {
      transport_mode = snap.force_relay ? "turn-relay-forced" : "turn-relay";
    } else if (local_topo.find("tailnet") != std::string::npos ||
               remote_topo.find("tailnet") != std::string::npos) {
      transport_mode = "p2p-tailnet";
    } else if (local_topo.find("lan") != std::string::npos &&
               remote_topo.find("lan") != std::string::npos) {
      transport_mode = "p2p-lan";
    } else {
      transport_mode = "p2p-direct";
    }
  }

  const std::string encoder = snap.remote_encoder.empty()
      ? "unknown"
      : RedactSensitiveDiagnosticsText(snap.remote_encoder);
  const std::string decoder = snap.local_decoder.empty()
      ? "unknown"
      : RedactSensitiveDiagnosticsText(snap.local_decoder);
  const std::string version = snap.app_version.empty()
      ? "unknown"
      : RedactSensitiveDiagnosticsText(snap.app_version);
  const std::string local_os = snap.local_platform.empty()
      ? "unknown"
      : RedactSensitiveDiagnosticsText(snap.local_platform);
  const std::string remote_os = snap.remote_platform.empty()
      ? "unknown"
      : RedactSensitiveDiagnosticsText(snap.remote_platform);

  std::vector<std::string> hints;
  if (!snap.connected) {
    hints.emplace_back("session_not_connected");
  } else {
    if (snap.relay && !snap.force_relay) {
      hints.emplace_back("relay_active_check_udp_firewall_or_symmetric_nat");
    }
    if (!snap.srtp_active) {
      hints.emplace_back("srtp_inactive");
    }
    if (snap.net_stats.video_inbound_stats.loss_rate >= 0.02f) {
      hints.emplace_back("high_video_packet_loss_above_2pct");
    }
    if (snap.smoothed_rtt_ms && *snap.smoothed_rtt_ms >= 120.0) {
      hints.emplace_back("high_rtt_above_120ms_check_derp_or_relay_region");
    }
    if (!snap.hevc_timeout_stream.empty()) {
      hints.emplace_back("hevc_decode_timeout_fallback_active");
    }
    if (snap.target_fps && snap.decode_fps && *snap.target_fps >= 30 &&
        *snap.decode_fps * 2 < *snap.target_fps) {
      hints.emplace_back("decode_fps_below_50pct_of_target");
    }
  }
  if (hints.empty()) {
    hints.emplace_back("healthy");
  }

  std::ostringstream out;
  out << "YunDesk Diagnostics: v1 (zero-pii)\n";
  out << "Version: " << version << "\n";
  out << "Platform: " << local_os << " -> " << remote_os << "\n";
  out << "Transport: " << transport_mode
      << " (srtp=" << (snap.srtp_active ? "on" : "off") << ")\n";
  out << "Topology: " << local_topo << " <-> " << remote_topo << "\n";

  out << "Video: ";
  if (snap.video_width > 0 && snap.video_height > 0) {
    out << snap.video_width << "x" << snap.video_height;
  } else {
    out << "unknown";
  }
  out << " | fps=" << snap.display_fps << "/"
      << (snap.decode_fps ? std::to_string(*snap.decode_fps) : "-") << "/"
      << (snap.target_fps ? std::to_string(*snap.target_fps) : "-")
      << " (display/decode/target)\n";

  out << "Codecs: " << encoder << " -> " << decoder << "\n";

  out << "Latency: rtt=";
  if (snap.smoothed_rtt_ms) {
    out << static_cast<int>(std::lround(*snap.smoothed_rtt_ms)) << "ms";
  } else if (snap.raw_rtt_ms >= 0) {
    out << snap.raw_rtt_ms << "ms";
  } else {
    out << "n/a";
  }
  out << ", video=";
  if (snap.video_latency_ms) {
    out << static_cast<int>(std::lround(*snap.video_latency_ms)) << "ms\n";
  } else {
    out << "n/a\n";
  }

  out << "VideoRxTx: in=" << FormatCompactBitrateForAi(snap.net_stats.video_inbound_stats.bitrate)
      << " (" << snap.net_stats.video_inbound_stats.rtp_packet_count << " pkts, loss="
      << FormatLossPctForAi(snap.net_stats.video_inbound_stats.loss_rate) << ")"
      << ", out=" << FormatCompactBitrateForAi(snap.net_stats.video_outbound_stats.bitrate) << "\n";
  out << "TotalRxTx: in=" << FormatCompactBitrateForAi(snap.net_stats.total_inbound_stats.bitrate)
      << " (loss=" << FormatLossPctForAi(snap.net_stats.total_inbound_stats.loss_rate) << ")"
      << ", out=" << FormatCompactBitrateForAi(snap.net_stats.total_outbound_stats.bitrate) << "\n";

  out << "Hints: ";
  for (size_t i = 0; i < hints.size(); ++i) {
    if (i > 0) out << ", ";
    out << hints[i];
  }
  out << "\n";
  return out.str();
}

}  // namespace crossdesk::gui_detail

#endif

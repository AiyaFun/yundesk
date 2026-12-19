#include "runtime/ai_diagnostics_report.h"

#include <cstring>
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
  using namespace crossdesk::gui_detail;
  bool ok = true;

  // 1. Topology classification without leaking real addresses
  ok &= Expect(ClassifyEndpointTopology("192.168.31.42:52888") == "ipv4-lan-private",
               "192.168.x.x should classify as ipv4-lan-private");
  ok &= Expect(ClassifyEndpointTopology("10.0.4.12:60123") == "ipv4-lan-private",
               "10.x.x.x should classify as ipv4-lan-private");
  ok &= Expect(ClassifyEndpointTopology("172.20.1.9:52888") == "ipv4-lan-private",
               "172.16-31.x.x should classify as ipv4-lan-private");
  ok &= Expect(ClassifyEndpointTopology("100.88.12.34:41641") == "ipv4-tailnet-cgnat",
               "100.64/10 should classify as ipv4-tailnet-cgnat");
  ok &= Expect(ClassifyEndpointTopology("[fd7a:115c:a1e0::1234]:52888") == "ipv6-tailnet-ula",
               "Tailscale IPv6 ULA should classify as ipv6-tailnet-ula");
  ok &= Expect(ClassifyEndpointTopology("office-mac.local:52888 -> 192.168.1.9:52888") ==
                   "ipv4-lan-private",
               "DNS arrow chain should resolve active private socket topology");
  ok &= Expect(ClassifyEndpointTopology("203.0.113.55:54321") == "ipv4-public",
               "Public IPv4 should classify as ipv4-public");
  ok &= Expect(ClassifyEndpointTopology("") == "none",
               "Empty endpoint should classify as none");

  // 2. Free-form redaction guarantees
  const std::string dirty =
      "Encoder on 192.168.1.88:52888 id=987654321 token=YDS-AbCdEf123 cross=YD-4F9A-88BC "
      "mutual=YDM-SecretKey99 ipv6=[2001:db8:85a3::8a2e:370:7334]:9099";
  const std::string clean = RedactSensitiveDiagnosticsText(dirty);
  ok &= Expect(clean.find("192.168.1.88") == std::string::npos, "IPv4 must be redacted");
  ok &= Expect(clean.find("52888") == std::string::npos, "Port must be redacted");
  ok &= Expect(clean.find("987654321") == std::string::npos, "9-digit ID must be redacted");
  ok &= Expect(clean.find("AbCdEf123") == std::string::npos, "YDS token must be redacted");
  ok &= Expect(clean.find("4F9A-88BC") == std::string::npos, "YD cross token must be redacted");
  ok &= Expect(clean.find("SecretKey99") == std::string::npos, "YDM token must be redacted");
  ok &= Expect(clean.find("2001:db8") == std::string::npos, "IPv6 must be redacted");

  // 3. Full report generation: Zero PII + accurate hints
  AiDiagnosticsSnapshot snap;
  snap.app_version = "3.7.0";
  snap.local_platform = "macOS";
  snap.remote_platform = "Windows";
  snap.connected = true;
  snap.relay = true;
  snap.force_relay = false;
  snap.srtp_active = true;
  snap.video_width = 2560;
  snap.video_height = 1440;
  snap.display_fps = 58;
  snap.decode_fps = 59;
  snap.target_fps = 60;
  snap.smoothed_rtt_ms = 142.4;
  snap.video_latency_ms = 34.2;
  snap.remote_encoder = "NVENC HEVC (host 10.12.34.56:9099)";
  snap.local_decoder = "VideoToolbox HEVC";
  std::snprintf(snap.net_stats.local_endpoint, sizeof(snap.net_stats.local_endpoint),
                "100.92.10.5:51234");
  std::snprintf(snap.net_stats.remote_endpoint, sizeof(snap.net_stats.remote_endpoint),
                "203.0.113.9:3478");
  snap.net_stats.video_inbound_stats = {8500000, 12400, 0.032f};
  snap.net_stats.total_inbound_stats = {8750000, 13100, 0.030f};

  const std::string report = BuildAiDiagnosticsReport(snap);
  ok &= Expect(report.find("100.92.10.5") == std::string::npos,
               "Report must never contain local IP");
  ok &= Expect(report.find("203.0.113.9") == std::string::npos,
               "Report must never contain remote IP");
  ok &= Expect(report.find("10.12.34.56") == std::string::npos,
               "Report must scrub IP inside encoder name");
  ok &= Expect(report.find("Transport: turn-relay (srtp=on)") != std::string::npos,
               "Report should show relay transport state");
  ok &= Expect(report.find("Topology: ipv4-tailnet-cgnat <-> ipv4-public") != std::string::npos,
               "Report should show anonymized endpoint topology");
  ok &= Expect(report.find("relay_active_check_udp_firewall_or_symmetric_nat") != std::string::npos,
               "Report should include relay diagnostic hint");
  ok &= Expect(report.find("high_video_packet_loss_above_2pct") != std::string::npos,
               "Report should include high loss diagnostic hint");
  ok &= Expect(report.find("high_rtt_above_120ms_check_derp_or_relay_region") != std::string::npos,
               "Report should include high RTT diagnostic hint");

  if (!ok) return 1;
  std::cout << "ai_diagnostics_report_test passed\n";
  return 0;
}

#include "wake_on_lan.h"

#include <cstring>
#include <iostream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

bool Expect(bool cond, const char* msg) {
  if (cond) return true;
  std::cerr << "FAIL: " << msg << "\n";
  return false;
}

}  // namespace

int main() {
  using namespace crossdesk::wol;
  bool ok = true;

  // 1. MAC format parsing & normalization
  ok &= Expect(NormalizeMacAddress("a4:83:e7:12:34:56") == "A4:83:E7:12:34:56",
               "colon lowercase MAC should normalize");
  ok &= Expect(NormalizeMacAddress("  A4-83-E7-12-34-56 ") == "A4:83:E7:12:34:56",
               "hyphen MAC with whitespace should normalize");
  ok &= Expect(NormalizeMacAddress("a483.e712.3456") == "A4:83:E7:12:34:56",
               "Cisco dotted MAC should normalize");
  ok &= Expect(NormalizeMacAddress("A483E7123456") == "A4:83:E7:12:34:56",
               "compact 12-hex MAC should normalize");

  // 2. Reject invalid / broadcast / zero / multicast MACs
  ok &= Expect(NormalizeMacAddress("00:00:00:00:00:00").empty(),
               "all-zero MAC must be rejected");
  ok &= Expect(NormalizeMacAddress("FF:FF:FF:FF:FF:FF").empty(),
               "broadcast MAC must be rejected");
  ok &= Expect(NormalizeMacAddress("01:00:5E:12:34:56").empty(),
               "multicast MAC (LSB of first byte = 1) must be rejected");
  ok &= Expect(NormalizeMacAddress("A4:83-E7:12:34:56").empty(),
               "mixed separators must be rejected");
  ok &= Expect(NormalizeMacAddress("A4:83:E7:12:34").empty(),
               "short MAC must be rejected");

  // 3. Magic packet byte layout (6x 0xFF + 16x MAC = 102 bytes)
  std::array<uint8_t, kMacAddressBytes> mac{};
  ok &= Expect(ParseMacAddress("A4:83:E7:12:34:56", mac), "ParseMacAddress should succeed");
  const auto pkt = BuildMagicPacket(mac);
  ok &= Expect(pkt.size() == 102, "Magic packet must be 102 bytes");
  for (std::size_t i = 0; i < 6; ++i) {
    ok &= Expect(pkt[i] == 0xFF, "Header bytes 0..5 must be 0xFF");
  }
  for (std::size_t rep = 0; rep < 16; ++rep) {
    ok &= Expect(std::memcmp(pkt.data() + 6 + rep * 6, mac.data(), 6) == 0,
                 "Each of 16 MAC repetitions must match");
  }

  // 4. Directed broadcast math
  ok &= Expect(ComputeIpv4DirectedBroadcast("192.168.31.42", 24) == "192.168.31.255",
               "/24 directed broadcast mismatch");
  ok &= Expect(ComputeIpv4DirectedBroadcast("10.12.34.56", 16) == "10.12.255.255",
               "/16 directed broadcast mismatch");
  ok &= Expect(ComputeIpv4DirectedBroadcast("172.16.5.9", 20) == "172.16.15.255",
               "/20 directed broadcast mismatch");
  ok &= Expect(ComputeIpv4DirectedBroadcast("192.168.1.1", 32).empty(),
               "/32 has no directed broadcast");
  ok &= Expect(ComputeIpv4DirectedBroadcastFromMask("192.168.50.10", "255.255.255.0") ==
                   "192.168.50.255",
               "netmask directed broadcast mismatch");

  // 5. End-to-end loopback UDP socket delivery test
#ifndef _WIN32
  const int rx = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  ok &= Expect(rx >= 0, "loopback receiver socket must open");
  if (rx >= 0) {
    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind_addr.sin_port = 0;
    ok &= Expect(::bind(rx, reinterpret_cast<const sockaddr*>(&bind_addr),
                        sizeof(bind_addr)) == 0,
                 "loopback bind must succeed");
    socklen_t len = sizeof(bind_addr);
    ok &= Expect(::getsockname(rx, reinterpret_cast<sockaddr*>(&bind_addr), &len) == 0,
                 "getsockname must succeed");
    const uint16_t port = ntohs(bind_addr.sin_port);

    timeval tv{1, 0};
    ::setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    WakeRequest req;
    req.mac = "A4:83:E7:12:34:56";
    req.broadcast_ip = "127.0.0.1";
    req.port = port;
    req.also_port_7 = false;
    req.fanout_local_interfaces = false;
    const WakeResult res = SendWakeOnLan(req);
    ok &= Expect(res.ok && res.packets_sent == 1,
                 "SendWakeOnLan to loopback must succeed with 1 packet");

    std::array<uint8_t, 128> rx_buf{};
    const ssize_t got = ::recv(rx, rx_buf.data(), rx_buf.size(), 0);
    ok &= Expect(got == 102, "Loopback receiver must receive exact 102-byte magic packet");
    ok &= Expect(got == 102 && std::memcmp(rx_buf.data(), pkt.data(), 102) == 0,
                 "Received UDP payload must match 102-byte magic packet byte-for-byte");
    ::close(rx);
  }
#endif

  if (!ok) return 1;
  std::cout << "wake_on_lan_test passed\n";
  return 0;
}

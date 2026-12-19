/*
 * Clean-room Wake-on-LAN (Magic Packet + Local Subnet Discovery) for YunDesk
 * Licensed under GPL-3.0-only.
 */

#ifndef _YUNDESK_WAKE_ON_LAN_H_
#define _YUNDESK_WAKE_ON_LAN_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace crossdesk::wol {

inline constexpr std::size_t kMacAddressBytes = 6;
inline constexpr std::size_t kMagicPacketBytes = 6 + 16 * kMacAddressBytes;  // 102 bytes

struct LocalHostNetInfo {
  std::string mac;
  std::string ipv4;
  std::string directed_broadcast;
};

struct WakeRequest {
  std::string mac;
  std::string broadcast_ip;
  uint16_t port = 9;
  bool also_port_7 = true;
  bool fanout_local_interfaces = true;
};

struct WakeResult {
  bool ok = false;
  std::string normalized_mac;
  std::size_t packets_sent = 0;
  std::vector<std::string> targets;
  std::string error;
};

// Parses unicast Ethernet MAC in AA:BB:CC:DD:EE:FF, AA-BB-CC-DD-EE-FF,
// AABB.CCDD.EEFF, or AABBCCDDEEFF format. Rejects all-zero, broadcast, and multicast MACs.
bool ParseMacAddress(std::string_view text, std::array<uint8_t, kMacAddressBytes>& out);

// Formats 6-byte MAC as uppercase "AA:BB:CC:DD:EE:FF".
std::string FormatMacAddress(const std::array<uint8_t, kMacAddressBytes>& mac);

// Returns canonical uppercase "AA:BB:CC:DD:EE:FF", or empty string if invalid.
std::string NormalizeMacAddress(std::string_view text);

// Builds standard 102-byte WoL magic packet (6x 0xFF + 16x 6-byte MAC).
std::array<uint8_t, kMagicPacketBytes> BuildMagicPacket(
    const std::array<uint8_t, kMacAddressBytes>& mac);

// Computes IPv4 subnet directed broadcast (e.g. "192.168.1.42", 24 -> "192.168.1.255").
// Returns empty string for invalid IPv4 or point-to-point prefixes (/31, /32, /0).
std::string ComputeIpv4DirectedBroadcast(std::string_view ipv4, uint8_t prefix_len);
std::string ComputeIpv4DirectedBroadcastFromMask(std::string_view ipv4,
                                                 std::string_view netmask);

// Discovers active local non-loopback physical IPv4 subnet directed broadcast addresses.
std::vector<std::string> DiscoverLocalBroadcastTargets();

// Discovers this machine's primary physical unicast MAC, LAN IPv4, and directed broadcast.
LocalHostNetInfo DiscoverPrimaryHostNetInfo();

// Sends UDP Wake-on-LAN magic packets to the requested broadcast/target and local subnets.
WakeResult SendWakeOnLan(const WakeRequest& request);

}  // namespace crossdesk::wol

#endif

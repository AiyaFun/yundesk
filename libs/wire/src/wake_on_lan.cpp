/*
 * Clean-room Wake-on-LAN (Magic Packet + Local Subnet Discovery) for YunDesk
 * Licensed under GPL-3.0-only.
 */

#include "wake_on_lan.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <net/if_dl.h>
#include <net/if_types.h>
#elif defined(__linux__)
#include <linux/if_packet.h>
#endif
#endif

namespace crossdesk::wol {
namespace {

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

bool ParseIpv4HostOrder(std::string_view text, uint32_t& out_host_order) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
  if (text.empty() || text.size() > 15) return false;
  uint32_t result = 0;
  int part = 0;
  int accum = 0;
  int digits = 0;
  for (std::size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '.') {
      if (digits == 0 || accum > 255 || part >= 4) return false;
      result = (result << 8) | static_cast<uint32_t>(accum);
      ++part;
      accum = 0;
      digits = 0;
    } else if (text[i] >= '0' && text[i] <= '9') {
      accum = accum * 10 + (text[i] - '0');
      ++digits;
      if (digits > 3) return false;
    } else {
      return false;
    }
  }
  if (part != 4) return false;
  out_host_order = result;
  return true;
}

std::string FormatIpv4HostOrder(uint32_t addr) {
  char buf[16]{};
  std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                (addr >> 24) & 0xFFu,
                (addr >> 16) & 0xFFu,
                (addr >> 8) & 0xFFu,
                addr & 0xFFu);
  return buf;
}

bool IsValidUnicastMacBytes(const std::array<uint8_t, kMacAddressBytes>& mac) {
  bool all_zero = true;
  bool all_ff = true;
  for (uint8_t b : mac) {
    if (b != 0x00) all_zero = false;
    if (b != 0xFF) all_ff = false;
  }
  if (all_zero || all_ff) return false;
  // Reject IEEE 802 group/multicast bit (LSB of first octet).
  if ((mac[0] & 0x01u) != 0) return false;
  return true;
}

bool IsVirtualOrTunnelInterfaceName(std::string_view name) {
  const char* prefixes[] = {
      "lo", "utun", "tun", "tap", "wg", "tailscale", "zt", "docker",
      "br-", "veth", "virbr", "vmnet", "vboxnet", "awdl", "llw", "gif", "stf"};
  for (const char* p : prefixes) {
    const std::size_t len = std::strlen(p);
    if (name.size() >= len && name.substr(0, len) == p) return true;
  }
  return false;
}

bool IsLanPrivateOrRoutableIpv4(uint32_t host_ip) {
  const uint8_t a = static_cast<uint8_t>((host_ip >> 24) & 0xFFu);
  const uint8_t b = static_cast<uint8_t>((host_ip >> 16) & 0xFFu);
  if (a == 0 || a == 127 || a >= 224) return false;
  if (a == 169 && b == 254) return false;  // APIPA link-local
  if (a == 100 && (b >= 64 && b <= 127)) return false;  // CGNAT / Tailscale overlay
  return true;
}

void AppendUnique(std::vector<std::string>& list, const std::string& item) {
  if (item.empty()) return;
  if (std::find(list.begin(), list.end(), item) == list.end()) {
    list.push_back(item);
  }
}

}  // namespace

bool ParseMacAddress(std::string_view text, std::array<uint8_t, kMacAddressBytes>& out) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
  if (text.empty()) return false;

  std::array<uint8_t, 12> nibbles{};
  std::size_t count = 0;
  char sep = '\0';
  int group_digits = 0;

  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    const int hv = HexValue(c);
    if (hv >= 0) {
      if (count >= 12) return false;
      nibbles[count++] = static_cast<uint8_t>(hv);
      ++group_digits;
      if (sep == ':' || sep == '-') {
        if (group_digits > 2) return false;
      } else if (sep == '.') {
        if (group_digits > 4) return false;
      }
    } else if (c == ':' || c == '-' || c == '.') {
      if (group_digits == 0) return false;
      if (sep == '\0') {
        sep = c;
      } else if (sep != c) {
        return false;
      }
      if ((sep == ':' || sep == '-') && group_digits != 2) return false;
      if (sep == '.' && group_digits != 4) return false;
      group_digits = 0;
    } else {
      return false;
    }
  }

  if (count != 12) return false;
  if ((sep == ':' || sep == '-') && group_digits != 2) return false;
  if (sep == '.' && group_digits != 4) return false;

  for (std::size_t i = 0; i < kMacAddressBytes; ++i) {
    out[i] = static_cast<uint8_t>((nibbles[i * 2] << 4) | nibbles[i * 2 + 1]);
  }
  return IsValidUnicastMacBytes(out);
}

std::string FormatMacAddress(const std::array<uint8_t, kMacAddressBytes>& mac) {
  char buf[18]{};
  std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return buf;
}

std::string NormalizeMacAddress(std::string_view text) {
  std::array<uint8_t, kMacAddressBytes> mac{};
  if (!ParseMacAddress(text, mac)) return {};
  return FormatMacAddress(mac);
}

std::array<uint8_t, kMagicPacketBytes> BuildMagicPacket(
    const std::array<uint8_t, kMacAddressBytes>& mac) {
  std::array<uint8_t, kMagicPacketBytes> packet{};
  packet.fill(0xFF);
  for (std::size_t rep = 0; rep < 16; ++rep) {
    std::memcpy(packet.data() + 6 + rep * kMacAddressBytes, mac.data(), kMacAddressBytes);
  }
  return packet;
}

std::string ComputeIpv4DirectedBroadcast(std::string_view ipv4, uint8_t prefix_len) {
  if (prefix_len == 0 || prefix_len >= 31) return {};
  uint32_t ip = 0;
  if (!ParseIpv4HostOrder(ipv4, ip)) return {};
  const uint32_t mask = (~uint32_t{0}) << (32 - prefix_len);
  const uint32_t bcast = (ip & mask) | (~mask);
  if (bcast == 0 || bcast == 0xFFFFFFFFu) return {};
  return FormatIpv4HostOrder(bcast);
}

std::string ComputeIpv4DirectedBroadcastFromMask(std::string_view ipv4,
                                                 std::string_view netmask) {
  uint32_t ip = 0;
  uint32_t mask = 0;
  if (!ParseIpv4HostOrder(ipv4, ip) || !ParseIpv4HostOrder(netmask, mask)) return {};
  if (mask == 0 || mask >= 0xFFFFFFFEu) return {};
  // Ensure contiguous subnet mask
  const uint32_t inv = ~mask;
  if ((inv & (inv + 1u)) != 0) return {};
  const uint32_t bcast = (ip & mask) | inv;
  return FormatIpv4HostOrder(bcast);
}

std::vector<std::string> DiscoverLocalBroadcastTargets() {
  std::vector<std::string> targets;
#ifdef _WIN32
  ULONG buf_len = 16384;
  std::vector<uint8_t> buffer(buf_len);
  auto* adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
  ULONG rc = GetAdaptersAddresses(AF_INET,
                                  GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                      GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, adapters, &buf_len);
  if (rc == ERROR_BUFFER_OVERFLOW) {
    buffer.resize(buf_len);
    adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
    rc = GetAdaptersAddresses(AF_INET,
                              GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                  GAA_FLAG_SKIP_DNS_SERVER,
                              nullptr, adapters, &buf_len);
  }
  if (rc == NO_ERROR) {
    for (auto* cur = adapters; cur != nullptr; cur = cur->Next) {
      if (cur->OperStatus != IfOperStatusUp ||
          cur->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
          cur->IfType == IF_TYPE_TUNNEL) {
        continue;
      }
      for (auto* ua = cur->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
        if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
        const auto* sin = reinterpret_cast<const sockaddr_in*>(ua->Address.lpSockaddr);
        const uint32_t host_ip = ntohl(sin->sin_addr.s_addr);
        if (!IsLanPrivateOrRoutableIpv4(host_ip)) continue;
        const auto bcast = ComputeIpv4DirectedBroadcast(
            FormatIpv4HostOrder(host_ip), ua->OnLinkPrefixLength);
        AppendUnique(targets, bcast);
      }
    }
  }
#else
  ifaddrs* ifap = nullptr;
  if (getifaddrs(&ifap) == 0 && ifap != nullptr) {
    for (auto* ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next) {
      if (!ifa->ifa_addr || !ifa->ifa_name) continue;
      if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0) continue;
      if (IsVirtualOrTunnelInterfaceName(ifa->ifa_name)) continue;
      if (ifa->ifa_addr->sa_family != AF_INET) continue;
      const auto* sin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_addr);
      const uint32_t host_ip = ntohl(sin->sin_addr.s_addr);
      if (!IsLanPrivateOrRoutableIpv4(host_ip)) continue;

      if ((ifa->ifa_flags & IFF_BROADCAST) != 0 && ifa->ifa_broadaddr &&
          ifa->ifa_broadaddr->sa_family == AF_INET) {
        const auto* bsin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_broadaddr);
        const uint32_t bcast = ntohl(bsin->sin_addr.s_addr);
        if (bcast != 0 && bcast != 0xFFFFFFFFu) {
          AppendUnique(targets, FormatIpv4HostOrder(bcast));
          continue;
        }
      }
      if (ifa->ifa_netmask && ifa->ifa_netmask->sa_family == AF_INET) {
        const auto* msin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_netmask);
        const std::string bcast = ComputeIpv4DirectedBroadcastFromMask(
            FormatIpv4HostOrder(host_ip),
            FormatIpv4HostOrder(ntohl(msin->sin_addr.s_addr)));
        AppendUnique(targets, bcast);
      }
    }
    freeifaddrs(ifap);
  }
#endif
  return targets;
}

LocalHostNetInfo DiscoverPrimaryHostNetInfo() {
  LocalHostNetInfo info;
#ifdef _WIN32
  ULONG buf_len = 16384;
  std::vector<uint8_t> buffer(buf_len);
  auto* adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
  ULONG rc = GetAdaptersAddresses(AF_INET,
                                  GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                      GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, adapters, &buf_len);
  if (rc == ERROR_BUFFER_OVERFLOW) {
    buffer.resize(buf_len);
    adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
    rc = GetAdaptersAddresses(AF_INET,
                              GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                  GAA_FLAG_SKIP_DNS_SERVER,
                              nullptr, adapters, &buf_len);
  }
  if (rc == NO_ERROR) {
    for (auto* cur = adapters; cur != nullptr; cur = cur->Next) {
      if (cur->OperStatus != IfOperStatusUp ||
          cur->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
          cur->IfType == IF_TYPE_TUNNEL ||
          cur->PhysicalAddressLength != kMacAddressBytes) {
        continue;
      }
      std::array<uint8_t, kMacAddressBytes> mac{};
      std::memcpy(mac.data(), cur->PhysicalAddress, kMacAddressBytes);
      if (!IsValidUnicastMacBytes(mac)) continue;
      for (auto* ua = cur->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
        if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
        const auto* sin = reinterpret_cast<const sockaddr_in*>(ua->Address.lpSockaddr);
        const uint32_t host_ip = ntohl(sin->sin_addr.s_addr);
        if (!IsLanPrivateOrRoutableIpv4(host_ip)) continue;
        info.mac = FormatMacAddress(mac);
        info.ipv4 = FormatIpv4HostOrder(host_ip);
        info.directed_broadcast =
            ComputeIpv4DirectedBroadcast(info.ipv4, ua->OnLinkPrefixLength);
        return info;
      }
      if (info.mac.empty()) info.mac = FormatMacAddress(mac);
    }
  }
#else
  ifaddrs* ifap = nullptr;
  if (getifaddrs(&ifap) == 0 && ifap != nullptr) {
    struct IfCandidate {
      std::string name;
      std::string mac;
      std::string ipv4;
      std::string bcast;
    };
    std::vector<IfCandidate> candidates;
    auto find_or_add = [&](const char* name) -> IfCandidate& {
      for (auto& c : candidates) {
        if (c.name == name) return c;
      }
      candidates.push_back(IfCandidate{name, {}, {}, {}});
      return candidates.back();
    };

    for (auto* ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next) {
      if (!ifa->ifa_addr || !ifa->ifa_name) continue;
      if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0) continue;
      if (IsVirtualOrTunnelInterfaceName(ifa->ifa_name)) continue;

#if defined(__APPLE__)
      if (ifa->ifa_addr->sa_family == AF_LINK) {
        const auto* sdl = reinterpret_cast<const sockaddr_dl*>(ifa->ifa_addr);
        if (sdl->sdl_alen == kMacAddressBytes) {
          std::array<uint8_t, kMacAddressBytes> mac{};
          std::memcpy(mac.data(), LLADDR(sdl), kMacAddressBytes);
          if (IsValidUnicastMacBytes(mac)) {
            find_or_add(ifa->ifa_name).mac = FormatMacAddress(mac);
          }
        }
      }
#elif defined(__linux__)
      if (ifa->ifa_addr->sa_family == AF_PACKET) {
        const auto* sll = reinterpret_cast<const sockaddr_ll*>(ifa->ifa_addr);
        if (sll->sll_halen == kMacAddressBytes) {
          std::array<uint8_t, kMacAddressBytes> mac{};
          std::memcpy(mac.data(), sll->sll_addr, kMacAddressBytes);
          if (IsValidUnicastMacBytes(mac)) {
            find_or_add(ifa->ifa_name).mac = FormatMacAddress(mac);
          }
        }
      }
#endif
      if (ifa->ifa_addr->sa_family == AF_INET) {
        const auto* sin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_addr);
        const uint32_t host_ip = ntohl(sin->sin_addr.s_addr);
        if (!IsLanPrivateOrRoutableIpv4(host_ip)) continue;
        auto& entry = find_or_add(ifa->ifa_name);
        if (entry.ipv4.empty()) {
          entry.ipv4 = FormatIpv4HostOrder(host_ip);
          if ((ifa->ifa_flags & IFF_BROADCAST) != 0 && ifa->ifa_broadaddr &&
              ifa->ifa_broadaddr->sa_family == AF_INET) {
            const auto* bsin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_broadaddr);
            const uint32_t bcast = ntohl(bsin->sin_addr.s_addr);
            if (bcast != 0 && bcast != 0xFFFFFFFFu) {
              entry.bcast = FormatIpv4HostOrder(bcast);
            }
          }
          if (entry.bcast.empty() && ifa->ifa_netmask &&
              ifa->ifa_netmask->sa_family == AF_INET) {
            const auto* msin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_netmask);
            entry.bcast = ComputeIpv4DirectedBroadcastFromMask(
                entry.ipv4, FormatIpv4HostOrder(ntohl(msin->sin_addr.s_addr)));
          }
        }
      }
    }
    freeifaddrs(ifap);

    for (const auto& c : candidates) {
      if (!c.mac.empty() && !c.ipv4.empty()) {
        info.mac = c.mac;
        info.ipv4 = c.ipv4;
        info.directed_broadcast = c.bcast;
        return info;
      }
    }
    for (const auto& c : candidates) {
      if (!c.mac.empty()) {
        info.mac = c.mac;
        break;
      }
    }
  }
#endif
  return info;
}

WakeResult SendWakeOnLan(const WakeRequest& request) {
  WakeResult result;
  std::array<uint8_t, kMacAddressBytes> mac{};
  if (!ParseMacAddress(request.mac, mac)) {
    result.error = "invalid_unicast_mac_address";
    return result;
  }
  result.normalized_mac = FormatMacAddress(mac);
  const auto packet = BuildMagicPacket(mac);

  std::vector<std::string> destinations;
  if (!request.broadcast_ip.empty()) {
    uint32_t parsed = 0;
    if (!ParseIpv4HostOrder(request.broadcast_ip, parsed)) {
      result.error = "invalid_broadcast_ipv4_address";
      return result;
    }
    AppendUnique(destinations, FormatIpv4HostOrder(parsed));
  }
  if (request.fanout_local_interfaces) {
    for (const auto& bcast : DiscoverLocalBroadcastTargets()) {
      AppendUnique(destinations, bcast);
    }
    AppendUnique(destinations, "255.255.255.255");
  }
  if (destinations.empty()) {
    destinations.emplace_back("255.255.255.255");
  }

  std::vector<uint16_t> ports;
  ports.push_back(request.port == 0 ? uint16_t{9} : request.port);
  if (request.also_port_7 && ports.front() != 7) {
    ports.push_back(7);
  }

#ifdef _WIN32
  WSADATA wsa{};
  const bool wsa_started = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
  SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == INVALID_SOCKET) {
    if (wsa_started) WSACleanup();
    result.error = "udp_socket_open_failed";
    return result;
  }
  const BOOL enable_broadcast = TRUE;
  setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
             reinterpret_cast<const char*>(&enable_broadcast),
             sizeof(enable_broadcast));
#else
  const int sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock < 0) {
    result.error = "udp_socket_open_failed";
    return result;
  }
  const int enable_broadcast = 1;
  ::setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &enable_broadcast,
               sizeof(enable_broadcast));
#endif

  for (const auto& dest : destinations) {
    uint32_t host_ip = 0;
    if (!ParseIpv4HostOrder(dest, host_ip)) continue;
    bool sent_to_dest = false;
    for (uint16_t p : ports) {
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(p);
      addr.sin_addr.s_addr = htonl(host_ip);
#ifdef _WIN32
      const int rc = ::sendto(sock, reinterpret_cast<const char*>(packet.data()),
                              static_cast<int>(packet.size()), 0,
                              reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
#else
      const ssize_t rc = ::sendto(sock, packet.data(), packet.size(), 0,
                                  reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
#endif
      if (rc == static_cast<decltype(rc)>(packet.size())) {
        ++result.packets_sent;
        sent_to_dest = true;
      }
    }
    if (sent_to_dest) {
      result.targets.push_back(dest);
    }
  }

#ifdef _WIN32
  closesocket(sock);
  if (wsa_started) WSACleanup();
#else
  ::close(sock);
#endif

  result.ok = (result.packets_sent > 0);
  if (!result.ok) {
    result.error = "udp_sendto_failed";
  }
  return result;
}

}  // namespace crossdesk::wol

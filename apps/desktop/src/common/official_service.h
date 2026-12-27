#ifndef _OFFICIAL_SERVICE_H_
#define _OFFICIAL_SERVICE_H_

#include <algorithm>
#include <string>
#include <string_view>

namespace crossdesk {

// The signaling server of an installation that nobody has configured.
inline constexpr char kBuiltInSignalHost[] = "";

// Whether a signaling address belongs to the official service, whose relay must
// not carry clipboards. Pass the address that the connection in question really
// uses, with or without a scheme, a port or a path. Anything that cannot be
// understood counts as official.
//
// Only known addresses are listed. Servers of our users may have names under
// iyunci.cn as well, so the domain alone proves nothing.
inline bool IsOfficialServiceHost(std::string_view address) {
  constexpr std::string_view kSpace = " \t\r\n";
  const auto first = address.find_first_not_of(kSpace);
  if (first == std::string_view::npos) return true;
  address = address.substr(first, address.find_last_not_of(kSpace) - first + 1);
  if (const auto scheme = address.find("://"); scheme != std::string_view::npos)
    address.remove_prefix(scheme + 3);
  address = address.substr(0, address.find_first_of("/?#\\"));
  if (const auto user = address.rfind('@'); user != std::string_view::npos)
    address.remove_prefix(user + 1);

  const auto digits = [](std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(),
                                        [](char c) { return c >= '0' && c <= '9'; });
  };
  std::string_view port;
  if (!address.empty() && address.front() == '[') {
    const auto end = address.find(']');
    if (end == std::string_view::npos) return true;
    port = address.substr(end + 1);
    address = address.substr(1, end - 1);
    if (address.find(':') == std::string_view::npos) return true;
  } else if (const auto colon = address.find(':');
             colon != std::string_view::npos && address.find(':', colon + 1) == std::string_view::npos) {
    port = address.substr(colon);
    address = address.substr(0, colon);
  }
  if (!port.empty() && (port.front() != ':' || !digits(port.substr(1)))) return true;

  std::string host(address);
  for (auto& c : host)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  if (!host.empty() && host.back() == '.') host.pop_back();
  // An IPv4 address in IPv6 notation.
  if (host.rfind("::ffff:", 0) == 0 && host.find('.') != std::string::npos) host.erase(0, 7);
  const bool ipv6 = host.find(':') != std::string::npos;
  if (host.empty() || host.front() == '.' || host.find("..") != std::string::npos ||
      !std::all_of(host.begin(), host.end(), [ipv6](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
               c == '_' || (ipv6 && (c == ':' || c == '%'));
      }))
    return true;
  // Numbers have many spellings, "731407761" or "0x2b.143.101.145" for example.
  // Only the usual one can be compared.
  if (const auto last = std::string_view(host).substr(host.rfind('.') + 1);
      !ipv6 && (digits(last) || last.rfind("0x", 0) == 0)) {
    int parts = 0;
    for (size_t at = 0; at <= host.size(); ++parts) {
      const auto dot = std::min(host.find('.', at), host.size());
      const auto part = std::string_view(host).substr(at, dot - at);
      if (!digits(part) || part.size() > 3 || (part.size() > 1 && part.front() == '0') ||
          std::stoi(std::string(part)) > 255)
        return true;
      at = dot + 1;
    }
    if (parts != 4) return true;
  }
  for (const std::string_view known :
       {std::string_view("yundesk-pub.iyunci.cn"), std::string_view("signal.iyunci.cn"),
        std::string_view("id.iyunci.cn"), std::string_view(kBuiltInSignalHost)})
    if (!known.empty() && host == known) return true;
  return false;
}

}  // namespace crossdesk

#endif

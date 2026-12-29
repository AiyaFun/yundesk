#ifndef CROSSDESK_COMMON_SERVER_ENDPOINT_SHIELD_H_
#define CROSSDESK_COMMON_SERVER_ENDPOINT_SHIELD_H_

#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crossdesk::endpoint_shield {

namespace detail {

inline constexpr std::array<uint32_t, 64> kSha256K = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

inline uint32_t Ror32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

inline std::array<uint8_t, 32> Sha256(const uint8_t* data, size_t len) {
  uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  const uint64_t bit_len = static_cast<uint64_t>(len) * 8u;
  size_t padded_len = ((len + 9u + 63u) / 64u) * 64u;
  std::vector<uint8_t> msg(padded_len, 0);
  if (len > 0) std::memcpy(msg.data(), data, len);
  msg[len] = 0x80u;
  for (int i = 0; i < 8; ++i) {
    msg[padded_len - 1 - i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu);
  }
  for (size_t off = 0; off < padded_len; off += 64u) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      size_t j = off + static_cast<size_t>(i) * 4u;
      w[i] = (static_cast<uint32_t>(msg[j]) << 24) |
             (static_cast<uint32_t>(msg[j + 1]) << 16) |
             (static_cast<uint32_t>(msg[j + 2]) << 8) |
             static_cast<uint32_t>(msg[j + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      uint32_t s0 = Ror32(w[i - 15], 7) ^ Ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = Ror32(w[i - 2], 17) ^ Ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      uint32_t S1 = Ror32(e, 6) ^ Ror32(e, 11) ^ Ror32(e, 25);
      uint32_t ch = (e & f) ^ ((~e) & g);
      uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
      uint32_t S0 = Ror32(a, 2) ^ Ror32(a, 13) ^ Ror32(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t temp2 = S0 + maj;
      hh = g; g = f; f = e; e = d + temp1;
      d = c; c = b; b = a; a = temp1 + temp2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  std::array<uint8_t, 32> out{};
  for (int i = 0; i < 8; ++i) {
    out[i * 4] = static_cast<uint8_t>((h[i] >> 24) & 0xFFu);
    out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFu);
    out[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFu);
    out[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFu);
  }
  return out;
}

inline std::array<uint8_t, 32> Sha256Str(std::string_view s) {
  return Sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

inline std::array<uint8_t, 32> HmacSha256(const std::array<uint8_t, 32>& key,
                                          const std::vector<uint8_t>& msg) {
  std::array<uint8_t, 64> kopad{}, kipad{};
  kopad.fill(0x5cu);
  kipad.fill(0x36u);
  for (size_t i = 0; i < 32; ++i) {
    kopad[i] ^= key[i];
    kipad[i] ^= key[i];
  }
  std::vector<uint8_t> inner;
  inner.reserve(64 + msg.size());
  inner.insert(inner.end(), kipad.begin(), kipad.end());
  inner.insert(inner.end(), msg.begin(), msg.end());
  auto inner_hash = Sha256(inner.data(), inner.size());

  std::array<uint8_t, 96> outer{};
  std::memcpy(outer.data(), kopad.data(), 64);
  std::memcpy(outer.data() + 64, inner_hash.data(), 32);
  return Sha256(outer.data(), outer.size());
}

inline std::vector<uint8_t> StreamXor(const std::array<uint8_t, 32>& k_enc,
                                      const uint8_t* nonce8,
                                      const uint8_t* in,
                                      size_t len) {
  std::vector<uint8_t> out(len);
  const size_t blocks = (len + 31u) / 32u;
  uint8_t buf[32 + 8 + 4];
  std::memcpy(buf, k_enc.data(), 32);
  std::memcpy(buf + 32, nonce8, 8);
  for (size_t b = 0; b < blocks; ++b) {
    buf[40] = static_cast<uint8_t>((b >> 24) & 0xFFu);
    buf[41] = static_cast<uint8_t>((b >> 16) & 0xFFu);
    buf[42] = static_cast<uint8_t>((b >> 8) & 0xFFu);
    buf[43] = static_cast<uint8_t>(b & 0xFFu);
    auto ks = Sha256(buf, sizeof(buf));
    const size_t base = b * 32u;
    const size_t lim = (len - base < 32u) ? (len - base) : 32u;
    for (size_t i = 0; i < lim; ++i) {
      out[base + i] = static_cast<uint8_t>(in[base + i] ^ ks[i]);
    }
  }
  return out;
}

inline std::string Base64UrlEncode(const uint8_t* data, size_t len) {
  static constexpr char kTbl[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string out;
  out.reserve(((len + 2u) / 3u) * 4u);
  for (size_t i = 0; i < len; i += 3u) {
    uint32_t v = static_cast<uint32_t>(data[i]) << 16;
    if (i + 1u < len) v |= static_cast<uint32_t>(data[i + 1u]) << 8;
    if (i + 2u < len) v |= static_cast<uint32_t>(data[i + 2u]);
    out.push_back(kTbl[(v >> 18) & 0x3Fu]);
    out.push_back(kTbl[(v >> 12) & 0x3Fu]);
    if (i + 1u < len) out.push_back(kTbl[(v >> 6) & 0x3Fu]);
    if (i + 2u < len) out.push_back(kTbl[v & 0x3Fu]);
  }
  return out;
}

inline bool Base64UrlDecode(std::string_view s, std::vector<uint8_t>& out) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
  };
  out.clear();
  uint32_t buf = 0;
  int bits = 0;
  for (char c : s) {
    if (c == '=') break;
    int v = val(c);
    if (v < 0) return false;
    buf = (buf << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((buf >> bits) & 0xFFu));
    }
  }
  return !out.empty();
}

}  // namespace detail

inline constexpr std::string_view kPrefix = "YDS-";
inline constexpr std::string_view kConfigPrefix = "YDS:";

inline std::string EncryptEndpoint(std::string_view host, int port, bool config_format = false) {
  while (!host.empty() && std::isspace(static_cast<unsigned char>(host.front()))) host.remove_prefix(1);
  while (!host.empty() && std::isspace(static_cast<unsigned char>(host.back()))) host.remove_suffix(1);
  if (host.empty() || port < 1 || port > 65535) return {};

  const auto k_enc = detail::Sha256Str("YunDesk-Endpoint-Shield-Enc-v1::iyunci.cn");
  const auto k_mac = detail::Sha256Str("YunDesk-Endpoint-Shield-Mac-v1::iyunci.cn");

  uint8_t nonce[8]{};
  std::random_device rd;
  for (int i = 0; i < 8; i += 4) {
    uint32_t r = rd();
    nonce[i] = static_cast<uint8_t>((r >> 24) & 0xFFu);
    nonce[i + 1] = static_cast<uint8_t>((r >> 16) & 0xFFu);
    nonce[i + 2] = static_cast<uint8_t>((r >> 8) & 0xFFu);
    nonce[i + 3] = static_cast<uint8_t>(r & 0xFFu);
  }

  const std::string plain = std::string(host) + ":" + std::to_string(port);
  const auto cipher = detail::StreamXor(
      k_enc, nonce, reinterpret_cast<const uint8_t*>(plain.data()), plain.size());

  std::vector<uint8_t> mac_input;
  mac_input.reserve(4 + 8 + cipher.size());
  mac_input.insert(mac_input.end(), {'Y', 'D', 'S', '1'});
  mac_input.insert(mac_input.end(), nonce, nonce + 8);
  mac_input.insert(mac_input.end(), cipher.begin(), cipher.end());
  const auto tag = detail::HmacSha256(k_mac, mac_input);

  std::vector<uint8_t> packet;
  packet.reserve(8 + cipher.size() + 12);
  packet.insert(packet.end(), nonce, nonce + 8);
  packet.insert(packet.end(), cipher.begin(), cipher.end());
  packet.insert(packet.end(), tag.begin(), tag.begin() + 12);

  const std::string b64 = detail::Base64UrlEncode(packet.data(), packet.size());
  return std::string(config_format ? kConfigPrefix : kPrefix) + b64;
}

inline std::optional<std::pair<std::string, int>> DecryptEndpoint(std::string_view raw) {
  auto is_b64url = [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_';
  };

  std::string_view b64;
  for (std::string_view pfx : {kPrefix, kConfigPrefix}) {
    size_t pos = raw.find(pfx);
    if (pos != std::string_view::npos) {
      size_t start = pos + pfx.size();
      size_t end = start;
      while (end < raw.size() && is_b64url(raw[end])) ++end;
      if (end - start >= 24 && end - start <= 400) {
        b64 = raw.substr(start, end - start);
        break;
      }
    }
  }
  if (b64.empty()) return std::nullopt;

  std::vector<uint8_t> packet;
  if (!detail::Base64UrlDecode(b64, packet) || packet.size() <= 8 + 12 + 2 || packet.size() > 320) {
    return std::nullopt;
  }
  const size_t cipher_len = packet.size() - 8 - 12;
  const uint8_t* nonce = packet.data();
  const uint8_t* cipher = packet.data() + 8;
  const uint8_t* tag = packet.data() + 8 + cipher_len;

  const auto k_enc = detail::Sha256Str("YunDesk-Endpoint-Shield-Enc-v1::iyunci.cn");
  const auto k_mac = detail::Sha256Str("YunDesk-Endpoint-Shield-Mac-v1::iyunci.cn");

  std::vector<uint8_t> mac_input;
  mac_input.reserve(4 + 8 + cipher_len);
  mac_input.insert(mac_input.end(), {'Y', 'D', 'S', '1'});
  mac_input.insert(mac_input.end(), nonce, nonce + 8);
  mac_input.insert(mac_input.end(), cipher, cipher + cipher_len);
  const auto expected = detail::HmacSha256(k_mac, mac_input);

  uint8_t diff = 0;
  for (size_t i = 0; i < 12; ++i) diff |= static_cast<uint8_t>(tag[i] ^ expected[i]);
  if (diff != 0) return std::nullopt;

  const auto plain_bytes = detail::StreamXor(k_enc, nonce, cipher, cipher_len);
  std::string decoded(reinterpret_cast<const char*>(plain_bytes.data()), plain_bytes.size());
  const size_t colon = decoded.rfind(':');
  if (colon == std::string::npos || colon == 0 || colon + 1 >= decoded.size()) {
    return std::nullopt;
  }
  std::string host = decoded.substr(0, colon);
  int port = 0;
  try {
    port = std::stoi(decoded.substr(colon + 1));
  } catch (...) {
    return std::nullopt;
  }
  if (host.empty() || host.size() > 253 || port < 1 || port > 65535) return std::nullopt;
  return std::make_pair(std::move(host), port);
}

inline bool LooksLikeEncryptedEndpoint(std::string_view raw) {
  return raw.find(kPrefix) != std::string_view::npos ||
         raw.find(kConfigPrefix) != std::string_view::npos;
}

inline constexpr std::string_view kMutualPrefix = "YDM-";

inline std::string NormalizeMutualEmail(std::string_view email) {
  std::string out;
  out.reserve(email.size());
  for (char ch : email) {
    unsigned char uc = static_cast<unsigned char>(ch);
    if (!std::isspace(uc)) out.push_back(static_cast<char>(std::tolower(uc)));
  }
  return out;
}

inline std::string MaskMutualEmail(std::string_view norm_email, size_t prefix_len) {
  const auto at = norm_email.find('@');
  if (at == std::string_view::npos || at == 0 || norm_email.find('*') != std::string_view::npos) {
    return {};
  }
  const size_t keep = std::min(prefix_len, at);
  return std::string(norm_email.substr(0, keep)) + "***" + std::string(norm_email.substr(at));
}

inline std::string CanonicalMutualKey(std::string_view email) {
  const std::string norm = NormalizeMutualEmail(email);
  const std::string masked = MaskMutualEmail(norm, 2);
  return masked.empty() ? norm : masked;
}

inline std::string SealMutualPass(std::string_view email,
                                  std::string_view peer_id,
                                  std::string_view password) {
  const std::string norm_email = CanonicalMutualKey(email);
  std::string digits;
  for (char c : peer_id) {
    if (c >= '0' && c <= '9') digits.push_back(c);
  }
  if (norm_email.empty() || digits.size() != 9 || password.empty() || password.size() > 32) {
    return {};
  }
  const auto k_enc = detail::Sha256Str(
      "YunDesk-Mutual-Pass-Enc-v1::" + norm_email + "::" + digits);
  const auto k_mac = detail::Sha256Str(
      "YunDesk-Mutual-Pass-Mac-v1::" + norm_email + "::" + digits);

  uint8_t nonce[8]{};
  std::random_device rd;
  for (int i = 0; i < 8; i += 4) {
    uint32_t r = rd();
    nonce[i] = static_cast<uint8_t>((r >> 24) & 0xFFu);
    nonce[i + 1] = static_cast<uint8_t>((r >> 16) & 0xFFu);
    nonce[i + 2] = static_cast<uint8_t>((r >> 8) & 0xFFu);
    nonce[i + 3] = static_cast<uint8_t>(r & 0xFFu);
  }

  const auto cipher = detail::StreamXor(
      k_enc, nonce, reinterpret_cast<const uint8_t*>(password.data()), password.size());

  std::vector<uint8_t> mac_input;
  mac_input.reserve(4 + 8 + cipher.size());
  mac_input.insert(mac_input.end(), {'Y', 'D', 'M', '1'});
  mac_input.insert(mac_input.end(), nonce, nonce + 8);
  mac_input.insert(mac_input.end(), cipher.begin(), cipher.end());
  const auto tag = detail::HmacSha256(k_mac, mac_input);

  std::vector<uint8_t> packet;
  packet.reserve(8 + cipher.size() + 12);
  packet.insert(packet.end(), nonce, nonce + 8);
  packet.insert(packet.end(), cipher.begin(), cipher.end());
  packet.insert(packet.end(), tag.begin(), tag.begin() + 12);

  return std::string(kMutualPrefix) + detail::Base64UrlEncode(packet.data(), packet.size());
}

inline std::string UnsealMutualPassWithKey(const std::string& norm_email,
                                           const std::string& digits,
                                           const std::vector<uint8_t>& packet) {
  const size_t cipher_len = packet.size() - 8 - 12;
  const uint8_t* nonce = packet.data();
  const uint8_t* cipher = packet.data() + 8;
  const uint8_t* tag = packet.data() + 8 + cipher_len;

  const auto k_enc = detail::Sha256Str(
      "YunDesk-Mutual-Pass-Enc-v1::" + norm_email + "::" + digits);
  const auto k_mac = detail::Sha256Str(
      "YunDesk-Mutual-Pass-Mac-v1::" + norm_email + "::" + digits);

  std::vector<uint8_t> mac_input;
  mac_input.reserve(4 + 8 + cipher_len);
  mac_input.insert(mac_input.end(), {'Y', 'D', 'M', '1'});
  mac_input.insert(mac_input.end(), nonce, nonce + 8);
  mac_input.insert(mac_input.end(), cipher, cipher + cipher_len);
  const auto expected = detail::HmacSha256(k_mac, mac_input);

  uint8_t diff = 0;
  for (size_t i = 0; i < 12; ++i) diff |= static_cast<uint8_t>(tag[i] ^ expected[i]);
  if (diff != 0) return {};

  const auto plain_bytes = detail::StreamXor(k_enc, nonce, cipher, cipher_len);
  std::string out(reinterpret_cast<const char*>(plain_bytes.data()), plain_bytes.size());
  for (unsigned char ch : out) {
    if (ch < 0x20 || ch >= 0x7F) return {};
  }
  return out;
}

inline std::string UnsealMutualPass(std::string_view email,
                                    std::string_view peer_id,
                                    std::string_view token) {
  if (token.size() <= kMutualPrefix.size() + 16 ||
      token.substr(0, kMutualPrefix.size()) != kMutualPrefix) {
    return {};
  }
  const std::string norm_email = NormalizeMutualEmail(email);
  std::string digits;
  for (char c : peer_id) {
    if (c >= '0' && c <= '9') digits.push_back(c);
  }
  if (norm_email.empty() || digits.size() != 9) return {};

  std::vector<uint8_t> packet;
  if (!detail::Base64UrlDecode(token.substr(kMutualPrefix.size()), packet) ||
      packet.size() <= 8 + 12 || packet.size() > 8 + 12 + 32) {
    return {};
  }

  if (auto plain = UnsealMutualPassWithKey(norm_email, digits, packet); !plain.empty()) {
    return plain;
  }
  // Peers signed in via OAuth/SSO may only receive a masked display email (e.g.
  // "ab***@domain") from /v1/me, while email-code logins hold the full address.
  // Try the masked forms so cross-device mutual auth works regardless of sign-in method.
  for (size_t prefix : {size_t{2}, size_t{1}}) {
    const std::string masked = MaskMutualEmail(norm_email, prefix);
    if (!masked.empty() && masked != norm_email) {
      if (auto plain = UnsealMutualPassWithKey(masked, digits, packet); !plain.empty()) {
        return plain;
      }
    }
  }
  return {};
}

}  // namespace crossdesk::endpoint_shield

#endif  // CROSSDESK_COMMON_SERVER_ENDPOINT_SHIELD_H_

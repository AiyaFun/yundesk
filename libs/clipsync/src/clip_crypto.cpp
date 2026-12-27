#include "clipsync/clip_crypto.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <algorithm>
#include <stdexcept>

namespace crossdesk::clipsync {
namespace {
void Require(bool ok) {
  if (!ok) throw std::runtime_error("Clipboard sync cryptography is unavailable");
}
const unsigned char* Data(std::string_view bytes) {
  return reinterpret_cast<const unsigned char*>(bytes.data());
}
int Digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}
}  // namespace

std::string Hex(std::string_view bytes) {
  constexpr char digits[] = "0123456789abcdef";
  std::string result;
  result.reserve(bytes.size() * 2);
  for (const unsigned char c : bytes) {
    result += digits[c >> 4];
    result += digits[c & 15];
  }
  return result;
}

bool IsHex(std::string_view text, size_t bytes) {
  return text.size() == bytes * 2 &&
         std::all_of(text.begin(), text.end(), [](char c) { return Digit(c) >= 0; });
}

std::string Unhex(std::string_view text) {
  if (!IsHex(text, text.size() / 2)) return {};
  std::string result(text.size() / 2, '\0');
  for (size_t i = 0; i < result.size(); ++i)
    result[i] = static_cast<char>((Digit(text[2 * i]) << 4) | Digit(text[2 * i + 1]));
  return result;
}

std::string RandomBytes(size_t count) {
  std::string result(count, '\0');
  Require(RAND_bytes(reinterpret_cast<unsigned char*>(result.data()),
                     static_cast<int>(count)) == 1);
  return result;
}
std::string RandomHex(size_t bytes) { return Hex(RandomBytes(bytes)); }

std::string Base64(std::string_view bytes) {
  if (bytes.empty()) return {};
  std::string result(4 * ((bytes.size() + 2) / 3) + 1, '\0');
  const int size = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(result.data()),
                                   Data(bytes), static_cast<int>(bytes.size()));
  result.resize(static_cast<size_t>(size));
  return result;
}

std::string Unbase64(std::string_view text) {
  if (text.empty() || text.size() % 4) return {};
  std::string result(text.size() / 4 * 3, '\0');
  const int size = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(result.data()),
                                   Data(text), static_cast<int>(text.size()));
  if (size < 0) return {};
  size_t padding = 0;
  while (padding < 2 && text[text.size() - 1 - padding] == '=') ++padding;
  result.resize(static_cast<size_t>(size) - padding);
  return result;
}

struct Sha256::State {
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context{EVP_MD_CTX_new(),
                                                                  EVP_MD_CTX_free};
  void Start() {
    Require(context && EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) == 1);
  }
};
Sha256::Sha256() : state_(std::make_unique<State>()) { state_->Start(); }
Sha256::~Sha256() = default;
void Sha256::Update(std::string_view bytes) {
  Require(EVP_DigestUpdate(state_->context.get(), bytes.data(), bytes.size()) == 1);
}
std::string Sha256::Finish() {
  std::string digest(SHA256_DIGEST_LENGTH, '\0');
  unsigned size = 0;
  Require(EVP_DigestFinal_ex(state_->context.get(),
                             reinterpret_cast<unsigned char*>(digest.data()), &size) == 1);
  state_->Start();
  return digest;
}
std::string Sha256Hex(std::string_view bytes) {
  Sha256 hash;
  hash.Update(bytes);
  return Hex(hash.Finish());
}

std::string HmacSha256(std::string_view key, std::string_view bytes) {
  std::string result(SHA256_DIGEST_LENGTH, '\0');
  unsigned size = 0;
  Require(HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), Data(bytes),
               bytes.size(), reinterpret_cast<unsigned char*>(result.data()), &size) &&
          size == result.size());
  return result;
}

bool VerifySignature(const std::string& public_key, std::string_view transcript,
                     const std::string& signature) {
  if (!IsHex(public_key, 32) || !IsHex(signature, 64)) return false;
  const auto raw = Unhex(public_key), sig = Unhex(signature);
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, Data(raw), raw.size()),
      EVP_PKEY_free);
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(),
                                                                  EVP_MD_CTX_free);
  return key && context &&
         EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
         EVP_DigestVerify(context.get(), Data(sig), sig.size(), Data(transcript),
                          transcript.size()) == 1;
}

std::string Fingerprint(const std::string& public_key) {
  return IsHex(public_key, 32) ? Sha256Hex(Unhex(public_key)) : std::string{};
}

std::string CleanUtf8(std::string_view text) {
  std::string result;
  result.reserve(text.size());
  const auto* bytes = Data(text);
  for (size_t i = 0; i < text.size();) {
    const uint32_t first = bytes[i];
    if (first < 0x80) {
      if (first) result += static_cast<char>(first);
      ++i;
      continue;
    }
    const size_t extra = first >= 0xc2 && first <= 0xdf   ? 1
                         : first >= 0xe0 && first <= 0xef ? 2
                         : first >= 0xf0 && first <= 0xf4 ? 3
                                                          : 0;
    uint32_t code = extra ? first & (0x7fu >> (extra + 1)) : 0;
    bool ok = extra && text.size() - i > extra;
    for (size_t j = 1; ok && j <= extra; ++j) {
      ok = (bytes[i + j] & 0xc0) == 0x80;
      code = (code << 6) | (bytes[i + j] & 0x3f);
    }
    ok = ok && code >= (extra == 1 ? 0x80u : extra == 2 ? 0x800u : 0x10000u) &&
         code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff);
    if (ok) {
      result.append(text.substr(i, extra + 1));
      i += extra + 1;
    } else {
      result += "\xef\xbf\xbd";
      ++i;
    }
  }
  return result;
}

}  // namespace crossdesk::clipsync

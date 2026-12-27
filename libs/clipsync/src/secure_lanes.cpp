#include "secure_lanes.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <stdexcept>

#include "clipsync/clip_crypto.h"

namespace crossdesk::clipsync {
namespace {
constexpr char kDomain[] = "yundesk.clip-p2p.v1";
constexpr size_t kNonce = 12;

void Require(bool ok) {
  if (!ok) throw std::runtime_error("Clipboard sync cryptography is unavailable");
}
unsigned char* Bytes(std::string& text) { return reinterpret_cast<unsigned char*>(text.data()); }
const unsigned char* Bytes(std::string_view text) {
  return reinterpret_cast<const unsigned char*>(text.data());
}
// HKDF-Expand of RFC 5869 with SHA-256.
std::string Expand(const std::string& secret, const std::string& info, size_t size) {
  std::string result, block;
  for (char i = 1; result.size() < size; ++i) {
    block = HmacSha256(secret, block + info + i);
    result += block;
  }
  result.resize(size);
  return result;
}
void Wipe(std::string& secret) { OPENSSL_cleanse(secret.data(), secret.size()); }
}  // namespace

struct SecureLanes::Cipher {
  std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> context{EVP_CIPHER_CTX_new(),
                                                                          EVP_CIPHER_CTX_free};
  std::string nonce;
  uint64_t frames = 0;

  void Set(std::string secret, bool seal) {
    nonce = secret.substr(32);
    Require(context && EVP_CipherInit_ex(context.get(), EVP_chacha20_poly1305(), nullptr,
                                         Bytes(secret), nullptr, seal) == 1);
    Wipe(secret);
  }
  // The nonce of the next frame: the frame's number mixed into the secret one.
  bool Next(char lane_context) {
    auto unique = nonce;
    for (int i = 0; i < 8; ++i)
      unique[kNonce - 1 - i] = static_cast<char>(unique[kNonce - 1 - i] ^ (frames >> (8 * i)));
    ++frames;
    int size = 0;
    const auto context_byte = static_cast<unsigned char>(lane_context);
    return EVP_CipherInit_ex(context.get(), nullptr, nullptr, nullptr, Bytes(unique), -1) == 1 &&
           EVP_CipherUpdate(context.get(), nullptr, &size, &context_byte, 1) == 1;
  }
};

struct SecureLanes::Keys {
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> own{nullptr, EVP_PKEY_free};
  Cipher seal[kLanes], open[kLanes];
};

SecureLanes::SecureLanes(bool initiator)
    : initiator_(initiator), keys_(std::make_unique<Keys>()), public_key_(kKeySize, '\0') {
  keys_->own.reset(EVP_PKEY_Q_keygen(nullptr, nullptr, "X25519"));
  size_t size = kKeySize;
  Require(keys_->own && EVP_PKEY_get_raw_public_key(keys_->own.get(), Bytes(public_key_), &size) == 1 &&
          size == kKeySize);
}
SecureLanes::~SecureLanes() = default;

bool SecureLanes::Agree(std::string_view peer_key) {
  if (!keys_->own || peer_key.size() != kKeySize || peer_key == public_key_) return false;
  const auto own = std::move(keys_->own);
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> peer(
      EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, Bytes(peer_key), peer_key.size()),
      EVP_PKEY_free);
  std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> derive(
      EVP_PKEY_CTX_new(own.get(), nullptr), EVP_PKEY_CTX_free);
  std::string shared(kKeySize, '\0');
  size_t size = shared.size();
  // Fails for the few keys that would make the secret known to everybody.
  if (!peer || !derive || EVP_PKEY_derive_init(derive.get()) != 1 ||
      EVP_PKEY_derive_set_peer(derive.get(), peer.get()) != 1 ||
      EVP_PKEY_derive(derive.get(), Bytes(shared), &size) != 1 || size != kKeySize)
    return false;

  const auto keys = initiator_ ? public_key_ + std::string(peer_key)
                               : std::string(peer_key) + public_key_;
  const auto binding = Sha256Hex(kDomain + keys);
  auto secret = HmacSha256(binding, shared);
  Wipe(shared);
  for (int lane = 0; lane < kLanes; ++lane)
    for (const bool from_initiator : {true, false}) {
      const auto info = std::string(kDomain) + (from_initiator ? " initiator " : " listener ") +
                        static_cast<char>('0' + lane);
      const bool seal = from_initiator == initiator_;
      (seal ? keys_->seal : keys_->open)[lane].Set(Expand(secret, info, 32 + kNonce), seal);
    }
  Wipe(secret);
  binding_ = binding;
  return true;
}

std::string SecureLanes::Seal(int lane, char context, std::string_view plain) {
  auto& cipher = keys_->seal[lane];
  std::string sealed(plain.size() + kOverhead, '\0');
  int size = 0, end = 0;
  Require(ready() && cipher.Next(context) &&
          EVP_CipherUpdate(cipher.context.get(), Bytes(sealed), &size, Bytes(plain),
                           static_cast<int>(plain.size())) == 1 &&
          EVP_CipherFinal_ex(cipher.context.get(), Bytes(sealed) + size, &end) == 1 &&
          EVP_CIPHER_CTX_ctrl(cipher.context.get(), EVP_CTRL_AEAD_GET_TAG, kOverhead,
                              Bytes(sealed) + plain.size()) == 1);
  return sealed;
}

std::optional<std::string> SecureLanes::Open(int lane, char context, std::string_view sealed) {
  if (!ready() || sealed.size() < kOverhead) return std::nullopt;
  auto& cipher = keys_->open[lane];
  std::string plain(sealed.size() - kOverhead, '\0');
  std::string tag(sealed.substr(plain.size()));
  int size = 0, end = 0;
  if (!cipher.Next(context) ||
      EVP_CIPHER_CTX_ctrl(cipher.context.get(), EVP_CTRL_AEAD_SET_TAG, kOverhead, tag.data()) != 1 ||
      EVP_CipherUpdate(cipher.context.get(), Bytes(plain), &size, Bytes(sealed),
                       static_cast<int>(plain.size())) != 1 ||
      EVP_CipherFinal_ex(cipher.context.get(), Bytes(plain) + size, &end) != 1)
    return std::nullopt;
  return plain;
}

}  // namespace crossdesk::clipsync

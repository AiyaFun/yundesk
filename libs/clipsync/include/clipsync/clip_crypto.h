#ifndef CROSSDESK_CLIPSYNC_CLIP_CRYPTO_H_
#define CROSSDESK_CLIPSYNC_CLIP_CRYPTO_H_

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace crossdesk::clipsync {

std::string Hex(std::string_view bytes);
bool IsHex(std::string_view text, size_t bytes);
std::string Unhex(std::string_view text);  // Empty when malformed.
std::string RandomBytes(size_t count);
std::string RandomHex(size_t bytes);
std::string Base64(std::string_view bytes);
std::string Unbase64(std::string_view text);  // Empty when malformed.

class Sha256 {
 public:
  Sha256();
  ~Sha256();
  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;
  void Update(std::string_view bytes);
  std::string Finish();  // 32 raw bytes; starts over.
 private:
  struct State;
  std::unique_ptr<State> state_;
};
std::string Sha256Hex(std::string_view bytes);
std::string HmacSha256(std::string_view key, std::string_view bytes);

// This device's Ed25519 key. The host owns the secret: the desktop signs with
// TrustedDevices, phones with the key in their secure store.
struct Signer {
  std::string public_key;  // 64 hex digits.
  std::function<std::string(std::string_view transcript)> sign;  // 128 hex digits.
};
bool VerifySignature(const std::string& public_key, std::string_view transcript,
                     const std::string& signature);
// Same value as TrustedDevices::Fingerprint().
std::string Fingerprint(const std::string& public_key);

// Drops NUL and replaces what is not UTF-8, so that every device hashes and
// shows the same text.
std::string CleanUtf8(std::string_view text);

}  // namespace crossdesk::clipsync

#endif

#ifndef CROSSDESK_CLIPSYNC_SECURE_LANES_H_
#define CROSSDESK_CLIPSYNC_SECURE_LANES_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace crossdesk::clipsync {

// Encrypts a connection from one device to the other, whatever carries it. The
// layers below may send data in the clear, for example to an older MiniRTC.
//
// Each end makes an X25519 key for this one connection. From the shared secret
// comes a key for every direction and lane; frames are sealed with
// ChaCha20-Poly1305 and numbered, so none can be read, changed, left out,
// repeated or moved. That alone would not notice somebody in the middle.
// Therefore Binding() names both keys, and the handshake on top (clip_handshake.h)
// signs it with the keys by which the devices know each other.
class SecureLanes {
 public:
  static constexpr size_t kKeySize = 32, kOverhead = 16;
  static constexpr int kLanes = 2;

  explicit SecureLanes(bool initiator);
  ~SecureLanes();
  const std::string& public_key() const { return public_key_; }
  // The key that arrived from the other end. Only once. False: unusable.
  bool Agree(std::string_view peer_key);
  bool ready() const { return !binding_.empty(); }
  const std::string& binding() const { return binding_; }

  // `context` is not sent along; both ends must use the same.
  std::string Seal(int lane, char context, std::string_view plain);
  // Nothing if it is not the next frame that the other end has sealed.
  std::optional<std::string> Open(int lane, char context, std::string_view sealed);

 private:
  struct Cipher;
  const bool initiator_;
  struct Keys;
  std::unique_ptr<Keys> keys_;
  std::string public_key_, binding_;
};

}  // namespace crossdesk::clipsync

#endif

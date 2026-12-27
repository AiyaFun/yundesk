#ifndef CROSSDESK_CLIPSYNC_TLS_TRANSPORT_H_
#define CROSSDESK_CLIPSYNC_TLS_TRANSPORT_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "clipsync/clip_hub.h"

namespace crossdesk::clipsync {

// A self-signed certificate for one run. Nobody relies on it by itself: the
// handshake signs the hash of its key with the device's own key.
struct Certificate {
  std::string pem, key_pem;
  static Certificate Create();
};

// Length-prefixed frames over TLS 1.3 on TCP. It uses a port and a thread of
// its own, apart from remote control, and never leaves the direct path between
// two devices: there is no relay to fall back to.
//
// Callbacks run on the transport's thread and must not block.
class TlsNetwork {
 public:
  static constexpr unsigned kDefaultPort = 52910;
  static constexpr unsigned kPorts = 10;  // Tried one after another.
  static constexpr size_t kMaxFrame = 4u << 20;

  struct Callbacks {
    // A connection is encrypted. Frames follow only after Start() on it.
    std::function<void(std::shared_ptr<Transport>, int id)> opened;
    std::function<void(int id, std::string frame)> frame;
    std::function<void(int id)> closed;  // Exactly once for every opened one.
    std::function<void(const std::string& endpoint, const std::string& tag)> dial_failed;
    std::function<void()> writable;  // Queued bytes have left.
  };

  TlsNetwork(Certificate certificate, Callbacks callbacks);
  ~TlsNetwork();  // Closes everything and waits for the thread.

  // Listens on all interfaces, on the first free one of kPorts ports, or on any
  // port if they are all taken.
  // Returns the port, or zero if there is none.
  unsigned Listen(unsigned port);
  void StopListening();

  // `tag` comes back with the transport (Tag()) or with dial_failed.
  void Dial(const std::string& address, unsigned port, const std::string& tag);
  void Start(int id);
  // Reading pauses while more than a few megabytes wait for Consumed().
  void Consumed(int id, size_t bytes);

  static const std::string& Tag(const Transport& transport);

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

// "192.168.1.5:52910", "[fe80::1%en0]:52910"
std::string FormatEndpoint(const std::string& address, unsigned port);
bool ParseEndpoint(const std::string& text, std::string& address, unsigned& port,
                   unsigned default_port = TlsNetwork::kDefaultPort);

}  // namespace crossdesk::clipsync

#endif

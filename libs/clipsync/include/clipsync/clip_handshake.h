#ifndef CROSSDESK_CLIPSYNC_CLIP_HANDSHAKE_H_
#define CROSSDESK_CLIPSYNC_CLIP_HANDSHAKE_H_

#include <cstdint>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

#include "clipsync/clip_crypto.h"
#include "clipsync/clip_roster.h"

namespace crossdesk::clipsync {

// What two devices tell each other once both have proved who they are.
struct PeerInfo {
  std::string name, platform, version;
  std::vector<std::string> ids;  // Its remote-control IDs, to recognize a session with it.
  int64_t ping_ms = 15000;
  // How to reach it from another network (Carrier::Meeting), or empty. With a
  // password, so it is told only to a device that has proved who it is.
  std::string meeting = {};
};

// The first messages on a connection, for one of two purposes:
//  - Link: both sides must already be in each other's roster. Each signs the
//    other's nonce together with `binding`, the hash of the TLS server key both
//    of them see, so nobody in the middle can pass a proof on.
//  - Pair: two strangers show the same six digits and both users confirm them.
//    The initiator commits to its key first, so a man in the middle has one
//    guess in a million.
class Handshake {
 public:
  enum class Purpose { Link, Pair };
  enum class State { Working, Comparing, Ready, Paired, Failed };
  struct Config {
    Signer signer;
    PeerInfo self;
    std::function<bool(const std::string& key)> allowed;
    std::function<int64_t()> now;
    bool pairing_open = false;  // A listener pairs only while its user asks for it.
  };
  using Messages = std::vector<nlohmann::json>;

  // A listener learns the purpose from the first message.
  Handshake(Config config, bool initiator, std::string binding,
            Purpose purpose = Purpose::Link, std::string expected_key = {});

  Messages Begin();
  State Handle(const nlohmann::json& message, Messages& replies);
  // The user says that the digits are the same.
  State Confirm(Messages& replies);

  State state() const { return state_; }
  Purpose purpose() const { return purpose_; }
  const std::string& peer_key() const { return peer_key_; }
  const PeerInfo& peer() const { return peer_; }
  // Add to a time of the peer to get the same moment on the local clock.
  int64_t clock_correction() const { return clock_correction_; }
  const std::string& digits() const { return digits_; }

 private:
  State Fail(Messages* replies = nullptr);
  std::string Transcript(const char* domain, bool by_initiator) const;
  std::string Commitment(const std::string& key, const std::string& nonce) const;
  void MakeDigits();
  State FinishPairing();
  bool TakePeer(const nlohmann::json& message);
  nlohmann::json Describe() const;

  Config config_;
  const bool initiator_;
  const std::string binding_;
  Purpose purpose_;
  const std::string expected_key_;
  const std::string nonce_;
  State state_ = State::Working;
  int step_ = 0;
  std::string peer_key_, peer_nonce_, commitment_, digits_;
  PeerInfo peer_;
  int64_t clock_correction_ = 0;
  bool confirmed_ = false, peer_confirmed_ = false;
};

}  // namespace crossdesk::clipsync

#endif

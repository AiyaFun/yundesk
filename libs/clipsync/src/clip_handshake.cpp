#include "clipsync/clip_handshake.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace crossdesk::clipsync {
namespace {
constexpr int kVersion = 1;
constexpr size_t kMaxMeeting = 512;
constexpr char kLinkDomain[] = "yundesk.clip-link.v1";
constexpr char kPairDomain[] = "yundesk.clip-pair.v1";
constexpr char kCommitDomain[] = "yundesk.clip-pair-commit.v1";

std::string Text(const nlohmann::json& message, const char* name, size_t limit = 256) {
  const auto found = message.find(name);
  if (found == message.end() || !found->is_string()) return {};
  auto text = CleanUtf8(found->get_ref<const std::string&>());
  text.erase(std::remove_if(text.begin(), text.end(),
                            [](unsigned char c) { return c < 32 || c == 127; }),
             text.end());
  return text.size() <= limit ? text : std::string{};
}
int64_t Number(const nlohmann::json& message, const char* name) {
  const auto found = message.find(name);
  return found != message.end() && found->is_number_integer() ? found->get<int64_t>() : 0;
}
}  // namespace

Handshake::Handshake(Config config, bool initiator, std::string binding, Purpose purpose,
                     std::string expected_key)
    : config_(std::move(config)),
      initiator_(initiator),
      binding_(std::move(binding)),
      purpose_(purpose),
      expected_key_(std::move(expected_key)),
      nonce_(RandomHex(32)) {}

Handshake::State Handshake::Fail(Messages* replies) {
  // One answer for every reason: a stranger learns nothing about the roster.
  if (replies && state_ != State::Failed) replies->push_back({{"t", "refuse"}});
  return state_ = State::Failed;
}

std::string Handshake::Transcript(const char* domain, bool by_initiator) const {
  const auto& own = config_.signer.public_key;
  return nlohmann::json::array({domain, by_initiator ? "initiator" : "listener", binding_,
                                initiator_ ? own : peer_key_, initiator_ ? peer_key_ : own,
                                initiator_ ? nonce_ : peer_nonce_,
                                initiator_ ? peer_nonce_ : nonce_})
      .dump();
}
std::string Handshake::Commitment(const std::string& key, const std::string& nonce) const {
  return Sha256Hex(nlohmann::json::array({kCommitDomain, key, nonce, binding_}).dump());
}
void Handshake::MakeDigits() {
  const auto digest = Unhex(Sha256Hex(Transcript(kPairDomain, true)));
  uint64_t value = 0;
  for (int i = 0; i < 8; ++i) value = (value << 8) | static_cast<unsigned char>(digest[i]);
  char text[8];
  std::snprintf(text, sizeof(text), "%06u", static_cast<unsigned>(value % 1000000));
  digits_ = text;
}

nlohmann::json Handshake::Describe() const {
  nlohmann::json info{{"name", CleanUtf8(config_.self.name)},
                      {"platform", config_.self.platform},
                      {"version", config_.self.version},
                      {"ids", config_.self.ids},
                      {"ping", config_.self.ping_ms}};
  // Strangers who are being paired do not get it yet.
  if (purpose_ == Purpose::Link && !config_.self.meeting.empty())
    info["meeting"] = config_.self.meeting;
  return info;
}
bool Handshake::TakePeer(const nlohmann::json& message) {
  const auto info = message.find("info");
  if (info == message.end() || !info->is_object()) return false;
  peer_.name = Text(*info, "name", 128);
  peer_.platform = Text(*info, "platform", 32);
  peer_.version = Text(*info, "version", 64);
  peer_.meeting = Text(*info, "meeting", kMaxMeeting);
  peer_.ping_ms = std::clamp<int64_t>(Number(*info, "ping"), 5000, 600000);
  if (const auto ids = info->find("ids"); ids != info->end() && ids->is_array())
    for (const auto& id : *ids)
      if (id.is_string() && peer_.ids.size() < 8 && id.get_ref<const std::string&>().size() <= 64)
        peer_.ids.push_back(id.get<std::string>());
  return true;
}

Handshake::Messages Handshake::Begin() {
  if (!initiator_) return {};
  if (purpose_ == Purpose::Pair)
    return {{{"t", "pair"},
             {"v", kVersion},
             {"commit", Commitment(config_.signer.public_key, nonce_)}}};
  return {{{"t", "hello"},
           {"v", kVersion},
           {"key", config_.signer.public_key},
           {"nonce", nonce_},
           {"now", config_.now()}}};
}

Handshake::State Handshake::Handle(const nlohmann::json& message, Messages& replies) {
  if (state_ == State::Failed || state_ == State::Ready || state_ == State::Paired)
    return state_;
  if (!message.is_object()) return Fail(&replies);
  const auto type = Text(message, "t", 16);
  if (type == "refuse") return Fail();
  if (!initiator_ && step_ == 0) {
    if (Number(message, "v") != kVersion) return Fail(&replies);
    if (type == "pair") {
      purpose_ = Purpose::Pair;
      commitment_ = Text(message, "commit");
      if (!config_.pairing_open || !IsHex(commitment_, 32)) return Fail(&replies);
      replies.push_back({{"t", "pair"},
                         {"key", config_.signer.public_key},
                         {"nonce", nonce_},
                         {"info", Describe()}});
      ++step_;
      return state_;
    }
    peer_key_ = Text(message, "key");
    peer_nonce_ = Text(message, "nonce");
    if (type != "hello" || !IsHex(peer_key_, 32) || !IsHex(peer_nonce_, 32) ||
        peer_key_ == config_.signer.public_key || !config_.allowed(peer_key_))
      return Fail(&replies);
    clock_correction_ = config_.now() - Number(message, "now");
    replies.push_back({{"t", "hello"},
                       {"key", config_.signer.public_key},
                       {"nonce", nonce_},
                       {"now", config_.now()},
                       {"sig", config_.signer.sign(Transcript(kLinkDomain, false))}});
    ++step_;
    return state_;
  }

  if (purpose_ == Purpose::Pair) {
    if (type == "pair_ok" && state_ == State::Comparing) {
      if (!VerifySignature(peer_key_, Transcript(kPairDomain, !initiator_), Text(message, "sig")))
        return Fail(&replies);
      peer_confirmed_ = true;
      return FinishPairing();
    }
    if (step_ > (initiator_ ? 0 : 1) || type != (initiator_ ? "pair" : "pair_open"))
      return Fail(&replies);
    peer_key_ = Text(message, "key");
    peer_nonce_ = Text(message, "nonce");
    if (!IsHex(peer_key_, 32) || !IsHex(peer_nonce_, 32) ||
        peer_key_ == config_.signer.public_key || !TakePeer(message) ||
        (!initiator_ && Commitment(peer_key_, peer_nonce_) != commitment_))
      return Fail(&replies);
    if (initiator_)
      replies.push_back({{"t", "pair_open"},
                         {"key", config_.signer.public_key},
                         {"nonce", nonce_},
                         {"info", Describe()}});
    ++step_;
    MakeDigits();
    return state_ = State::Comparing;
  }

  if (initiator_ && step_ == 0) {
    peer_key_ = Text(message, "key");
    peer_nonce_ = Text(message, "nonce");
    if (type != "hello" || !IsHex(peer_key_, 32) || !IsHex(peer_nonce_, 32) ||
        (!expected_key_.empty() && peer_key_ != expected_key_) ||
        peer_key_ == config_.signer.public_key || !config_.allowed(peer_key_) ||
        !VerifySignature(peer_key_, Transcript(kLinkDomain, false), Text(message, "sig")))
      return Fail(&replies);
    clock_correction_ = config_.now() - Number(message, "now");
    replies.push_back({{"t", "auth"},
                       {"sig", config_.signer.sign(Transcript(kLinkDomain, true))},
                       {"info", Describe()}});
    ++step_;
    return state_;
  }
  if (!initiator_ && step_ == 1) {
    // The roster may have changed since the first message.
    if (type != "auth" || !config_.allowed(peer_key_) ||
        !VerifySignature(peer_key_, Transcript(kLinkDomain, true), Text(message, "sig")) ||
        !TakePeer(message))
      return Fail(&replies);
    replies.push_back({{"t", "ready"}, {"info", Describe()}});
    return state_ = State::Ready;
  }
  if (initiator_ && step_ == 1 && type == "ready" && TakePeer(message))
    return state_ = State::Ready;
  return Fail(&replies);
}

Handshake::State Handshake::Confirm(Messages& replies) {
  if (state_ != State::Comparing || confirmed_) return state_;
  confirmed_ = true;
  replies.push_back({{"t", "pair_ok"},
                     {"sig", config_.signer.sign(Transcript(kPairDomain, initiator_))}});
  return FinishPairing();
}
Handshake::State Handshake::FinishPairing() {
  if (confirmed_ && peer_confirmed_) state_ = State::Paired;
  return state_;
}

}  // namespace crossdesk::clipsync

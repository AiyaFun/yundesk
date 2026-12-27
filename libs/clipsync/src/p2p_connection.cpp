#include "p2p_connection.h"

#include <algorithm>
#include <utility>

namespace crossdesk::clipsync {
namespace {
using Lane = SignalPeer::Lane;
// First byte of a message.
constexpr char kHello = 1, kSealed = 2;
constexpr char kVersion = 1;
// First byte of a sealed control message.
constexpr char kRoute = 'R', kAck = 'A';
constexpr size_t kHelloSize = 2 + SecureLanes::kKeySize;  // Type, version, key.

int Number(Lane lane) { return lane == Lane::Control ? 0 : 1; }
}  // namespace

// --- FlowWindow ------------------------------------------------------------

void FlowWindow::Sent(size_t bytes, int64_t now) {
  if (sent_ == acked_) round_end_ = sent_;  // Nothing was measured while idle.
  sent_ += bytes;
  marks_.push_back({sent_, now});
}

bool FlowWindow::Acked(uint64_t total, int64_t now) {
  if (total > sent_) return false;
  if (total <= acked_) return true;
  acked_ = total;
  while (!marks_.empty() && marks_.front().end <= total) {
    round_ms_ = std::min(round_ms_, std::max<int64_t>(0, now - marks_.front().at));
    marks_.pop_front();
  }
  if (acked_ <= round_end_ || round_ms_ == INT64_MAX) return true;
  round_end_ = sent_;
  if (now - minute_ >= 60'000) {
    // The path may have become longer for good, so old values are forgotten.
    minute_ = now;
    least_ms_[1] = std::exchange(least_ms_[0], INT64_MAX);
  }
  least_ms_[0] = std::min(least_ms_[0], round_ms_);
  const auto least = std::min(least_ms_[0], least_ms_[1]);
  if (round_ms_ > least + kQueueMs) size_ = std::max(kLeast, size_ * 7 / 10);
  else if (limited_ && round_ms_ <= least + kQueueMs / 2) size_ = std::min(kMost, size_ + kStep);
  round_ms_ = INT64_MAX;
  limited_ = false;
  return true;
}

// --- P2pConnection ---------------------------------------------------------

P2pConnection::P2pConnection(bool initiator, bool relay_allowed, Below below)
    : initiator_(initiator),
      relay_allowed_(relay_allowed),
      below_(std::move(below)),
      secure_(initiator) {}

void P2pConnection::Detach() {
  detached_ = true;
  below_ = {};
  queue_.clear();
  queued_ = 0;
}

bool P2pConnection::OwnRouteUsable() const {
  return Usable(own_) && below_.now() - own_at_ <= kFreshMs;
}
bool P2pConnection::MayCarryContents() const {
  if (detached_ || !secure_.ready() || !OwnRouteUsable()) return false;
  return Usable(peer_) && below_.now() - peer_at_ <= kFreshMs &&
         ((own_ != Route::Relay && peer_ != Route::Relay) || peer_allows_relay_);
}
bool P2pConnection::forbidden() const {
  // The other end has said that it must not, so neither may this one.
  const bool allowed = relay_allowed_ && (!peer_at_ || peer_allows_relay_);
  return !allowed && (own_ == Route::Relay || peer_ == Route::Relay);
}
bool P2pConnection::finished() const {
  return closing_ && (detached_ || below_.now() - closing_at_ > kCloseMs ||
                      (!queued_ && data_.empty() && !window_.on_the_way()));
}
bool P2pConnection::Busy() const {
  if (detached_) return false;
  return closing_ || (OwnRouteUsable() && (!control_.empty() || hello_due_)) ||
         ((queued_ || !data_.empty()) && MayCarryContents());
}

void P2pConnection::SetRoute(Route route) {
  if (detached_) return;
  own_ = route;
  own_at_ = below_.now();
  route_due_ = true;
  Flush();
}

void P2pConnection::Send(std::string frame) {
  if (detached_ || closing_ || frame.empty() || frame.size() > kMaxFrame) return;
  std::string message;
  message.reserve(4 + frame.size());
  for (int i = 0; i < 4; ++i) message += static_cast<char>(frame.size() >> (8 * i));
  message += frame;
  queued_ += message.size();
  queue_.push_back(std::move(message));
  Flush();
}
void P2pConnection::Close() {
  if (detached_ || std::exchange(closing_, true)) return;
  closing_at_ = below_.now();
}

void P2pConnection::Flush() {
  // Nothing at all leaves this end before it knows that the way is a direct
  // one, or that relays are fine.
  if (detached_ || forbidden() || !OwnRouteUsable()) return;
  FlushControl();
  FlushData();
}

void P2pConnection::FlushControl() {
  while (true) {
    if (control_.empty()) {
      std::string plain;
      if (std::exchange(hello_due_, false)) {
        control_ = std::string{kHello, kVersion} + secure_.public_key();
      } else if (!secure_.ready()) {
        return;
      } else if (std::exchange(route_due_, false)) {
        plain = {kRoute, static_cast<char>(own_), static_cast<char>(relay_allowed_)};
      } else if (std::exchange(ack_due_, false)) {
        // The beginning of a frame counts too, or one that is larger than the
        // window would never arrive.
        plain = kAck;
        for (int i = 0; i < 8; ++i) plain += static_cast<char>(received_ >> (8 * i));
      } else {
        return;
      }
      if (!plain.empty()) control_ = kSealed + secure_.Seal(Number(Lane::Control), kSealed, plain);
    }
    if (!below_.send(Lane::Control, control_)) return;
    control_.clear();
  }
}

void P2pConnection::FlushData() {
  while (MayCarryContents()) {
    if (data_.empty()) {
      const auto size = std::min(kChunk, queued_);
      if (!size || !window_.Allows(size) || !below_.spend(size)) return;
      std::string plain;
      plain.reserve(size);
      while (plain.size() < size) {
        const auto& first = queue_.front();
        const auto part = std::min(size - plain.size(), first.size() - head_);
        plain.append(first, head_, part);
        head_ += part;
        if (head_ < first.size()) continue;
        queue_.pop_front();
        head_ = 0;
      }
      data_ = kSealed + secure_.Seal(Number(Lane::Data), kSealed, plain);
      data_size_ = size;
    }
    if (!below_.send(Lane::Data, data_)) return;
    window_.Sent(data_size_, below_.now());
    queued_ -= data_size_;
    data_size_ = 0;
    data_.clear();
  }
}

bool P2pConnection::Receive(SignalPeer::Lane lane, std::string_view message,
                            const std::function<void(std::string_view)>& frame) {
  if (detached_) return true;
  if (message.empty()) return false;
  if (!secure_.ready()) {
    if (lane != Lane::Control || message.size() != kHelloSize || message[0] != kHello ||
        message[1] != kVersion || !secure_.Agree(message.substr(2)))
      return false;
    route_due_ = true;
    Flush();
    return true;
  }
  if (message[0] != kSealed) return false;
  const auto plain = secure_.Open(Number(lane), kSealed, message.substr(1));
  if (!plain || plain->empty()) return false;

  if (lane == Lane::Control) {
    if (plain->front() == kRoute && plain->size() == 3) {
      const auto route = static_cast<unsigned char>((*plain)[1]);
      peer_ = route <= static_cast<unsigned char>(Route::Relay) ? static_cast<Route>(route)
                                                               : Route::Unknown;
      peer_allows_relay_ = (*plain)[2] != 0;
      peer_at_ = below_.now();
    } else if (plain->front() == kAck && plain->size() == 9) {
      uint64_t total = 0;
      for (int i = 0; i < 8; ++i)
        total |= uint64_t(static_cast<unsigned char>((*plain)[1 + i])) << (8 * i);
      if (!window_.Acked(total, below_.now())) return false;
    }  // Others come from a newer version.
    Flush();
    return true;
  }

  received_ += plain->size();
  input_ += *plain;
  size_t at = 0;
  while (!detached_ && input_.size() - at >= 4) {
    size_t size = 0;
    for (int i = 0; i < 4; ++i)
      size |= size_t(static_cast<unsigned char>(input_[at + i])) << (8 * i);
    if (!size || size > kMaxFrame) return false;
    if (input_.size() - at - 4 < size) break;
    // The receiver writes it to the disk before this returns, so that a slow
    // disk slows down the sender.
    frame(std::string_view(input_).substr(at + 4, size));
    at += 4 + size;
  }
  input_.erase(0, at);
  ack_due_ = true;
  Flush();
  return true;
}

}  // namespace crossdesk::clipsync

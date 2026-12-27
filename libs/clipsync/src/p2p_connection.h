#ifndef CROSSDESK_CLIPSYNC_P2P_CONNECTION_H_
#define CROSSDESK_CLIPSYNC_P2P_CONNECTION_H_

#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "clipsync/clip_p2p.h"
#include "secure_lanes.h"

namespace crossdesk::clipsync {

// How many bytes may be on their way at once.
//
// MiniRTC's reliable channel does not say how much it has queued, refuses more
// than 16384 segments, and below 180 ms of round trip has no congestion control
// at all: left alone, a file would fill every buffer between the two devices and
// make remote control unusable. So the receiver acknowledges what it has used,
// and the window shrinks as soon as the round trip grows, which happens when
// packets begin to queue somewhere and long before any get lost.
class FlowWindow {
 public:
  static constexpr size_t kLeast = 16 * 1024, kFirst = 32 * 1024, kMost = 1024 * 1024;
  static constexpr size_t kStep = 8 * 1024;
  static constexpr int64_t kQueueMs = 50;  // Delay of our own making that is acceptable.

  size_t size() const { return size_; }
  uint64_t on_the_way() const { return sent_ - acked_; }
  bool Allows(size_t bytes) {
    if (!on_the_way() || on_the_way() + bytes <= size_) return true;
    limited_ = true;
    return false;
  }
  void Sent(size_t bytes, int64_t now);
  // `total` counts from the start of the connection. False if it is impossible.
  bool Acked(uint64_t total, int64_t now);

 private:
  struct Mark {
    uint64_t end;
    int64_t at;
  };
  uint64_t sent_ = 0, acked_ = 0;
  uint64_t round_end_ = 0;  // The window changes once per round trip.
  int64_t round_ms_ = INT64_MAX;
  int64_t least_ms_[2] = {INT64_MAX, INT64_MAX};  // This minute's, and the last one's.
  int64_t minute_ = 0;
  size_t size_ = kFirst;
  bool limited_ = false;
  std::deque<Mark> marks_;
};

// Turns the messages of a SignalPeer into a Transport: encryption, the watch on
// the route, flow control, and frames of any size.
class P2pConnection : public Transport {
 public:
  // A route that was not confirmed for this long is unknown.
  static constexpr int64_t kFreshMs = 3000;
  // Small, because on a slow line everybody else waits for one of these.
  static constexpr size_t kChunk = 8 * 1024;
  static constexpr size_t kMaxFrame = 4u << 20;
  static constexpr int64_t kCloseMs = 3000;

  struct Below {
    // False: not taken, the same bytes are offered again.
    std::function<bool(SignalPeer::Lane, std::string_view)> send;
    std::function<bool(size_t)> spend;  // From the common speed limit. False: later.
    std::function<int64_t()> now;
  };
  P2pConnection(bool initiator, bool relay_allowed, Below below);

  // --- From below ---
  void SetRoute(Route route);
  // Whole frames that have arrived, for `frame`. False: this end must hang up.
  bool Receive(SignalPeer::Lane lane, std::string_view message,
               const std::function<void(std::string_view)>& frame);
  void Flush();   // Sends whatever may be sent now.
  void Detach();  // The connection is gone. Everything becomes a no-op.

  bool agreed() const { return secure_.ready(); }
  // It leads through a relay that must not be used. Hang up without a word,
  // since even a goodbye would go through it.
  bool forbidden() const;
  bool finished() const;  // Close() was called, and there is nothing left to do.
  bool Busy() const;

  // --- Transport ---
  void Send(std::string frame) override;
  size_t Queued() const override { return queued_; }
  void Close() override;
  bool Initiator() const override { return initiator_; }
  const std::string& Binding() const override { return secure_.binding(); }
  bool MayCarryContents() const override;
  bool AcrossNetworks() const override { return true; }
  size_t MaxPayload() const override { return 32 * 1024; }
  // Little, so that a text does not wait behind a long file.
  size_t HighWater() const override { return 256 * 1024; }

 private:
  bool Usable(Route route) const {
    return route == Route::Direct || (route == Route::Relay && relay_allowed_);
  }
  bool OwnRouteUsable() const;
  void FlushControl();
  void FlushData();

  const bool initiator_, relay_allowed_;
  Below below_;
  SecureLanes secure_;
  bool detached_ = false, closing_ = false;
  int64_t closing_at_ = 0;

  Route own_ = Route::Unknown, peer_ = Route::Unknown;
  int64_t own_at_ = 0, peer_at_ = 0;
  bool peer_allows_relay_ = false;

  // Sealed messages carry a number, so one that was refused must go first.
  std::string control_, data_;
  bool hello_due_ = true, route_due_ = false, ack_due_ = false;

  std::deque<std::string> queue_;  // Frames with their length in front.
  size_t head_ = 0;                // Bytes of the first one that are gone.
  size_t queued_ = 0;
  FlowWindow window_;
  size_t data_size_ = 0;  // Of the queue's bytes in `data_`.

  std::string input_;  // Part of a frame.
  uint64_t received_ = 0;
};

}  // namespace crossdesk::clipsync

#endif

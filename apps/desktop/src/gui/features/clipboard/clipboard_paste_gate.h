#ifndef CROSSDESK_CLIPBOARD_PASTE_GATE_H_
#define CROSSDESK_CLIPBOARD_PASTE_GATE_H_

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>

namespace crossdesk {

// Holds a remote paste shortcut back until the clipboard value it belongs to
// has reached the OS clipboard. Clipboard data and keys use separate streams,
// and an image needs many chunks, so the shortcut usually arrives first.
class ClipboardPasteGate {
 public:
  using Clock = std::chrono::steady_clock;
  struct Limits {
    // Writing a complete value: short text, or an image that must be decoded.
    std::chrono::milliseconds small_write{200};
    std::chrono::milliseconds large_write{2000};
    // A sender that stopped mid-value no longer holds input back.
    std::chrono::milliseconds stall{1500};
    // All remote input waits behind the shortcut, so do not wait for ever.
    // Enough for a 4 MB screenshot at 10 Mbps.
    std::chrono::milliseconds transfer{5000};
    std::chrono::milliseconds poll{50};
  };
  enum class Result {
    ready,       // The clipboard holds the newest value we know of.
    incomplete,  // Still arriving. Pasting now would insert older contents.
  };
  static constexpr size_t kLargeValueBytes = 256 * 1024;

  ClipboardPasteGate() = default;
  explicit ClipboardPasteGate(Limits limits) : limits_(limits) {}

  // A chunk was accepted, but the value is not complete yet.
  void OnChunk(const std::string& remote) {
    std::lock_guard lock(mutex_);
    arriving_[remote] = Clock::now();
  }
  // The value completed, was rejected, or its sender went away. Call it after
  // OnQueued() for a completed value so that there is no gap between the two.
  void OnTransferEnded(const std::string& remote) {
    {
      std::lock_guard lock(mutex_);
      if (!arriving_.erase(remote)) return;
    }
    changed_.notify_all();
  }
  // A complete value waits for the UI thread to write it.
  void OnQueued(size_t bytes) {
    std::lock_guard lock(mutex_);
    ++queued_;
    writing_ = true;
    large_ = bytes >= kLargeValueBytes;
  }
  // Take the newest value for writing, and pass the result to OnWritten().
  uint64_t BeginWrite() {
    std::lock_guard lock(mutex_);
    return queued_;
  }
  // The write finished, failed or was dropped. A value queued meanwhile keeps
  // the gate closed.
  void OnWritten(uint64_t write) {
    {
      std::lock_guard lock(mutex_);
      if (write != queued_) return;
      writing_ = false;
    }
    changed_.notify_all();
  }
  // Clipboard sync was turned off: nothing is on its way any more.
  void Reset() {
    {
      std::lock_guard lock(mutex_);
      ++queued_;
      writing_ = false;
      arriving_.clear();
    }
    changed_.notify_all();
  }

  // The UI thread performs the writes. It must suspend waiting before it
  // blocks on the input thread, or both would wait for each other. Calls nest;
  // a shutdown suspends for good.
  void Suspend() {
    {
      std::lock_guard lock(mutex_);
      ++suspended_;
    }
    changed_.notify_all();
  }
  void Resume() {
    std::lock_guard lock(mutex_);
    --suspended_;
  }

  // Never call this on the UI thread. `keep_waiting` runs without the lock at
  // every poll; returning false gives the paste up.
  Result Wait(const std::string& remote,
              const std::function<bool()>& keep_waiting = {}) {
    std::unique_lock lock(mutex_);
    const auto start = Clock::now();
    auto write_deadline = start + WriteLimit();
    while (suspended_ == 0) {
      const auto now = Clock::now();
      const auto it = arriving_.find(remote);
      if (it != arriving_.end() && now - it->second < limits_.stall) {
        if (now - start >= limits_.transfer) return Result::incomplete;
        write_deadline = now + limits_.large_write;
      } else if (!writing_ || now >= write_deadline) {
        return Result::ready;
      }
      changed_.wait_for(lock, limits_.poll);
      if (keep_waiting) {
        lock.unlock();
        const bool more = keep_waiting();
        lock.lock();
        if (!more) return Result::incomplete;
      }
    }
    return Result::ready;
  }

 private:
  std::chrono::milliseconds WriteLimit() const {
    return large_ ? limits_.large_write : limits_.small_write;
  }

  const Limits limits_{};
  std::mutex mutex_;
  std::condition_variable changed_;
  std::unordered_map<std::string, Clock::time_point> arriving_;
  uint64_t queued_ = 0;
  bool writing_ = false;
  bool large_ = false;
  int suspended_ = 0;
};

}  // namespace crossdesk

#endif  // CROSSDESK_CLIPBOARD_PASTE_GATE_H_

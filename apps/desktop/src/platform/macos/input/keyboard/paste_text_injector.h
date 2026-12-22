#ifndef _PASTE_TEXT_INJECTOR_H_
#define _PASTE_TEXT_INJECTOR_H_

#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace crossdesk {

// Types committed text by borrowing the pasteboard for a Cmd+V.
//
// Applications read the pasteboard some time after Cmd+V was posted. Replacing
// its contents too early makes the earlier paste insert the later text, so
// consecutive pastes are spaced out, and the user's own contents return only
// after typing has settled. Contents copied by anyone else meanwhile win.
//
// Backend provides: Saved, Now(), SleepUntil(t), OwnsPasteboard(), Snapshot(),
// Write(text), Restore(saved) and PostPaste().
template <typename Backend>
class PasteTextInjector {
 public:
  using TimePoint = std::chrono::steady_clock::time_point;
  static constexpr std::chrono::milliseconds kPasteGap{80};
  static constexpr std::chrono::milliseconds kKeyGap{40};
  static constexpr std::chrono::milliseconds kRestoreDelay{900};

  explicit PasteTextInjector(Backend& backend) : backend_(backend) {}

  // On success, `start_restore` tells the caller to run RestoreWhenIdle()
  // on a background thread. At most one such thread is active.
  bool Inject(const std::string& text, bool& start_restore) {
    std::lock_guard lock(mutex_);
    start_restore = false;
    WaitAfterPasteLocked(kPasteGap);
    // A copy made since the previous paste replaces the older snapshot.
    if (!backend_.OwnsPasteboard()) {
      saved_ = backend_.Snapshot();
    } else if (!saved_) {
      saved_.emplace();
    }
    const bool pasted = backend_.Write(text) && backend_.PostPaste();
    if (pasted) last_paste_ = backend_.Now();
    if (!restoring_) start_restore = restoring_ = true;
    return pasted;
  }

  // Keys posted right after a paste may overtake it in multi-process apps.
  void WaitBeforeKey() {
    std::lock_guard lock(mutex_);
    WaitAfterPasteLocked(kKeyGap);
  }

  // The user is pasting: give their own contents back first.
  void RestoreBeforeUserPaste() {
    std::lock_guard lock(mutex_);
    if (!saved_) return;
    WaitAfterPasteLocked(kPasteGap);
    RestoreLocked();
  }

  void RestoreWhenIdle() {
    std::unique_lock lock(mutex_);
    while (saved_) {
      const auto due = last_paste_ ? *last_paste_ + kRestoreDelay : backend_.Now();
      if (backend_.Now() >= due) {
        RestoreLocked();
        break;
      }
      lock.unlock();
      backend_.SleepUntil(due);
      lock.lock();
    }
    restoring_ = false;
  }

 private:
  void WaitAfterPasteLocked(std::chrono::milliseconds gap) {
    if (last_paste_ && backend_.Now() < *last_paste_ + gap)
      backend_.SleepUntil(*last_paste_ + gap);
  }

  void RestoreLocked() {
    if (backend_.OwnsPasteboard()) backend_.Restore(*saved_);
    saved_.reset();
  }

  Backend& backend_;
  std::mutex mutex_;
  std::optional<typename Backend::Saved> saved_;
  std::optional<TimePoint> last_paste_;
  bool restoring_ = false;
};

}  // namespace crossdesk

#endif

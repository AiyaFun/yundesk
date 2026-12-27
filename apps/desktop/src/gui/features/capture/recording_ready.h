#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_RECORDING_READY_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_RECORDING_READY_H_

#include <functional>
#include <mutex>
#include <string>
#include <utility>

namespace crossdesk::capture {

// Told about every finished recording, and about an edited version of it once
// that is saved. May be called on any thread.
class RecordingReady {
 public:
  using Handler = std::function<void(const std::string& path, bool edited)>;
  static void Set(Handler handler) {
    std::lock_guard lock(Mutex());
    Slot() = std::move(handler);
  }
  static void Notify(const std::string& path, bool edited) {
    Handler handler;
    {
      std::lock_guard lock(Mutex());
      handler = Slot();
    }
    if (handler && !path.empty()) handler(path, edited);
  }

 private:
  static std::mutex& Mutex() {
    static std::mutex mutex;
    return mutex;
  }
  static Handler& Slot() {
    static Handler handler;
    return handler;
  }
};

}  // namespace crossdesk::capture

#endif

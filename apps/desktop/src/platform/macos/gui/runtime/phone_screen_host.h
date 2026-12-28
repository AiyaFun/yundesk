#ifndef CROSSDESK_PHONE_SCREEN_HOST_H_
#define CROSSDESK_PHONE_SCREEN_HOST_H_

#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>

#include "phone_screen_fit.h"
#include "phone_workspace.h"
#include "platform/macos/virtual_display/phone_display.h"

namespace crossdesk {

// Runs the phone display for one controller; see docs/phone-screen.md.
// Request() and HandleApps() accept any thread, everything else is UI thread.
class MacPhoneScreenHost {
 public:
  struct Callbacks {
    std::function<void(const std::string& controller, const nlohmann::json&)> send;
    // Shows a display in the first capture slot; zero restores its own display.
    std::function<bool(CGDirectDisplayID)> show_display;
    // The advertised display changed: refresh input mapping and host information.
    std::function<void()> display_changed;
    std::function<void()> wake;
  };
  using Clock = std::chrono::steady_clock;
  struct Environment {
    std::function<bool(const std::string&)> connected;
    bool desktop_controller = false;
    bool privacy = false;
    bool displays_mirrored = false;  // Wait until the mirror is dissolved.
    Clock::time_point now = Clock::now();
  };

  MacPhoneScreenHost(std::filesystem::path journal, Callbacks callbacks);
  ~MacPhoneScreenHost();

  void Request(const std::string& controller, const nlohmann::json& message);
  void HandleApps(const std::string& controller, const nlohmann::json& message);
  void Update(const Environment& environment);

  // A phone display is wanted, so the displays must not be merged into one.
  bool Wanted() const { return wanted_.load(std::memory_order_acquire); }
  // The first capture slot shows the phone display.
  bool Active() const { return active_.load(std::memory_order_acquire); }

 private:
  struct Command {
    std::string controller;
    uint32_t request_id = 0;
    bool enabled = false;
    std::optional<PhoneScreenFit> fit;
    bool compact = true;
  };
  struct ResizeRequest {
    uint64_t sequence = 0;
    int width = 0;
    int height = 0;
  };

  void Apply(const Command& command, const Environment& environment);
  void Status(const std::string& controller, uint32_t request_id, const char* state,
              const char* reason = "", PhoneScreenFit::Size size = {});
  void Stop(const char* reason, bool notify);
  void LeaveSlot();
  void Drive();
  bool ReadArea(const MacPhoneDisplay& display, MacPhoneWorkspace::Screen& screen);

  Callbacks callbacks_;
  std::atomic<bool> wanted_{false};
  std::atomic<bool> active_{false};
  std::mutex mutex_;
  std::deque<Command> commands_;          // Guarded by mutex_.
  std::optional<ResizeRequest> resize_;   // Guarded by mutex_.

  Clock::time_point now_{};
  std::string owner_;
  uint32_t request_id_ = 0;  // Zero once answered.
  std::optional<PhoneScreenFit> fit_;
  bool compact_ = true;
  std::optional<Clock::time_point> owner_lost_;
  // While the device rotates, the next display starts before this one leaves.
  std::unique_ptr<MacPhoneDisplay> current_;
  std::unique_ptr<MacPhoneDisplay> next_;
  CGDirectDisplayID shown_ = 0;
  PhoneScreenFit::Size shown_size_;
  CGRect shown_area_{};
  std::optional<Clock::time_point> area_wait_;
  uint64_t pending_answer_ = 0;
  std::shared_ptr<std::atomic<bool>> restored_;  // Set while windows return.
  Clock::time_point restore_deadline_{};
  std::unique_ptr<MacPhoneWorkspace> workspace_;
};

}  // namespace crossdesk

#endif  // CROSSDESK_PHONE_SCREEN_HOST_H_

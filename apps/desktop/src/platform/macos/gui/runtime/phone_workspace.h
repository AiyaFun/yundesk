#ifndef CROSSDESK_PHONE_WORKSPACE_H_
#define CROSSDESK_PHONE_WORKSPACE_H_

#include <CoreGraphics/CoreGraphics.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>

namespace crossdesk {

// Lists the applications of this Mac and shows one window at a time across the
// phone display. Accessibility calls block on other applications, so all of
// them run on one private queue; see docs/phone-screen.md for the messages.
class MacPhoneWorkspace {
 public:
  struct Screen {
    CGDirectDisplayID id = 0;
    CGRect area{};  // Usable part, in accessibility (top-left) coordinates.
    CGRect home{};  // Where stray windows go when the phone display leaves.
    bool compact = false;  // A phone rather than a tablet.
  };
  using Reply = std::function<void(nlohmann::json)>;
  // Asks for a display size that holds a window of this size; zero asks for the
  // base size. Every request is answered by SetScreen with its sequence number.
  using ResizeDisplay = std::function<void(uint64_t sequence, int width, int height)>;

  MacPhoneWorkspace(std::filesystem::path journal, ResizeDisplay resize);
  ~MacPhoneWorkspace();
  MacPhoneWorkspace(const MacPhoneWorkspace&) = delete;
  MacPhoneWorkspace& operator=(const MacPhoneWorkspace&) = delete;

  void SetScreen(std::optional<Screen> screen, uint64_t answered = 0);
  void Handle(nlohmann::json request, Reply reply);
  // Returns windows to where they were. |done| runs on the private queue.
  void RestoreAll(std::function<void()> done);

 private:
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace crossdesk

#endif  // CROSSDESK_PHONE_WORKSPACE_H_

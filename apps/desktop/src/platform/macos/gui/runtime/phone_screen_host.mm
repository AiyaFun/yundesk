#include "phone_screen_host.h"

#import <AppKit/AppKit.h>

#include <utility>

#include "rd_log.h"

namespace crossdesk {
namespace {

using namespace std::chrono_literals;
using nlohmann::json;

// A phone that briefly loses its connection finds its windows as it left them.
constexpr auto kReconnectGrace = 15s;

uint32_t RequestId(const json& message) {
  const auto found = message.find("request_id");
  if (found == message.end() || !found->is_number_integer()) return 0;
  const auto value = found->get<int64_t>();
  return value > 0 && value <= UINT32_MAX ? uint32_t(value) : 0;
}

CGRect AccessibilityRect(NSRect rect) {
  const CGFloat primary = NSMaxY(NSScreen.screens.firstObject.frame);
  return CGRectMake(NSMinX(rect), primary - NSMaxY(rect), NSWidth(rect), NSHeight(rect));
}

NSScreen* ScreenFor(CGDirectDisplayID id) {
  for (NSScreen* screen in NSScreen.screens)
    if ([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue] == id) return screen;
  return nil;
}

}  // namespace

MacPhoneScreenHost::MacPhoneScreenHost(std::filesystem::path journal, Callbacks callbacks)
    : callbacks_(std::move(callbacks)),
      workspace_(std::make_unique<MacPhoneWorkspace>(
          std::move(journal), [this](uint64_t sequence, int width, int height) {
            {
              std::lock_guard lock(mutex_);
              resize_ = ResizeRequest{sequence, width, height};
            }
            callbacks_.wake();
          })) {}

MacPhoneScreenHost::~MacPhoneScreenHost() {
  // Windows go back before their display disappears.
  workspace_.reset();
  next_.reset();
  current_.reset();
}

void MacPhoneScreenHost::Request(const std::string& controller, const json& message) {
  Command command;
  command.controller = controller;
  command.request_id = RequestId(message);
  const auto enabled = message.find("enabled");
  if (!command.request_id || enabled == message.end() || !enabled->is_boolean()) return;
  command.enabled = enabled->get<bool>();
  const auto number = [&](const char* key) {
    const auto found = message.find(key);
    if (found == message.end() || !found->is_number()) return 0;
    const double value = found->get<double>();
    return value >= 0 && value <= PhoneScreenFit::kMaxReported ? int(value + 0.5) : 0;
  };
  const auto tablet = message.find("tablet");
  command.compact = tablet == message.end() || !tablet->is_boolean() || !tablet->get<bool>();
  if (command.enabled)
    command.fit = PhoneScreenFit::Make(number("width"), number("height"), !command.compact);
  {
    std::lock_guard lock(mutex_);
    if (commands_.size() >= 16) return;
    commands_.push_back(std::move(command));
  }
  callbacks_.wake();
}

void MacPhoneScreenHost::HandleApps(const std::string& controller, const json& message) {
  if (!RequestId(message) || !message.contains("op") || !message["op"].is_string()) return;
  workspace_->Handle(message, [this, controller](json reply) { callbacks_.send(controller, reply); });
}

void MacPhoneScreenHost::Status(const std::string& controller, uint32_t request_id,
                                const char* state, const char* reason,
                                PhoneScreenFit::Size size) {
  json message{{"type", "yundesk_phone_screen_status"}, {"request_id", request_id},
               {"state", state}, {"reason", reason}};
  if (size.width) {
    message["width"] = size.width;
    message["height"] = size.height;
  }
  callbacks_.send(controller, message);
}

void MacPhoneScreenHost::Apply(const Command& command, const Environment& environment) {
  if (!environment.connected(command.controller)) return;
  if (!command.enabled) {
    if (command.controller == owner_) Stop("", false);
    Status(command.controller, command.request_id, "off");
    return;
  }
  const char* refusal = !command.fit ? "invalid"
      : environment.privacy ? "privacy"
      : environment.desktop_controller ? "other_controller"
      : !MacPhoneDisplay::Supported() ? "unavailable" : nullptr;
  if (refusal) {
    if (command.controller == owner_) Stop(refusal, false);
    Status(command.controller, command.request_id, "off", refusal);
    return;
  }
  owner_ = command.controller;
  request_id_ = command.request_id;
  fit_ = command.fit;
  compact_ = command.compact;
  owner_lost_.reset();
  wanted_.store(true, std::memory_order_release);
  Status(owner_, request_id_, "starting");
}

// Returns the capture slot to the Mac's own display.
void MacPhoneScreenHost::LeaveSlot() {
  if (!shown_) return;
  shown_ = 0;
  shown_size_ = {};
  shown_area_ = CGRectZero;
  active_.store(false, std::memory_order_release);
  callbacks_.show_display(kCGNullDirectDisplay);
  callbacks_.display_changed();
}

void MacPhoneScreenHost::Stop(const char* reason, bool notify) {
  const auto owner = std::exchange(owner_, {});
  request_id_ = 0;
  fit_.reset();
  owner_lost_.reset();
  area_wait_.reset();
  wanted_.store(false, std::memory_order_release);
  LeaveSlot();
  next_.reset();
  if (notify && !owner.empty()) Status(owner, 0, "off", reason);
  if (!current_ || restored_) return;
  LOG_INFO("Phone screen stopping: reason='{}'", reason);
  auto restored = restored_ = std::make_shared<std::atomic<bool>>(false);
  restore_deadline_ = now_ + 10s;
  workspace_->RestoreAll([restored, wake = callbacks_.wake] {
    restored->store(true);
    wake();
  });
  workspace_->SetScreen(std::nullopt);
}

void MacPhoneScreenHost::Update(const Environment& environment) {
  now_ = environment.now;
  std::deque<Command> commands;
  {
    std::lock_guard lock(mutex_);
    commands.swap(commands_);
  }
  for (const auto& command : commands) Apply(command, environment);

  if (!owner_.empty()) {
    if (environment.privacy) {
      Stop("privacy", true);
    } else if (environment.desktop_controller) {
      Stop("other_controller", true);
    } else if (!environment.connected(owner_)) {
      if (!owner_lost_) {
        owner_lost_ = now_;
        // Another controller must not find the previous phone's display.
        LeaveSlot();
      } else if (now_ - *owner_lost_ >= kReconnectGrace) {
        Stop("", false);
      }
    } else {
      owner_lost_.reset();
    }
  }
  if (restored_) {
    if (!restored_->load() && now_ < restore_deadline_) return;
    restored_.reset();
    current_.reset();
  }
  if (fit_ && !owner_lost_ && !environment.displays_mirrored) Drive();
}

bool MacPhoneScreenHost::ReadArea(const MacPhoneDisplay& display,
                                  MacPhoneWorkspace::Screen& screen) {
  const auto size = display.size();
  NSScreen* found = ScreenFor(display.id());
  screen.id = display.id();
  screen.compact = compact_;
  const bool ready = found && int(NSWidth(found.frame)) == size.width &&
                     int(NSHeight(found.frame)) == size.height;
  if (ready) {
    screen.area = AccessibilityRect(found.visibleFrame);
  } else {
    // AppKit follows WindowServer with a delay.
    if (!area_wait_) area_wait_ = now_;
    if (now_ - *area_wait_ < 2s) return false;
    screen.area = CGDisplayBounds(display.id());
    screen.area.origin.y += 30;
    screen.area.size.height -= 30;
  }
  area_wait_.reset();
  NSScreen* home = nil;
  for (NSScreen* other in NSScreen.screens)
    if (!home && !MacPhoneDisplay::Is([other.deviceDescription[@"NSScreenNumber"] unsignedIntValue]))
      home = other;
  if (home) screen.home = AccessibilityRect(home.visibleFrame);
  return true;
}

void MacPhoneScreenHost::Drive() {
  // Orientations have separate displays: macOS remembers one per identity, and
  // the picture stays on the current one until the next is ready.
  auto& slot = current_ && current_->fit() && current_->fit()->portrait != fit_->portrait
                   ? next_ : current_;
  if (&slot == &current_) next_.reset();
  if (!slot) slot = std::make_unique<MacPhoneDisplay>();
  if (slot->state() == MacPhoneDisplay::State::off || slot->fit() != fit_) slot->Show(*fit_);

  if (slot.get() == current_.get() && shown_) {
    std::optional<ResizeRequest> resize;
    {
      std::lock_guard lock(mutex_);
      resize.swap(resize_);
    }
    if (resize) {
      const int reserved_width = shown_size_.width - int(shown_area_.size.width);
      const int reserved_height = shown_size_.height - int(shown_area_.size.height);
      slot->SwitchTo(resize->width || resize->height
                         ? fit_->Holding(resize->width, resize->height, reserved_width, reserved_height)
                         : fit_->Base());
      pending_answer_ = resize->sequence;
    }
  }

  const auto state = slot->Update();
  if (state == MacPhoneDisplay::State::failed) {
    const auto owner = owner_;
    const auto request_id = request_id_;
    Stop("unavailable", false);
    Status(owner, request_id, "off", "unavailable");
    return;
  }
  if (state != MacPhoneDisplay::State::on || !slot->Settled()) return;

  MacPhoneWorkspace::Screen screen;
  if (!ReadArea(*slot, screen)) return;
  const bool moved = shown_ != slot->id() || !(shown_size_ == slot->size());
  if (moved) {
    if (!callbacks_.show_display(slot->id())) return;
    shown_ = slot->id();
    shown_size_ = slot->size();
    active_.store(true, std::memory_order_release);
    callbacks_.display_changed();
    LOG_INFO("Phone screen shows {}x{}", shown_size_.width, shown_size_.height);
  }
  if (moved || pending_answer_ || !CGRectEqualToRect(shown_area_, screen.area)) {
    shown_area_ = screen.area;
    workspace_->SetScreen(screen, std::exchange(pending_answer_, 0));
  }
  if (&slot == &next_) {
    // Refilling moves the window over; macOS keeps it if the old display is gone first.
    current_ = std::move(next_);
  }
  if (request_id_) Status(owner_, std::exchange(request_id_, 0), "on", "", shown_size_);
}

}  // namespace crossdesk

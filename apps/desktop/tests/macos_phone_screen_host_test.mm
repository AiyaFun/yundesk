// The host state machine with a scripted display and workspace. Creating a real
// virtual display would rearrange the screens of the machine running the test.
#include "platform/macos/gui/runtime/phone_screen_host.h"

#include <algorithm>
#include <iostream>
#include <set>
#include <vector>

using namespace crossdesk;
using namespace std::chrono_literals;
using nlohmann::json;

namespace {
int failures = 0;
void Expect(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAILED: " << message << "\n";
  ++failures;
}
bool fail_displays = false;
int live_displays = 0;
int restores = 0;
bool finish_restore = true;
std::function<void()> pending_restore;
std::vector<std::pair<bool, uint64_t>> screens;
MacPhoneWorkspace::ResizeDisplay ask_resize;
}  // namespace

namespace crossdesk {
MacPhoneDisplay::~MacPhoneDisplay() { Hide(); }
bool MacPhoneDisplay::Supported() { return true; }
bool MacPhoneDisplay::Is(CGDirectDisplayID id) { return id >= 900000; }
CGDirectDisplayID MacPhoneDisplay::id() const { return fit_ ? (fit_->portrait ? 900001 : 900002) : 0; }
void MacPhoneDisplay::Show(const PhoneScreenFit& fit) {
  if (!fit_) ++live_displays;
  fit_ = fit;
  target_ = fit.Base();
  state_ = fail_displays ? State::failed : State::starting;
  settled_ = false;
}
void MacPhoneDisplay::Hide() {
  if (fit_) --live_displays;
  fit_.reset();
  state_ = State::off;
}
void MacPhoneDisplay::SwitchTo(PhoneScreenFit::Size size) { target_ = size; settled_ = false; }
MacPhoneDisplay::State MacPhoneDisplay::Update() {
  if (state_ == State::starting || state_ == State::on) { state_ = State::on; settled_ = true; }
  return state_;
}
struct MacPhoneWorkspace::State {};
MacPhoneWorkspace::MacPhoneWorkspace(std::filesystem::path, ResizeDisplay resize) { ask_resize = resize; }
MacPhoneWorkspace::~MacPhoneWorkspace() = default;
void MacPhoneWorkspace::SetScreen(std::optional<Screen> screen, uint64_t answered) {
  screens.emplace_back(screen.has_value(), answered);
}
void MacPhoneWorkspace::Handle(json request, Reply reply) { reply({{"echo", request["op"]}}); }
void MacPhoneWorkspace::RestoreAll(std::function<void()> done) {
  ++restores;
  if (finish_restore) done(); else pending_restore = std::move(done);
}
}  // namespace crossdesk

int main() {
  std::vector<std::pair<std::string, json>> sent;
  CGDirectDisplayID shown = 0;
  std::set<std::string> online{"phone"};
  auto now = std::chrono::steady_clock::now();
  bool desktop = false, privacy = false, mirrored = false;
  auto host = std::make_unique<MacPhoneScreenHost>("/dev/null", MacPhoneScreenHost::Callbacks{
      [&](const std::string& id, const json& message) { sent.emplace_back(id, message); },
      [&](CGDirectDisplayID id) { shown = id; return true; }, [] {}, [] {}});
  const auto run = [&](std::chrono::milliseconds duration = 5s) {
    const auto end = now + duration;
    while (now < end) {
      MacPhoneScreenHost::Environment environment;
      environment.connected = [&](const std::string& id) { return online.contains(id); };
      environment.desktop_controller = desktop;
      environment.privacy = privacy;
      environment.displays_mirrored = mirrored;
      environment.now = now += 100ms;
      host->Update(environment);
    }
  };
  const auto ask = [&](unsigned id, bool enabled, int width = 393, int height = 790) {
    host->Request("phone", {{"type", "yundesk_phone_screen"}, {"request_id", id},
                            {"enabled", enabled}, {"width", width}, {"height", height}});
  };
  const auto last = [&](const char* state, const char* reason, unsigned id) {
    if (sent.empty()) return false;
    const auto& message = sent.back().second;
    return message.value("state", "") == state && message.value("reason", "") == reason &&
           message.value("request_id", 99u) == id;
  };

  // Several displays are first merged for a phone; wait for that to dissolve.
  mirrored = true;
  ask(1, true);
  run();
  Expect(host->Wanted() && !host->Active() && last("starting", "", 1) && !live_displays,
         "a mirrored desktop delays the display");
  mirrored = false;
  run();
  Expect(host->Active() && shown == 900001 && last("on", "", 1), "the phone display is shown");
  Expect(sent.back().second["width"] == 540, "the status reports the size");
  Expect(sent.size() == 2, "each request is answered once");

  screens.clear();
  ask_resize(7, 700, 500);
  run(3s);
  Expect(!screens.empty(), "a size change reaches the workspace");
  Expect(std::any_of(screens.begin(), screens.end(), [](auto& s) { return s.second == 7; }),
         "the window that asked is answered");
  ask_resize(8, 0, 0);
  run(3s);
  Expect(std::any_of(screens.begin(), screens.end(), [](auto& s) { return s.second == 8; }),
         "returning to the base size is answered");

  ask(2, true, 852, 393);
  run();
  Expect(shown == 900002 && live_displays == 1 && last("on", "", 2),
         "rotating replaces the display");
  ask(3, true, 393, 790);
  run();
  Expect(shown == 900001 && live_displays == 1 && last("on", "", 3), "rotating back works");

  online.clear();
  run(2s);
  Expect(shown == 0 && !host->Active() && live_displays == 1 && !restores,
         "a lost phone frees the slot and keeps its windows");
  online.insert("phone");
  ask(4, true);
  run();
  Expect(shown == 900001 && host->Active() && !restores && last("on", "", 4),
         "a quick reconnect continues");
  online.clear();
  run(20s);
  Expect(restores == 1 && live_displays == 0 && !host->Wanted(), "a long absence ends the session");

  online.insert("phone");
  ask(5, true);
  run();
  finish_restore = false;
  ask(6, false);
  run(1s);
  Expect(shown == 0 && last("off", "", 6) && live_displays == 1,
         "the display waits for its windows to leave");
  ask(7, true);
  run(1s);
  Expect(!host->Active(), "a new request waits for the restoration");
  finish_restore = true;
  pending_restore();
  run();
  Expect(host->Active() && live_displays == 1 && last("on", "", 7), "and then starts");

  privacy = true;
  run(1s);
  Expect(shown == 0 && last("off", "privacy", 0), "privacy mode ends the phone screen");
  ask(8, true);
  run(1s);
  Expect(last("off", "privacy", 8), "and refuses a new one");
  privacy = false;
  ask(9, true);
  run();
  desktop = true;
  run(1s);
  Expect(last("off", "other_controller", 0), "a desktop controller ends it");
  desktop = false;
  ask(10, true, 5, 5);
  run(1s);
  Expect(last("off", "invalid", 10), "an invalid size is refused");
  fail_displays = true;
  ask(11, true);
  run();
  Expect(last("off", "unavailable", 11) && !host->Wanted() && live_displays == 0,
         "a display that cannot start is reported");
  fail_displays = false;

  const auto count = sent.size();
  host->Request("phone", {{"request_id", "x"}, {"enabled", true}});
  host->Request("phone", {{"request_id", 12}, {"enabled", "yes"}});
  host->HandleApps("phone", {{"op", "list"}});
  host->HandleApps("phone", {{"request_id", 1}, {"op", 5}});
  run(1s);
  Expect(sent.size() == count, "malformed messages are dropped");
  host->HandleApps("phone", {{"request_id", 1}, {"op", "list"}});
  Expect(sent.size() == count + 1, "application requests reach the workspace");
  host.reset();
  Expect(live_displays == 0, "destroying the host removes the display");
  if (!failures) std::cout << "phone screen host tests passed\n";
  return failures != 0;
}

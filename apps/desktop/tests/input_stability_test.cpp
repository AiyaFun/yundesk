#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "clipboard_paste_gate.h"
#include "clipboard_text_channels.h"
#include "display_merge_choice.h"
#include "paste_text_injector.h"
#include "remote_input_dispatcher.h"
#include "still_refresh_schedule.h"
#include "video_bitrate_stabilizer.h"

namespace {
using namespace crossdesk;
using namespace std::chrono_literals;

int failures = 0;
void Expect(bool ok, const char* name) {
  if (!ok) { std::cerr << "FAIL: " << name << '\n'; ++failures; }
}

// An application that reads the pasteboard some time after Cmd+V.
struct FakeDesktop {
  using Saved = std::string;
  using TimePoint = std::chrono::steady_clock::time_point;
  TimePoint now{1s};
  std::string board = "user copy", document;
  bool owned = false;
  std::chrono::milliseconds app_delay{60};
  std::vector<TimePoint> reads;

  TimePoint Now() { return now; }
  void SleepUntil(TimePoint time) {
    while (!reads.empty() && reads.front() <= time) {
      document += board;
      reads.erase(reads.begin());
    }
    if (time > now) now = time;
  }
  bool OwnsPasteboard() { return owned; }
  Saved Snapshot() { return board; }
  bool Write(const std::string& text) { board = text; owned = true; return true; }
  void Restore(const Saved& saved) { board = saved; owned = false; }
  bool PostPaste() { reads.push_back(now + app_delay); return true; }
  void UserCopies(const std::string& text) { board = text; owned = false; }
};

void TestInjector() {
  bool start = false;
  {
    FakeDesktop desktop;
    PasteTextInjector injector(desktop);
    injector.Inject("你好", start);
    Expect(start, "first paste starts restore");
    injector.Inject("世界", start);
    Expect(!start, "one restore thread");
    injector.RestoreWhenIdle();
    Expect(desktop.document == "你好世界", "each paste inserts its own text");
    Expect(desktop.board == "user copy", "user contents restored");
  }
  {
    FakeDesktop desktop;
    PasteTextInjector injector(desktop);
    injector.Inject("一", start);
    desktop.SleepUntil(desktop.now + 100ms);
    desktop.UserCopies("new copy");
    injector.Inject("二", start);
    injector.RestoreWhenIdle();
    Expect(desktop.board == "new copy", "a copy made while typing survives");
    injector.Inject("三", start);
    desktop.SleepUntil(desktop.now + 100ms);
    desktop.UserCopies("latest");
    injector.RestoreWhenIdle();
    Expect(desktop.board == "latest", "a later copy is not overwritten");
  }
  {
    FakeDesktop desktop;
    PasteTextInjector injector(desktop);
    injector.Inject("字", start);
    injector.RestoreBeforeUserPaste();
    Expect(desktop.document == "字" && desktop.board == "user copy",
           "explicit paste sees the user's contents");
  }
}

void TestTextCoalescing() {
  std::mutex mutex;
  std::condition_variable cv;
  bool entered = false, release = false, queued_before_wait = false;
  std::chrono::steady_clock::time_point released_at{};
  std::vector<std::string> applied;
  RemoteInputDispatcher dispatcher(
      [&](const std::string&, const RemoteAction& action) {
        std::unique_lock lock(mutex);
        entered = true; cv.notify_all();
        cv.wait(lock, [&] { return release; });
        if (action.type == ControlType::keyboard)
          queued_before_wait = *RemoteInputDispatcher::CurrentQueuedAt() <= released_at;
        applied.push_back(action.type == ControlType::text_input ? action.text : "<key>");
        return InputOutcome::applied;
      },
      [](const std::string&) { return InputOutcome::applied; });
  dispatcher.Connect("a");
  RemoteAction text{}; text.type = ControlType::text_input;
  RemoteAction key{}; key.type = ControlType::keyboard;
  const auto push = [&](const char* value) { text.text = value; dispatcher.Push("a", text); };
  push("0");
  { std::unique_lock lock(mutex); cv.wait(lock, [&] { return entered; }); }
  push("你"); push("好"); push("\n"); push("a"); dispatcher.Push("a", key); push("b"); push("c");
  const auto pending = dispatcher.PendingInputs("a");
  { std::lock_guard lock(mutex); released_at = std::chrono::steady_clock::now(); release = true; } cv.notify_all();
  dispatcher.WaitIdle();
  Expect(pending == 5 && dispatcher.PendingInputs("a") == 0, "reports queued input");
  Expect(queued_before_wait, "an item knows it was queued during a wait");
  Expect(!RemoteInputDispatcher::CurrentQueuedAt(), "no queue time outside the worker");
  Expect(applied == std::vector<std::string>{"0", "你好", "\n", "a", "<key>", "bc"},
         "queued text merges without crossing keys or newlines");
}

void TestPasteGate() {
  using Gate = ClipboardPasteGate;
  using Clock = std::chrono::steady_clock;
  // Far apart, so that a busy machine does not blur one outcome into another.
  const Gate::Limits limits{50ms, 3000ms, 500ms, 1500ms, 5ms};
  const auto elapsed = [](Clock::time_point start) { return Clock::now() - start; };
  {
    Gate gate(limits);
    const auto start = Clock::now();
    Expect(gate.Wait("a") == Gate::Result::ready && elapsed(start) < 400ms,
           "nothing on its way: paste at once");
  }
  {
    // The shortcut overtakes an image: chunks, queueing, then a slow write.
    Gate gate(limits);
    std::atomic<bool> written{false};
    gate.OnChunk("a");
    std::thread peer([&] {
      for (int i = 0; i < 4; ++i) { std::this_thread::sleep_for(20ms); gate.OnChunk("a"); }
      gate.OnQueued(Gate::kLargeValueBytes);
      gate.OnTransferEnded("a");
      const auto write = gate.BeginWrite();
      std::this_thread::sleep_for(80ms);
      written = true;
      gate.OnWritten(write);
    });
    int kept_alive = 0;
    const auto result = gate.Wait("a", [&] { ++kept_alive; return true; });
    Expect(result == Gate::Result::ready && written, "paste waits for the written image");
    Expect(kept_alive > 0, "held modifiers are kept alive while waiting");
    peer.join();
  }
  {
    Gate gate(limits);
    gate.OnChunk("a");
    auto start = Clock::now();
    gate.Wait("b");
    Expect(elapsed(start) < 400ms, "another controller's transfer does not matter");
    gate.Wait("a");
    Expect(elapsed(start) >= 450ms && elapsed(start) < 1400ms, "a stalled transfer is given up");
  }
  {
    Gate gate(limits);
    gate.OnChunk("a");
    std::atomic<bool> stop{false};
    std::thread peer([&] { while (!stop) { gate.OnChunk("a"); std::this_thread::sleep_for(10ms); } });
    Expect(gate.Wait("a") == Gate::Result::incomplete, "never paste older contents instead");
    int polls = 0;
    const auto start = Clock::now();
    Expect(gate.Wait("a", [&] { return ++polls < 3; }) == Gate::Result::incomplete &&
               elapsed(start) < 1000ms, "queued input ends the wait early");
    stop = true;
    peer.join();
  }
  {
    // A value queued while an older one is written keeps the gate closed.
    Gate gate(limits);
    gate.OnQueued(Gate::kLargeValueBytes);
    const auto older = gate.BeginWrite();
    gate.OnQueued(Gate::kLargeValueBytes);
    gate.OnWritten(older);
    std::thread ui([&] { std::this_thread::sleep_for(60ms); gate.OnWritten(gate.BeginWrite()); });
    const auto start = Clock::now();
    gate.Wait("a");
    Expect(elapsed(start) >= 50ms, "waits for the newest value");
    ui.join();
  }
  {
    // The UI thread suspends waiting before it blocks on the input thread.
    Gate gate(limits);
    gate.OnQueued(Gate::kLargeValueBytes);
    std::thread ui([&] { std::this_thread::sleep_for(20ms); gate.Suspend(); });
    const auto start = Clock::now();
    gate.Wait("a");
    Expect(elapsed(start) < 2000ms, "suspending releases a waiting paste");
    ui.join();
    gate.Resume();
    gate.Reset();
    Expect(gate.Wait("a") == Gate::Result::ready, "reset forgets everything on its way");
  }
}

void TestChunkedImage() {
  ClipboardTextChannels sender, receiver;
  sender.SetSupport("host", true);
  const std::string image = "\x01YUNDESK_IMG_PNG:" + std::string(700'000, 'A');
  std::vector<std::string> frames;
  const auto result = sender.Send("host", image, [&](std::string_view frame) {
    frames.emplace_back(frame);
    return true;
  });
  Expect(result == ClipboardTextChannels::SendResult::Sent && frames.size() > 2,
         "image is sent in chunks");
  bool incomplete = true;
  for (size_t i = 0; i + 1 < frames.size(); ++i) {
    const auto value = receiver.Receive("controller", frames[i], 1);
    incomplete = incomplete && value.incomplete && value.text.empty();
  }
  Expect(incomplete, "partial image is reported as on its way");
  const auto last = receiver.Receive("controller", frames.back(), 1);
  Expect(!last.incomplete && last.text == image, "last chunk completes the image");
  receiver.Receive("controller", frames.front(), 1);
  Expect(receiver.Receive("controller", frames[1], 1).incomplete, "the same sync session continues");
  Expect(!receiver.Receive("controller", frames[2], 2).incomplete,
         "turning sync off and on discards an unfinished value");
  receiver.Receive("controller", frames.front(), 1);
  Expect(!receiver.Receive("controller", "text", 1).incomplete,
         "a newer value replaces an unfinished one");
}

void TestDisplayMerge() {
  DisplayMergeChoice choice;
  Expect(choice.Wanted(true, false) && !choice.Wanted(true, true) && !choice.Wanted(false, true),
         "without a request only phones merge the displays");
  Expect(!choice.TakeUnanswered(false), "nothing to answer");

  choice.Choose("mac", true);
  Expect(choice.Wanted(false, true), "a desktop controller can ask for one display");
  auto request = choice.TakeUnanswered(true);
  Expect(request && request->controller == "mac" && request->merged, "answered once");
  Expect(!choice.TakeUnanswered(true) && choice.Wanted(false, true), "and stays merged");

  choice.Choose("pc", false);
  Expect(!choice.Wanted(true, true), "the latest request wins");
  choice.Disconnected("mac");
  Expect(!choice.Wanted(true, false), "another controller leaving changes nothing");
  choice.Disconnected("pc");
  Expect(choice.Wanted(true, false) && !choice.Wanted(false, true),
         "leaving withdraws the request");

  choice.Choose("mac", true);
  request = choice.TakeUnanswered(false);
  Expect(request && !choice.Wanted(false, true), "a host that cannot merge does not keep trying");
}

void TestDisplayMergeWire() {
  RemoteAction info = {};
  info.type = ControlType::host_infomation;
  char name[] = "host";
  char* displays[] = {name};
  int zero[] = {0}, size[] = {100};
  std::snprintf(info.i.host_name, sizeof(info.i.host_name), "host");
  info.i.host_name_size = 4;
  info.i.display_list = displays;
  info.i.display_num = 1;
  info.i.left = info.i.top = zero;
  info.i.right = info.i.bottom = size;
  info.i.supports_display_merge = info.i.displays_merged = true;
  auto text = info.to_json();
  RemoteAction parsed{};
  Expect(parsed.from_json(text) && parsed.i.supports_display_merge && parsed.i.displays_merged,
         "host reports merged displays");
  FreeRemoteAction(parsed);
  for (const char* field : {"supports_display_merge", "displays_merged"}) {
    const auto at = text.find(field);
    Expect(at != std::string::npos, field);
    if (at != std::string::npos) text[at] = 'x';
  }
  RemoteAction legacy{};
  Expect(legacy.from_json(text) && !legacy.i.supports_display_merge && !legacy.i.displays_merged,
         "older hosts do not offer it");
  FreeRemoteAction(legacy);
}

void TestStillRefresh() {
  StillRefreshSchedule schedule;
  Expect(!schedule.Settling() && schedule.Interval() == 1000ms, "idle cadence at first");
  schedule.OnChange();
  std::vector<int> intervals;
  for (; schedule.Settling(); schedule.OnRefresh())
    intervals.push_back(static_cast<int>(schedule.Interval().count()));
  Expect(intervals == std::vector<int>{67, 67, 67, 250, 250, 250, 250, 250, 250, 250, 250},
         "quick refreshes, then slower ones");
  schedule.OnRefresh();
  Expect(schedule.Interval() == 1000ms, "idle cadence afterwards");
}

void TestBitrate() {
  minirtc::VideoBitrateStabilizer rate;
  Expect(rate.Update(10'000'000, 0) == 10'000'000, "initial rate");
  Expect(rate.Update(9'700'000, 25) == 10'000'000, "small dip ignored");
  Expect(rate.Update(9'000'000, 50) == 9'000'000, "real drop immediate");
  Expect(rate.Update(9'500'000, 75) == 9'000'000, "small rise waits");
  Expect(rate.Update(9'500'000, 1100) == 9'500'000, "small rise after hold");
  Expect(rate.Update(12'000'000, 1125) == 12'000'000, "large recovery immediate");
  Expect(rate.Update(0, 1150) == 0 && rate.Update(100, 1175) == 100, "pause and resume");
}
}  // namespace

int main() {
  TestInjector();
  TestTextCoalescing();
  TestPasteGate();
  TestChunkedImage();
  TestDisplayMerge();
  TestDisplayMergeWire();
  TestStillRefresh();
  TestBitrate();
  if (!failures) std::cout << "input stability: PASS\n";
  return failures;
}

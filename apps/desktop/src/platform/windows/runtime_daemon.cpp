#include "platform/windows/runtime_daemon.h"

#include "platform/windows/executable_path.h"

#include <shellapi.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cwchar>
#include <limits>

namespace crossdesk::platform {
namespace {

constexpr DWORD kStartupTimeoutMs = 3000;
constexpr DWORD kRestartDelayMs = 1000;
constexpr DWORD kPollIntervalMs = 250;
constexpr ULONGLONG kHeartbeatIntervalMs = 1000;
constexpr ULONGLONG kHeartbeatTimeoutMs = 20'000;
constexpr ULONGLONG kFirstHeartbeatTimeoutMs = 60'000;
constexpr ULONGLONG kRestartWindowMs = 5 * 60 * 1000;
constexpr size_t kFastRestartLimit = 3;
constexpr size_t kMaxTrackedRestarts = 8;
constexpr wchar_t kWindowClass[] = L"CrossDesk.RuntimeDaemon";
constexpr wchar_t kRestartHistory[] = L"YUNDESK_WINDOWS_DAEMON_RESTART_HISTORY";

ULONGLONG AwakeMilliseconds() {
  ULONGLONG time = 0;
  QueryUnbiasedInterruptTime(&time);
  return time / 10'000;
}

class RestartBudget {
 public:
  RestartBudget() {
    // Each GUI launched by the watchdog inherits the preceding restart times.
    wchar_t history[kMaxTrackedRestarts * 21 + 1]{};
    const auto length = GetEnvironmentVariableW(kRestartHistory, history,
                                                ARRAYSIZE(history));
    if (!length || length >= ARRAYSIZE(history)) return;
    for (auto* cursor = history; *cursor && restarts_.size() < kMaxTrackedRestarts;) {
      if (*cursor < L'0' || *cursor > L'9') break;
      wchar_t* end = nullptr;
      errno = 0;
      const auto stamp = std::wcstoull(cursor, &end, 10);
      if (errno || (*end && *end != L',')) break;
      restarts_.push_back(stamp);
      cursor = *end ? end + 1 : end;
    }
  }

  void Prune(ULONGLONG now) {
    restarts_.erase(std::remove_if(restarts_.begin(), restarts_.end(),
        [now](auto stamp) { return stamp > now || now - stamp >= kRestartWindowMs; }),
        restarts_.end());
  }

  // Never permanently abandon an unattended remote machine: use backoff instead.
  bool Available(ULONGLONG now) {
    Prune(now);
    return true;
  }

  ULONGLONG NextDelayMs(ULONGLONG now) {
    Prune(now);
    if (restarts_.size() < kFastRestartLimit) return kRestartDelayMs;
    if (restarts_.size() == kFastRestartLimit) return 10'000;
    if (restarts_.size() == kFastRestartLimit + 1) return 30'000;
    return 60'000;
  }

  bool Record() {
    const auto now = GetTickCount64();
    Prune(now);
    if (restarts_.size() >= kMaxTrackedRestarts) {
      restarts_.erase(restarts_.begin());
    }
    restarts_.push_back(now);
    std::wstring history;
    for (auto stamp : restarts_) history += std::to_wstring(stamp) + L',';
    return SetEnvironmentVariableW(kRestartHistory, history.c_str()) != FALSE;
  }

 private:
  std::vector<ULONGLONG> restarts_;
};

struct Handle {
  HANDLE value = nullptr;
  ~Handle() { if (value) CloseHandle(value); }
};

struct Arguments {
  int count = 0;
  wchar_t** values = CommandLineToArgvW(GetCommandLineW(), &count);
  ~Arguments() { if (values) LocalFree(values); }
};

std::wstring QuoteArgument(const std::wstring& value) {
  std::wstring result = L"\"";
  size_t slashes = 0;
  for (const wchar_t c : value) {
    if (c == L'\\') {
      ++slashes;
    } else {
      result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
      result += c;
      slashes = 0;
    }
  }
  result.append(slashes * 2, L'\\');
  return result + L'"';
}

bool Failed(const char* operation, std::string& error,
            DWORD code = GetLastError()) {
  error = std::string(operation) + " failed (Windows error " +
          std::to_string(code ? code : ERROR_GEN_FAILURE) + ")";
  return false;
}

template <typename Integer>
Integer ParsePositiveInteger(const wchar_t* text) {
  if (*text < L'0' || *text > L'9') return 0;
  wchar_t* end = nullptr;
  errno = 0;
  const auto value = std::wcstoull(text, &end, 10);
  if (errno || *end || value > (std::numeric_limits<Integer>::max)()) return 0;
  return static_cast<Integer>(value);
}

HANDLE ParseHandle(const wchar_t* text) {
  return reinterpret_cast<HANDLE>(ParsePositiveInteger<uintptr_t>(text));
}

bool ResponsiveNativeModalLoop(DWORD owner, DWORD gui_thread) {
  // Windows pumps its own menu and move/size loops on the GUI thread while
  // Slint's timer is paused. Require an actual response from that thread.
  GUITHREADINFO info{};
  info.cbSize = sizeof(info);
  if (!GetGUIThreadInfo(gui_thread, &info)) return false;
  HWND window = nullptr;
  if (info.flags & (GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE))
    window = info.hwndMenuOwner;
  else if (info.flags & GUI_INMOVESIZE) window = info.hwndMoveSize;
  DWORD process = 0;
  if (!window || GetWindowThreadProcessId(window, &process) != gui_thread ||
      process != owner) return false;
  DWORD_PTR response = 0;
  return SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK,
                             kPollIntervalMs, &response) != 0;
}

std::wstring ProcessImage(HANDLE process) {
  std::wstring path(32768, L'\0');
  DWORD size = static_cast<DWORD>(path.size());
  if (!QueryFullProcessImageNameW(process, 0, path.data(), &size)) return {};
  path.resize(size);
  return path;
}

bool CanRecover(const std::wstring& executable,
                WindowsMaintenanceCheck maintenance_check) {
  try {
    return !maintenance_check || !maintenance_check(executable);
  } catch (...) {
    return false;
  }
}

struct SessionWindow {
  HWND window = nullptr;
  bool query_pending = false;
  bool ending = false;
  bool suspended = false;
  ULONGLONG resume_at = 0;

  ~SessionWindow() { if (window) DestroyWindow(window); }

  bool RecoveryPaused(ULONGLONG now) const {
    return query_pending || suspended || now < resume_at ||
           GetSystemMetrics(SM_SHUTTINGDOWN);
  }

  static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                    WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
      const auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
      SetWindowLongPtrW(window, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* state = reinterpret_cast<SessionWindow*>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (state && message == WM_QUERYENDSESSION) {
      state->query_pending = true;
      return TRUE;
    }
    if (state && message == WM_ENDSESSION) {
      state->query_pending = false;
      state->ending = wparam != FALSE;
      state->resume_at = AwakeMilliseconds() + kHeartbeatTimeoutMs;
      return 0;
    }
    if (state && message == WM_POWERBROADCAST) {
      if (wparam == PBT_APMSUSPEND) {
        state->suspended = true;
      } else if (wparam == PBT_APMRESUMEAUTOMATIC ||
                 (state->suspended && wparam == PBT_APMRESUMESUSPEND)) {
        state->suspended = false;
        state->resume_at = AwakeMilliseconds() + kHeartbeatTimeoutMs;
      }
      return TRUE;
    }
    return DefWindowProcW(window, message, wparam, lparam);
  }

  bool Create(DWORD owner) {
    WNDCLASSW klass{};
    klass.lpfnWndProc = WindowProc;
    klass.hInstance = GetModuleHandleW(nullptr);
    klass.lpszClassName = kWindowClass;
    if (!RegisterClassW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
      return false;
    const auto title = std::to_wstring(owner);
    // Message-only windows do not receive session-end broadcasts.
    window = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClass, title.c_str(),
                             WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr,
                             klass.hInstance, this);
    return window != nullptr;
  }

  void Pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      if (message.message == WM_QUIT) ending = true;
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }
};

}  // namespace

WindowsRuntimeDaemon& WindowsRuntimeDaemon::Instance() {
  static WindowsRuntimeDaemon daemon;
  return daemon;
}

WindowsRuntimeDaemon::~WindowsRuntimeDaemon() { Shutdown(); }

void WindowsRuntimeDaemon::Initialize() {
  std::lock_guard<std::mutex> lock(mutex_);
  initialized_ = true;
  gui_thread_ = GetCurrentThreadId();
  executable_ = CurrentExecutablePath();
  arguments_.clear();
  Arguments arguments;
  if (!arguments.values) {
    executable_.clear();
    return;
  }
  for (int i = 1; i < arguments.count; ++i)
    arguments_.emplace_back(arguments.values[i]);
}

bool WindowsRuntimeDaemon::SetEnabled(bool enabled, std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  error.clear();
  // Config-only callers and the unattended service do not own a GUI watcher.
  if (!initialized_) return true;
  if (!enabled) return Stop(error);
  if (process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) return true;
  if (!Stop(error)) return false;
  if (executable_.empty())
    return Failed("Resolve daemon executable", error, ERROR_FILE_NOT_FOUND);

  SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
  Handle owner;
  if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(),
                       GetCurrentProcess(), &owner.value,
                       SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION |
                           PROCESS_TERMINATE,
                       TRUE, 0))
    return Failed("Duplicate daemon owner", error);
  Handle stop{CreateEventW(&security, TRUE, FALSE, nullptr)};
  Handle ready{CreateEventW(&security, TRUE, FALSE, nullptr)};
  Handle heartbeat{CreateEventW(&security, FALSE, FALSE, nullptr)};
  if (!stop.value || !ready.value || !heartbeat.value)
    return Failed("Create daemon events", error);

  SIZE_T bytes = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
  std::vector<unsigned char> attributes(bytes);
  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.lpAttributeList =
      reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
  if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes))
    return Failed("Initialize daemon handle list", error);
  // Inherit only these private handles, never GUI locks, sockets or files.
  HANDLE inherited[] = {owner.value, stop.value, ready.value, heartbeat.value};
  bool started = UpdateProcThreadAttribute(
      startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
      inherited, sizeof(inherited), nullptr, nullptr) != FALSE;
  PROCESS_INFORMATION child{};
  if (started) {
    std::wstring command = QuoteArgument(executable_) + L" --windows-daemon";
    for (HANDLE handle : inherited)
      command += L" " + std::to_wstring(reinterpret_cast<uintptr_t>(handle));
    command += L" " + std::to_wstring(gui_thread_);
    for (const auto& argument : arguments_)
      command += L" " + QuoteArgument(argument);
    started = CreateProcessW(executable_.c_str(), command.data(), nullptr,
        nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
        nullptr, nullptr, &startup.StartupInfo, &child) != FALSE;
  }
  const DWORD code = GetLastError();
  DeleteProcThreadAttributeList(startup.lpAttributeList);
  if (!started) return Failed("Start daemon", error, code);
  CloseHandle(child.hThread);
  process_ = child.hProcess;
  stop_ = stop.value;
  stop.value = nullptr;
  heartbeat_ = heartbeat.value;
  heartbeat.value = nullptr;
  last_heartbeat_ = 0;
  HANDLE startup_events[] = {process_, ready.value};
  if (WaitForMultipleObjects(2, startup_events, FALSE, kStartupTimeoutMs) !=
      WAIT_OBJECT_0 + 1) {
    std::string cleanup;
    Stop(cleanup);
    return Failed("Wait for daemon readiness", error, ERROR_PROCESS_ABORTED);
  }
  return true;
}

void WindowsRuntimeDaemon::PulseGuiHeartbeat() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!heartbeat_) return;
  const auto now = GetTickCount64();
  if (last_heartbeat_ && now - last_heartbeat_ < kHeartbeatIntervalMs) return;
  if (SetEvent(heartbeat_)) last_heartbeat_ = now;
}

bool WindowsRuntimeDaemon::Stop(std::string& error) {
  if (!process_) return true;
  SetEvent(stop_);
  if (WaitForSingleObject(process_, kStartupTimeoutMs) != WAIT_OBJECT_0) {
    // The handle still identifies our helper even if its PID has been reused.
    if (!TerminateProcess(process_, ERROR_PROCESS_ABORTED) ||
        WaitForSingleObject(process_, kStartupTimeoutMs) != WAIT_OBJECT_0)
      return Failed("Stop daemon", error);
  }
  CloseHandle(process_);
  CloseHandle(stop_);
  CloseHandle(heartbeat_);
  process_ = stop_ = heartbeat_ = nullptr;
  return true;
}

void WindowsRuntimeDaemon::Shutdown(bool restart) {
  std::lock_guard<std::mutex> lock(mutex_);
  initialized_ = false;
  if (!restart) {
    std::string error;
    Stop(error);
  } else {
    // Leave the helper armed until this process exits and releases its leases.
    if (process_) CloseHandle(process_);
    if (stop_) CloseHandle(stop_);
    if (heartbeat_) CloseHandle(heartbeat_);
    process_ = stop_ = heartbeat_ = nullptr;
  }
}

int RunWindowsRuntimeDaemon(WindowsMaintenanceCheck maintenance_check) {
  Arguments arguments;
  if (!arguments.values || arguments.count < 7 ||
      std::wcscmp(arguments.values[1], L"--windows-daemon") != 0) return 1;
  Handle owner{ParseHandle(arguments.values[2])};
  Handle stop{ParseHandle(arguments.values[3])};
  Handle ready{ParseHandle(arguments.values[4])};
  Handle heartbeat{ParseHandle(arguments.values[5])};
  const DWORD gui_thread = ParsePositiveInteger<DWORD>(arguments.values[6]);
  const DWORD owner_id = GetProcessId(owner.value);
  if (!owner_id || owner_id == GetCurrentProcessId() || !stop.value ||
      !ready.value || !heartbeat.value || !gui_thread) return 1;
  for (HANDLE handle : {owner.value, stop.value, ready.value, heartbeat.value}) {
    DWORD flags = 0;
    if (!GetHandleInformation(handle, &flags) || !(flags & HANDLE_FLAG_INHERIT) ||
        !SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0)) return 1;
  }
  const auto executable = CurrentExecutablePath();
  const auto owner_image = ProcessImage(owner.value);
  const auto daemon_image = ProcessImage(GetCurrentProcess());
  if (executable.empty() || owner_image.empty() || daemon_image.empty() ||
      CompareStringOrdinal(owner_image.c_str(), -1, daemon_image.c_str(), -1,
                           TRUE) != CSTR_EQUAL) return 1;

  SessionWindow session;
  RestartBudget budget;
  if (!session.Create(owner_id) || !SetEvent(ready.value)) return 1;
  const auto stopped = [&] {
    session.Pump();
    return session.ending || WaitForSingleObject(stop.value, 0) != WAIT_TIMEOUT;
  };

  bool exited = false;
  bool terminating = false;
  ULONGLONG restart_at = 0;
  ULONGLONG next_recovery_check = 0;
  auto previous_tick = GetTickCount64();
  auto previous_awake = AwakeMilliseconds();
  // Allow GUI initialization extra time before its event loop first responds.
  auto heartbeat_deadline = previous_awake + kFirstHeartbeatTimeoutMs;
  HANDLE watched[] = {stop.value, owner.value, heartbeat.value};
  for (;;) {
    if (stopped()) return 0;
    const auto tick = GetTickCount64();
    const auto now = AwakeMilliseconds();
    // Sleep is excluded by the unbiased clock. A clock gap also covers a
    // resume notification that has not reached this window yet.
    if (tick - previous_tick > now - previous_awake + kHeartbeatIntervalMs)
      session.resume_at = now + kHeartbeatTimeoutMs;
    previous_tick = tick;
    previous_awake = now;

    if (!session.RecoveryPaused(now)) {
      if (exited && now >= restart_at) {
        if (!CanRecover(executable, maintenance_check)) return 0;
        if (stopped()) return 0;
        if (session.RecoveryPaused(AwakeMilliseconds())) continue;
        if (!budget.Record()) return 0;
        break;
      }
      if (!exited && !terminating && now >= heartbeat_deadline &&
          now >= next_recovery_check) {
        next_recovery_check = now + kHeartbeatIntervalMs;
        if (ResponsiveNativeModalLoop(owner_id, gui_thread)) {
          heartbeat_deadline = AwakeMilliseconds() + kHeartbeatTimeoutMs;
        } else if (budget.Available(tick) && CanRecover(executable, maintenance_check)) {
          if (stopped()) return 0;
          if (!session.RecoveryPaused(AwakeMilliseconds())) {
            const auto heartbeat_state = WaitForSingleObject(heartbeat.value, 0);
            if (heartbeat_state == WAIT_OBJECT_0) {
              heartbeat_deadline = AwakeMilliseconds() + kHeartbeatTimeoutMs;
            } else if (heartbeat_state == WAIT_TIMEOUT &&
                       WaitForSingleObject(owner.value, 0) == WAIT_TIMEOUT) {
              // Wait for the original GUI to release its instance leases.
              if (!TerminateProcess(owner.value, ERROR_TIMEOUT) &&
                  WaitForSingleObject(owner.value, 0) != WAIT_OBJECT_0) return 1;
              terminating = true;
            }
          }
        }
      }
    }

    const DWORD count = exited ? 1 : terminating ? 2 : 3;
    const DWORD timeout = exited ? kPollIntervalMs : terminating ? INFINITE :
        static_cast<DWORD>(kHeartbeatIntervalMs);
    const DWORD result = MsgWaitForMultipleObjectsEx(
        count, watched, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (result == WAIT_OBJECT_0) return 0;
    if (!exited && result == WAIT_OBJECT_0 + 1) {
      DWORD exit_status = 0;
      if (!GetExitCodeProcess(owner.value, &exit_status)) return 1;
      // Permanent-online mode: unless stop_ was signaled (updater/shutdown) or
      // the Windows session is ending, always restart even after an unexpected
      // clean exit code.
      exited = true;
      restart_at = AwakeMilliseconds() + budget.NextDelayMs(GetTickCount64());
    } else if (count == 3 && result == WAIT_OBJECT_0 + 2) {
      heartbeat_deadline = AwakeMilliseconds() + kHeartbeatTimeoutMs;
    } else if (result != WAIT_OBJECT_0 + count && result != WAIT_TIMEOUT) {
      return 1;
    }
  }
  std::wstring command = QuoteArgument(executable);
  for (int i = 7; i < arguments.count; ++i)
    command += L" " + QuoteArgument(arguments.values[i]);
  STARTUPINFOW startup{sizeof(startup)};
  PROCESS_INFORMATION child{};
  if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr,
                      FALSE, 0, nullptr, nullptr, &startup, &child)) return 1;
  CloseHandle(child.hThread);
  CloseHandle(child.hProcess);
  return 0;
}

}  // namespace crossdesk::platform

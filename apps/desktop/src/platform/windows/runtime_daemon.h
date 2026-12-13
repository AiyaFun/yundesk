#ifndef CROSSDESK_PLATFORM_WINDOWS_RUNTIME_DAEMON_H_
#define CROSSDESK_PLATFORM_WINDOWS_RUNTIME_DAEMON_H_

#include <windows.h>

#include <mutex>
#include <string>
#include <vector>

namespace crossdesk::platform {

inline constexpr char kWindowsDaemonArgument[] = "--windows-daemon";

// Watches GUI crashes and main-thread stalls from a separate process.
class WindowsRuntimeDaemon {
 public:
  static WindowsRuntimeDaemon& Instance();
  ~WindowsRuntimeDaemon();

  void Initialize();
  bool SetEnabled(bool enabled, std::string& error);
  // Call from the GUI thread when entering and servicing its event loop.
  void PulseGuiHeartbeat();
  void Shutdown(bool restart = false);

 private:
  WindowsRuntimeDaemon() = default;
  bool Stop(std::string& error);
  std::mutex mutex_;
  bool initialized_ = false;
  std::wstring executable_;
  std::vector<std::wstring> arguments_;
  DWORD gui_thread_ = 0;
  HANDLE process_ = nullptr;
  HANDLE stop_ = nullptr;
  HANDLE heartbeat_ = nullptr;
  ULONGLONG last_heartbeat_ = 0;
};

using WindowsMaintenanceCheck = bool (*)(const std::wstring& executable);

// Dispatch before logging, configuration, service startup and instance locks.
// Reads the Unicode command line itself, including the original GUI arguments.
int RunWindowsRuntimeDaemon(WindowsMaintenanceCheck maintenance_check = nullptr);

}  // namespace crossdesk::platform

#endif

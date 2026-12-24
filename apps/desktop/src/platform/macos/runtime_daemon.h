#ifndef CROSSDESK_PLATFORM_MACOS_RUNTIME_DAEMON_H_
#define CROSSDESK_PLATFORM_MACOS_RUNTIME_DAEMON_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

namespace crossdesk::platform {

inline constexpr char kMacDaemonArgument[] = "--macos-daemon";

// Attach a separate crash watcher to the running GUI without restarting it or
// forking its threads. The watcher shares the GUI's login session.
class MacRuntimeDaemon {
 public:
  static MacRuntimeDaemon& Instance();
  ~MacRuntimeDaemon();

  void Initialize(int argc, char* argv[]);
  bool SetEnabled(bool enabled, std::string& error);
  // Install on the GUI main thread before entering the native event loop.
  void StartGuiHeartbeat();
  // Normal exit disarms the watcher; a failed startup lets it restart after
  // this process has exited and released its single-instance leases.
  void Shutdown(bool restart = false);

 private:
  struct GuiHeartbeat;
  MacRuntimeDaemon();
  void SendHeartbeat();
  void ListenForRecovery(int socket);
  void Stop(bool restart = false);
  std::mutex mutex_;
  bool initialized_ = false;
  std::unique_ptr<GuiHeartbeat> heartbeat_;
  std::atomic<std::uint64_t> last_heartbeat_{0};
  std::thread recovery_listener_;
  std::vector<std::string> arguments_;
  int socket_ = -1;
  int child_ = -1;
};

// Returns true when the current process can reach an active WindowServer
// session (including Aqua, lock screen, or LoginWindow). Returns false when no
// GUI session exists, preventing HIServices abort() crash loops.
bool HasMacWindowServerSession();

using MacMaintenanceCheck = bool (*)(const char* executable);
// Dispatch on the main thread before logging, GUI setup or instance locks.
int RunMacRuntimeDaemon(int argc, char* argv[],
                        MacMaintenanceCheck maintenance_check = nullptr);

}  // namespace crossdesk::platform

#endif

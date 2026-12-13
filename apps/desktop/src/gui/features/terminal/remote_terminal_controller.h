#ifndef _REMOTE_TERMINAL_CONTROLLER_H_
#define _REMOTE_TERMINAL_CONTROLLER_H_

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace crossdesk {

class GuiRuntime;
class PeerEventHandler;

struct RemoteTerminalLine {
  std::string kind;  // "cmd" | "out" | "err" | "sys"
  std::string text;
};

struct RemoteTerminalSnapshot {
  bool ready = false;
  bool running = false;
  std::string remote_os;
  std::string remote_host;
  std::string remote_user;
  std::string remote_shell;
  std::string cwd;
  std::vector<RemoteTerminalLine> lines;
  uint64_t revision = 0;
};

class RemoteTerminalController {
 public:
  explicit RemoteTerminalController(GuiRuntime& owner);
  ~RemoteTerminalController();

  void Shutdown();
  void OnControllerDisconnected(const std::string& remote_id);

  // Returns true if the message on kControlStream was a yundesk_terminal frame.
  bool HandleMessage(const std::string& remote_id, PeerEventHandler* handler,
                     const char* data, size_t size, bool from_host);

  // Controller-side API (Desktop controlling Remote Host)
  bool RequestOpen(const std::string& remote_id, bool headless);
  bool ExecuteCommand(const std::string& remote_id, const std::string& command);
  bool SendInterrupt(const std::string& remote_id);
  void ClearOutput(const std::string& remote_id);
  std::string ExportPlainText(const std::string& remote_id);
  RemoteTerminalSnapshot Snapshot(const std::string& remote_id);

 private:
  struct HostShellSession;
  struct ClientTerminalState {
    bool ready = false;
    bool running = false;
    bool open_sent = false;
    uint64_t next_cmd_id = 1;
    std::string remote_os;
    std::string remote_host;
    std::string remote_user;
    std::string remote_shell;
    std::string cwd;
    std::string partial_line;
    std::vector<RemoteTerminalLine> lines;
    uint64_t revision = 1;
  };

  bool SendJsonToHost(const std::string& remote_id, const std::string& payload);
  bool SendJsonToController(const std::string& remote_id, const std::string& payload);
  void AppendClientOutput(ClientTerminalState& state, const std::string& kind,
                          const std::string& chunk, bool flush_partial);

  GuiRuntime& owner_;
  std::atomic<bool> shutting_down_{false};

  std::mutex host_mutex_;
  std::unordered_map<std::string, std::shared_ptr<HostShellSession>> host_sessions_;

  std::mutex client_mutex_;
  std::map<std::string, ClientTerminalState> client_states_;
};

}  // namespace crossdesk

#endif

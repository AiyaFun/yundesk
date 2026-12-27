#include "features/terminal/remote_terminal_controller.h"

#include <nlohmann/json.hpp>
#include <stream_names.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <shared_mutex>
#include <thread>

#include "filesystem_utf8.h"
#include "rd_log.h"
#include "runtime/gui_runtime.h"
#include "localization.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace crossdesk {
namespace {
using Json = nlohmann::json;
constexpr size_t kMaxTerminalLines = 600;
constexpr size_t kMaxOutputChunkBytes = 8192;
constexpr char kCwdMarker[] = "__YUNDESK_CWD__:";
constexpr char kHostBusyNotice[] =
    "[上一条命令仍在运行，请先点击「中断 Ctrl+C」后再执行新命令]\n";

std::string SanitizeUtf8(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  size_t i = 0;
  while (i < input.size()) {
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (c == '\r') {
      if (i + 1 >= input.size() || input[i + 1] != '\n') out.push_back('\n');
      ++i;
      continue;
    }
    // Strip ESC ANSI CSI color sequences so terminal UI stays clean & readable
    if (c == 0x1B && i + 1 < input.size() && input[i + 1] == '[') {
      i += 2;
      while (i < input.size()) {
        const unsigned char m = static_cast<unsigned char>(input[i++]);
        if (m >= 0x40 && m <= 0x7E) break;
      }
      continue;
    }
    if (c < 0x80) {
      if (c >= 0x20 || c == '\n' || c == '\t') out.push_back(static_cast<char>(c));
      ++i;
    } else if ((c & 0xE0) == 0xC0 && i + 1 < input.size() &&
               (static_cast<unsigned char>(input[i + 1]) & 0xC0) == 0x80) {
      out.append(input.substr(i, 2));
      i += 2;
    } else if ((c & 0xF0) == 0xE0 && i + 2 < input.size() &&
               (static_cast<unsigned char>(input[i + 1]) & 0xC0) == 0x80 &&
               (static_cast<unsigned char>(input[i + 2]) & 0xC0) == 0x80) {
      out.append(input.substr(i, 3));
      i += 3;
    } else if ((c & 0xF8) == 0xF0 && i + 3 < input.size() &&
               (static_cast<unsigned char>(input[i + 1]) & 0xC0) == 0x80 &&
               (static_cast<unsigned char>(input[i + 2]) & 0xC0) == 0x80 &&
               (static_cast<unsigned char>(input[i + 3]) & 0xC0) == 0x80) {
      out.append(input.substr(i, 4));
      i += 4;
    } else {
      out.append("\xEF\xBF\xBD");
      ++i;
    }
  }
  return out;
}

std::string DefaultHomeDirectory() {
#if defined(_WIN32)
  wchar_t buf[MAX_PATH]{};
  DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
  if (n > 0 && n < MAX_PATH) {
    const auto u8 = std::filesystem::path(buf).u8string();
    return std::string(u8.begin(), u8.end());
  }
#else
  if (const char* home = std::getenv("HOME"); home && *home) return home;
  if (struct passwd* pw = getpwuid(getuid()); pw && pw->pw_dir) return pw->pw_dir;
#endif
  std::error_code ec;
  const auto cur = std::filesystem::current_path(ec);
  if (!ec) {
    const auto u8 = cur.u8string();
    return std::string(u8.begin(), u8.end());
  }
  return "/";
}

std::string LocalHostName() {
#if defined(_WIN32)
  wchar_t buf[256]{};
  DWORD sz = 255;
  if (GetComputerNameW(buf, &sz) && sz > 0) {
    const auto u8 = std::filesystem::path(buf).u8string();
    return std::string(u8.begin(), u8.end());
  }
  return "Windows";
#else
  char buf[256]{};
  if (gethostname(buf, sizeof(buf) - 1) == 0 && buf[0]) return buf;
  return "host";
#endif
}

std::string LocalUserName() {
#if defined(_WIN32)
  wchar_t buf[256]{};
  DWORD sz = 255;
  if (GetUserNameW(buf, &sz) && sz > 0) {
    const auto u8 = std::filesystem::path(buf).u8string();
    return std::string(u8.begin(), u8.end());
  }
  return "user";
#else
  if (const char* u = std::getenv("USER"); u && *u) return u;
  if (struct passwd* pw = getpwuid(getuid()); pw && pw->pw_name) return pw->pw_name;
  return "user";
#endif
}

const char* LocalOsName() {
#if defined(_WIN32)
  return "Windows";
#elif defined(__APPLE__)
  return "macOS";
#else
  return "Linux";
#endif
}

const char* LocalShellName() {
#if defined(_WIN32)
  return "PowerShell";
#elif defined(__APPLE__)
  return "zsh";
#else
  return "bash";
#endif
}

#if defined(_WIN32)
std::wstring Utf8ToWide(const std::string& utf8) {
  if (utf8.empty()) return {};
  const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                         static_cast<int>(utf8.size()), nullptr, 0);
  if (needed <= 0) return {};
  std::wstring out(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      out.data(), needed);
  return out;
}
#endif

}  // namespace

struct RemoteTerminalController::HostShellSession {
  std::mutex mutex;
  std::string cwd = DefaultHomeDirectory();
  std::atomic<bool> busy{false};
  std::atomic<bool> abort_flag{false};
#if defined(_WIN32)
  HANDLE active_job = nullptr;
#else
  pid_t active_pgid = -1;
#endif

  void Interrupt() {
    abort_flag.store(true);
    std::lock_guard lock(mutex);
#if defined(_WIN32)
    if (active_job) {
      TerminateJobObject(active_job, 130);
    }
#else
    if (active_pgid > 1) {
      kill(-active_pgid, SIGINT);
      kill(-active_pgid, SIGTERM);
    }
#endif
  }
};

RemoteTerminalController::RemoteTerminalController(GuiRuntime& owner)
    : owner_(owner) {}

RemoteTerminalController::~RemoteTerminalController() { Shutdown(); }

void RemoteTerminalController::Shutdown() {
  shutting_down_.store(true);
  std::unordered_map<std::string, std::shared_ptr<HostShellSession>> sessions;
  {
    std::lock_guard lock(host_mutex_);
    sessions.swap(host_sessions_);
  }
  for (auto& [_, s] : sessions) {
    if (s) s->Interrupt();
  }
}

void RemoteTerminalController::OnControllerDisconnected(const std::string& remote_id) {
  std::shared_ptr<HostShellSession> session;
  {
    std::lock_guard lock(host_mutex_);
    auto it = host_sessions_.find(remote_id);
    if (it != host_sessions_.end()) {
      session = std::move(it->second);
      host_sessions_.erase(it);
    }
  }
  if (session) session->Interrupt();
}

bool RemoteTerminalController::SendJsonToHost(const std::string& remote_id,
                                              const std::string& payload) {
  auto props = owner_.FindRemoteSession(remote_id);
  std::shared_lock lock(owner_.remote_sessions_mutex_);
  if (!props || props->closing_ || !props->peer_ ||
      props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    return false;
  }
  return MiniRtcSendReliableDataFrame(props->peer_, payload.data(), payload.size(),
                                      props->control_data_label_.c_str()) == 0;
}

bool RemoteTerminalController::SendJsonToController(const std::string& remote_id,
                                                    const std::string& payload) {
  if (shutting_down_.load()) return false;
  return owner_.SendControllerData(remote_id, payload.data(), payload.size(),
                                   kControlStream) == 0;
}

void RemoteTerminalController::AppendClientOutput(ClientTerminalState& state,
                                                  const std::string& kind,
                                                  const std::string& chunk,
                                                  bool flush_partial) {
  const std::string clean = SanitizeUtf8(chunk);
  if (kind != "out") {
    if (!state.partial_line.empty()) {
      state.lines.push_back({"out", std::move(state.partial_line)});
      state.partial_line.clear();
    }
    size_t pos = 0;
    while (pos < clean.size()) {
      const size_t nl = clean.find('\n', pos);
      if (nl == std::string::npos) {
        state.lines.push_back({kind, clean.substr(pos)});
        break;
      }
      state.lines.push_back({kind, clean.substr(pos, nl - pos)});
      pos = nl + 1;
    }
  } else {
    state.partial_line.append(clean);
    size_t pos = 0;
    while (true) {
      const size_t nl = state.partial_line.find('\n', pos);
      if (nl == std::string::npos) break;
      state.lines.push_back({"out", state.partial_line.substr(pos, nl - pos)});
      pos = nl + 1;
    }
    if (pos > 0) state.partial_line.erase(0, pos);
    if (flush_partial && !state.partial_line.empty()) {
      state.lines.push_back({"out", std::move(state.partial_line)});
      state.partial_line.clear();
    }
  }
  if (state.lines.size() > kMaxTerminalLines) {
    state.lines.erase(state.lines.begin(),
                      state.lines.begin() + (state.lines.size() - kMaxTerminalLines));
  }
  ++state.revision;
}

bool RemoteTerminalController::RequestOpen(const std::string& remote_id, bool headless) {
  {
    std::lock_guard lock(client_mutex_);
    auto& st = client_states_[remote_id];
    if (st.lines.empty()) {
      st.lines.push_back({"sys", localization::Tr("正在建立端到端加密远程终端通道（免进桌面画面）…")});
      ++st.revision;
    }
    st.open_sent = true;
  }
  const std::string msg = Json{
      {"type", "yundesk_terminal"},
      {"v", 1},
      {"op", "open"},
      {"headless", headless}}.dump();
  return SendJsonToHost(remote_id, msg);
}

bool RemoteTerminalController::ExecuteCommand(const std::string& remote_id,
                                              const std::string& command) {
  std::string trimmed = command;
  while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r'))
    trimmed.pop_back();
  if (trimmed.empty()) return false;
  if (trimmed == "clear" || trimmed == "cls") {
    ClearOutput(remote_id);
    return true;
  }

  uint64_t cmd_id = 0;
  {
    std::lock_guard lock(client_mutex_);
    auto& st = client_states_[remote_id];
    cmd_id = st.next_cmd_id++;
    const std::string prompt =
        (st.remote_user.empty() ? std::string("") : st.remote_user + "@" + st.remote_host + " ") +
        (st.cwd.empty() ? std::string("~") : st.cwd) + " % " + trimmed;
    AppendClientOutput(st, "cmd", prompt, true);
    st.running = true;
  }
  const std::string msg = Json{
      {"type", "yundesk_terminal"},
      {"v", 1},
      {"op", "exec"},
      {"id", cmd_id},
      {"cmd", trimmed}}.dump();
  if (!SendJsonToHost(remote_id, msg)) {
    std::lock_guard lock(client_mutex_);
    auto& st = client_states_[remote_id];
    st.running = false;
    AppendClientOutput(st, "err", "[" + localization::Tr("连接尚未就绪，请等待加密通道连通后重试") + "]", true);
    return false;
  }
  return true;
}

bool RemoteTerminalController::SendInterrupt(const std::string& remote_id) {
  {
    std::lock_guard lock(client_mutex_);
    auto& st = client_states_[remote_id];
    AppendClientOutput(st, "sys", "^C (" + localization::Tr("正在向远端进程组发送中断信号…") + ")", true);
  }
  const std::string msg = Json{
      {"type", "yundesk_terminal"},
      {"v", 1},
      {"op", "signal"},
      {"sig", "INT"}}.dump();
  return SendJsonToHost(remote_id, msg);
}

void RemoteTerminalController::ClearOutput(const std::string& remote_id) {
  std::lock_guard lock(client_mutex_);
  auto& st = client_states_[remote_id];
  st.lines.clear();
  st.partial_line.clear();
  ++st.revision;
}

std::string RemoteTerminalController::ExportPlainText(const std::string& remote_id) {
  std::lock_guard lock(client_mutex_);
  auto it = client_states_.find(remote_id);
  if (it == client_states_.end()) return {};
  std::string out;
  for (const auto& line : it->second.lines) {
    out.append(line.text);
    out.push_back('\n');
  }
  if (!it->second.partial_line.empty()) {
    out.append(it->second.partial_line);
  }
  return out;
}

RemoteTerminalSnapshot RemoteTerminalController::Snapshot(const std::string& remote_id) {
  std::lock_guard lock(client_mutex_);
  auto& st = client_states_[remote_id];
  RemoteTerminalSnapshot snap;
  snap.ready = st.ready;
  snap.running = st.running;
  snap.remote_os = st.remote_os;
  snap.remote_host = st.remote_host;
  snap.remote_user = st.remote_user;
  snap.remote_shell = st.remote_shell;
  snap.cwd = st.cwd;
  snap.lines = st.lines;
  if (!st.partial_line.empty()) {
    snap.lines.push_back({"out", st.partial_line});
  }
  snap.revision = st.revision;
  return snap;
}

bool RemoteTerminalController::HandleMessage(const std::string& remote_id,
                                             PeerEventHandler* handler,
                                             const char* data, size_t size,
                                             bool from_host) {
  if (!data || size < 16 || size > 65536 ||
      std::string_view(data, size).find("\"yundesk_terminal\"") == std::string_view::npos) {
    return false;
  }
  const auto msg = Json::parse(data, data + size, nullptr, false);
  if (!msg.is_object() || msg.value("type", std::string{}) != "yundesk_terminal") {
    return false;
  }
  const std::string op = msg.value("op", std::string{});

  // 1. Client-side handling (responses from Remote Host)
  if (from_host) {
    std::lock_guard lock(client_mutex_);
    auto& st = client_states_[remote_id];
    if (op == "ready") {
      const bool first_ready = !st.ready;
      st.ready = true;
      st.remote_os = msg.value("os", std::string{});
      st.remote_host = msg.value("host", std::string{});
      st.remote_user = msg.value("user", std::string{});
      st.remote_shell = msg.value("shell", std::string{});
      st.cwd = msg.value("cwd", std::string{});
      if (first_ready) {
        AppendClientOutput(
            st, "sys",
            localization::Tr("已直连远端终端") + " · " + st.remote_os + " (" + st.remote_shell + ") · " +
                st.remote_user + "@" + st.remote_host,
            true);
      } else {
        ++st.revision;
      }
      return true;
    }
    if (op == "output") {
      const std::string stream = msg.value("stream", std::string("stdout"));
      const std::string chunk = msg.value("data", std::string{});
      if (!chunk.empty()) {
        // The host writes this notice in Chinese; everything else is command output.
        const bool busy_notice = stream == "stderr" && chunk == kHostBusyNotice;
        AppendClientOutput(st, stream == "stderr" ? "err" : "out",
                           busy_notice ? "[" + localization::Tr("上一条命令仍在运行，请先点击「中断 Ctrl+C」后再执行新命令") + "]\n"
                                       : chunk, false);
      }
      return true;
    }
    if (op == "exit") {
      st.running = false;
      const int code = msg.value("code", 0);
      const std::string next_cwd = msg.value("cwd", std::string{});
      if (!next_cwd.empty()) st.cwd = next_cwd;
      if (!st.partial_line.empty()) {
        st.lines.push_back({"out", std::move(st.partial_line)});
        st.partial_line.clear();
      }
      if (code != 0) {
        AppendClientOutput(st, "err", "[" + localization::Tr("命令退出码: {0}", {std::to_string(code)}) + "]", true);
      } else {
        ++st.revision;
      }
      return true;
    }
    return true;
  }

  // 2. Host-side handling (commands from an authenticated Controller)
  if (shutting_down_.load() || owner_.unattended_host_ ||
      !owner_.IsAuthorizedController(remote_id)) {
    return true;
  }

  std::shared_ptr<HostShellSession> session;
  {
    std::lock_guard lock(host_mutex_);
    auto& slot = host_sessions_[remote_id];
    if (!slot) slot = std::make_shared<HostShellSession>();
    session = slot;
  }

  if (op == "open") {
    if (msg.value("headless", false) && handler) {
      const std::string wire_id = handler->WireId(remote_id);
      MiniRtcPeerPtr* bound_peer =
          handler->IsDirect() ? handler->DirectPeer() : owner_.peer_;
      if (bound_peer) {
        MiniRtcSetVideoSendPaused(bound_peer, wire_id.data(), wire_id.size(), true);
        MiniRtcSetAudioSendPaused(bound_peer, wire_id.data(), wire_id.size(), true);
      }
    }
    std::string cwd_copy;
    {
      std::lock_guard lock(session->mutex);
      cwd_copy = session->cwd;
    }
    const std::string reply = Json{
        {"type", "yundesk_terminal"},
        {"v", 1},
        {"op", "ready"},
        {"os", LocalOsName()},
        {"host", LocalHostName()},
        {"user", LocalUserName()},
        {"shell", LocalShellName()},
        {"cwd", cwd_copy}}.dump();
    SendJsonToController(remote_id, reply);
    return true;
  }

  if (op == "signal") {
    session->Interrupt();
    return true;
  }

  if (op == "close") {
    OnControllerDisconnected(remote_id);
    return true;
  }

  if (op == "exec") {
    const uint64_t cmd_id = msg.value("id", uint64_t{0});
    const std::string cmd = msg.value("cmd", std::string{});
    if (cmd.empty() || cmd.size() > 16384) return true;

    bool expected = false;
    if (!session->busy.compare_exchange_strong(expected, true)) {
      const std::string busy_msg = Json{
          {"type", "yundesk_terminal"},
          {"v", 1},
          {"op", "output"},
          {"id", cmd_id},
          {"stream", "stderr"},
          {"data", kHostBusyNotice}}.dump();
      SendJsonToController(remote_id, busy_msg);
      return true;
    }
    session->abort_flag.store(false);

    std::thread([this, remote_id, session, cmd_id, cmd]() {
      struct BusyReset {
        std::shared_ptr<HostShellSession> s;
        ~BusyReset() { s->busy.store(false); }
      } reset{session};

      std::string start_cwd;
      {
        std::lock_guard lock(session->mutex);
        start_cwd = session->cwd;
      }

      auto emit_chunk = [&](std::string_view text) {
        size_t off = 0;
        while (off < text.size()) {
          const size_t n = std::min(kMaxOutputChunkBytes, text.size() - off);
          const std::string safe = SanitizeUtf8(text.substr(off, n));
          if (!safe.empty()) {
            const std::string pkt = Json{
                {"type", "yundesk_terminal"},
                {"v", 1},
                {"op", "output"},
                {"id", cmd_id},
                {"stream", "stdout"},
                {"data", safe}}.dump();
            SendJsonToController(remote_id, pkt);
          }
          off += n;
        }
      };

      int exit_code = 0;
      std::string tail_buffer;

      auto flush_retaining_marker = [&](std::string_view incoming, bool final_flush) {
        tail_buffer.append(incoming.data(), incoming.size());
        if (!final_flush) {
          // Keep last 512 bytes buffered so trailing __YUNDESK_CWD__: sentinel isn't split
          if (tail_buffer.size() > 1024) {
            const size_t send_len = tail_buffer.size() - 512;
            emit_chunk(std::string_view(tail_buffer.data(), send_len));
            tail_buffer.erase(0, send_len);
          }
          return;
        }
        const size_t marker_pos = tail_buffer.rfind(kCwdMarker);
        if (marker_pos != std::string::npos) {
          size_t line_end = tail_buffer.find('\n', marker_pos);
          if (line_end == std::string::npos) line_end = tail_buffer.size();
          std::string new_cwd = tail_buffer.substr(
              marker_pos + std::strlen(kCwdMarker),
              line_end - (marker_pos + std::strlen(kCwdMarker)));
          while (!new_cwd.empty() && (new_cwd.back() == '\r' || new_cwd.back() == '\n'))
            new_cwd.pop_back();
          if (!new_cwd.empty()) {
            std::lock_guard lock(session->mutex);
            session->cwd = new_cwd;
          }
          size_t cut_start = marker_pos;
          if (cut_start > 0 && tail_buffer[cut_start - 1] == '\n') --cut_start;
          if (cut_start > 0 && tail_buffer[cut_start - 1] == '\r') --cut_start;
          tail_buffer.erase(cut_start, line_end - cut_start);
        }
        if (!tail_buffer.empty()) {
          emit_chunk(tail_buffer);
          tail_buffer.clear();
        }
      };

#if defined(_WIN32)
      SECURITY_ATTRIBUTES sa{};
      sa.nLength = sizeof(sa);
      sa.bInheritHandle = TRUE;
      HANDLE read_pipe = nullptr, write_pipe = nullptr;
      if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        emit_chunk("Failed to create command pipe\n");
        exit_code = -1;
      } else {
        SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job) {
          JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
          info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
          SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
        }

        // Build Unicode environment inheriting current env + YUNDESK_RAW_CMD
        std::wstring env_block;
        if (LPWCH raw_env = GetEnvironmentStringsW()) {
          const wchar_t* p = raw_env;
          while (*p) {
            const size_t len = std::wcslen(p);
            if (_wcsnicmp(p, L"YUNDESK_RAW_CMD=", 16) != 0) {
              env_block.append(p, len + 1);
            }
            p += len + 1;
          }
          FreeEnvironmentStringsW(raw_env);
        }
        env_block.append(L"YUNDESK_RAW_CMD=" + Utf8ToWide(cmd));
        env_block.push_back(L'\0');
        env_block.push_back(L'\0');

        std::wstring cmdline =
            L"powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "
            L"\"[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
            L"$OutputEncoding=[System.Text.Encoding]::UTF8; "
            L"Invoke-Expression $env:YUNDESK_RAW_CMD; "
            L"$rc=$LASTEXITCODE; if($null -eq $rc){$rc=$(if($?){0}else{1})}; "
            L"[Console]::WriteLine('__YUNDESK_CWD__:' + (Get-Location).Path); exit $rc\"";

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = write_pipe;
        si.hStdError = write_pipe;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi{};
        const std::wstring wide_cwd = PathFromUtf8(start_cwd).wstring();
        const BOOL started = CreateProcessW(
            nullptr, cmdline.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
            env_block.data(), wide_cwd.empty() ? nullptr : wide_cwd.c_str(), &si, &pi);
        CloseHandle(write_pipe);
        write_pipe = nullptr;

        if (!started) {
          CloseHandle(read_pipe);
          if (job) CloseHandle(job);
          emit_chunk("Failed to launch PowerShell\n");
          exit_code = -1;
        } else {
          if (job) AssignProcessToJobObject(job, pi.hProcess);
          {
            std::lock_guard lock(session->mutex);
            session->active_job = job;
          }
          ResumeThread(pi.hThread);
          CloseHandle(pi.hThread);

          char buf[4096];
          DWORD nread = 0;
          while (ReadFile(read_pipe, buf, sizeof(buf), &nread, nullptr) && nread > 0) {
            flush_retaining_marker(std::string_view(buf, nread), false);
          }
          CloseHandle(read_pipe);

          WaitForSingleObject(pi.hProcess, 5000);
          DWORD win_rc = 0;
          if (GetExitCodeProcess(pi.hProcess, &win_rc)) {
            exit_code = static_cast<int>(win_rc);
          }
          CloseHandle(pi.hProcess);
          {
            std::lock_guard lock(session->mutex);
            session->active_job = nullptr;
          }
          if (job) CloseHandle(job);
          flush_retaining_marker({}, true);
        }
      }
#else
      int pipefd[2]{-1, -1};
      if (pipe(pipefd) != 0) {
        emit_chunk("Failed to create pipe\n");
        exit_code = -1;
      } else {
        fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
        fcntl(pipefd[1], F_SETFD, FD_CLOEXEC);

        // Prepare child environment safely BEFORE fork() (async-signal-safe in child!)
        std::vector<std::string> env_strings;
        if (environ) {
          for (char** ep = environ; *ep; ++ep) {
            if (std::strncmp(*ep, "YUNDESK_CWD=", 12) != 0 &&
                std::strncmp(*ep, "YUNDESK_RAW_CMD=", 16) != 0 &&
                std::strncmp(*ep, "TERM=", 5) != 0) {
              env_strings.emplace_back(*ep);
            }
          }
        }
        env_strings.emplace_back("TERM=dumb");
        env_strings.emplace_back("YUNDESK_CWD=" + start_cwd);
        env_strings.emplace_back("YUNDESK_RAW_CMD=" + cmd);
        std::vector<char*> envp;
        envp.reserve(env_strings.size() + 1);
        for (auto& s : env_strings) envp.push_back(s.data());
        envp.push_back(nullptr);

        const char* shell = "/bin/sh";
        if (access("/bin/zsh", X_OK) == 0) shell = "/bin/zsh";
        else if (access("/bin/bash", X_OK) == 0) shell = "/bin/bash";

        char arg0[] = "sh";
        char arg1[] = "-c";
        char script[] =
            "cd -- \"$YUNDESK_CWD\" >/dev/null 2>&1 || cd \"$HOME\" >/dev/null 2>&1 || true; "
            "eval \"$YUNDESK_RAW_CMD\"; __yd_rc=$?; "
            "printf '\\n__YUNDESK_CWD__:%s\\n' \"$(pwd)\"; exit $__yd_rc";
        char* argv[] = {arg0, arg1, script, nullptr};

        const pid_t pid = fork();
        if (pid < 0) {
          close(pipefd[0]);
          close(pipefd[1]);
          emit_chunk("Failed to fork shell process\n");
          exit_code = -1;
        } else if (pid == 0) {
          setsid();
          int devnull = open("/dev/null", O_RDONLY);
          if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > 2) close(devnull);
          }
          dup2(pipefd[1], STDOUT_FILENO);
          dup2(pipefd[1], STDERR_FILENO);
          close(pipefd[0]);
          close(pipefd[1]);
          execve(shell, argv, envp.data());
          _exit(127);
        } else {
          close(pipefd[1]);
          {
            std::lock_guard lock(session->mutex);
            session->active_pgid = pid;
          }
          fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
          char buf[4096];
          for (;;) {
            if (session->abort_flag.load() || shutting_down_.load()) {
              kill(-pid, SIGKILL);
            }
            pollfd pfd{pipefd[0], POLLIN, 0};
            const int pr = poll(&pfd, 1, 80);
            if (pr > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
              const ssize_t n = read(pipefd[0], buf, sizeof(buf));
              if (n > 0) {
                flush_retaining_marker(std::string_view(buf, static_cast<size_t>(n)), false);
              } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                break;
              }
            } else if (pr < 0 && errno != EINTR) {
              break;
            }
          }
          close(pipefd[0]);
          int status = 0;
          while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
          {
            std::lock_guard lock(session->mutex);
            session->active_pgid = -1;
          }
          if (WIFEXITED(status)) exit_code = WEXITSTATUS(status);
          else if (WIFSIGNALED(status)) exit_code = 128 + WTERMSIG(status);
          flush_retaining_marker({}, true);
        }
      }
#endif

      std::string final_cwd;
      {
        std::lock_guard lock(session->mutex);
        final_cwd = session->cwd;
      }
      const std::string done = Json{
          {"type", "yundesk_terminal"},
          {"v", 1},
          {"op", "exit"},
          {"id", cmd_id},
          {"code", exit_code},
          {"cwd", final_cwd}}.dump();
      SendJsonToController(remote_id, done);
    }).detach();
    return true;
  }

  return true;
}

}  // namespace crossdesk

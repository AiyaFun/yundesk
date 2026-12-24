#include "platform/macos/runtime_daemon.h"

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreGraphics/CoreGraphics.h>

#include <fcntl.h>
#include <libproc.h>
#include <mach-o/dyld.h>
#include <os/log.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

extern char** environ;

namespace crossdesk::platform {
namespace {

constexpr int kControlSocket = 3;
constexpr int kStartupTimeoutMs = 3000;
constexpr int kPollIntervalMs = 100;
constexpr std::uint64_t kSecond = 1000000000;
constexpr std::uint64_t kHeartbeatTimeout = 20 * kSecond;
constexpr std::uint64_t kFirstHeartbeatTimeout = 60 * kSecond;
constexpr std::uint64_t kForceKillGrace = 5 * kSecond;
constexpr std::uint64_t kRestartWindow = 5 * 60 * kSecond;
constexpr std::size_t kFastRestartLimit = 5;
constexpr std::size_t kMaxTrackedRestarts = 10;
constexpr char kRestartHistory[] = "YUNDESK_MAC_DAEMON_RESTART_HISTORY";

std::uint64_t AwakeTime() {
  return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

class RestartBudget {
 public:
  explicit RestartBudget(const char* history) {
    while (*history && restarts_.size() < kMaxTrackedRestarts) {
      char* end = nullptr;
      const auto stamp = std::strtoull(history, &end, 10);
      if (end == history || (*end != ',' && *end != '\0')) break;
      restarts_.push_back(stamp);
      history = *end ? end + 1 : end;
    }
  }

  void Prune() {
    const auto now = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    restarts_.erase(std::remove_if(restarts_.begin(), restarts_.end(),
        [now](auto stamp) { return stamp > now || now - stamp >= kRestartWindow; }),
        restarts_.end());
  }

  // Never permanently abandon an unattended remote machine: use backoff instead.
  bool Available() {
    Prune();
    return true;
  }

  std::chrono::milliseconds NextDelay() {
    Prune();
    if (restarts_.empty()) return std::chrono::milliseconds(400);
    if (restarts_.size() < kFastRestartLimit) return std::chrono::milliseconds(900);
    if (restarts_.size() == kFastRestartLimit) return std::chrono::seconds(5);
    if (restarts_.size() == kFastRestartLimit + 1) return std::chrono::seconds(15);
    return std::chrono::seconds(30);
  }

  bool Record() {
    Prune();
    if (restarts_.size() >= kMaxTrackedRestarts) {
      restarts_.erase(restarts_.begin());
    }
    restarts_.push_back(clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW));
    std::string history;
    for (auto stamp : restarts_) history += std::to_string(stamp) + ',';
    return setenv(kRestartHistory, history.c_str(), 1) == 0;
  }

 private:
  std::vector<std::uint64_t> restarts_;
};

struct Descriptor {
  int value = -1;
  ~Descriptor() { if (value >= 0) close(value); }
};

std::string ExecutablePath() {
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> path(size);
  if (!size || _NSGetExecutablePath(path.data(), &size) != 0) return {};
  char* resolved = realpath(path.data(), nullptr);
  if (!resolved) return {};
  const std::string result(resolved);
  std::free(resolved);
  return result;
}

bool ConfigureSocket(int socket) {
  const int enabled = 1;
  return fcntl(socket, F_SETFD, FD_CLOEXEC) == 0 &&
         setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled,
                    sizeof(enabled)) == 0;
}

bool Send(int socket, char command, int flags = 0) {
  ssize_t count;
  do {
    count = send(socket, &command, 1, flags);
  } while (count < 0 && errno == EINTR);
  return count == 1;
}

bool Receive(int socket, char expected) {
  pollfd fd{socket, POLLIN, 0};
  int result;
  do {
    result = poll(&fd, 1, kStartupTimeoutMs);
  } while (result < 0 && errno == EINTR);
  if (result <= 0) return false;
  char reply = 0;
  return recv(socket, &reply, 1, 0) == 1 && reply == expected;
}

void Reap(int child) {
  if (child < 0) return;
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    const auto result = waitpid(child, nullptr, WNOHANG);
    if (result == child || (result < 0 && errno != EINTR)) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  // Still an unreaped direct child: its PID cannot have been reused.
  kill(child, SIGKILL);
  while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
}

class LoginSession {
 public:
  LoginSession() {
    // NSWorkspace does not require creating NSApplication or another Dock icon.
    // Only logout/poweroff ends monitoring; sleep, lock and user switching do
    // not end the login session.
    center_ = NSWorkspace.sharedWorkspace.notificationCenter;
    const auto state = state_;
    power_off_ = [center_ addObserverForName:NSWorkspaceWillPowerOffNotification
                                   object:nil queue:nil
                               usingBlock:^(NSNotification*) {
      state->ending.store(true);
    }];
    sleep_ = [center_ addObserverForName:NSWorkspaceWillSleepNotification
                                object:nil queue:nil
                            usingBlock:^(NSNotification*) {
      state->resume_at.store(UINT64_MAX);
    }];
    wake_ = [center_ addObserverForName:NSWorkspaceDidWakeNotification
                               object:nil queue:nil
                           usingBlock:^(NSNotification*) {
      state->resume_at.store(AwakeTime() + kHeartbeatTimeout);
    }];
  }
  ~LoginSession() {
    if (power_off_) [center_ removeObserver:power_off_];
    if (sleep_) [center_ removeObserver:sleep_];
    if (wake_) [center_ removeObserver:wake_];
  }

  bool Alive() {
    // The watcher has no GUI event loop. Deliver workspace notifications even
    // while waiting for process teardown or delaying a crash restart.
    @autoreleasepool {
      while (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true) ==
             kCFRunLoopRunHandledSource) {}
      return power_off_ && sleep_ && wake_ && !state_->ending.load() &&
             HasMacWindowServerSession();
    }
  }

  bool Awake() const { return AwakeTime() >= state_->resume_at.load(); }

 private:
  struct State {
    std::atomic<bool> ending{false};
    std::atomic<std::uint64_t> resume_at{0};
  };
  std::shared_ptr<State> state_ = std::make_shared<State>();
  NSNotificationCenter* center_ = nil;
  id power_off_ = nil;
  id sleep_ = nil;
  id wake_ = nil;
};

bool CanRecover(const char* executable, MacMaintenanceCheck maintenance_check) {
  try {
    return !maintenance_check || !maintenance_check(executable);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "YunDesk watchdog could not check update maintenance: %s\n",
                 error.what());
    return false;
  }
}

int Watch(int argc, char* argv[], MacMaintenanceCheck maintenance_check) {
  Descriptor control{kControlSocket};
  int type = 0;
  socklen_t size = sizeof(type);
  uid_t user = 0;
  gid_t group = 0;
  const pid_t owner = getppid();
  if (owner <= 1 ||
      getsockopt(control.value, SOL_SOCKET, SO_TYPE, &type, &size) != 0 ||
      type != SOCK_STREAM || getpeereid(control.value, &user, &group) != 0 ||
      user != geteuid() || !ConfigureSocket(control.value)) return 1;

  pid_t peer = 0;
  size = sizeof(peer);
  char owner_path[PROC_PIDPATHINFO_MAXSIZE]{};
  const auto executable = ExecutablePath();
  if (getsockopt(control.value, SOL_LOCAL, LOCAL_PEERPID, &peer, &size) != 0 ||
      peer != owner || proc_pidpath(owner, owner_path, sizeof(owner_path)) <= 0 ||
      owner_path != executable || argv[0] != executable) return 1;

  Descriptor events{kqueue()};
  struct kevent change{};
  EV_SET(&change, owner, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, nullptr);
  if (events.value < 0 || fcntl(events.value, F_SETFD, FD_CLOEXEC) != 0 ||
      kevent(events.value, &change, 1, nullptr, 0, nullptr) != 0) return 1;

  LoginSession session;
  RestartBudget budget(argv[2]);
  if (!session.Alive() || !Send(control.value, 'R')) return 1;
  bool armed = false;
  std::uint64_t armed_at = 0;
  std::uint64_t heartbeat = 0;
  std::uint64_t kill_requested_at = 0;
  auto last_poll = AwakeTime();
  auto last_continuous = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
  for (;;) {
    if (!session.Alive()) return 0;
    pollfd fd{control.value, POLLIN, 0};
    const int ready = poll(&fd, 1, kPollIntervalMs);
    if (ready < 0 && errno == EINTR) continue;
    if (ready < 0) return 1;
    const auto now = AwakeTime();
    const auto continuous = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    const auto awake_elapsed = now - last_poll;
    // Ignore time during sleep and scheduling gaps even if the workspace
    // notification is delivered late.
    if (!session.Awake() || awake_elapsed > 2 * kSecond ||
        continuous - last_continuous > awake_elapsed + kSecond) {
      if (heartbeat) heartbeat = now;
      if (armed_at && !heartbeat) armed_at = now;
    }
    last_poll = now;
    last_continuous = continuous;
    if (ready == 0) {
      const bool runtime_hang = heartbeat && now - heartbeat >= kHeartbeatTimeout;
      const bool startup_hang = armed && !heartbeat && armed_at &&
                                now - armed_at >= kFirstHeartbeatTimeout;
      if (kill_requested_at && now - kill_requested_at >= kForceKillGrace) {
        kill_requested_at = 0;
        if (getppid() == owner && session.Alive() && session.Awake() &&
            CanRecover(argv[0], maintenance_check)) {
          os_log_error(OS_LOG_DEFAULT,
                       "YunDesk watchdog force-killing unresponsive GUI process %d",
                       static_cast<int>(owner));
          kill(owner, SIGKILL);
        }
      } else if (runtime_hang || startup_hang) {
        if (heartbeat) heartbeat = now;
        if (armed_at) armed_at = now;
        if (getppid() == owner && budget.Available() && session.Alive() &&
            session.Awake() && CanRecover(argv[0], maintenance_check)) {
          // First request clean _exit(1) via private socket; if all threads in
          // the GUI process are deadlocked, kill_requested_at escalates to SIGKILL.
          Send(control.value, 'K', MSG_DONTWAIT);
          if (!kill_requested_at) kill_requested_at = now;
          os_log_error(OS_LOG_DEFAULT,
                       "YunDesk watchdog requested recovery after unresponsive GUI (%s)",
                       startup_hang ? "startup hang" : "heartbeat timeout");
        }
      }
      continue;
    }
    char commands[256];
    const auto count = recv(control.value, commands, sizeof(commands), 0);
    if (count < 0 && errno == EINTR) continue;
    if (count == 0 || (count < 0 && errno == ECONNRESET)) break;
    if (count < 0) return 1;
    for (ssize_t i = 0; i < count; ++i) {
      const char command = commands[i];
      if (command == 'S') return 0;
      if (command == 'A' && !armed) {
        armed = true;
        armed_at = now;
        // Drain a queued stop even if the GUI disappears before receiving this.
        Send(control.value, 'A');
      } else if (command == 'H' && armed) {
        heartbeat = now;
        kill_requested_at = 0;
      } else {
        return 1;
      }
    }
  }
  if (!armed) return 0;

  // Closing the control socket can precede the GUI's destructors. kqueue
  // watches the original process instance, so PID reuse cannot fool this wait.
  for (;;) {
    if (!session.Alive()) return 0;
    struct kevent event{};
    const timespec timeout{0, kPollIntervalMs * 1000000};
    const int count = kevent(events.value, nullptr, 0, &event, 1, &timeout);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0 || (count > 0 && (event.flags & EV_ERROR))) return 1;
    if (count > 0 && (event.fflags & NOTE_EXIT)) break;
  }
  const auto delay = budget.NextDelay();
  const auto restart_at = std::chrono::steady_clock::now() + delay;
  do {
    if (!session.Alive()) return 0;
    std::this_thread::sleep_for(std::chrono::milliseconds(kPollIntervalMs));
  } while (!session.Awake() || std::chrono::steady_clock::now() < restart_at);
  if (!session.Alive() || !CanRecover(argv[0], maintenance_check)) return 0;
  if (!budget.Record()) {
    os_log_error(OS_LOG_DEFAULT,
                 "YunDesk watchdog did not restart: restart limit reached or unavailable");
    return 0;
  }

  std::vector<char*> arguments{argv[0]};
  for (int i = 3; i < argc; ++i) arguments.push_back(argv[i]);
  arguments.push_back(nullptr);
  execv(argv[0], arguments.data());
  return 1;
}

}  // namespace

struct MacRuntimeDaemon::GuiHeartbeat {
  explicit GuiHeartbeat(MacRuntimeDaemon& daemon) {
    CFRunLoopTimerContext context{0, &daemon, nullptr, nullptr, nullptr};
    timer = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent(), 1.0, 0, 0,
        [](CFRunLoopTimerRef, void* info) {
          static_cast<MacRuntimeDaemon*>(info)->SendHeartbeat();
        }, &context);
    if (timer) {
      auto loop = CFRunLoopGetMain();
      CFRunLoopAddTimer(loop, timer, kCFRunLoopCommonModes);
      CFRunLoopAddTimer(loop, timer, (__bridge CFStringRef)NSEventTrackingRunLoopMode);
      CFRunLoopAddTimer(loop, timer, (__bridge CFStringRef)NSModalPanelRunLoopMode);
    }
    // Do NOT disarm the watchdog on NSApplicationWillTerminateNotification:
    // real macOS shutdown/logout is handled by LoginSession's
    // NSWorkspaceWillPowerOffNotification inside the watchdog itself.
  }

  ~GuiHeartbeat() {
    if (timer) {
      CFRunLoopTimerInvalidate(timer);
      CFRelease(timer);
    }
  }

  CFRunLoopTimerRef timer = nullptr;
};

MacRuntimeDaemon::MacRuntimeDaemon() = default;

MacRuntimeDaemon& MacRuntimeDaemon::Instance() {
  static MacRuntimeDaemon daemon;
  return daemon;
}

MacRuntimeDaemon::~MacRuntimeDaemon() { Shutdown(); }

void MacRuntimeDaemon::Initialize(int argc, char* argv[]) {
  std::lock_guard<std::mutex> lock(mutex_);
  Stop();
  initialized_ = true;
  arguments_.clear();
  const char* inherited_history = std::getenv(kRestartHistory);
  const std::string history = inherited_history ? inherited_history : "";
  if (inherited_history) unsetenv(kRestartHistory);
  const auto executable = ExecutablePath();
  if (executable.empty()) return;
  arguments_.push_back(executable);
  arguments_.emplace_back(kMacDaemonArgument);
  arguments_.push_back(history);
  for (int i = 1; i < argc; ++i) arguments_.emplace_back(argv[i]);
}

bool MacRuntimeDaemon::SetEnabled(bool enabled, std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  error.clear();
  // Configuration-only callers do not own a GUI watcher.
  if (!initialized_) return true;
  if (!enabled) {
    Stop();
    return true;
  }
  if (child_ >= 0) {
    pollfd fd{socket_, POLLIN, 0};
    if (poll(&fd, 1, 0) == 0) return true;
    Stop();
  }
  if (arguments_.empty()) {
    error = "Cannot resolve the executable for the daemon";
    return false;
  }
  int sockets[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) {
    error = std::strerror(errno);
    return false;
  }
  // Keep IPC away from stdio and the fixed child descriptor, including when
  // the application was launched with one or more standard streams closed.
  Descriptor parent{fcntl(sockets[0], F_DUPFD_CLOEXEC, kControlSocket + 1)};
  Descriptor child_socket{fcntl(sockets[1], F_DUPFD_CLOEXEC, kControlSocket + 1)};
  const int duplicate_error = errno;
  close(sockets[0]);
  close(sockets[1]);
  if (parent.value < 0 || child_socket.value < 0) {
    error = std::strerror(duplicate_error);
    return false;
  }
  if (!ConfigureSocket(parent.value) || !ConfigureSocket(child_socket.value)) {
    error = std::strerror(errno);
    return false;
  }

  posix_spawn_file_actions_t actions;
  posix_spawnattr_t attributes;
  int result = posix_spawn_file_actions_init(&actions);
  const bool actions_ready = result == 0;
  bool attributes_ready = false;
  if (result == 0) {
    result = posix_spawnattr_init(&attributes);
    attributes_ready = result == 0;
  }
  if (result == 0)
    result = posix_spawn_file_actions_adddup2(&actions, child_socket.value,
                                             kControlSocket);
  // Keep only the control socket and standard streams. In particular, never
  // retain GUI sockets, files or single-instance locks after a crash.
  for (int fd = 0; result == 0 && fd <= STDERR_FILENO; ++fd) {
    result = fcntl(fd, F_GETFD) >= 0
        ? posix_spawn_file_actions_addinherit_np(&actions, fd)
        : posix_spawn_file_actions_addopen(&actions, fd, "/dev/null", O_RDWR, 0);
  }
  sigset_t empty, defaults;
  sigemptyset(&empty);
  sigfillset(&defaults);
  if (result == 0) result = posix_spawnattr_setsigmask(&attributes, &empty);
  if (result == 0) result = posix_spawnattr_setsigdefault(&attributes, &defaults);
  if (result == 0) result = posix_spawnattr_setpgroup(&attributes, 0);
  if (result == 0)
    result = posix_spawnattr_setflags(&attributes,
        POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETPGROUP |
        POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
  std::vector<char*> args;
  for (auto& argument : arguments_) args.push_back(argument.data());
  args.push_back(nullptr);
  pid_t child = -1;
  if (result == 0)
    result = posix_spawn(&child, arguments_[0].c_str(), &actions, &attributes,
                         args.data(), environ);
  if (attributes_ready) posix_spawnattr_destroy(&attributes);
  if (actions_ready) posix_spawn_file_actions_destroy(&actions);
  if (result != 0) {
    error = "Cannot start daemon: " + std::string(std::strerror(result));
    return false;
  }
  close(child_socket.value);
  child_socket.value = -1;
  socket_ = parent.value;
  parent.value = -1;
  child_ = child;
  if (!Receive(socket_, 'R') || !Send(socket_, 'A') || !Receive(socket_, 'A')) {
    error = "Daemon did not acknowledge startup";
    Stop();
    return false;
  }
  try {
    recovery_listener_ = std::thread(&MacRuntimeDaemon::ListenForRecovery, this, socket_);
  } catch (const std::exception& exception) {
    error = exception.what();
    Stop();
    return false;
  }
  return true;
}

void MacRuntimeDaemon::StartGuiHeartbeat() {
  if (pthread_main_np() && !heartbeat_)
    heartbeat_ = std::make_unique<GuiHeartbeat>(*this);
}

void MacRuntimeDaemon::SendHeartbeat() {
  std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
  if (!lock || socket_ < 0) return;
  auto previous = last_heartbeat_.load();
  if (previous == UINT64_MAX) return;
  if (!last_heartbeat_.compare_exchange_strong(previous, AwakeTime())) return;
  Send(socket_, 'H', MSG_DONTWAIT);
}

void MacRuntimeDaemon::ListenForRecovery(int socket) {
  for (;;) {
    char command = 0;
    const auto count = recv(socket, &command, 1, 0);
    if (count < 0 && errno == EINTR) continue;
    if (count != 1 || command != 'K') return;
    auto last = last_heartbeat_.load();
    if (last && last != UINT64_MAX && AwakeTime() - last >= kHeartbeatTimeout &&
        last_heartbeat_.compare_exchange_strong(last, UINT64_MAX)) {
      // This socket came from our own posix_spawn handshake. Only this process
      // exits, even if the watcher or the GUI is concurrent with PID reuse.
      _exit(1);
    }
  }
}

void MacRuntimeDaemon::Stop(bool restart) {
  last_heartbeat_.store(0);
  if (socket_ >= 0) {
    if (!restart) Send(socket_, 'S', MSG_DONTWAIT);
    shutdown(socket_, SHUT_RD);
    if (recovery_listener_.joinable()) recovery_listener_.join();
  }
  // Keep the write end open until a disarmed watcher is reaped. If the stop
  // message could not be queued, it must not mistake EOF for a crash.
  if (!restart) Reap(child_);
  if (socket_ >= 0) close(socket_);
  socket_ = -1;
  child_ = -1;
}

void MacRuntimeDaemon::Shutdown(bool restart) {
  std::lock_guard<std::mutex> lock(mutex_);
  initialized_ = false;
  Stop(restart);
  heartbeat_.reset();
}

bool HasMacWindowServerSession() {
  CFDictionaryRef session = CGSessionCopyCurrentDictionary();
  if (!session) return false;
  CFRelease(session);
  return true;
}

int RunMacRuntimeDaemon(int argc, char* argv[], MacMaintenanceCheck maintenance_check) {
  if (argc < 3 || std::strcmp(argv[1], kMacDaemonArgument) != 0 ||
      argv[0][0] != '/') return 1;
  @autoreleasepool {
    return Watch(argc, argv, maintenance_check);
  }
}

}  // namespace crossdesk::platform

#include "platform/autostart_backend.h"

#import <Foundation/Foundation.h>

#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <vector>

extern char** environ;

namespace crossdesk::platform {
namespace {

int RunLaunchctl(const std::vector<std::string>& args) {
  std::vector<char*> argv;
  argv.reserve(args.size() + 2);
  std::string cmd = "/bin/launchctl";
  argv.push_back(cmd.data());
  std::vector<std::string> owned = args;
  for (auto& arg : owned) argv.push_back(arg.data());
  argv.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

  pid_t pid = -1;
  const int spawn_err = posix_spawn(&pid, cmd.c_str(), &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (spawn_err != 0 || pid < 0) return -1;

  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void EnsureLaunchAgentLoaded(const std::string& app_name,
                             const std::filesystem::path& path) {
  const std::string domain = "gui/" + std::to_string(getuid());
  const std::string target = domain + "/" + app_name;
  // Only bootstrap if launchd does not already have this job loaded; never
  // bootout an active launchd-managed instance from inside itself.
  if (RunLaunchctl({"print", target}) != 0) {
    RunLaunchctl({"bootstrap", domain, path.string()});
  }
}

std::filesystem::path AutostartPath(const std::string& app_name) {
  const char* home = std::getenv("HOME");
  if (!home || !home[0]) return {};
  return std::filesystem::path(home) / "Library" / "LaunchAgents" /
         (app_name + ".plist");
}

bool ConfigureLaunchAgent(const std::string& app_name,
                          const std::string& executable_path, bool create) {
  const std::filesystem::path path = AutostartPath(app_name);
  if (path.empty()) return false;

  std::error_code error;
  @autoreleasepool {
    NSString* label = @(app_name.c_str());
    NSString* executable = @(executable_path.c_str());
    NSURL* url = [NSURL fileURLWithPath:@(path.c_str())];
    NSMutableDictionary* agent = [NSMutableDictionary dictionary];
    NSArray* arguments = @[executable];
    if (std::filesystem::exists(path, error)) {
      NSDictionary* existing = [NSDictionary dictionaryWithContentsOfURL:url error:nullptr];
      if (!existing) return false;
      arguments = existing[@"ProgramArguments"];
      [agent addEntriesFromDictionary:existing];
      agent[@"Label"] = label;
      agent[@"RunAtLoad"] = @YES;
      if ([existing[@"Label"] isEqual:label] && [arguments isKindOfClass:NSArray.class] &&
          [arguments.firstObject isEqual:executable] &&
          [existing[@"KeepAlive"] isEqual:@YES] &&
          [existing[@"ThrottleInterval"] isEqual:@2] &&
          [existing[@"ProcessType"] isEqual:@"Interactive"] &&
          [existing[@"LimitLoadToSessionType"] isEqual:@[@"Aqua"]] &&
          ([arguments containsObject:@"--autostart"] || (!create && arguments.count != 1))) {
        EnsureLaunchAgentLoaded(app_name, path);
        return true;
      }
      arguments = @[executable];
    } else {
      if (error) return false;
      if (!create) return true;
      std::filesystem::create_directories(path.parent_path(), error);
      if (error) return false;
      agent[@"Label"] = label;
      agent[@"RunAtLoad"] = @YES;
    }
    // Keep YunDesk online only inside an active Aqua GUI session; when
    // WindowServer exits or returns to LoginWindow, launchd must not respawn
    // the per-user GUI agent into a HIServices SIGABRT crash loop.
    agent[@"KeepAlive"] = @YES;
    agent[@"ThrottleInterval"] = @2;
    agent[@"ProcessType"] = @"Interactive";
    agent[@"LimitLoadToSessionType"] = @[@"Aqua"];
    agent[@"ProgramArguments"] = [arguments arrayByAddingObject:@"--autostart"];
    NSData* plist = [NSPropertyListSerialization
        dataWithPropertyList:agent format:NSPropertyListXMLFormat_v1_0
                     options:0 error:nullptr];
    const bool written = [plist writeToURL:url options:NSDataWritingAtomic error:nullptr];
    if (written) {
      EnsureLaunchAgentLoaded(app_name, path);
    }
    return written;
  }
}

}  // namespace

std::string GetAutostartExecutablePath() {
  char path[PATH_MAX] = {};
  uint32_t size = sizeof(path);
  if (_NSGetExecutablePath(path, &size) != 0) return {};
  char resolved[PATH_MAX] = {};
  return realpath(path, resolved) ? std::string(resolved) : std::string(path);
}

bool EnableAutostart(const std::string& app_name,
                     const std::string& executable_path) {
  return ConfigureLaunchAgent(app_name, executable_path, true);
}

bool MigrateLegacyAutostart(const std::string& app_name) {
  const auto executable = GetAutostartExecutablePath();
  return !executable.empty() && ConfigureLaunchAgent(app_name, executable, false);
}

bool DisableAutostart(const std::string& app_name) {
  const std::filesystem::path path = AutostartPath(app_name);
  if (path.empty()) return false;
  const std::string target = "gui/" + std::to_string(getuid()) + "/" + app_name;
  RunLaunchctl({"bootout", target});
  std::error_code error;
  return std::filesystem::remove(path, error) && !error;
}

bool IsAutostartEnabled(const std::string& app_name) {
  const std::filesystem::path path = AutostartPath(app_name);
  return !path.empty() && std::filesystem::is_regular_file(path);
}

}  // namespace crossdesk::platform

#include "updater/update_platform.h"
#include "common/filesystem_utf8.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <sddl.h>
#include <aclapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <stdexcept>
#include <thread>

namespace crossdesk::updater {
namespace {
bool service_was_running = false;

std::wstring Wide(const std::string& text) { return PathFromUtf8(text).wstring(); }

std::wstring Quote(const std::wstring& value) {
  std::wstring result = L"\"";
  unsigned slashes = 0;
  for (wchar_t c : value) {
    if (c == L'\\') { ++slashes; continue; }
    result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    result += c;
  }
  result.append(slashes * 2, L'\\');
  return result + L"\"";
}

std::wstring Arguments(const std::vector<std::string>& args) {
  std::wstring result;
  for (const auto& argument : args) {
    if (!result.empty()) result += L' ';
    result += Quote(Wide(argument));
  }
  return result;
}

std::wstring Normalized(const fs::path& path) {
  std::error_code ec;
  auto canonical = fs::weakly_canonical(path, ec);
  auto value = (ec ? path.lexically_normal() : canonical).wstring();
  std::transform(value.begin(), value.end(), value.begin(), towlower);
  return value;
}

std::wstring LockName(const fs::path& app) {
  return L"Global\\CrossDeskUpdate-" + Wide(Sha256(PathUtf8(fs::path(Normalized(app)))));
}

void StopService() {
  SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!manager) throw std::runtime_error("Cannot query CrossDesk service");
  SC_HANDLE service = OpenServiceW(manager, L"CrossDeskService", SERVICE_STOP | SERVICE_QUERY_STATUS);
  const DWORD error = GetLastError();
  CloseServiceHandle(manager);
  if (!service) {
    if (error == ERROR_SERVICE_DOES_NOT_EXIST) return;
    throw std::runtime_error("Cannot open CrossDesk service");
  }
  SERVICE_STATUS_PROCESS status{};
  DWORD bytes = 0;
  if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
      reinterpret_cast<BYTE*>(&status), sizeof(status), &bytes)) {
    CloseServiceHandle(service);
    throw std::runtime_error("Cannot query CrossDesk service state");
  }
  service_was_running = status.dwCurrentState == SERVICE_RUNNING ||
                        status.dwCurrentState == SERVICE_START_PENDING;
  SERVICE_STATUS ignored{};
  if (status.dwCurrentState != SERVICE_STOPPED && status.dwCurrentState != SERVICE_STOP_PENDING &&
      !ControlService(service, SERVICE_CONTROL_STOP, &ignored)) {
    CloseServiceHandle(service);
    throw std::runtime_error("Cannot stop CrossDesk service");
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (std::chrono::steady_clock::now() < deadline) {
    if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
        reinterpret_cast<BYTE*>(&status), sizeof(status), &bytes)) break;
    if (status.dwCurrentState == SERVICE_STOPPED) {
      CloseServiceHandle(service);
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  CloseServiceHandle(service);
  throw std::runtime_error("CrossDesk service did not stop");
}
}  // namespace

fs::path ExecutablePath() {
  wchar_t buffer[32768];
  const DWORD size = GetModuleFileNameW(nullptr, buffer, 32768);
  if (!size || size >= 32768) throw std::runtime_error("Cannot locate executable");
  return fs::path(std::wstring(buffer, size));
}

fs::path HelperPath(const fs::path& application) {
  return application.parent_path() / L"crossdesk_updater.exe";
}

bool SupportedInstallation(const fs::path& application) {
  // Only the installer owns this value. Portable/development directories cannot
  // become destinations for an elevated update. Support both YunDesk and legacy
  // CrossDesk registry keys / executable names so existing installs can upgrade
  // smoothly to YunDesk.exe.
  const wchar_t* keys[] = {
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\YunDesk",
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\CrossDesk",
  };
  const std::wstring normalized_app = Normalized(application);
  for (const wchar_t* key : keys) {
    for (DWORD view : {static_cast<DWORD>(RRF_SUBKEY_WOW6432KEY),
                       static_cast<DWORD>(RRF_SUBKEY_WOW6464KEY)}) {
      wchar_t directory[32768];
      DWORD bytes = sizeof(directory);
      if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"InstallLocation",
                       RRF_RT_REG_SZ | view, nullptr,
                       directory, &bytes) != ERROR_SUCCESS) {
        continue;
      }
      const fs::path dir(directory);
      if ((Normalized(dir / L"YunDesk.exe") == normalized_app ||
           Normalized(dir / L"CrossDesk.exe") == normalized_app) &&
          fs::is_regular_file(HelperPath(application))) {
        return true;
      }
    }
  }
  return false;
}

bool IsPrivileged() {
  SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
  PSID admins = nullptr;
  BOOL member = FALSE;
  if (AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID,
      DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) {
    CheckTokenMembership(nullptr, admins, &member);
    FreeSid(admins);
  }
  return member != FALSE;
}

fs::path PrivateDirectory() {
  PWSTR base = nullptr;
  if (FAILED(SHGetKnownFolderPath(IsPrivileged() ? FOLDERID_ProgramData : FOLDERID_LocalAppData,
      0, nullptr, &base))) throw std::runtime_error("Cannot locate update storage");
  const fs::path directory = fs::path(base) / (L"CrossDesk-update-" + Wide(RandomId()));
  CoTaskMemFree(base);
  std::wstring acl = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
  if (!IsPrivileged()) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
      throw std::runtime_error("Cannot read update owner");
    DWORD bytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    std::vector<unsigned char> data(bytes);
    const BOOL ok = GetTokenInformation(token, TokenUser, data.data(), bytes, &bytes);
    CloseHandle(token);
    if (!ok) throw std::runtime_error("Cannot read update owner");
    PWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid, &sid))
      throw std::runtime_error("Cannot format update owner");
    acl += L"(A;OICI;FA;;;" + std::wstring(sid) + L")";
    LocalFree(sid);
  }
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1,
      &descriptor, nullptr)) throw std::runtime_error("Cannot protect update storage");
  SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
  const BOOL created = CreateDirectoryW(directory.c_str(), &attributes);
  const DWORD err = created ? ERROR_SUCCESS : GetLastError();
  LocalFree(descriptor);
  if (!created)
    throw std::runtime_error("Cannot create private update directory (err=" +
                             std::to_string(err) + ")");
  return directory;
}

bool OwnedJobDirectory(const fs::path& job) {
  if (!IsPrivileged()) return true;
  // Elevated coordinators only write to a directory owned by Administrators,
  // LocalSystem, or the current elevated token user (some Windows Admin tokens
  // stamp the user SID as default owner on CreateDirectoryW), never a directory
  // with writable ACEs for unrelated/non-admin users.
  PSID current_user_sid = nullptr;
  std::vector<unsigned char> token_user_buf;
  HANDLE token = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    DWORD bytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    if (bytes > 0) {
      token_user_buf.resize(bytes);
      if (GetTokenInformation(token, TokenUser, token_user_buf.data(), bytes, &bytes)) {
        current_user_sid = reinterpret_cast<TOKEN_USER*>(token_user_buf.data())->User.Sid;
      }
    }
    CloseHandle(token);
  }
  const auto is_trusted_sid = [&](PSID sid) {
    return sid && (IsWellKnownSid(sid, WinBuiltinAdministratorsSid) ||
                   IsWellKnownSid(sid, WinLocalSystemSid) ||
                   (current_user_sid && EqualSid(sid, current_user_sid)));
  };
  PSID owner = nullptr;
  PACL acl = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (GetNamedSecurityInfoW(job.c_str(), SE_FILE_OBJECT,
      OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
      &owner, nullptr, &acl, nullptr, &descriptor) != ERROR_SUCCESS) return false;
  bool safe = is_trusted_sid(owner) && acl;
  for (DWORD i = 0; safe && i < acl->AceCount; ++i) {
    void* raw = nullptr;
    if (!GetAce(acl, i, &raw)) { safe = false; break; }
    const auto ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
    if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
        !is_trusted_sid(&ace->SidStart)) safe = false;
  }
  LocalFree(descriptor);
  return safe;
}

void Launch(const fs::path& executable, const std::vector<std::string>& arguments) {
  auto command = Quote(executable.wstring()) + L" " + Arguments(arguments);
  STARTUPINFOW startup{sizeof(startup)};
  PROCESS_INFORMATION process{};
  const auto cwd = executable.parent_path();
  if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
      CREATE_NO_WINDOW, nullptr, cwd.c_str(), &startup, &process))
    throw std::runtime_error("Cannot start update process");
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
}

int Run(const fs::path& executable, const std::vector<std::string>& arguments, bool elevate) {
  const auto parameters = Arguments(arguments);
  const auto cwd = executable.parent_path();
  SHELLEXECUTEINFOW execution{sizeof(execution)};
  execution.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  execution.lpVerb = elevate ? L"runas" : L"open";
  execution.lpFile = executable.c_str();
  execution.lpParameters = parameters.c_str();
  execution.lpDirectory = cwd.c_str();
  execution.nShow = SW_HIDE;
  if (!ShellExecuteExW(&execution) || !execution.hProcess)
    throw std::runtime_error("Installation authorization was cancelled or could not start");
  WaitForSingleObject(execution.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(execution.hProcess, &code);
  CloseHandle(execution.hProcess);
  return static_cast<int>(code);
}

int RunElevated(const fs::path& executable, const fs::path& job) {
  return Run(executable, {"--install", PathUtf8(job)}, true);
}

void WaitForApplicationExit(const fs::path& application) {
  StopService();
  const std::wstring dir = Normalized(application.parent_path()) + L"\\";
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
  bool terminate = false;
  for (;;) {
    bool running = false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot enumerate application processes");
    PROCESSENTRY32W entry{sizeof(entry)};
    if (Process32FirstW(snapshot, &entry)) do {
      if (entry.th32ProcessID == GetCurrentProcessId()) continue;
      HANDLE process = OpenProcess(
          PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
          FALSE, entry.th32ProcessID);
      if (!process) continue;
      wchar_t image[32768];
      DWORD size = 32768;
      if (QueryFullProcessImageNameW(process, 0, image, &size)) {
        const std::wstring img_norm = Normalized(fs::path(std::wstring(image, size)));
        if (img_norm.rfind(dir, 0) == 0 && WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
          if (terminate) {
            TerminateProcess(process, 1);
            WaitForSingleObject(process, 5000);
          } else {
            running = true;
          }
        }
      }
      CloseHandle(process);
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    if (!running) return;
    if (std::chrono::steady_clock::now() >= deadline) {
      if (terminate) throw std::runtime_error("YunDesk is still running in this or another session");
      terminate = true;
      continue;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
}

namespace {
bool WritableTempDir(const fs::path& dir) {
  wchar_t file[MAX_PATH]{};
  if (!GetTempFileNameW(dir.c_str(), L"yd", 0, file)) return false;
  DeleteFileW(file);
  return true;
}

fs::path CreateInstallerTempDir(const fs::path& fallback_parent) {
  std::vector<fs::path> candidates;
  wchar_t buf[MAX_PATH + 1]{};
  using GetTempPath2WFn = DWORD(WINAPI*)(DWORD, LPWSTR);
  const auto get_temp_path2 = reinterpret_cast<GetTempPath2WFn>(
      GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetTempPath2W"));
  const DWORD n = get_temp_path2 ? get_temp_path2(MAX_PATH + 1, buf)
                                 : GetTempPathW(MAX_PATH + 1, buf);
  if (n > 0 && n <= MAX_PATH) candidates.emplace_back(buf);
  const UINT win_len = GetWindowsDirectoryW(buf, MAX_PATH);
  if (win_len > 0 && win_len <= MAX_PATH) {
    const fs::path windir(std::wstring(buf, win_len));
    candidates.push_back(windir / L"SystemTemp");
    candidates.push_back(windir / L"Temp");
  }
  candidates.push_back(fallback_parent);

  for (const auto& base : candidates) {
    std::error_code ec;
    if (!fs::is_directory(base, ec)) continue;
    const fs::path dir = base / (L"YunDesk-setup-" + Wide(RandomId()));
    // Inherit standard parent ACL (e.g. C:\Windows\SystemTemp or %WINDIR%\Temp)
    // so NSIS exehead can always create ns*.tmp and extract plugins without
    // tripping protected ProgramData ACLs or AV/CFA heuristics.
    if (CreateDirectoryW(dir.c_str(), nullptr)) {
      if (WritableTempDir(dir)) return dir;
      RemoveDirectoryW(dir.c_str());
    }
  }
  throw std::runtime_error("No writable temporary directory available for installer");
}

std::wstring BuildEnvWithTemp(const std::wstring& tmp_dir) {
  std::wstring env;
  wchar_t* block = GetEnvironmentStringsW();
  if (block) {
    for (wchar_t* p = block; *p; p += wcslen(p) + 1) {
      if (_wcsnicmp(p, L"TEMP=", 5) == 0 || _wcsnicmp(p, L"TMP=", 4) == 0) continue;
      env += p;
      env.push_back(L'\0');
    }
    FreeEnvironmentStringsW(block);
  }
  env += L"TEMP=" + tmp_dir;
  env.push_back(L'\0');
  env += L"TMP=" + tmp_dir;
  env.push_back(L'\0');
  env.push_back(L'\0');
  return env;
}
}  // namespace

void InstallPackage(const fs::path& package, const fs::path& application) {
  // Provision a verified, standard-ACL ASCII temp directory (preferring
  // SystemTemp / %WINDIR%\Temp via GetTempPath2W) and pass it via an explicit
  // Unicode environment block so NSIS never hits "Error writing temporary file".
  const fs::path tmp = CreateInstallerTempDir(package.parent_path());
  std::wstring env = BuildEnvWithTemp(tmp.wstring());
  // NSIS requires /D to be the final argument, without quotes around its value.
  std::wstring command = Quote(package.wstring()) + L" /S /CROSSDESK_UPDATE /D=" +
                         application.parent_path().wstring();
  STARTUPINFOW startup{sizeof(startup)};
  PROCESS_INFORMATION process{};
  const BOOL ok = CreateProcessW(
      package.c_str(), command.data(), nullptr, nullptr, FALSE,
      CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, env.data(),
      tmp.c_str(), &startup, &process);
  const DWORD launch_err = ok ? ERROR_SUCCESS : GetLastError();
  if (!ok) {
    std::error_code ec;
    fs::remove_all(tmp, ec);
    throw std::runtime_error("Cannot start YunDesk installer (err=" +
                             std::to_string(launch_err) + ")");
  }
  WaitForSingleObject(process.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(process.hProcess, &code);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  std::error_code ec;
  fs::remove_all(tmp, ec);
  if (code != 0) throw std::runtime_error("YunDesk installer failed: " + std::to_string(code));
}

void PauseAutoRestartForUpdate() {}

void RestoreServices() {
  if (!service_was_running) return;
  SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!manager) return;
  SC_HANDLE service = OpenServiceW(manager, L"CrossDeskService", SERVICE_START);
  if (service) { StartServiceW(service, 0, nullptr); CloseServiceHandle(service); }
  CloseServiceHandle(manager);
}

std::vector<std::string> RestartArguments() { return {}; }
void Restart(const fs::path& application, const std::vector<std::string>&) {
  const fs::path yundesk = application.parent_path() / L"YunDesk.exe";
  Launch(fs::is_regular_file(yundesk) ? yundesk : application, {});
}

std::shared_ptr<void> PinHelper(const fs::path& helper) {
  HANDLE handle = CreateFileW(helper.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot lock update helper");
  return {handle, [](void* value) { CloseHandle(value); }};
}

MaintenanceLock::MaintenanceLock(const fs::path& application) {
  HANDLE mutex = CreateMutexExW(nullptr, LockName(application).c_str(), 0, SYNCHRONIZE);
  const DWORD error = GetLastError();
  if (!mutex || error == ERROR_ALREADY_EXISTS) {
    if (mutex) CloseHandle(mutex);
    throw std::runtime_error("An update is already running");
  }
  handle_ = reinterpret_cast<std::intptr_t>(mutex);
}
MaintenanceLock::~MaintenanceLock() {
  if (handle_ != -1) CloseHandle(reinterpret_cast<HANDLE>(handle_));
}
bool MaintenanceActive(const fs::path& application) {
  HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, LockName(application).c_str());
  if (mutex) { CloseHandle(mutex); return true; }
  return GetLastError() != ERROR_FILE_NOT_FOUND;
}
}  // namespace crossdesk::updater

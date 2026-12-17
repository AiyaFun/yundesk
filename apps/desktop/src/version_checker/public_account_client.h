#ifndef _PUBLIC_ACCOUNT_CLIENT_H_
#define _PUBLIC_ACCOUNT_CLIENT_H_

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace crossdesk {

inline constexpr char kOfficialPublicSignalHost[] = "yundesk-pub.iyunci.cn";
inline constexpr int kOfficialPublicSignalPort = 443;
inline constexpr char kOfficialPublicHttpsOrigin[] = "https://yundesk-pub.iyunci.cn";

class PublicAccountClient {
 public:
  enum class EventKind {
    kIdle,
    kCodeSent,
    kVerified,
    kSignedOut,
    kAccountDeleted,
    kSessionExpired,
    kError
  };

  struct Event {
    EventKind kind = EventKind::kIdle;
    std::string reason;
    std::string email;
  };

  explicit PublicAccountClient(std::filesystem::path storage_file);
  ~PublicAccountClient();

  PublicAccountClient(const PublicAccountClient&) = delete;
  PublicAccountClient& operator=(const PublicAccountClient&) = delete;

  bool IsSignedIn() const;
  std::string SignedInEmail() const;
  int CooldownSeconds() const;
  bool IsBusy() const { return busy_.load(); }

  void SendCodeAsync(const std::string& email, const std::string& lang_code);
  void VerifyCodeAsync(const std::string& email, const std::string& code,
                       const std::string& device_name);
  void HeartbeatAsync();
  void SignOutAsync();
  void DeleteAccountAsync();

  Event PollEvent();

 private:
  void LoadFromDisk();
  void SaveToDiskLocked(const std::string& email, const std::string& token);
  void ClearDiskLocked();
  void StartWorker(std::function<void()> task);
  void JoinFinishedWorker();

  std::filesystem::path storage_file_;
  mutable std::mutex mutex_;
  std::string email_;
  std::string token_;
  std::chrono::steady_clock::time_point cooldown_until_{};
  Event pending_event_{};

  std::atomic<bool> busy_{false};
  std::atomic<bool> heartbeat_inflight_{false};
  std::atomic<bool> stopping_{false};
  std::thread worker_;
  std::thread heartbeat_worker_;
};

}  // namespace crossdesk

#endif

#ifndef _PUBLIC_ACCOUNT_CLIENT_H_
#define _PUBLIC_ACCOUNT_CLIENT_H_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace httplib {
class Server;
}

namespace crossdesk {

inline constexpr char kOfficialPublicSignalHost[] = "yundesk-pub.iyunci.cn";
inline constexpr int kOfficialPublicSignalPort = 443;
inline constexpr char kOfficialPublicHttpsOrigin[] = "https://yundesk-pub.iyunci.cn";
inline constexpr char kIyunciAccountIssuer[] = "https://id.iyunci.cn";
inline constexpr char kIyunciAppId[] = "yundesk";

class PublicAccountClient {
 public:
  enum class EventKind {
    kIdle,
    kCodeSent,
    kVerified,
    kSignedOut,
    kAccountDeleted,
    kSessionExpired,
    kSsoReady,
    kOAuthPending,
    kError
  };

  struct Event {
    EventKind kind = EventKind::kIdle;
    std::string reason;
    std::string email;
    std::string message;
  };

  explicit PublicAccountClient(std::filesystem::path storage_file);
  ~PublicAccountClient();

  PublicAccountClient(const PublicAccountClient&) = delete;
  PublicAccountClient& operator=(const PublicAccountClient&) = delete;

  bool IsSignedIn() const;
  std::string SignedInEmail() const;
  std::string SignedInUid() const;
  bool HasSsoCandidate() const;
  std::string SsoCandidateLabel() const;
  bool IsOAuthWaiting() const { return oauth_waiting_.load(); }
  int CooldownSeconds() const;
  bool IsBusy() const { return busy_.load(); }

  std::string BuildManageAccountUrl() const;

  void ProbeLocalSsoAsync();
  void LoginWithLocalSsoAsync(const std::string& device_name);
  void StartBrowserOAuthAsync(std::function<bool(const std::string&)> open_url,
                              const std::string& device_name);
  void CancelBrowserOAuth();

  void SendCodeAsync(const std::string& account_input, const std::string& lang_code);
  void VerifyCodeAsync(const std::string& account_input, const std::string& code,
                       const std::string& device_name);
  void HeartbeatAsync();
  void SignOutAsync();
  void DeleteAccountAsync();

  Event PollEvent();

 private:
  void LoadFromDisk();
  void SaveToDiskLocked();
  void ClearSessionLocked();
  bool RefreshAccessToken(std::string* out_access_token);
  void StartWorker(std::function<void()> task);
  void JoinFinishedWorker();

  std::filesystem::path storage_file_;
  mutable std::mutex mutex_;
  std::string uid_;
  std::string email_;
  std::string token_;
  std::string refresh_token_;
  std::int64_t expires_at_ = 0;
  std::string device_id_;

  std::string sso_candidate_token_;
  std::string sso_candidate_label_;

  std::chrono::steady_clock::time_point cooldown_until_{};
  Event pending_event_{};

  std::mutex oauth_mutex_;
  std::shared_ptr<httplib::Server> oauth_server_;
  std::atomic<bool> oauth_cancel_{false};
  std::atomic<bool> oauth_waiting_{false};
  std::atomic<bool> sso_probing_{false};

  std::atomic<bool> busy_{false};
  std::atomic<bool> heartbeat_inflight_{false};
  std::atomic<bool> stopping_{false};
  std::thread worker_;
  std::thread heartbeat_worker_;
  std::thread sso_worker_;
};

}  // namespace crossdesk

#endif

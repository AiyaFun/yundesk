#ifndef _PUBLIC_ACCOUNT_CLIENT_H_
#define _PUBLIC_ACCOUNT_CLIENT_H_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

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
    kDevicesUpdated,
    kPassCreated,
    kPassResolved,
    kPassError,
    kError
  };

  struct CloudDevice {
    std::string device_key;
    std::string peer_id;
    std::string signal_host;
    int signal_port = 0;
    std::string device_name;
    std::string platform;
    bool can_host = true;
    bool online = false;
    std::int64_t last_seen_at = 0;
    std::string mutual_token;
  };

  struct ParsedConnectTarget {
    std::string peer_id;
    std::string signal_host;
    int signal_port = 0;
    bool has_server_override = false;
    bool valid = false;
  };

  static ParsedConnectTarget ParseConnectTarget(const std::string& raw);
  static bool IsCrossServerPassCode(const std::string& raw);

  struct Event {
    EventKind kind = EventKind::kIdle;
    std::string reason;
    std::string email;
    std::string message;
    std::string pass_code;
    std::string peer_id;
    std::string signal_host;
    int signal_port = 0;
    bool for_terminal = false;
  };

  explicit PublicAccountClient(std::filesystem::path storage_file);
  ~PublicAccountClient();

  PublicAccountClient(const PublicAccountClient&) = delete;
  PublicAccountClient& operator=(const PublicAccountClient&) = delete;

  bool IsSignedIn() const;
  std::string SignedInEmail() const;  // For display. May be a nickname or a number.
  // The address that the service has checked, or empty. Rights depend on this one.
  std::string VerifiedEmail() const;
  std::string SignedInUid() const;
  bool HasSsoCandidate() const;
  std::string SsoCandidateLabel() const;
  bool IsOAuthWaiting() const { return oauth_waiting_.load(); }
  int CooldownSeconds() const;
  bool IsBusy() const { return busy_.load(); }

  std::string BuildManageAccountUrl() const;
  std::vector<CloudDevice> CloudDevices() const;
  std::string LocalDeviceKey() const;
  bool ConsumeDevicesDirty() { return devices_dirty_.exchange(false); }

  void ReportDeviceAsync(const std::string& peer_id,
                         const std::string& signal_host, int signal_port,
                         const std::string& device_name,
                         const std::string& mutual_token = {});
  void ReportSavedDevicesAsync(std::vector<CloudDevice> devices);
  void FetchDevicesAsync();

  // The key by which the other devices of the account recognize this one when
  // they keep their clipboards in sync. A service that does not store unknown
  // fields gets it in an entry of its own, under `entry_key` and `entry_host`,
  // which older clients ignore. An empty key takes this device out again.
  struct ClipIdentity {
    std::string public_key, entry_key, entry_host, device_name, meeting;
  };
  void SetClipIdentity(ClipIdentity identity);
  struct ClipEntry {
    std::string device_key, identity_key, device_name, platform, meeting;
  };
  // Every entry of the last list, unlike CloudDevices(). Nothing before the
  // first list has arrived. `revision` changes with every list.
  std::optional<std::vector<ClipEntry>> ClipEntries(uint64_t* revision = nullptr) const;
  void RemoveDeviceAsync(const std::string& device_key);
  void ReportDeviceOfflineAsync(const std::string& device_key);
  void ReportDeviceOfflineSync(const std::string& device_key);
  void CreateCrossServerPassAsync(const std::string& peer_id,
                                  const std::string& signal_host,
                                  int signal_port, int ttl_sec = 600);
  void ResolveCrossServerPassAsync(const std::string& code,
                                   bool for_terminal = false);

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
  std::string email_, verified_email_;
  bool verified_known_ = false;  // Sessions from older versions only have the label.
  std::chrono::steady_clock::time_point next_verification_{};
  std::string token_;
  std::string refresh_token_;
  std::int64_t expires_at_ = 0;
  std::string device_id_;

  std::string sso_candidate_token_;
  std::string sso_candidate_label_;
  std::vector<CloudDevice> cloud_devices_;
  // Asks for the address once if this session does not have it yet.
  void LearnVerifiedEmail(const std::string& access_token);
  void KeepClipEntry(const std::string& access_token, const std::vector<ClipEntry>& entries);
  ClipIdentity clip_identity_;
  std::string old_clip_entry_;  // To be removed.
  std::optional<std::vector<ClipEntry>> clip_entries_;
  uint64_t clip_revision_ = 0;
  int clip_missing_ = 0;  // Lists in a row without this device's key.
  std::chrono::steady_clock::time_point next_clip_entry_{};

  std::chrono::steady_clock::time_point cooldown_until_{};
  Event pending_event_{};

  std::mutex oauth_mutex_;
  std::shared_ptr<httplib::Server> oauth_server_;
  std::atomic<bool> oauth_cancel_{false};
  std::atomic<bool> oauth_waiting_{false};
  std::atomic<bool> sso_probing_{false};
  std::atomic<bool> devices_inflight_{false};
  std::atomic<bool> devices_dirty_{false};
  // Set by any thread that wants a new list. PollEvent() starts the request:
  // only the thread that calls this class may touch the std::thread members.
  std::atomic<bool> refetch_devices_{false};
  std::atomic<bool> report_inflight_{false};
  std::atomic<bool> pass_inflight_{false};

  std::atomic<bool> busy_{false};
  std::atomic<bool> heartbeat_inflight_{false};
  std::atomic<bool> stopping_{false};
  std::thread worker_;
  std::thread heartbeat_worker_;
  std::thread sso_worker_;
  std::thread devices_worker_;
  std::thread report_worker_;
  std::atomic<bool> saved_report_inflight_{false};
  std::thread saved_report_worker_;
  std::unordered_set<std::string> synced_saved_device_keys_;
  std::thread pass_worker_;
};

}  // namespace crossdesk

#endif

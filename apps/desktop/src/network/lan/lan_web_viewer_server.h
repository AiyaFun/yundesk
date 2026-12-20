/*
 * Clean-room Embedded HTTPS Zero-Install Browser WebRTC Viewer Server for YunDesk
 * Licensed under GPL-3.0-only.
 */

#ifndef _YUNDESK_LAN_WEB_VIEWER_SERVER_H_
#define _YUNDESK_LAN_WEB_VIEWER_SERVER_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "lan_auth_limiter.h"
#include "lan_identity.h"
#include "lan_session_manager.h"
#include "lan_web_viewer_policy.h"

namespace crossdesk::lan {

class WebViewerServer {
 public:
  WebViewerServer(const Identity& identity,
                  unsigned lan_port,
                  SessionManager::Hooks hooks);
  ~WebViewerServer();

  WebViewerServer(const WebViewerServer&) = delete;
  WebViewerServer& operator=(const WebViewerServer&) = delete;

  unsigned port() const { return bound_port_.load(std::memory_order_relaxed); }
  bool listening() const { return listening_.load(std::memory_order_relaxed); }

  void UpdateVerifier(const nlohmann::json& verifier);
  void UpdateHostPassword(std::string host_password);
  void RequestCloseByKey(const std::string& session_key);
  void Tick();
  void Stop();
  bool Quiescent() const;
  std::string PendingWork() const;

 private:
  struct CandidateItem {
    std::string candidate;
    std::string mid;
  };

  struct OfferExchange {
    std::mutex mutex;
    std::condition_variable cv;
    bool completed = false;
    bool ok = false;
    std::string error;
    std::string session_id;
    std::string token;
    std::string offer_sdp;
    std::vector<CandidateItem> candidates;
  };

  struct PendingOfferRequest {
    std::string local_ip;
    std::string remote_ip;
    std::shared_ptr<OfferExchange> exchange;
  };

  struct WebSessionEntry {
    SessionManager::SessionPtr session;
    std::string token;
    std::string local_ip;
    std::shared_ptr<OfferExchange> pending_offer;
    std::string offer_sdp;
    std::vector<CandidateItem> trickle_candidates;
    std::set<std::string> emitted_candidates;
    std::chrono::steady_clock::time_point created_at{};
    std::chrono::steady_clock::time_point offer_deadline{};
    bool connected_notified = false;
    std::atomic<bool> close_requested{false};
  };

  void StartHttpThread(std::filesystem::path cert_path,
                       std::filesystem::path key_path,
                       unsigned desired_port);
  void DrainSessionSignalsLocked(WebSessionEntry& entry);
  void DisposeEntryOnUiThread(std::shared_ptr<WebSessionEntry> entry);

  std::string host_id_;
  SessionManager::Hooks hooks_;

  mutable std::mutex verifier_mutex_;
  nlohmann::json verifier_;
  std::string host_password_;

  DeviceAuthLimiter auth_limiter_;
  CredentialWorkLimiter work_limiter_;

  std::mutex queue_mutex_;
  std::deque<PendingOfferRequest> offer_queue_;

  mutable std::mutex sessions_mutex_;
  std::map<std::string, std::shared_ptr<WebSessionEntry>> sessions_;

  std::vector<std::future<void>> cleanup_jobs_;

  struct HttpServerHolder;
  std::unique_ptr<HttpServerHolder> http_holder_;
  std::thread server_thread_;
  std::thread server_thread_v6_;
  std::atomic<unsigned> bound_port_{0};
  std::atomic<bool> listening_{false};
  std::atomic<bool> stopping_{false};
};

}  // namespace crossdesk::lan

#endif

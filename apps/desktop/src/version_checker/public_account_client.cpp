#include "public_account_client.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <utility>

#include "rd_log.h"

namespace crossdesk {

namespace {

std::string TrimLower(const std::string& raw) {
  size_t start = 0;
  while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) {
    ++start;
  }
  size_t end = raw.size();
  while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) {
    --end;
  }
  std::string out = raw.substr(start, end - start);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

std::string DigitsOnly(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char c : raw) {
    if (std::isdigit(c)) out.push_back(static_cast<char>(c));
  }
  return out;
}

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
void ConfigurePublicAuthLinuxCa(httplib::Client* cli) {
  namespace fs = std::filesystem;
  if (const char* env_file = std::getenv("SSL_CERT_FILE")) {
    std::error_code ec;
    if (*env_file && fs::exists(env_file, ec)) {
      cli->set_ca_cert_path(env_file);
      return;
    }
  }
  for (const char* p : {
           "/etc/ssl/certs/ca-certificates.crt",
           "/etc/pki/tls/certs/ca-bundle.crt",
           "/etc/ssl/ca-bundle.pem",
           "/etc/pki/tls/cacert.pem",
           "/etc/ssl/cert.pem",
           "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
       }) {
    std::error_code ec;
    if (fs::exists(p, ec)) {
      cli->set_ca_cert_path(p);
      return;
    }
  }
}
#endif

void PrepareHttpsClient(httplib::Client& cli, int timeout_sec = 15) {
  cli.set_connection_timeout(10);
  cli.set_read_timeout(timeout_sec);
  cli.set_write_timeout(10);
  cli.set_follow_location(true);
#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
  ConfigurePublicAuthLinuxCa(&cli);
#elif defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__APPLE__)
  std::error_code ec;
  if (std::filesystem::exists("/etc/ssl/cert.pem", ec)) {
    cli.set_ca_cert_path("/etc/ssl/cert.pem");
  }
#endif
}

}  // namespace

PublicAccountClient::PublicAccountClient(std::filesystem::path storage_file)
    : storage_file_(std::move(storage_file)) {
  LoadFromDisk();
}

PublicAccountClient::~PublicAccountClient() {
  stopping_.store(true);
  if (worker_.joinable()) worker_.join();
  if (heartbeat_worker_.joinable()) heartbeat_worker_.join();
}

void PublicAccountClient::LoadFromDisk() {
  std::error_code ec;
  if (!std::filesystem::exists(storage_file_, ec)) return;
  std::ifstream in(storage_file_, std::ios::binary);
  if (!in) return;
  try {
    const auto j = nlohmann::json::parse(in);
    const std::string em = j.value("email", "");
    const std::string tk = j.value("token", "");
    if (!em.empty() && !tk.empty()) {
      std::lock_guard<std::mutex> lock(mutex_);
      email_ = em;
      token_ = tk;
    }
  } catch (const std::exception& e) {
    LOG_WARN("Failed to load public_account.json: {}", e.what());
  }
}

void PublicAccountClient::SaveToDiskLocked(const std::string& email,
                                           const std::string& token) {
  std::error_code ec;
  if (storage_file_.has_parent_path()) {
    std::filesystem::create_directories(storage_file_.parent_path(), ec);
  }
  const auto tmp = storage_file_.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return;
    const nlohmann::json j{{"email", email}, {"token", token}};
    out << j.dump();
  }
#ifndef _WIN32
  std::filesystem::permissions(
      tmp,
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace, ec);
#endif
  std::filesystem::rename(tmp, storage_file_, ec);
  if (ec) {
    std::filesystem::copy_file(tmp, storage_file_,
                               std::filesystem::copy_options::overwrite_existing,
                               ec);
    std::filesystem::remove(tmp, ec);
  }
}

void PublicAccountClient::ClearDiskLocked() {
  std::error_code ec;
  std::filesystem::remove(storage_file_, ec);
}

bool PublicAccountClient::IsSignedIn() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !email_.empty() && !token_.empty();
}

std::string PublicAccountClient::SignedInEmail() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return email_;
}

int PublicAccountClient::CooldownSeconds() const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto now = std::chrono::steady_clock::now();
  if (cooldown_until_ <= now) return 0;
  const auto rem = std::chrono::duration_cast<std::chrono::seconds>(
                       cooldown_until_ - now)
                       .count();
  return static_cast<int>(std::max<long long>(1, rem));
}

void PublicAccountClient::JoinFinishedWorker() {
  if (!busy_.load() && worker_.joinable()) {
    worker_.join();
  }
  if (!heartbeat_inflight_.load() && heartbeat_worker_.joinable()) {
    heartbeat_worker_.join();
  }
}

void PublicAccountClient::StartWorker(std::function<void()> task) {
  if (stopping_.load()) return;
  if (busy_.exchange(true)) return;
  if (worker_.joinable()) worker_.join();
  worker_ = std::thread([this, task = std::move(task)]() {
    task();
    busy_.store(false);
  });
}

void PublicAccountClient::SendCodeAsync(const std::string& raw_email,
                                        const std::string& lang_code) {
  const std::string email = TrimLower(raw_email);
  if (email.find('@') == std::string::npos || email.find('.') == std::string::npos) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_event_ = {EventKind::kError, "INVALID_EMAIL", {}};
    return;
  }
  if (CooldownSeconds() > 0) return;

  StartWorker([this, email, lang_code]() {
    httplib::Client cli(kOfficialPublicHttpsOrigin);
    PrepareHttpsClient(cli, 15);
    const nlohmann::json body{{"email", email},
                              {"lang", lang_code.empty() ? "zh-Hans" : lang_code}};
    const auto res = cli.Post("/api/auth/send-code", body.dump(), "application/json");
    std::lock_guard<std::mutex> lock(mutex_);
    if (!res) {
      pending_event_ = {EventKind::kError, "NETWORK_ERROR", {}};
      return;
    }
    try {
      const auto j = nlohmann::json::parse(res->body);
      if (res->status == 200 && j.value("ok", false)) {
        const int cd = std::clamp(j.value("cooldown", 60), 5, 300);
        cooldown_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(cd);
        pending_event_ = {EventKind::kCodeSent, {}, email};
        return;
      }
      pending_event_ = {EventKind::kError, j.value("reason", "EMAIL_SEND_FAILED"), {}};
    } catch (...) {
      pending_event_ = {EventKind::kError, "EMAIL_SEND_FAILED", {}};
    }
  });
}

void PublicAccountClient::VerifyCodeAsync(const std::string& raw_email,
                                          const std::string& raw_code,
                                          const std::string& device_name) {
  const std::string email = TrimLower(raw_email);
  const std::string code = DigitsOnly(raw_code);
  if (email.find('@') == std::string::npos || code.size() != 6) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_event_ = {EventKind::kError, "MISSING_EMAIL_OR_CODE", {}};
    return;
  }

  StartWorker([this, email, code, device_name]() {
    httplib::Client cli(kOfficialPublicHttpsOrigin);
    PrepareHttpsClient(cli, 15);
    const nlohmann::json body{
        {"email", email},
        {"code", code},
        {"device_name", device_name.empty() ? "YunDesk Desktop" : device_name},
    };
    const auto res = cli.Post("/api/auth/verify-code", body.dump(), "application/json");
    if (!res) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "NETWORK_ERROR", {}};
      return;
    }
    try {
      const auto j = nlohmann::json::parse(res->body);
      const std::string tok = j.value("token", "");
      if (res->status == 200 && j.value("ok", false) && !tok.empty()) {
        const std::string verified_email = j.value("email", email);
        // Immediately authorize this device's public IP before signaling connects.
        httplib::Headers hb_headers = {{"Authorization", "Bearer " + tok}};
        (void)cli.Post("/api/auth/heartbeat", hb_headers, "{}", "application/json");

        std::lock_guard<std::mutex> lock(mutex_);
        email_ = verified_email;
        token_ = tok;
        SaveToDiskLocked(email_, token_);
        pending_event_ = {EventKind::kVerified, {}, email_};
        return;
      }
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, j.value("reason", "INVALID_CODE"), {}};
    } catch (...) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_event_ = {EventKind::kError, "INVALID_CODE", {}};
    }
  });
}

void PublicAccountClient::HeartbeatAsync() {
  if (stopping_.load()) return;
  std::string tok;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    tok = token_;
  }
  if (tok.empty()) return;
  if (heartbeat_inflight_.exchange(true)) return;
  if (heartbeat_worker_.joinable()) heartbeat_worker_.join();

  heartbeat_worker_ = std::thread([this, tok]() {
    httplib::Client cli(kOfficialPublicHttpsOrigin);
    PrepareHttpsClient(cli, 10);
    httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
    const auto res = cli.Post("/api/auth/heartbeat", headers, "{}", "application/json");
    if (res && res->status == 401) {
      std::lock_guard<std::mutex> lock(mutex_);
      if (token_ == tok) {
        email_.clear();
        token_.clear();
        ClearDiskLocked();
        pending_event_ = {EventKind::kSessionExpired, "SESSION_EXPIRED", {}};
      }
    }
    heartbeat_inflight_.store(false);
  });
}

void PublicAccountClient::SignOutAsync() {
  StartWorker([this]() {
    std::string tok;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tok = token_;
      email_.clear();
      token_.clear();
      ClearDiskLocked();
    }
    if (!tok.empty()) {
      httplib::Client cli(kOfficialPublicHttpsOrigin);
      PrepareHttpsClient(cli, 8);
      httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
      (void)cli.Post("/api/auth/logout", headers, "{}", "application/json");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_event_ = {EventKind::kSignedOut, {}, {}};
  });
}

void PublicAccountClient::DeleteAccountAsync() {
  StartWorker([this]() {
    std::string tok;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tok = token_;
    }
    if (!tok.empty()) {
      httplib::Client cli(kOfficialPublicHttpsOrigin);
      PrepareHttpsClient(cli, 12);
      httplib::Headers headers = {{"Authorization", "Bearer " + tok}};
      const auto res = cli.Post("/api/auth/delete-account", headers, "{}", "application/json");
      if (!res || (res->status != 200 && res->status != 401)) {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_event_ = {EventKind::kError, "DELETE_FAILED", {}};
        return;
      }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    email_.clear();
    token_.clear();
    ClearDiskLocked();
    pending_event_ = {EventKind::kAccountDeleted, {}, {}};
  });
}

PublicAccountClient::Event PublicAccountClient::PollEvent() {
  JoinFinishedWorker();
  std::lock_guard<std::mutex> lock(mutex_);
  Event out = std::move(pending_event_);
  pending_event_ = {};
  return out;
}

}  // namespace crossdesk

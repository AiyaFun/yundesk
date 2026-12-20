/*
 * Clean-room Embedded HTTPS Zero-Install Browser WebRTC Viewer Server for YunDesk
 * Licensed under GPL-3.0-only.
 */

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include "lan_web_viewer_server.h"

#ifndef CPPHTTPLIB_OPENSSL_SUPPORT
#define CPPHTTPLIB_OPENSSL_SUPPORT
#endif
#include <httplib.h>
#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <set>

#include "lan_web_viewer_assets.h"
#include "lan_web_viewer_logo.h"
#include "rd_log.h"

namespace crossdesk::lan {
namespace {

constexpr size_t kMaxActiveBrowserSessions = 4;

unsigned ResolveConfiguredWebViewerPort(unsigned lan_port) {
  if (const char* env = std::getenv("YUNDESK_WEB_VIEWER_PORT")) {
    if (env[0] != '\0') {
      char* end = nullptr;
      const long parsed = std::strtol(env, &end, 10);
      if (end && *end == '\0' && parsed >= 0 && parsed <= 65535) {
        return static_cast<unsigned>(parsed);
      }
    }
  }
  return DefaultWebViewerPortForLanPort(lan_port);
}

bool ConstantTimeTokenEquals(std::string_view a, std::string_view b) {
  if (a.empty() || a.size() != b.size()) return false;
  return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

std::string ExtractBearerToken(const httplib::Request& req) {
  const auto it = req.headers.find("Authorization");
  if (it == req.headers.end()) return {};
  const std::string& val = it->second;
  constexpr std::string_view kPrefix = "Bearer ";
  if (val.size() <= kPrefix.size() ||
      val.compare(0, kPrefix.size(), kPrefix) != 0) {
    return {};
  }
  return val.substr(kPrefix.size());
}

std::string NormalizeSocketIp(std::string ip) {
  if (ip.rfind("::ffff:", 0) == 0) {
    ip.erase(0, 7);
  }
  return ip;
}

void ApplySecurityHeaders(httplib::Response& res) {
  res.set_header("Cache-Control", "no-store");
  res.set_header("X-Frame-Options", "DENY");
  res.set_header("X-Content-Type-Options", "nosniff");
  res.set_header("Referrer-Policy", "no-referrer");
  res.set_header(
      "Content-Security-Policy",
      "default-src 'self'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
      "connect-src 'self'; media-src 'self' blob:; img-src 'self' data:; "
      "frame-ancestors 'none'");
}

// Generates a dedicated <=365-day X.509v3 ECDSA P-256 TLS certificate with
// Subject Alternative Name (SAN) covering localhost, loopback, and all current
// local LAN / Tailscale interface IPs so modern browsers (Apple/Chromium <=398d
// & SAN rules) never hard-reject the HTTPS listener, while keeping native port
// 52888's pinned identity certificate untouched.
bool GenerateBrowserSanCertificate(const std::filesystem::path& cert_dir,
                                   std::filesystem::path& out_cert,
                                   std::filesystem::path& out_key) {
  std::error_code ec;
  if (cert_dir.empty() || !std::filesystem::exists(cert_dir, ec)) return false;

  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "prime256v1"), EVP_PKEY_free);
  std::unique_ptr<X509, decltype(&X509_free)> cert(X509_new(), X509_free);
  if (!key || !cert) return false;

  X509_set_version(cert.get(), 2);
  uint64_t serial_rand = 1;
  RAND_bytes(reinterpret_cast<unsigned char*>(&serial_rand),
             sizeof(serial_rand));
  serial_rand = (serial_rand & 0x7fffffffffffffffULL) | 1ULL;
  ASN1_INTEGER_set_uint64(X509_get_serialNumber(cert.get()), serial_rand);
  X509_gmtime_adj(X509_getm_notBefore(cert.get()), -300);
  X509_gmtime_adj(X509_getm_notAfter(cert.get()), 365L * 86400);
  X509_set_pubkey(cert.get(), key.get());

  auto* name = X509_get_subject_name(cert.get());
  X509_NAME_add_entry_by_txt(
      name, "CN", MBSTRING_ASC,
      reinterpret_cast<const unsigned char*>("YunDesk LAN Web Direct"), -1, -1,
      0);
  X509_set_issuer_name(cert.get(), name);

  std::string san = "DNS:localhost,IP:127.0.0.1,IP:::1";
  std::set<std::string> seen_ips{"127.0.0.1", "::1"};
  for (const auto& iface : LocalIpInterfaces(/*physical_only=*/false)) {
    std::string ip = iface.address;
    if (ip.empty() || ip.find('%') != std::string::npos ||
        ip.find(',') != std::string::npos || ip.find(' ') != std::string::npos) {
      continue;
    }
    if (seen_ips.insert(ip).second) {
      san += ",IP:" + ip;
    }
  }

  X509V3_CTX v3ctx;
  X509V3_set_ctx_nodb(&v3ctx);
  X509V3_set_ctx(&v3ctx, cert.get(), cert.get(), nullptr, nullptr, 0);

  const std::pair<int, const char*> exts[] = {
      {NID_basic_constraints, "critical,CA:FALSE"},
      {NID_key_usage, "critical,digitalSignature"},
      {NID_ext_key_usage, "serverAuth"},
      {NID_subject_alt_name, san.c_str()},
  };
  for (const auto& [nid, val] : exts) {
    X509_EXTENSION* ext =
        X509V3_EXT_conf_nid(nullptr, &v3ctx, nid, const_cast<char*>(val));
    if (!ext) return false;
    const int added = X509_add_ext(cert.get(), ext, -1);
    X509_EXTENSION_free(ext);
    if (added != 1) return false;
  }

  if (X509_sign(cert.get(), key.get(), EVP_sha256()) <= 0) return false;

  const auto write_bio_file = [&](const std::filesystem::path& target,
                                  BIO* bio, bool secret) -> bool {
    BUF_MEM* mem = nullptr;
    BIO_get_mem_ptr(bio, &mem);
    if (!mem || !mem->data || mem->length == 0) return false;
    std::ofstream ofs(target, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(mem->data, static_cast<std::streamsize>(mem->length));
    ofs.close();
    if (!ofs) return false;
    if (secret) {
      std::filesystem::permissions(
          target,
          std::filesystem::perms::owner_read |
              std::filesystem::perms::owner_write,
          std::filesystem::perm_options::replace, ec);
    }
    return true;
  };

  std::unique_ptr<BIO, decltype(&BIO_free)> key_bio(BIO_new(BIO_s_mem()),
                                                    BIO_free);
  std::unique_ptr<BIO, decltype(&BIO_free)> cert_bio(BIO_new(BIO_s_mem()),
                                                     BIO_free);
  if (!key_bio || !cert_bio) return false;
  if (PEM_write_bio_PrivateKey(key_bio.get(), key.get(), nullptr, nullptr, 0,
                               nullptr, nullptr) != 1 ||
      PEM_write_bio_X509(cert_bio.get(), cert.get()) != 1) {
    return false;
  }

  const auto next_cert = cert_dir / "web-viewer-cert.pem";
  const auto next_key = cert_dir / "web-viewer-key.pem";
  if (!write_bio_file(next_key, key_bio.get(), true) ||
      !write_bio_file(next_cert, cert_bio.get(), false)) {
    return false;
  }
  out_cert = next_cert;
  out_key = next_key;
  return true;
}

}  // namespace

struct WebViewerServer::HttpServerHolder {
  std::unique_ptr<httplib::SSLServer> server;
  std::unique_ptr<httplib::SSLServer> server_v6;
  std::mutex mutex;
};

WebViewerServer::WebViewerServer(const Identity& identity,
                                 unsigned lan_port,
                                 SessionManager::Hooks hooks)
    : host_id_(identity.id()),
      hooks_(std::move(hooks)),
      verifier_(identity.verifier()),
      http_holder_(std::make_unique<HttpServerHolder>()) {
  const unsigned desired_port = ResolveConfiguredWebViewerPort(lan_port);
  if (desired_port == 0) {
    LOG_INFO("LAN Browser WebRTC Viewer disabled via YUNDESK_WEB_VIEWER_PORT=0");
    return;
  }
  std::filesystem::path web_cert = identity.certificate();
  std::filesystem::path web_key = identity.private_key();
  GenerateBrowserSanCertificate(identity.certificate().parent_path(), web_cert,
                                web_key);
  StartHttpThread(std::move(web_cert), std::move(web_key), desired_port);
}

WebViewerServer::~WebViewerServer() {
  Stop();
  for (auto& job : cleanup_jobs_) {
    if (job.valid()) job.wait();
  }
}

void WebViewerServer::UpdateVerifier(const nlohmann::json& verifier) {
  std::lock_guard lock(verifier_mutex_);
  verifier_ = verifier;
}

void WebViewerServer::UpdateHostPassword(std::string host_password) {
  std::lock_guard lock(verifier_mutex_);
  host_password_ = std::move(host_password);
}

void WebViewerServer::StartHttpThread(std::filesystem::path cert_path,
                                      std::filesystem::path key_path,
                                      unsigned desired_port) {
  const std::string cert_str = cert_path.string();
  const std::string key_str = key_path.string();
  auto server_v4 = std::make_unique<httplib::SSLServer>(cert_str.c_str(),
                                                        key_str.c_str());
  if (!server_v4->is_valid()) {
    LOG_WARN("LAN Browser WebRTC Viewer TLS init skipped (invalid cert/key)");
    return;
  }
  auto server_v6 = std::make_unique<httplib::SSLServer>(cert_str.c_str(),
                                                        key_str.c_str());

  const auto configure_server = [this](httplib::SSLServer* server) {
  server->set_payload_max_length(256 * 1024);
  server->set_read_timeout(5, 0);
  server->set_write_timeout(5, 0);

  server->set_pre_routing_handler(
      [this](const httplib::Request& req, httplib::Response& res) {
        ApplySecurityHeaders(res);
        if (stopping_.load(std::memory_order_acquire) ||
            !IsAllowedWebViewerPeerIp(req.remote_addr)) {
          res.status = 403;
          res.set_content("{\"error\":\"forbidden_network\"}",
                          "application/json");
          return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
      });

  server->Get("/", [](const httplib::Request&, httplib::Response& res) {
    res.set_content(std::string(kYunDeskWebViewerHtml),
                    "text/html; charset=utf-8");
  });

  const auto serve_logo = [](const httplib::Request&, httplib::Response& res) {
    res.set_header("Cache-Control", "public, max-age=86400");
    res.set_content(reinterpret_cast<const char*>(kYunDeskWebLogoPng),
                    kYunDeskWebLogoPngSize, "image/png");
  };
  server->Get("/logo.png", serve_logo);
  server->Get("/favicon.ico", serve_logo);

  server->Post(
      "/api/web/offer",
      [this](const httplib::Request& req, httplib::Response& res) {
        const std::string remote_ip = NormalizeSocketIp(req.remote_addr);
        const std::string local_ip =
            NormalizeSocketIp(req.local_addr.empty() ? remote_ip : req.local_addr);

        if (const int retry = work_limiter_.Admit(remote_ip); retry > 0) {
          res.status = 429;
          res.set_content(
              nlohmann::json{{"error", "rate_limited"}, {"retry_after", retry}}
                  .dump(),
              "application/json");
          return;
        }

        const auto body = nlohmann::json::parse(req.body, nullptr, false);
        if (!body.is_object() || !body.contains("password") ||
            !body["password"].is_string()) {
          res.status = 400;
          res.set_content("{\"error\":\"invalid_request\"}", "application/json");
          return;
        }
        const std::string password = body["password"].get<std::string>();

        nlohmann::json verifier_snapshot;
        std::string host_pwd_snapshot;
        {
          std::lock_guard lock(verifier_mutex_);
          verifier_snapshot = verifier_;
          host_pwd_snapshot = host_password_;
        }

        const auto auth = auth_limiter_.Verify(
            remote_ip, host_id_, [&]() {
              if (!host_pwd_snapshot.empty() &&
                  ConstantTimeTokenEquals(password, host_pwd_snapshot)) {
                return true;
              }
              return ValidPassword(password) &&
                     Identity::VerifyPassword(verifier_snapshot, password);
            });
        if (!auth.authenticated) {
          res.status = auth.retry_after > 0 ? 429 : 401;
          res.set_content(
              nlohmann::json{
                  {"error",
                   auth.retry_after > 0 ? "too_many_attempts" : "invalid_password"},
                  {"retry_after", auth.retry_after},
              }
                  .dump(),
              "application/json");
          return;
        }

        {
          std::lock_guard slock(sessions_mutex_);
          if (sessions_.size() >= kMaxActiveBrowserSessions) {
            res.status = 503;
            res.set_content("{\"error\":\"too_many_active_sessions\"}",
                            "application/json");
            return;
          }
        }

        auto exchange = std::make_shared<OfferExchange>();
        {
          std::lock_guard qlock(queue_mutex_);
          if (stopping_.load(std::memory_order_acquire) ||
              offer_queue_.size() >= kMaxActiveBrowserSessions) {
            res.status = 503;
            res.set_content("{\"error\":\"server_busy\"}", "application/json");
            return;
          }
          offer_queue_.push_back(PendingOfferRequest{local_ip, remote_ip, exchange});
        }

        std::unique_lock elock(exchange->mutex);
        exchange->cv.wait_for(elock, std::chrono::seconds(4), [&] {
          return exchange->completed || stopping_.load(std::memory_order_acquire);
        });
        if (!exchange->completed || !exchange->ok) {
          res.status = 500;
          res.set_content(
              nlohmann::json{
                  {"error", exchange->error.empty() ? "offer_timeout"
                                                    : exchange->error}}
                  .dump(),
              "application/json");
          return;
        }

        nlohmann::json cands = nlohmann::json::array();
        for (const auto& c : exchange->candidates) {
          cands.push_back({{"candidate", c.candidate}, {"mid", c.mid}});
        }
        res.status = 200;
        res.set_content(
            nlohmann::json{
                {"session_id", exchange->session_id},
                {"token", exchange->token},
                {"sdp", exchange->offer_sdp},
                {"candidates", std::move(cands)},
            }
                .dump(),
            "application/json");
      });

  server->Post(
      "/api/web/signal",
      [this](const httplib::Request& req, httplib::Response& res) {
        const std::string bearer = ExtractBearerToken(req);
        const auto body = nlohmann::json::parse(req.body, nullptr, false);
        if (bearer.empty() || !body.is_object() ||
            !body.contains("session_id") || !body["session_id"].is_string() ||
            !body.contains("type") || !body["type"].is_string()) {
          res.status = 400;
          res.set_content("{\"error\":\"invalid_signal\"}", "application/json");
          return;
        }
        const std::string sid = body["session_id"].get<std::string>();
        const std::string type = body["type"].get<std::string>();

        std::shared_ptr<WebSessionEntry> entry;
        MiniRtcPeerPtr* peer = nullptr;
        nlohmann::json out_cands = nlohmann::json::array();
        {
          std::lock_guard slock(sessions_mutex_);
          const auto it = sessions_.find(sid);
          if (it == sessions_.end() ||
              !ConstantTimeTokenEquals(it->second->token, bearer)) {
            res.status = 401;
            res.set_content("{\"error\":\"unauthorized\"}", "application/json");
            return;
          }
          entry = it->second;
          if (!entry->session || entry->session->closing ||
              entry->close_requested.load()) {
            res.status = 410;
            res.set_content("{\"error\":\"session_closed\"}",
                            "application/json");
            return;
          }
          peer = entry->session->peer;
          DrainSessionSignalsLocked(*entry);
          for (const auto& c : entry->trickle_candidates) {
            out_cands.push_back({{"candidate", c.candidate}, {"mid", c.mid}});
          }
          entry->trickle_candidates.clear();
        }

        if (type != "poll" && peer) {
          if ((type == "new_candidate_mid" || type == "candidate") &&
              body.contains("candidate") && body["candidate"].is_string()) {
            const std::string remote_sock_ip =
                (entry && entry->session &&
                 !entry->session->target.address.empty())
                    ? entry->session->target.address
                    : NormalizeSocketIp(req.remote_addr);
            if (auto unmasked = SynthesizeRemoteMdnsIceCandidate(
                    body["candidate"].get<std::string>(), remote_sock_ip)) {
              auto direct_body = body;
              direct_body["candidate"] = std::move(*unmasked);
              const std::string direct_payload = direct_body.dump();
              (void)MiniRtcReceiveDirectBrowserSignal(
                  peer, direct_payload.data(), direct_payload.size());
            }
          }
          const std::string payload = body.dump();
          if (MiniRtcReceiveDirectBrowserSignal(peer, payload.data(),
                                                payload.size()) != 0) {
            res.status = 400;
            res.set_content("{\"error\":\"signal_rejected\"}",
                            "application/json");
            return;
          }
        }

        res.status = 200;
        res.set_content(
            nlohmann::json{{"ok", true}, {"candidates", std::move(out_cands)}}
                .dump(),
            "application/json");
      });

  server->Post(
      "/api/web/close",
      [this](const httplib::Request& req, httplib::Response& res) {
        const std::string bearer = ExtractBearerToken(req);
        const auto body = nlohmann::json::parse(req.body, nullptr, false);
        if (!bearer.empty() && body.is_object() &&
            body.contains("session_id") && body["session_id"].is_string()) {
          const std::string sid = body["session_id"].get<std::string>();
          std::lock_guard slock(sessions_mutex_);
          const auto it = sessions_.find(sid);
          if (it != sessions_.end() &&
              ConstantTimeTokenEquals(it->second->token, bearer)) {
            it->second->close_requested.store(true);
          }
        }
        res.status = 200;
        res.set_content("{\"ok\":true}", "application/json");
      });
  };

  configure_server(server_v4.get());
  bool has_v6 = server_v6 && server_v6->is_valid();
  if (has_v6) {
    server_v6->set_ipv6_v6only(true);
    configure_server(server_v6.get());
  }

  httplib::SSLServer* raw_v4 = server_v4.get();
  httplib::SSLServer* raw_v6 = has_v6 ? server_v6.get() : nullptr;
  {
    std::lock_guard hlock(http_holder_->mutex);
    http_holder_->server = std::move(server_v4);
    if (has_v6) {
      http_holder_->server_v6 = std::move(server_v6);
    }
  }

  const bool bound_v4 =
      raw_v4->bind_to_port("0.0.0.0", static_cast<int>(desired_port));
  const bool bound_v6 =
      raw_v6 && raw_v6->bind_to_port("::", static_cast<int>(desired_port));
  if (!bound_v4 && !bound_v6) {
    LOG_WARN("LAN Browser WebRTC Viewer could not bind port {}", desired_port);
    return;
  }
  bound_port_.store(desired_port, std::memory_order_release);
  listening_.store(true, std::memory_order_release);
  LOG_INFO("LAN Browser WebRTC Viewer listening on port {} (ipv4={}, ipv6={})",
           desired_port, bound_v4, bound_v6);

  if (bound_v4) {
    server_thread_ = std::thread([this, raw_v4, bound_v6]() {
      raw_v4->listen_after_bind();
      if (!bound_v6) {
        listening_.store(false, std::memory_order_release);
      }
    });
  }
  if (bound_v6) {
    server_thread_v6_ = std::thread([this, raw_v6, bound_v4]() {
      raw_v6->listen_after_bind();
      if (!bound_v4) {
        listening_.store(false, std::memory_order_release);
      }
    });
  }
}

void WebViewerServer::DrainSessionSignalsLocked(WebSessionEntry& entry) {
  if (!entry.session) return;
  std::deque<std::string> batch;
  {
    std::lock_guard sig_lock(entry.session->signal_mutex);
    batch.swap(entry.session->signals);
  }
  const auto push_candidate = [&entry](std::string cand, std::string mid) {
    if (cand.empty()) return;
    if (!entry.emitted_candidates.insert(mid + "|" + cand).second) return;
    entry.trickle_candidates.push_back(
        CandidateItem{std::move(cand), std::move(mid)});
  };
  for (const auto& raw : batch) {
    const auto msg = nlohmann::json::parse(raw, nullptr, false);
    if (!msg.is_object()) continue;
    const std::string type = msg.value("type", std::string{});
    if (type == "offer" && msg.contains("sdp") && msg["sdp"].is_string()) {
      entry.offer_sdp = msg["sdp"].get<std::string>();
    } else if (type == "new_candidate_mid" && msg.contains("candidate") &&
               msg["candidate"].is_string()) {
      const std::string cand = msg["candidate"].get<std::string>();
      if (!cand.empty()) {
        const std::string mid = msg.value("mid", std::string{"0"});
        bool is_virtual_tun = false;
        auto pinned = SynthesizeLocalHostIceCandidate(cand, entry.local_ip,
                                                      &is_virtual_tun);
        if (pinned) {
          push_candidate(std::move(*pinned), mid);
        }
        // Keep real interface candidates; skip unrelated virtual TUN gateway
        // addresses (e.g. 172.19.0.1 / 198.18.0.1) unless the browser actually
        // connected through that address.
        if (!is_virtual_tun) {
          push_candidate(cand, mid);
        }
      }
    }
  }
}

void WebViewerServer::DisposeEntryOnUiThread(
    std::shared_ptr<WebSessionEntry> entry) {
  if (!entry || !entry->session) return;
  auto s = entry->session;
  s->closing = true;
  s->phase = Session::Closed;
  if (hooks_.closed) hooks_.closed(s);
  MiniRtcPeerPtr* peer = std::exchange(s->peer, nullptr);
  auto drain = std::move(s->drain_callbacks);
  auto owner = std::move(s->callback_owner);
  cleanup_jobs_.push_back(std::async(
      std::launch::async,
      [peer, drain = std::move(drain), owner = std::move(owner), s]() mutable {
        if (drain) drain();
        if (peer) {
          MiniRtcCloseDirectSession(peer);
          MiniRtcDestroyPeer(&peer);
        }
        owner.reset();
        s.reset();
      }));
}

void WebViewerServer::Tick() {
  cleanup_jobs_.erase(
      std::remove_if(cleanup_jobs_.begin(), cleanup_jobs_.end(),
                     [](std::future<void>& f) {
                       return !f.valid() ||
                              f.wait_for(std::chrono::seconds(0)) ==
                                  std::future_status::ready;
                     }),
      cleanup_jobs_.end());

  std::deque<PendingOfferRequest> pending;
  {
    std::lock_guard qlock(queue_mutex_);
    pending.swap(offer_queue_);
  }

  const auto now = std::chrono::steady_clock::now();
  for (auto& req : pending) {
    if (stopping_.load(std::memory_order_acquire)) {
      std::lock_guard elock(req.exchange->mutex);
      req.exchange->completed = true;
      req.exchange->ok = false;
      req.exchange->error = "shutting_down";
      req.exchange->cv.notify_all();
      continue;
    }

    auto s = std::make_shared<Session>();
    s->incoming = true;
    s->authorized = true;
    s->phase = Session::Negotiating;
    s->target.address = req.remote_ip;
    s->key = "lan/web-" + RandomHex(16);
    s->session_id = RandomHex(16);
    s->local_id = host_id_;
    s->remote_id = "web_" + RandomHex(12);

    try {
      auto make_prepared = hooks_.prepare(s);
      auto prepared = make_prepared();
      if (!prepared.peer) {
        throw std::runtime_error("peer_create_failed");
      }
      s->peer = prepared.peer;
      s->callback_owner = std::move(prepared.callback_owner);
      s->drain_callbacks = std::move(prepared.drain_callbacks);

      MiniRtcDirectOptions opts{};
      opts.struct_size = sizeof(opts);
      opts.version = 1;
      opts.local_id = s->local_id.c_str();
      opts.remote_id = s->remote_id.c_str();
      opts.session_id = s->session_id.c_str();
      opts.local_address = req.local_ip.c_str();
      opts.remote_address = req.remote_ip.c_str();
      opts.offerer = true;
      opts.send_signal = Session::SendSignal;
      opts.on_error = Session::Error;
      opts.context = s.get();

      if (MiniRtcInitDirectBrowserPeer(s->peer, &opts) != 0 ||
          MiniRtcStartDirectBrowserSession(s->peer) != 0) {
        throw std::runtime_error("browser_rtc_init_failed");
      }

      if (hooks_.attached) hooks_.attached(s);

      auto entry = std::make_shared<WebSessionEntry>();
      entry->session = s;
      entry->token = RandomHex(24);
      entry->local_ip = req.local_ip;
      entry->pending_offer = req.exchange;
      entry->created_at = now;
      entry->offer_deadline = now + std::chrono::seconds(3);

      std::lock_guard slock(sessions_mutex_);
      sessions_[s->session_id] = std::move(entry);
    } catch (const std::exception& ex) {
      if (s->peer) {
        MiniRtcPeerPtr* p = std::exchange(s->peer, nullptr);
        if (s->drain_callbacks) s->drain_callbacks();
        MiniRtcCloseDirectSession(p);
        MiniRtcDestroyPeer(&p);
      }
      std::lock_guard elock(req.exchange->mutex);
      req.exchange->completed = true;
      req.exchange->ok = false;
      req.exchange->error = ex.what();
      req.exchange->cv.notify_all();
    }
  }

  std::vector<std::shared_ptr<WebSessionEntry>> to_connect;
  std::vector<std::shared_ptr<WebSessionEntry>> to_dispose;
  {
    std::lock_guard slock(sessions_mutex_);
    for (auto it = sessions_.begin(); it != sessions_.end();) {
      auto& entry = it->second;
      DrainSessionSignalsLocked(*entry);

      if (entry->pending_offer) {
        // Complete offer once SDP offer has been emitted (and at least 1 candidate or 80 ms elapsed).
        const bool has_cand_or_waited =
            !entry->trickle_candidates.empty() ||
            (now - entry->created_at >= std::chrono::milliseconds(80));
        if (!entry->offer_sdp.empty() && has_cand_or_waited) {
          auto ex = std::exchange(entry->pending_offer, nullptr);
          std::lock_guard elock(ex->mutex);
          ex->session_id = entry->session->session_id;
          ex->token = entry->token;
          ex->offer_sdp = entry->offer_sdp;
          ex->candidates = std::move(entry->trickle_candidates);
          entry->trickle_candidates.clear();
          ex->ok = true;
          ex->completed = true;
          ex->cv.notify_all();
        } else if (now >= entry->offer_deadline) {
          auto ex = std::exchange(entry->pending_offer, nullptr);
          std::lock_guard elock(ex->mutex);
          ex->error = "offer_generation_timeout";
          ex->ok = false;
          ex->completed = true;
          ex->cv.notify_all();
          entry->close_requested.store(true);
        }
      }

      const bool negotiation_expired =
          !entry->connected_notified &&
          (now - entry->created_at >= std::chrono::seconds(30));
      if (stopping_.load(std::memory_order_acquire) ||
          entry->close_requested.load() ||
          entry->session->closing.load(std::memory_order_relaxed) ||
          entry->session->failed.load() || negotiation_expired) {
        to_dispose.push_back(entry);
        it = sessions_.erase(it);
        continue;
      }

      if (!entry->connected_notified && entry->session->ready.load()) {
        entry->connected_notified = true;
        entry->session->phase = Session::Connected;
        to_connect.push_back(entry);
      }
      ++it;
    }
  }

  for (auto& entry : to_connect) {
    if (hooks_.connected) hooks_.connected(entry->session);
  }
  for (auto& entry : to_dispose) {
    DisposeEntryOnUiThread(std::move(entry));
  }
}

void WebViewerServer::RequestCloseByKey(const std::string& session_key) {
  if (session_key.empty()) return;
  std::lock_guard slock(sessions_mutex_);
  for (auto& [id, entry] : sessions_) {
    if (entry && entry->session && entry->session->key == session_key) {
      entry->close_requested.store(true);
    }
  }
}

void WebViewerServer::Stop() {
  if (!stopping_.exchange(true)) {
    {
      std::lock_guard qlock(queue_mutex_);
      for (auto& req : offer_queue_) {
        std::lock_guard elock(req.exchange->mutex);
        req.exchange->completed = true;
        req.exchange->ok = false;
        req.exchange->error = "shutting_down";
        req.exchange->cv.notify_all();
      }
      offer_queue_.clear();
    }
    if (http_holder_) {
      std::lock_guard hlock(http_holder_->mutex);
      if (http_holder_->server) {
        http_holder_->server->stop();
      }
      if (http_holder_->server_v6) {
        http_holder_->server_v6->stop();
      }
    }
    listening_.store(false, std::memory_order_release);
  }
  if (server_thread_.joinable()) {
    server_thread_.join();
  }
  if (server_thread_v6_.joinable()) {
    server_thread_v6_.join();
  }
}

bool WebViewerServer::Quiescent() const {
  if (!stopping_.load(std::memory_order_acquire)) return false;
  if (server_thread_.joinable() || server_thread_v6_.joinable()) return false;
  std::lock_guard slock(sessions_mutex_);
  return sessions_.empty() && cleanup_jobs_.empty();
}

std::string WebViewerServer::PendingWork() const {
  std::lock_guard slock(sessions_mutex_);
  return "web_sessions=" + std::to_string(sessions_.size()) +
         ",web_cleanups=" + std::to_string(cleanup_jobs_.size());
}

}  // namespace crossdesk::lan

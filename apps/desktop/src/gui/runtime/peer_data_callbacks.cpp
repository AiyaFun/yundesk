#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>

#include "runtime/peer_event_handler.h"

#include <app_version.h>
#include <remote_action.h>
#include <stream_names.h>
#include <wake_on_lan.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "device_controller.h"
#include "file_transfer.h"
#include "localization.h"
#include "filesystem_utf8.h"
#include "platform.h"
#include "rd_log.h"
#include "runtime/gui_runtime.h"
#include "screen_capturer.h"
#include "web_clipboard_protocol.h"
#include "windows_unlock_credentials.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hpke.h>
#include <openssl/rand.h>
#ifdef __APPLE__
#include <CoreGraphics/CoreGraphics.h>
namespace crossdesk {
bool IsMacOSLockScreenActive();
void WakeMacDisplayForUnlock();
bool RecentlyWokeMacDisplay(int64_t within_ms = 1800);
void FocusMacLockScreenPasswordField();
bool QueryMacAutoLoginStatus(std::string* username_out);
bool ConfigureMacAutoLogin(bool enable, const std::string& password, std::string* message_out);
}
#endif
#ifdef __OHOS__
#include "platform/harmony/input/system_shortcuts.h"
#endif

#if _WIN32
#include "desktop_transition_policy.h"
#include "interactive_desktop.h"
#include "platform/windows/unlock/windows_unlock.h"
#include "service_host.h"
#include "session_helper_shared.h"
#include "unattended_config.h"
#endif

namespace crossdesk {

namespace {
#if _WIN32
constexpr uint32_t kSecureDesktopInputLogIntervalMs = 2000;

bool BuildAbsoluteMousePosition(const std::vector<DisplayInfo> &displays,
                                int display_index, float normalized_x,
                                float normalized_y, int *absolute_x_out,
                                int *absolute_y_out) {
  if (absolute_x_out == nullptr || absolute_y_out == nullptr ||
      display_index < 0 || display_index >= static_cast<int>(displays.size())) {
    return false;
  }

  const DisplayInfo &display = displays[display_index];
  if (display.width <= 0 || display.height <= 0) {
    return false;
  }

  const float clamped_x = std::clamp(normalized_x, 0.0f, 1.0f);
  const float clamped_y = std::clamp(normalized_y, 0.0f, 1.0f);
  *absolute_x_out = static_cast<int>(clamped_x * display.width) + display.left;
  *absolute_y_out = static_cast<int>(clamped_y * display.height) + display.top;
  return true;
}

void LogSecureDesktopInputBlocked(uint32_t *last_tick, const char *side,
                                  const char *stage) {
  if (last_tick == nullptr) {
    return;
  }

  const uint32_t now = static_cast<uint32_t>(SDL_GetTicks());
  if (*last_tick != 0 && now - *last_tick < kSecureDesktopInputLogIntervalMs) {
    return;
  }

  *last_tick = now;
  LOG_WARN("{} secure-desktop input blocked, stage={}, normal SendInput path "
           "cannot drive the Windows password UI",
           side != nullptr ? side : "unknown", stage != nullptr ? stage : "");
}

#endif

#if defined(__APPLE__) || defined(_WIN32)
constexpr OSSL_HPKE_SUITE kAutoUnlockSuite{
    OSSL_HPKE_KEM_ID_X25519, OSSL_HPKE_KDF_ID_HKDF_SHA256,
    OSSL_HPKE_AEAD_ID_AES_GCM_128};

struct EphemeralAutoUnlockChallenge {
  std::shared_ptr<EVP_PKEY> key;
  std::string nonce;
  std::chrono::steady_clock::time_point expires;
};

std::mutex g_auto_unlock_challenge_mutex;
std::unordered_map<std::string, std::vector<EphemeralAutoUnlockChallenge>>
    g_auto_unlock_challenges;
std::atomic<bool> g_auto_unlock_injecting{false};
std::atomic<int64_t> g_last_auto_unlock_done_ms{0};

int64_t AutoUnlockSteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string AutoUnlockToHex(const unsigned char* buf, size_t n) {
  constexpr char kHex[] = "0123456789abcdef";
  std::string s(n * 2, '0');
  for (size_t i = 0; i < n; ++i) {
    s[2 * i] = kHex[buf[i] >> 4];
    s[2 * i + 1] = kHex[buf[i] & 15];
  }
  return s;
}

bool AutoUnlockFromHex(const std::string& hex,
                       std::vector<unsigned char>& out) {
  if (hex.empty() || (hex.size() % 2) != 0) return false;
  out.resize(hex.size() / 2);
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  for (size_t i = 0; i < out.size(); ++i) {
    const int hi = nib(hex[2 * i]);
    const int lo = nib(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<unsigned char>((hi << 4) | lo);
  }
  return true;
}

bool MintAutoUnlockChallenge(const std::string& remote_id,
                             std::string& pub_hex_out,
                             std::string& nonce_hex_out) {
  std::array<unsigned char, 32> pub{};
  size_t pub_len = pub.size();
  EVP_PKEY* raw_key = nullptr;
  std::array<unsigned char, 16> nonce_raw{};
  if (RAND_bytes(nonce_raw.data(), static_cast<int>(nonce_raw.size())) != 1 ||
      OSSL_HPKE_keygen(kAutoUnlockSuite, pub.data(), &pub_len, &raw_key,
                       nullptr, 0, nullptr, nullptr) != 1 ||
      !raw_key) {
    if (raw_key) EVP_PKEY_free(raw_key);
    return false;
  }
  pub_hex_out = AutoUnlockToHex(pub.data(), pub_len);
  nonce_hex_out = AutoUnlockToHex(nonce_raw.data(), nonce_raw.size());
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock(g_auto_unlock_challenge_mutex);
  for (auto it = g_auto_unlock_challenges.begin();
       it != g_auto_unlock_challenges.end();) {
    auto& vec = it->second;
    vec.erase(std::remove_if(vec.begin(), vec.end(),
                             [&](const EphemeralAutoUnlockChallenge& c) {
                               return c.expires <= now;
                             }),
              vec.end());
    if (vec.empty()) {
      it = g_auto_unlock_challenges.erase(it);
    } else {
      ++it;
    }
  }
  auto& slot = g_auto_unlock_challenges[remote_id];
  if (slot.size() >= 4) {
    slot.erase(slot.begin());
  }
  slot.push_back(EphemeralAutoUnlockChallenge{
      std::shared_ptr<EVP_PKEY>(raw_key, EVP_PKEY_free),
      nonce_hex_out,
      now + std::chrono::seconds(15)});
  return true;
}

bool ConsumeAutoUnlockChallenge(const std::string& remote_id,
                                const std::string& nonce,
                                EphemeralAutoUnlockChallenge& out) {
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock(g_auto_unlock_challenge_mutex);
  auto it = g_auto_unlock_challenges.find(remote_id);
  if (it == g_auto_unlock_challenges.end()) return false;
  bool found = false;
  for (auto& candidate : it->second) {
    if (candidate.nonce == nonce && candidate.expires > now) {
      out = std::move(candidate);
      found = true;
      break;
    }
  }
  if (found) {
    // Single-use anti-replay: clear any concurrent challenge for this peer so
    // an automatic req + proactive challenge pair never injects twice.
    g_auto_unlock_challenges.erase(it);
  }
  return found;
}
#endif

std::mutex g_controller_unlock_cooldown_mutex;
std::unordered_map<std::string, int64_t> g_controller_last_auto_unlock_ms;

int64_t ControllerSteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

} // namespace

void GuiRuntime::IssueProactiveAutoUnlockChallenge(
    const std::string& remote_id) {
#if defined(__APPLE__) || defined(_WIN32)
  if (!IsAuthorizedController(remote_id)) return;
#ifdef __APPLE__
  const bool display_asleep = CGDisplayIsAsleep(CGMainDisplayID());
  if (display_asleep) {
    WakeMacDisplayForUnlock();
  } else if (IsMacOSLockScreenActive()) {
    // Pre-focus LockScreenUI password field while the HPKE challenge is in
    // flight over the network so zero local settle delay is wasted later.
    FocusMacLockScreenPasswordField();
  }
  const bool locked =
      display_asleep || IsMacOSLockScreenActive() || RecentlyWokeMacDisplay(1800);
  constexpr const char* kPlatform = "macos";
#elif defined(_WIN32)
  const bool locked = unattended_host_ || windows_unlock::ConsoleLocked();
  constexpr const char* kPlatform = "windows";
#endif
  if (!locked) return;

  std::string pub_hex;
  std::string nonce_hex;
  const bool minted = MintAutoUnlockChallenge(remote_id, pub_hex, nonce_hex);
  const auto lock_msg = nlohmann::json{
      {"type", "yundesk_lock_state"},
      {"locked", true},
      {"proactive_challenge", minted},
      {"platform", kPlatform}}.dump();
  SendControllerData(remote_id, lock_msg.data(), lock_msg.size(),
                     control_data_label_.c_str());
  if (minted) {
    const auto challenge_msg = nlohmann::json{
        {"type", "yundesk_auto_unlock_challenge"},
        {"pub", pub_hex},
        {"nonce", nonce_hex},
        {"lock_verified", true},
        {"proactive", true},
        {"platform", kPlatform}}.dump();
    SendControllerData(remote_id, challenge_msg.data(), challenge_msg.size(),
                       control_data_label_.c_str());
  }
#else
  (void)remote_id;
#endif
}

bool PeerEventHandler::QueueEarlyData(const char* data, size_t size,
                                      const char* label, size_t label_size) {
  if (!direct_bound_) return false;
  auto session = direct_.lock();
  if (!session || session->closing) return true;
  std::lock_guard lock(early_data_mutex_);
  if (session->authorized) return false;
  // Keep bounded reliable metadata until the manager commits Connected. Mouse,
  // keyboard, clipboard and files never enter this pre-authorization queue.
  if (std::string_view(label, label_size) != owner_.control_data_label_)
    return true;
  if (size > 8192 || early_data_.size() >= 16 ||
      early_data_bytes_ + size > 65536) {
    session->failed = true;
    return true;
  }
  early_data_bytes_ += size;
  early_data_.emplace_back(data, size);
  return true;
}
void PeerEventHandler::FlushEarlyData() {
  std::vector<std::string> queued;
  {
    std::lock_guard lock(early_data_mutex_);
    queued.swap(early_data_);
    early_data_bytes_ = 0;
  }
  const auto session = direct_.lock();
  if (!session || !session->authorized || session->closing) return;
  const auto& label = owner_.control_data_label_;
  for (const auto& data : queued)
    OnReceiveDataBuffer(data.data(), data.size(), session->remote_id.data(),
                        session->remote_id.size(), label.data(), label.size(),
                        this);
}

void PeerEventHandler::OnReceiveDataBuffer(
    const char *data, size_t size, const char *user_id, size_t user_id_size,
    const char *src_id, size_t src_id_size, void *user_data) {
  auto *handler = static_cast<PeerEventHandler *>(user_data);
  if (!handler) return;
  auto callback = handler->EnterCallback();
  if (!callback || handler->QueueEarlyData(data, size, src_id, src_id_size) ||
      !handler->DataAllowed())
    return;
  GuiRuntime* runtime = &handler->owner_;

  std::string source_id = std::string(src_id, src_id_size);
  const auto remote_id = handler->ConnectionKey(user_id, user_id_size);
  if (source_id == runtime->control_data_label_ &&
      runtime->HandleDeviceTrustMessage(remote_id, handler, data, size)) return;
  const auto viewer = runtime->FindRemoteSession(remote_id);
  if (viewer && viewer->peer_events_.get() != handler) return;
  if (!viewer) {
    const bool trusted = runtime->TrustedControllerAllowed(remote_id);
#ifdef _WIN32
    if (runtime->unattended_host_ &&
        runtime->ForwardUserSessionData(remote_id, source_id, data, size, trusted)) return;
#endif
    if (!trusted) return;
  }
  // The service-owned host runs as SYSTEM. Do not expose filesystem or
  // clipboard operations in that security context.
  if (runtime->unattended_host_ &&
      (source_id == runtime->file_label_ ||
       source_id == runtime->file_feedback_label_ ||
       source_id == runtime->clipboard_label_ ||
       source_id == kClipboardFilesStream ||
       source_id == web_clipboard::kStream))
    return;
  // MiniRTC reports the browser's reliable control channel as data-stream.
  if ((source_id == runtime->control_data_label_ || source_id == kWebControlStream) &&
      runtime->terminal_.HandleMessage(remote_id, handler, data, size,
                                       static_cast<bool>(viewer)))
    return;
  if ((source_id == runtime->control_data_label_ || source_id == kWebControlStream) &&
      runtime->transfers_.HandleBrowser(data, size, handler, remote_id)) return;
  if (source_id == web_clipboard::kStream) {
    runtime->clipboard_.ReceiveWeb(
        data, size, remote_id, handler);
    return;
  }
  if (source_id == kClipboardFilesStream) {
    runtime->clipboard_.ReceiveFiles(data, size, remote_id, handler);
    return;
  }
  if (source_id == runtime->file_label_) {
    runtime->transfers_.Receive(data, size, handler, remote_id);
    return;
  } else if (source_id == runtime->clipboard_label_) {
    runtime->clipboard_.ReceiveNativeText(data, size, remote_id, *handler, viewer);
    return;
  } else if (source_id == runtime->file_feedback_label_) {
    runtime->transfers_.HandleAck(data, size, handler, remote_id);
    return;
  }

  const std::string wire_id = handler->WireId(remote_id);
  MiniRtcPeerPtr* bound_peer =
      handler->IsDirect() ? handler->DirectPeer() : runtime->peer_;
  std::string json_str(data, size);
  if (json_str.find("\"automation\"") != std::string::npos) {
    const auto request = nlohmann::json::parse(json_str, nullptr, false);
    if (request.is_object() && request.value("type", nlohmann::json{}) == "automation") {
      if (source_id == runtime->control_data_label_ && runtime->IsAuthorizedController(remote_id))
        runtime->HandleAutomation(remote_id, request);
      return;
    }
  }
  const auto preview_json =
      (json_str.find("\"deskhub_preview") != std::string::npos ||
       json_str.find("\"yundesk_display_orientation") != std::string::npos ||
       json_str.find("\"yundesk_display_mouse") != std::string::npos ||
       json_str.find("\"yundesk_display_merge") != std::string::npos ||
       json_str.find("\"yundesk_phone_screen") != std::string::npos ||
       json_str.find("\"yundesk_apps") != std::string::npos ||
       json_str.find("\"yundesk_auto_unlock") != std::string::npos ||
       json_str.find("\"yundesk_lock_state") != std::string::npos ||
       json_str.find("\"yundesk_switch_ime") != std::string::npos ||
       json_str.find("\"yundesk_ime_status") != std::string::npos ||
       json_str.find("\"yundesk_show_desktop") != std::string::npos ||
       json_str.find("\"yundesk_text_focus") != std::string::npos ||
       json_str.find("\"yundesk_boot_control") != std::string::npos ||
       json_str.find("\"yundesk_boot_status") != std::string::npos ||
       json_str.find("\"yundesk_net_info") != std::string::npos ||
       json_str.find("\"yundesk_wol_") != std::string::npos)
          ? nlohmann::json::parse(json_str, nullptr, false)
          : nlohmann::json{};
  if (preview_json.is_object()) {
    const auto ptype = preview_json.value("type", std::string{});
    if (ptype == "yundesk_auto_unlock_req" || ptype == "yundesk_auto_unlock") {
#if defined(__APPLE__) || defined(_WIN32)
      if (source_id != runtime->control_data_label_ ||
          !runtime->IsAuthorizedController(remote_id)) {
        return;
      }
      if (ptype == "yundesk_auto_unlock_req") {
#ifdef __APPLE__
        const bool display_asleep = CGDisplayIsAsleep(CGMainDisplayID());
        if (display_asleep) {
          WakeMacDisplayForUnlock();
        } else if (!IsMacOSLockScreenActive() && !RecentlyWokeMacDisplay(1800)) {
          const auto skip_msg = nlohmann::json{
              {"type", "yundesk_auto_unlock_skip"},
              {"reason", "unlocked"}}.dump();
          PeerSendReliableDataFrameToPeer(bound_peer, skip_msg.data(), skip_msg.size(),
                                          runtime->control_data_label_.c_str(),
                                          wire_id.data(), wire_id.size());
          return;
        } else {
          FocusMacLockScreenPasswordField();
        }
        constexpr const char* kPlatform = "macos";
#elif defined(_WIN32)
        if (!runtime->unattended_host_ && !windows_unlock::ConsoleLocked()) {
          const auto skip_msg = nlohmann::json{
              {"type", "yundesk_auto_unlock_skip"},
              {"reason", "unlocked"}}.dump();
          PeerSendReliableDataFrameToPeer(bound_peer, skip_msg.data(), skip_msg.size(),
                                          runtime->control_data_label_.c_str(),
                                          wire_id.data(), wire_id.size());
          return;
        }
        constexpr const char* kPlatform = "windows";
#endif
        std::string pub_hex;
        std::string nonce_hex;
        if (!MintAutoUnlockChallenge(remote_id, pub_hex, nonce_hex)) {
          return;
        }
        const auto challenge_msg = nlohmann::json{
            {"type", "yundesk_auto_unlock_challenge"},
            {"pub", pub_hex},
            {"nonce", nonce_hex},
            {"lock_verified", true},
            {"platform", kPlatform}}.dump();
        PeerSendReliableDataFrameToPeer(bound_peer, challenge_msg.data(), challenge_msg.size(),
                                        runtime->control_data_label_.c_str(),
                                        wire_id.data(), wire_id.size());
        return;
      }

      std::string pwd;
      struct CleanPwd {
        std::string& s;
        ~CleanPwd() {
          if (!s.empty()) OPENSSL_cleanse(s.data(), s.size());
        }
      } clean_pwd{pwd};

      if (preview_json.value("v", 1) >= 2) {
        EphemeralAutoUnlockChallenge ch;
        const std::string nonce = preview_json.value("nonce", std::string{});
        if (nonce.empty() ||
            !ConsumeAutoUnlockChallenge(remote_id, nonce, ch)) {
          return;
        }
        std::vector<unsigned char> enc, ct;
        if (!AutoUnlockFromHex(preview_json.value("enc", std::string{}), enc) ||
            enc.size() != 32 ||
            !AutoUnlockFromHex(preview_json.value("ciphertext", std::string{}), ct) ||
            ct.size() < 17 || ct.size() > 512) {
          return;
        }
        const std::string info = "yundesk.auto-unlock.v2:" + ch.nonce;
        std::unique_ptr<OSSL_HPKE_CTX, decltype(&OSSL_HPKE_CTX_free)> ctx(
            OSSL_HPKE_CTX_new(OSSL_HPKE_MODE_BASE, kAutoUnlockSuite,
                              OSSL_HPKE_ROLE_RECEIVER, nullptr, nullptr),
            OSSL_HPKE_CTX_free);
        size_t plain_len = ct.size();
        pwd.resize(plain_len);
        if (!ctx ||
            OSSL_HPKE_decap(ctx.get(), enc.data(), enc.size(), ch.key.get(),
                            reinterpret_cast<const unsigned char*>(info.data()),
                            info.size()) != 1 ||
            OSSL_HPKE_open(ctx.get(), reinterpret_cast<unsigned char*>(pwd.data()),
                           &plain_len, nullptr, 0, ct.data(), ct.size()) != 1) {
          return;
        }
        pwd.resize(plain_len);
      } else {
        try { pwd = preview_json.value("password", std::string{}); } catch (...) {}
      }

      if (!pwd.empty() && pwd.size() <= 256 && pwd.find('\0') == std::string::npos) {
        const bool is_auto = preview_json.value("auto", false);
        if (is_auto &&
            (AutoUnlockSteadyMs() -
             g_last_auto_unlock_done_ms.load(std::memory_order_acquire)) < 900) {
          return;
        }
        if (g_auto_unlock_injecting.exchange(true, std::memory_order_acq_rel)) {
          return;
        }
#ifdef __APPLE__
        const bool was_asleep = CGDisplayIsAsleep(CGMainDisplayID());
        const bool recent_wake = RecentlyWokeMacDisplay(450);
        if (was_asleep) {
          WakeMacDisplayForUnlock();
        } else if (!IsMacOSLockScreenActive() && !RecentlyWokeMacDisplay(1800)) {
          g_auto_unlock_injecting.store(false, std::memory_order_release);
          LOG_INFO("Skip auto-unlock: macOS session is already unlocked");
          return;
        }
        std::string pwd_copy = pwd;
        auto alive = runtime->runtime_alive_;
        std::thread([runtime, alive, remote_id, pwd_copy, was_asleep, recent_wake]() mutable {
          struct InjectGuard {
            std::string& s;
            ~InjectGuard() {
              if (!s.empty()) OPENSSL_cleanse(s.data(), s.size());
              g_last_auto_unlock_done_ms.store(AutoUnlockSteadyMs(),
                                               std::memory_order_release);
              g_auto_unlock_injecting.store(false, std::memory_order_release);
            }
          } guard{pwd_copy};
          if (was_asleep || recent_wake) {
            // Poll at 12ms cadence (up to ~540ms) so wake transitions complete
            // in single-digit milliseconds once WindowServer activates LockScreenUI.
            for (int step = 0; step < 45; ++step) {
              if (!alive->load(std::memory_order_acquire) || runtime->stopping_) {
                return;
              }
              if (!CGDisplayIsAsleep(CGMainDisplayID()) &&
                  IsMacOSLockScreenActive()) {
                break;
              }
              std::this_thread::sleep_for(std::chrono::milliseconds(12));
            }
          }
          if (!alive->load(std::memory_order_acquire) || runtime->stopping_ ||
              !runtime->IsAuthorizedController(remote_id) ||
              !IsMacOSLockScreenActive()) {
            LOG_INFO("Skip auto-unlock after wake: macOS session is not at lock screen");
            return;
          }
          // Reveal & focus the macOS Lock Screen password SecureTextField.
          FocusMacLockScreenPasswordField();
          std::this_thread::sleep_for(
              std::chrono::milliseconds((was_asleep || recent_wake) ? 55 : 25));
          if (!alive->load(std::memory_order_acquire) || runtime->stopping_ ||
              !runtime->IsAuthorizedController(remote_id) ||
              !IsMacOSLockScreenActive()) {
            return;
          }
          runtime->keyboard_.ApplyRemoteText(remote_id, pwd_copy);
          std::this_thread::sleep_for(std::chrono::milliseconds(12));
          if (!alive->load(std::memory_order_acquire) || runtime->stopping_ ||
              !IsMacOSLockScreenActive()) {
            return;
          }
          runtime->keyboard_.ApplyRemoteText(remote_id, "\n");
        }).detach();
#elif defined(_WIN32)
        if (!runtime->unattended_host_ && !windows_unlock::ConsoleLocked()) {
          g_auto_unlock_injecting.store(false, std::memory_order_release);
          LOG_INFO("Skip auto-unlock: Windows console is already unlocked");
          return;
        }
        std::string pwd_copy = pwd;
        auto alive = runtime->runtime_alive_;
        std::thread([runtime, alive, remote_id, pwd_copy]() mutable {
          struct InjectGuard {
            std::string& s;
            ~InjectGuard() {
              if (!s.empty()) OPENSSL_cleanse(s.data(), s.size());
              g_last_auto_unlock_done_ms.store(AutoUnlockSteadyMs(),
                                               std::memory_order_release);
              g_auto_unlock_injecting.store(false, std::memory_order_release);
            }
          } guard{pwd_copy};
          if (!alive->load(std::memory_order_acquire) || runtime->stopping_ ||
              !runtime->IsAuthorizedController(remote_id) ||
              (!runtime->unattended_host_ && !windows_unlock::ConsoleLocked())) {
            return;
          }
          auto send_vk = [&](int vk, bool down, uint32_t sc, bool ext) {
            RemoteAction action{};
            action.type = ControlType::keyboard;
            action.k.flag = down ? KeyFlag::key_down : KeyFlag::key_up;
            action.k.key_value = vk;
            action.k.scan_code = sc;
            action.k.extended = ext;
            runtime->keyboard_.ApplyRemoteEvent(remote_id, action);
          };
          // Dismiss Windows lock-screen cover curtain first if present, then type password + Enter
          send_vk(VK_SPACE, true, 0x39, false);
          send_vk(VK_SPACE, false, 0x39, false);
          std::this_thread::sleep_for(std::chrono::milliseconds(110));
          if (!alive->load(std::memory_order_acquire) || runtime->stopping_ ||
              (!runtime->unattended_host_ && !windows_unlock::ConsoleLocked())) {
            return;
          }
          runtime->keyboard_.ApplyRemoteText(remote_id, pwd_copy);
          std::this_thread::sleep_for(std::chrono::milliseconds(15));
          if (!alive->load(std::memory_order_acquire) || runtime->stopping_ ||
              (!runtime->unattended_host_ && !windows_unlock::ConsoleLocked())) {
            return;
          }
          send_vk(VK_RETURN, true, 0x1C, false);
          send_vk(VK_RETURN, false, 0x1C, false);
        }).detach();
#endif
      }
#endif
      return;
    }
    if (ptype == "yundesk_boot_control") {
      if ((source_id != runtime->control_data_label_ &&
           source_id != kWebControlStream) ||
          !runtime->IsAuthorizedController(remote_id) ||
          !runtime->config_center_) {
        return;
      }
      const std::string op = preview_json.value("op", std::string("query"));
      std::string msg;
      if (op == "set_autostart") {
        const bool enabled = preview_json.value("enabled", true);
        std::string err;
#ifdef _WIN32
        const bool ok = (runtime->config_center_->SetAutostart(enabled, err) == 0);
#else
        const bool ok = (runtime->config_center_->SetAutostart(enabled) == 0);
#endif
        msg = ok ? (enabled ? "已开启设备开机自启动" : "已关闭设备开机自启动")
                 : (err.empty() ? "设置开机自启动失败" : err);
      } else if (op == "set_autologin") {
        const bool enabled = preview_json.value("enabled", true);
        const std::string pwd = preview_json.value("password", std::string{});
#ifdef __APPLE__
        if (enabled) {
          (void)runtime->config_center_->SetAutostart(true);
        }
        ConfigureMacAutoLogin(enabled, pwd, &msg);
#elif defined(_WIN32)
        if (enabled) {
          std::string err;
          (void)runtime->config_center_->SetAutostart(true, err);
        }
        wchar_t user_buf[256]{};
        DWORD user_len = 256;
        std::wstring wuser = GetUserNameW(user_buf, &user_len) ? user_buf : L"";
        HKEY hkey = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                          0, KEY_SET_VALUE, &hkey) == ERROR_SUCCESS) {
          const wchar_t* auto_val = enabled ? L"1" : L"0";
          RegSetValueExW(hkey, L"AutoAdminLogon", 0, REG_SZ,
                         reinterpret_cast<const BYTE*>(auto_val),
                         static_cast<DWORD>((wcslen(auto_val) + 1) * sizeof(wchar_t)));
          if (enabled && !wuser.empty()) {
            RegSetValueExW(hkey, L"DefaultUserName", 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(wuser.c_str()),
                           static_cast<DWORD>((wuser.size() + 1) * sizeof(wchar_t)));
            const int wlen = MultiByteToWideChar(CP_UTF8, 0, pwd.c_str(), -1, nullptr, 0);
            if (wlen > 0) {
              std::wstring wpwd(static_cast<size_t>(wlen), L'\0');
              MultiByteToWideChar(CP_UTF8, 0, pwd.c_str(), -1, wpwd.data(), wlen);
              RegSetValueExW(hkey, L"DefaultPassword", 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(wpwd.c_str()),
                             static_cast<DWORD>(wlen * sizeof(wchar_t)));
              SecureZeroMemory(wpwd.data(), wpwd.size() * sizeof(wchar_t));
            }
            msg = "已开启 Windows 重启后自动登录桌面";
          } else {
            RegDeleteValueW(hkey, L"DefaultPassword");
            msg = "已关闭 Windows 重启后自动登录桌面";
          }
          RegCloseKey(hkey);
        } else {
          msg = "需要以管理员权限运行 YunDesk 方可修改 Windows 自动登录设置（开机前无人值守服务仍可直接输密码登录）";
        }
#else
        msg = "当前远端系统暂不支持自动登录配置";
#endif
      }

      bool autostart_now = runtime->config_center_->IsEnableAutostart();
      bool autologin_now = false;
      std::string username_now;
#ifdef __APPLE__
      autologin_now = QueryMacAutoLoginStatus(&username_now);
#elif defined(_WIN32)
      HKEY hkey_q = nullptr;
      if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                        0, KEY_QUERY_VALUE, &hkey_q) == ERROR_SUCCESS) {
        wchar_t val[16]{};
        DWORD sz = sizeof(val);
        if (RegQueryValueExW(hkey_q, L"AutoAdminLogon", nullptr, nullptr,
                             reinterpret_cast<LPBYTE>(val), &sz) == ERROR_SUCCESS) {
          autologin_now = (wcscmp(val, L"1") == 0);
        }
        RegCloseKey(hkey_q);
      }
#endif
      const auto reply = nlohmann::json{
          {"type", "yundesk_boot_status"},
          {"autostart", autostart_now},
          {"autologin", autologin_now},
          {"username", username_now},
          {"message", msg}}.dump();
      PeerSendReliableDataFrameToPeer(bound_peer, reply.data(), reply.size(),
                                      runtime->control_data_label_.c_str(),
                                      wire_id.data(), wire_id.size());
      return;
    }
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) == "deskhub_preview") {
    if (source_id != runtime->control_data_label_ ||
        !runtime->IsAuthorizedController(remote_id))
      return;
    const auto subscription = PreviewSubscription::Parse(preview_json);
    if (!subscription) return;
    if (runtime->managed_host_frontend_ && !handler->IsDirect()) {
      runtime->preview_subscriptions_.Set(remote_id, *subscription);
      if (subscription->audio) runtime->devices_.StartSpeakerCapturer();
      return;  // The persistent host has already applied/acknowledged this.
    }
    const auto previous = runtime->preview_subscriptions_.Get(remote_id);
    bool accepted = subscription->frame_rate <= 60 || ScreenCapturer::kSupportsHighFrameRate;
    // Apply encoder quality to this controller only; other controllers retain
    // their own demand. MiniRTC owns per-peer video/audio pause state.
    if (accepted && (!previous || subscription->IsNewerThan(*previous))) {
      if (subscription->fps > 0)
        accepted = MiniRtcUpdateVideoSettings(
                       bound_peer, wire_id.data(), wire_id.size(),
                       static_cast<MiniRtcVideoQuality>(subscription->quality),
                       subscription->frame_rate,
                       static_cast<MiniRtcVideoDegradationPreference>(
                           subscription->EncoderPreference())) == 0;
      if (accepted && (!previous || previous->max_bitrate_bps.value_or(0) !=
                                       subscription->max_bitrate_bps.value_or(0)))
        accepted = MiniRtcUpdateVideoBitrateLimit(
                       bound_peer, wire_id.data(), wire_id.size(),
                       subscription->max_bitrate_bps.value_or(0)) == 0;
      // Rebalancing bandwidth alone must not force every device to send a
      // keyframe. The pause API requests its own keyframes on resume.
      if (accepted && (!previous || previous->width != subscription->width ||
                       previous->height != subscription->height))
        accepted = MiniRtcUpdateVideoResolution(bound_peer, wire_id.data(),
                                         wire_id.size(), subscription->width,
                                         subscription->height) == 0;
      if (accepted)
        accepted =
            MiniRtcSetVideoSendPaused(bound_peer, wire_id.data(), wire_id.size(),
                               subscription->fps == 0) == 0;
      if (accepted)
        accepted =
            MiniRtcSetAudioSendPaused(bound_peer, wire_id.data(), wire_id.size(),
                               !subscription->audio) == 0;
      if (accepted && subscription->audio)
        runtime->devices_.StartSpeakerCapturer();
    }
    if (accepted) {
      runtime->preview_subscriptions_.Set(remote_id, *subscription);
      if (subscription->fps > 0) {
        runtime->devices_.RequestImmediateFrame();
      }
    }
    const auto reply = nlohmann::json{
        {"type", "deskhub_preview_status"},
        {"version", subscription->version},
        {"request_id", subscription->request_id},
        {"accepted",
         accepted}}.dump();
    PeerSendReliableDataFrameToPeer(bound_peer, reply.data(), reply.size(),
                                runtime->control_data_label_.c_str(),
                                wire_id.data(), wire_id.size());
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) ==
          "deskhub_preview_status") {
    if (auto props = runtime->FindRemoteSession(remote_id);
        props && source_id == props->control_data_label_) {
      try {
        if ((preview_json.at("version") == 1 ||
             preview_json.at("version") == 2) &&
            preview_json.at("request_id").is_number_unsigned() &&
            preview_json.at("request_id").get<uint64_t>() > 0 &&
            preview_json.at("request_id").get<uint64_t>() <= UINT32_MAX &&
            preview_json.at("accepted").is_boolean()) {
          std::lock_guard lock(props->video_settings_mutex_);
          if (props->preview_subscription_supported_)
            props->confirmed_frame_rate_.PreviewReply(
                preview_json.at("request_id").get<uint32_t>(),
                preview_json.at("accepted").get<bool>());
        }
      } catch (...) {
      }
    }
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) ==
          "yundesk_display_mouse") {
    if ((source_id == runtime->control_data_label_ ||
         source_id == kWebControlStream) &&
        runtime->IsAuthorizedController(remote_id)) {
      int display_id = 0;
      int flag = 0;
      Mouse m{};
      try {
        display_id = preview_json.value("display_id", 0);
        m.x = preview_json.value("x", 0.0f);
        m.y = preview_json.value("y", 0.0f);
        m.s = preview_json.value("s", 0);
        flag = preview_json.value("flag", 0);
      } catch (const nlohmann::json::exception&) {
        return;  // Malformed fields must not take the host process down.
      }
      if (!std::isfinite(m.x) || !std::isfinite(m.y) || display_id < 0 ||
          flag < static_cast<int>(MouseFlag::move) ||
          flag > static_cast<int>(MouseFlag::wheel_horizontal)) return;
      m.x = std::clamp(m.x, 0.0f, 1.0f);
      m.y = std::clamp(m.y, 0.0f, 1.0f);
      m.flag = static_cast<MouseFlag>(flag);
      runtime->devices_.ApplyRemoteMouse(remote_id, m.flag,
          [runtime, &remote_id, m, display_id] {
            return runtime->InjectRemoteMouse(remote_id, m, display_id);
          });
      if (m.flag == MouseFlag::left_up) {
        runtime->ProbeHostTextFocusAfterClick(remote_id);
      }
    }
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) ==
          "yundesk_display_orientation") {
    if ((source_id == runtime->control_data_label_ ||
         source_id == kWebControlStream) &&
        runtime->IsAuthorizedController(remote_id)) {
      const int display_id = preview_json.value("display_id", 0);
      const std::string mode = preview_json.value("mode", std::string("toggle"));
      runtime->QueueDisplayOrientationChange(remote_id, handler, display_id, mode);
    }
    return;
  }
  if (preview_json.is_object() &&
      (preview_json.value("type", nlohmann::json{}) == "yundesk_phone_screen" ||
       preview_json.value("type", nlohmann::json{}) == "yundesk_apps")) {
    if (source_id == runtime->control_data_label_ && runtime->IsAuthorizedController(remote_id))
      runtime->HandlePhoneScreenMessage(remote_id, preview_json);
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) == "yundesk_display_merge") {
    const auto merged = preview_json.find("merged");
    if (source_id == runtime->control_data_label_ && merged != preview_json.end() &&
        merged->is_boolean() && runtime->IsAuthorizedController(remote_id)) {
      runtime->QueueHostDisplayMerge(remote_id, handler, merged->get<bool>());
      runtime->WakeRuntime();
    }
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) == "yundesk_display_merge_status") {
    const auto merged = preview_json.find("merged");
    const auto accepted = preview_json.find("accepted");
    if (!viewer || source_id != viewer->control_data_label_ || viewer->closing_ ||
        merged == preview_json.end() || !merged->is_boolean() ||
        accepted == preview_json.end() || !accepted->is_boolean())
      return;
    viewer->displays_merged_ = merged->get<bool>();
    viewer->display_merge_pending_.store(false, std::memory_order_release);
    if (!accepted->get<bool>()) viewer->display_merge_wanted_ = false;
    {
      std::lock_guard lock(viewer->ime_toast_mutex_);
      viewer->pending_host_notice_ = !accepted->get<bool>() ? "被控端暂时无法切换屏幕，请稍后再试"
                                     : merged->get<bool>() ? "已合为一屏，断开后自动恢复"
                                                           : "已恢复多屏";
    }
    runtime->WakeRuntime();
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) == "yundesk_show_desktop") {
    if ((source_id == runtime->control_data_label_ ||
         source_id == kWebControlStream) &&
        runtime->IsAuthorizedController(remote_id)) {
      runtime->QueueHostShowDesktop(remote_id, handler);
      if (const uint32_t ev = runtime->clipboard_.event_type()) {
        SDL_Event wake{};
        wake.type = ev;
        SDL_PushEvent(&wake);
      }
    }
    return;
  }
  if (preview_json.is_object() &&
      (preview_json.value("type", nlohmann::json{}) == "yundesk_lock_state" ||
       preview_json.value("type", nlohmann::json{}) ==
           "yundesk_auto_unlock_challenge" ||
       preview_json.value("type", nlohmann::json{}) ==
           "yundesk_auto_unlock_skip")) {
    if (viewer && source_id == viewer->control_data_label_ && !viewer->closing_ &&
        !viewer->view_only_ && viewer->history_store_) {
      const std::string mtype = preview_json.value("type", std::string{});
      const std::string plat = preview_json.value("platform", std::string{});
      bool native_win_unlock_active = false;
      if (plat == "windows") {
        std::lock_guard ulock(viewer->unlock_.mutex);
        native_win_unlock_active =
            viewer->unlock_.step == unlock::Step::offered ||
            viewer->unlock_.step == unlock::Step::loading ||
            viewer->unlock_.step == unlock::Step::prompt ||
            viewer->unlock_.step == unlock::Step::submitted;
      }
      if (mtype == "yundesk_lock_state" &&
          preview_json.value("locked", false) &&
          !preview_json.value("proactive_challenge", false)) {
        if (!native_win_unlock_active) {
          bool recently_sent = false;
          {
            std::lock_guard lock(g_controller_unlock_cooldown_mutex);
            const auto it = g_controller_last_auto_unlock_ms.find(remote_id);
            recently_sent =
                it != g_controller_last_auto_unlock_ms.end() &&
                (ControllerSteadyMs() - it->second) < 1500;
          }
          if (!recently_sent) {
            unlock::Secret saved_secret;
            if (unlock::LoadSavedUnlockPassword(
                    viewer->history_store_->UnlockHistoryKey(
                        viewer->DeviceRecordId()),
                    saved_secret) &&
                !saved_secret.text.empty()) {
              const std::string req =
                  nlohmann::json{{"type", "yundesk_auto_unlock_req"}}.dump();
              MiniRtcSendReliableDataFrame(
                  handler->IsDirect() ? handler->DirectPeer() : viewer->peer_,
                  req.data(), req.size(), viewer->control_data_label_.c_str());
            }
          }
        }
      } else if (mtype == "yundesk_auto_unlock_challenge" &&
                 preview_json.value("lock_verified", false) &&
                 !native_win_unlock_active) {
        const bool is_proactive = preview_json.value("proactive", false);
        bool recently_sent = false;
        {
          std::lock_guard lock(g_controller_unlock_cooldown_mutex);
          const auto it = g_controller_last_auto_unlock_ms.find(remote_id);
          recently_sent =
              it != g_controller_last_auto_unlock_ms.end() &&
              (ControllerSteadyMs() - it->second) < 1500;
        }
        if (recently_sent) {
          return;
        }
        unlock::Secret saved_secret;
        if (unlock::LoadSavedUnlockPassword(
                viewer->history_store_->UnlockHistoryKey(
                    viewer->DeviceRecordId()),
                saved_secret) &&
            !saved_secret.text.empty()) {
          const std::string pub_hex = preview_json.value("pub", std::string{});
          const std::string nonce_hex =
              preview_json.value("nonce", std::string{});
          auto decode_hex = [](const std::string& h,
                               std::vector<unsigned char>& out) {
            if (h.empty() || (h.size() % 2) != 0) return false;
            out.resize(h.size() / 2);
            auto nib = [](char c) -> int {
              if (c >= '0' && c <= '9') return c - '0';
              if (c >= 'a' && c <= 'f') return c - 'a' + 10;
              if (c >= 'A' && c <= 'F') return c - 'A' + 10;
              return -1;
            };
            for (size_t i = 0; i < out.size(); ++i) {
              int hi = nib(h[2 * i]), lo = nib(h[2 * i + 1]);
              if (hi < 0 || lo < 0) return false;
              out[i] = static_cast<unsigned char>((hi << 4) | lo);
            }
            return true;
          };
          auto encode_hex = [](const unsigned char* b, size_t n) {
            constexpr char kH[] = "0123456789abcdef";
            std::string s(n * 2, '0');
            for (size_t i = 0; i < n; ++i) {
              s[2 * i] = kH[b[i] >> 4];
              s[2 * i + 1] = kH[b[i] & 15];
            }
            return s;
          };
          std::vector<unsigned char> pub_bytes;
          if (nonce_hex.size() == 32 && decode_hex(pub_hex, pub_bytes) &&
              pub_bytes.size() == 32) {
            constexpr OSSL_HPKE_SUITE kSuite{
                OSSL_HPKE_KEM_ID_X25519, OSSL_HPKE_KDF_ID_HKDF_SHA256,
                OSSL_HPKE_AEAD_ID_AES_GCM_128};
            std::unique_ptr<OSSL_HPKE_CTX, decltype(&OSSL_HPKE_CTX_free)> hpke(
                OSSL_HPKE_CTX_new(OSSL_HPKE_MODE_BASE, kSuite,
                                  OSSL_HPKE_ROLE_SENDER, nullptr, nullptr),
                OSSL_HPKE_CTX_free);
            std::array<unsigned char, 32> enc{};
            size_t enc_len = enc.size();
            size_t ct_len =
                OSSL_HPKE_get_ciphertext_size(kSuite, saved_secret.text.size());
            std::vector<unsigned char> ct(ct_len);
            const std::string info = "yundesk.auto-unlock.v2:" + nonce_hex;
            if (hpke &&
                OSSL_HPKE_encap(
                    hpke.get(), enc.data(), &enc_len, pub_bytes.data(),
                    pub_bytes.size(),
                    reinterpret_cast<const unsigned char*>(info.data()),
                    info.size()) == 1 &&
                OSSL_HPKE_seal(
                    hpke.get(), ct.data(), &ct_len, nullptr, 0,
                    reinterpret_cast<const unsigned char*>(
                        saved_secret.text.data()),
                    saved_secret.text.size()) == 1) {
              ct.resize(ct_len);
              {
                std::lock_guard lock(g_controller_unlock_cooldown_mutex);
                g_controller_last_auto_unlock_ms[remote_id] =
                    ControllerSteadyMs();
              }
              const std::string sealed =
                  nlohmann::json{{"type", "yundesk_auto_unlock"},
                                 {"v", 2},
                                 {"auto", is_proactive || true},
                                 {"nonce", nonce_hex},
                                 {"enc", encode_hex(enc.data(), enc_len)},
                                 {"ciphertext", encode_hex(ct.data(), ct.size())}}
                      .dump();
              MiniRtcSendReliableDataFrame(
                  handler->IsDirect() ? handler->DirectPeer() : viewer->peer_,
                  sealed.data(), sealed.size(),
                  viewer->control_data_label_.c_str());
            }
          }
        }
      }
    }
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) == "yundesk_text_focus") {
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) == "yundesk_switch_ime") {
    if ((source_id == runtime->control_data_label_ ||
         source_id == kWebControlStream) &&
        runtime->IsAuthorizedController(remote_id)) {
      runtime->QueueHostImeSwitch(remote_id, handler);
      if (const uint32_t ev = runtime->clipboard_.event_type()) {
        SDL_Event wake{};
        wake.type = ev;
        SDL_PushEvent(&wake);
      }
    }
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) == "yundesk_ime_status") {
    if (viewer && source_id == viewer->control_data_label_ && !viewer->closing_) {
      const std::string ime_name = preview_json.value("name", std::string{});
      if (!ime_name.empty() && ime_name.size() <= 128) {
        {
          std::lock_guard lock(viewer->ime_toast_mutex_);
          viewer->pending_ime_toast_ = ime_name;
        }
        if (const uint32_t ev = runtime->clipboard_.event_type()) {
          SDL_Event wake{};
          wake.type = ev;
          SDL_PushEvent(&wake);
        }
      }
    }
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) ==
          "yundesk_display_orientation_status") {
    if (!viewer || source_id != viewer->control_data_label_ || viewer->closing_ ||
        viewer->view_only_ ||
        viewer->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
      return;
    const auto orientation = preview_json.find("orientation");
    const auto accepted = preview_json.find("accepted");
    if (orientation == preview_json.end() || !orientation->is_number_integer() ||
        accepted == preview_json.end() || !accepted->is_boolean())
      return;
    const bool is_portrait = *orientation == 90 || *orientation == 270;
    const bool is_landscape = *orientation == 0 || *orientation == 180;
    LOG_INFO("Remote display orientation status: orientation={} accepted={}",
             orientation->dump(), accepted->get<bool>());
    if (accepted->get<bool>() && (is_portrait || is_landscape) &&
        runtime->config_center_ && !viewer->device_preference_key_.empty() &&
        runtime->config_center_->SetDeviceRemotePortraitPreferred(
            viewer->device_preference_key_, is_portrait) != 0) {
      LOG_WARN("Could not save remote display orientation");
    }
    return;
  }
  if (preview_json.is_object()) {
    const auto ptype = preview_json.value("type", std::string{});
    if (ptype == "yundesk_net_info_req") {
      if (!viewer &&
          (source_id == runtime->control_data_label_ ||
           source_id == kWebControlStream) &&
          runtime->IsAuthorizedController(remote_id)) {
        const auto net_info = wol::DiscoverPrimaryHostNetInfo();
        if (!net_info.mac.empty()) {
          const auto reply = nlohmann::json{
              {"type", "yundesk_net_info"},
              {"mac", net_info.mac},
              {"lan_ip", net_info.ipv4},
              {"broadcast", net_info.directed_broadcast},
          }.dump();
          PeerSendReliableDataFrameToPeer(
              bound_peer, reply.data(), reply.size(),
              runtime->control_data_label_.c_str(), wire_id.data(),
              wire_id.size());
        }
      }
      return;
    }
    if (ptype == "yundesk_net_info") {
      if (viewer && source_id == viewer->control_data_label_) {
        const std::string mac =
            wol::NormalizeMacAddress(preview_json.value("mac", std::string{}));
        const std::string lan_ip = preview_json.value("lan_ip", std::string{});
        const std::string bcast = preview_json.value("broadcast", std::string{});
        if (!mac.empty()) {
          {
            std::lock_guard lock(viewer->remote_version_mutex_);
            viewer->remote_mac_address_ = mac;
            viewer->remote_lan_ip_ = lan_ip;
            viewer->remote_subnet_broadcast_ = bcast;
          }
          const auto store =
              viewer->history_store_ ? viewer->history_store_ : runtime->thumbnail_;
          if (store) {
            if (store->UpdateWakeInfo(viewer->DeviceRecordId(), mac, lan_ip,
                                      bcast)) {
              runtime->need_to_send_recent_connections_ = true;
            } else {
              viewer->recent_connection_dirty_ = true;
            }
          }
        }
      }
      return;
    }
    if (ptype == "yundesk_wol_relay") {
      if (!viewer &&
          (source_id == runtime->control_data_label_ ||
           source_id == kWebControlStream) &&
          runtime->IsAuthorizedController(remote_id)) {
        wol::WakeRequest req;
        req.mac = preview_json.value("mac", std::string{});
        req.broadcast_ip = preview_json.value("broadcast", std::string{});
        const int port_val = preview_json.value("port", 9);
        req.port = (port_val > 0 && port_val <= 65535)
                       ? static_cast<uint16_t>(port_val)
                       : uint16_t{9};
        const auto res = wol::SendWakeOnLan(req);
        LOG_INFO("Peer-relayed WoL for {}: ok={} packets={}",
                 res.normalized_mac.empty() ? "<invalid>" : res.normalized_mac,
                 res.ok, res.packets_sent);
        const auto reply = nlohmann::json{
            {"type", "yundesk_wol_status"},
            {"ok", res.ok},
            {"mac", res.normalized_mac},
            {"packets_sent", res.packets_sent},
            {"error", res.error},
        }.dump();
        PeerSendReliableDataFrameToPeer(bound_peer, reply.data(), reply.size(),
                                        runtime->control_data_label_.c_str(),
                                        wire_id.data(), wire_id.size());
      }
      return;
    }
    if (ptype == "yundesk_wol_status") {
      return;
    }
  }
  RemoteAction remote_action{};
  if (!remote_action.from_json(json_str)) {
    if (remote_action.type == ControlType::cursor_image)
      LOG_WARN("Invalid cursor image packet");
    else
      LOG_ERROR("Failed to parse RemoteAction JSON payload");
    return;
  }

  if (remote_action.type == ControlType::session_chat) {
    if ((viewer && source_id == viewer->control_data_label_) ||
        (!viewer && source_id == runtime->control_data_label_ &&
         runtime->IsAuthorizedController(remote_id))) {
      runtime->chat_.OnRemoteMessage(remote_id, remote_action.chat);
    }
    return;
  }
  if (remote_action.type == ControlType::display_windows) {
    if (viewer || source_id != runtime->control_data_label_ ||
        !runtime->IsAuthorizedController(remote_id) ||
        !runtime->devices_.SupportsDisplayWindows()) return;
    std::unique_lock lock(runtime->connection_status_mutex_);
    if (!runtime->controller_connection_epochs_.contains(remote_id)) return;
    if (remote_action.window_displays.empty())
      runtime->controller_display_windows_.erase(remote_id);
    else
      runtime->controller_display_windows_[remote_id] = std::move(remote_action.window_displays);
    return;
  }
  if (remote_action.type == ControlType::microphone_request) {
    if (!viewer && source_id == runtime->control_data_label_)
      runtime->HandleMicrophoneRequest(remote_id, handler, remote_action.microphone);
    return;
  }
  if (remote_action.type == ControlType::microphone_status) {
    if (viewer && source_id == viewer->control_data_label_) {
      std::lock_guard lock(viewer->microphone_reply_mutex_);
      if (viewer->microphone_request_id_ == remote_action.microphone.request_id)
        viewer->microphone_reply_ = remote_action.microphone.state;
    }
    return;
  }

  if (remote_action.type == ControlType::display_resolution_status) {
    if (auto props = runtime->FindRemoteSession(remote_id);
        props && source_id == props->control_data_label_ && !props->closing_ &&
        props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      std::lock_guard lock(props->display_resolution_mutex_);
      const auto confirmed = props->display_resolution_.Complete(
          remote_action.resolution_change, std::move(remote_action.display_resolutions));
      if (confirmed && !runtime->remote_resolutions_.Remember(props->device_preference_key_, *confirmed))
        LOG_WARN("Could not save remote display resolution");
    }
    return;
  }
  if (remote_action.type == ControlType::display_resolution) {
    if (source_id == runtime->control_data_label_ || source_id == kWebControlStream)
      runtime->QueueDisplayResolutionChange(remote_id, handler, remote_action.resolution_change);
    return;
  }
  if (remote_action.type == ControlType::video_codec_status) {
    if (auto props = runtime->FindRemoteSession(remote_id);
        props && source_id == props->control_data_label_ &&
        !props->closing_ &&
        props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      props->net_traffic_stats_.StoreRemoteVideoEncoder(remote_action.vcs.encoder,
                                                      remote_action.vcs.hevc_timeout_stream);
    }
    return;
  }

  if (remote_action.type == ControlType::video_settings_status) {
    if (auto props = runtime->FindRemoteSession(remote_id)) {
      if (source_id != props->control_data_label_) return;
      std::lock_guard lock(props->video_settings_mutex_);
      if (!props->video_settings_supported_ ||
          (remote_action.vs.frame_rate > 60 && !props->high_frame_rate_supported_)) return;
      if (remote_action.vs.accepted &&
          (!props->applied_video_settings_.accepted ||
           static_cast<int32_t>(remote_action.vs.request_id -
                                props->applied_video_settings_.request_id) > 0)) {
        props->applied_video_settings_ = remote_action.vs;
        props->confirmed_frame_rate_.SetEncoderRate(remote_action.vs.frame_rate);
      }
      if (remote_action.vs.request_id != props->video_settings_.request_id) return;
      props->video_settings_pending_ = false;
      props->video_settings_failed_ = !remote_action.vs.accepted;
      if (remote_action.vs.accepted) {
        props->video_settings_ = remote_action.vs;
        props->applied_video_settings_ = remote_action.vs;
      } else {
        const auto request_id = props->video_settings_.request_id;
        props->video_settings_ = props->applied_video_settings_;
        props->video_settings_.request_id = request_id;
      }
    }
    return;
  }
  if (remote_action.type == ControlType::video_settings) {
    // Web multiplexes its reliable control actions on a single DataChannel.
    // Accept that transport's source alias while retaining controller admission.
    if ((source_id != runtime->control_data_label_ &&
         source_id != kWebControlStream) ||
        !runtime->IsAuthorizedController(remote_id))
      return;
    const auto& settings = remote_action.vs;
    remote_action.vs.accepted =
        (settings.frame_rate <= 60 || ScreenCapturer::kSupportsHighFrameRate) &&
        MiniRtcUpdateVideoSettings(
            bound_peer, wire_id.data(), wire_id.size(),
            static_cast<MiniRtcVideoQuality>(settings.quality), settings.frame_rate,
            static_cast<MiniRtcVideoDegradationPreference>(settings.preference)) == 0;
    if (remote_action.vs.accepted) {
      runtime->preview_subscriptions_.SetVideoFrameRate(remote_id, settings.frame_rate);
      if (settings.frame_rate > 0) {
        runtime->devices_.RequestImmediateFrame();
      }
    }
    LOG_INFO(
        "Video settings: source={} request={} quality={} fps={} preference={} "
        "accepted={}",
        source_id, settings.request_id, settings.quality, settings.frame_rate,
        settings.preference, remote_action.vs.accepted);
    remote_action.type = ControlType::video_settings_status;
    const auto message = remote_action.to_json();
    PeerSendReliableDataFrameToPeer(bound_peer, message.data(), message.size(),
                                runtime->control_data_label_.c_str(),
                                wire_id.data(), wire_id.size());
    return;
  }
  if (remote_action.type == ControlType::privacy_status) {
    if (auto props = runtime->FindRemoteSession(remote_id)) {
      if (source_id != props->control_data_label_) return;
      std::lock_guard lock(props->privacy_status_mutex_);
      if (!props->privacy_status_received_ ||
          static_cast<int32_t>(remote_action.ps.revision - props->privacy_status_.revision) >= 0) {
        if (props->privacy_status_received_ &&
            static_cast<int32_t>(remote_action.ps.local_unlock_revision -
                                 props->privacy_status_.local_unlock_revision) > 0)
          props->privacy_unlock_notice_ = true;
        if (remote_action.ps.state == PrivacyState::on)
          props->privacy_unlock_notice_ = false;
        props->privacy_status_ = remote_action.ps;
        props->privacy_status_received_ = true;
        props->privacy_status_tick_ = SDL_GetTicks();
        if (static_cast<int32_t>(remote_action.ps.revision - props->privacy_request_revision_) > 0 &&
            remote_action.ps.state != PrivacyState::starting &&
            remote_action.ps.state != PrivacyState::stopping)
          props->privacy_command_pending_ = false;
      }
    }
    return;
  }
  if (remote_action.type == ControlType::privacy_command) {
    if (runtime->unattended_host_) return;
    if (source_id == runtime->control_data_label_)
      runtime->QueuePrivacyCommand(remote_id, remote_action.pc);
    return;
  }
  if (RemoteInputDispatcher::Accepts(remote_action)) {
    if (!runtime->IsAuthorizedController(remote_id)) return;
    if (remote_action.type == ControlType::touch_frame && source_id != runtime->mouse_label_) return;
    if (remote_action.type == ControlType::text_input &&
        source_id != runtime->keyboard_label_ &&
        source_id != runtime->control_data_label_ &&
        source_id != kWebControlStream)
      return;
    if (runtime->remote_input_.Push(remote_id, remote_action) ==
        RemoteInputDispatcher::Result::overflow)
      LOG_WARN(
          "Remote input queue overflow: clearing stale input and releasing "
          "keys/buttons");
    if ((remote_action.type == ControlType::mouse &&
         remote_action.m.flag == MouseFlag::left_up) ||
        remote_action.type == ControlType::touch_frame) {
      runtime->ProbeHostTextFocusAfterClick(remote_id);
    }
    return;
  }
  if (remote_action.type == ControlType::audio_capture) {
    if (!runtime->IsAuthorizedController(remote_id)) return;
#ifdef _WIN32
    if (runtime->privacy_.Engaged() && !IsWindowsPrivacyDesktopAvailable())
      runtime->privacy_.SuspendForDesktop();
#endif
  }
  if (remote_action.type == ControlType::service_status) {
    if (auto props = runtime->FindRemoteSession(remote_id)) {
      runtime->ApplyRemoteServiceStatus(*props, remote_action.ss);
    }
    return;
  }

  if (remote_action.type == ControlType::cursor_image) {
    if (!viewer || (source_id != viewer->mouse_label_ &&
                    source_id != kCursorImageStream)) return;
    std::function<void()> refresh;
    {
      std::lock_guard lock(viewer->remote_cursor_state_mutex_);
      const auto id = remote_action.cursor_bitmap.image_id;
      // Repeated references do not change admission order. The sender has no
      // image-cache acknowledgement, so keeping both caches FIFO prevents
      // their eviction order from diverging.
      if (viewer->cursor_images_.Find(id)) return;
      auto bitmap = DecodeCursorImage(remote_action.cursor_bitmap);
      if (!bitmap) LOG_WARN("Failed to decode cursor image: id={}", id);
      if (bitmap && viewer->remote_cursor_state_.image_id == id)
        refresh = viewer->refresh_cursor_image_;
      // Keep failed entries in wire LRU order. A later state referencing one
      // can still display the semantic cursor.
      viewer->cursor_images_.Insert(id, std::move(bitmap));
    }
    if (refresh) refresh();
    return;
  }

  if (remote_action.type == ControlType::cursor_state) {
    const auto& props = viewer;
    if (!props || source_id != props->mouse_label_) return;

    std::lock_guard lock(props->remote_cursor_state_mutex_);
    const uint32_t previous_seq = props->remote_cursor_state_.seq;
    const bool is_newer =
        !props->remote_cursor_state_received_ ||
        static_cast<int32_t>(remote_action.cs.seq - previous_seq) > 0;
    if (is_newer) {
      const bool changed =
          !props->remote_cursor_state_received_ ||
          props->remote_cursor_state_.visible != remote_action.cs.visible ||
          props->remote_cursor_state_.shape != remote_action.cs.shape ||
          props->remote_cursor_state_.render_mode !=
              remote_action.cs.render_mode ||
          props->remote_cursor_state_.hidden_reason !=
              remote_action.cs.hidden_reason;
      CursorState merged = remote_action.cs;
      if (!remote_action.cs.position_update &&
          props->remote_cursor_state_received_) {
        merged.position_valid = props->remote_cursor_state_.position_valid;
        merged.x = props->remote_cursor_state_.x;
        merged.y = props->remote_cursor_state_.y;
        merged.display_id = props->remote_cursor_state_.display_id;
      }
      props->remote_cursor_state_ = merged;
      props->remote_cursor_state_received_ = true;
      props->cursor_presentation_.Observe(merged, SDL_GetTicks());
      if (changed) {
        LOG_DEBUG("Received cursor state: seq={}, visible={}, shape={}, "
                 "mode={}, reason={}",
                 remote_action.cs.seq, remote_action.cs.visible,
                 static_cast<int>(remote_action.cs.shape),
                 static_cast<int>(remote_action.cs.render_mode),
                 static_cast<int>(remote_action.cs.hidden_reason));
      }
    }
    return;
  }

  if (remote_action.type == ControlType::host_infomation) {
    if (source_id == runtime->control_data_label_ || source_id == kWebControlStream) {
      handler->ClipboardText().SetSupport(remote_id, remote_action.i.supports_chunked_clipboard_text);
      runtime->transfers_.SetBrowserSupport(handler, remote_id,
          remote_action.i.supports_file_browser, remote_action.i.platform);
      runtime->clipboard_.SetFileSupport(remote_id, handler,
          remote_action.i.supports_file_clipboard && remote_action.i.file_clipboard_version == 2);
    }
    bool is_client_mode = false;
    std::shared_ptr<GuiRuntime::RemoteSession> props;
    {
      std::shared_lock lock(runtime->remote_sessions_mutex_);
      auto props_it = runtime->remote_sessions_.find(remote_id);
      if (props_it != runtime->remote_sessions_.end()) {
        is_client_mode = true;
        props = props_it->second;
      }
    }

    if (is_client_mode) {
      if (props && source_id == props->control_data_label_) {
        std::lock_guard lock(props->display_resolution_mutex_);
        props->display_resolution_.displays = std::move(remote_action.display_resolutions);
      }
      if (props && source_id == props->control_data_label_) {
        std::lock_guard lock(props->remote_version_mutex_);
        props->remote_host_info_received_ = true;
        props->wayland_share_ended_ = remote_action.i.wayland_share_ended;
        props->display_windows_supported_ = remote_action.i.supports_display_windows;
        props->display_merge_supported_ = remote_action.i.supports_display_merge;
        props->displays_merged_ = remote_action.i.displays_merged;
        if (props->display_merge_pending_.load(std::memory_order_relaxed) &&
            remote_action.i.displays_merged ==
                props->display_merge_wanted_.load(std::memory_order_relaxed)) {
          props->display_merge_pending_.store(false, std::memory_order_release);
        }
        props->display_windows_reported_ = remote_action.i.display_windows_reported;
        props->relative_mouse_supported_ = remote_action.i.supports_relative_mouse;
        props->precise_wheel_supported_ = remote_action.i.supports_precise_wheel;
        props->microphone_supported_ = remote_action.i.supports_microphone;
        props->remote_platform_ = remote_action.i.platform;
        props->recent_platform_ = remote_action.i.platform;
        props->remote_app_version_ = IsValidAppVersion(remote_action.i.app_version)
                                        ? remote_action.i.app_version : "";
      }
      // Negotiate live settings only on the reliable control stream. Old
      // hosts omit this capability and retain their existing video behavior.
      if (props && source_id == props->control_data_label_) {
        std::lock_guard lock(props->video_settings_mutex_);
        const bool first_advertisement = !props->video_settings_supported_;
        props->preview_subscription_supported_ =
            remote_action.i.supports_deskhub_preview;
        props->preview_resolution_supported_ =
            remote_action.i.supports_deskhub_resolution;
        props->high_frame_rate_supported_ = remote_action.i.supports_high_frame_rate;
        if (!props->high_frame_rate_supported_) {
          props->video_settings_.frame_rate = std::min(60, props->video_settings_.frame_rate);
          props->applied_video_settings_.frame_rate = std::min(60, props->applied_video_settings_.frame_rate);
        }
        props->preview_fps15_supported_ = remote_action.i.supports_deskhub_fps15;
        props->preview_bandwidth_supported_ = remote_action.i.supports_deskhub_bandwidth;
        props->video_settings_supported_ =
            remote_action.i.supports_video_settings;
        if (first_advertisement && props->video_settings_supported_) {
          RemoteAction settings{};
          settings.type = ControlType::video_settings;
          ++props->video_settings_.request_id;
          props->video_settings_pending_ = true;
          props->video_settings_request_tick_ = SDL_GetTicks();
          settings.vs = props->video_settings_;
          const auto message = settings.to_json();
          MiniRtcSendReliableDataFrame(
              handler->IsDirect() ? handler->DirectPeer() : props->peer_,
              message.data(), message.size(),
              props->control_data_label_.c_str());
          if (!props->view_only_ && props->history_store_ &&
              remote_action.i.platform == HostPlatform::MacOS) {
            bool recently_sent = false;
            {
              std::lock_guard lock(g_controller_unlock_cooldown_mutex);
              const auto it = g_controller_last_auto_unlock_ms.find(remote_id);
              recently_sent =
                  it != g_controller_last_auto_unlock_ms.end() &&
                  (ControllerSteadyMs() - it->second) < 1500;
            }
            if (!recently_sent) {
              unlock::Secret saved_secret;
              if (unlock::LoadSavedUnlockPassword(
                      props->history_store_->UnlockHistoryKey(
                          props->DeviceRecordId()),
                      saved_secret) &&
                  !saved_secret.text.empty()) {
                const std::string unlock_req =
                    nlohmann::json{{"type", "yundesk_auto_unlock_req"}}.dump();
                MiniRtcSendReliableDataFrame(
                    handler->IsDirect() ? handler->DirectPeer() : props->peer_,
                    unlock_req.data(), unlock_req.size(),
                    props->control_data_label_.c_str());
              }
            }
          }
          if (!props->view_only_ && props->display_merge_wanted_ &&
              remote_action.i.supports_display_merge && !remote_action.i.displays_merged) {
            const std::string merge_payload = nlohmann::json{
                {"type", "yundesk_display_merge"}, {"merged", true}}.dump();
            MiniRtcSendReliableDataFrame(
                handler->IsDirect() ? handler->DirectPeer() : props->peer_,
                merge_payload.data(), merge_payload.size(),
                props->control_data_label_.c_str());
          }
          if (!props->view_only_ && runtime->config_center_ &&
              runtime->config_center_->IsDeviceRemotePortraitPreferred(
                  props->device_preference_key_)) {
            const std::string orient_payload = nlohmann::json{
                {"type", "yundesk_display_orientation"},
                {"display_id", props->selected_display_.load()},
                {"mode", "portrait"}}.dump();
            MiniRtcSendReliableDataFrame(
                handler->IsDirect() ? handler->DirectPeer() : props->peer_,
                orient_payload.data(), orient_payload.size(),
                props->control_data_label_.c_str());
          }
        }
      }
      // client mode
      if (props) {
        std::lock_guard lock(props->remote_version_mutex_);
        if (props->remote_host_name_.empty()) {
          props->remote_host_name_ = std::string(remote_action.i.host_name,
                                                 remote_action.i.host_name_size);
          LOG_DEBUG("Remote hostname: [{}]", props->remote_host_name_);
        }
        // Preserve legacy hosts' initial display list on their original data
        // channel; live topology updates use the reliable control channel.
        if (source_id == props->control_data_label_ ||
            (source_id == props->data_label_ && !props->remote_host_info_received_ &&
             props->display_info_list_.empty())) {
          props->display_info_list_.clear();
          for (int i = 0; i < remote_action.i.display_num; i++) {
            props->display_info_list_.push_back(
                DisplayInfo(remote_action.i.display_list[i],
                            remote_action.i.left[i], remote_action.i.top[i],
                            remote_action.i.right[i], remote_action.i.bottom[i]));
          }
        }
        props->recent_connection_dirty_ = true;
      }
      FreeRemoteAction(remote_action);
      runtime->WakeRuntime();
    } else {
      // server mode
      std::string host_name(remote_action.i.host_name,
                            remote_action.i.host_name_size);
      const HostPlatform controller_platform = remote_action.i.platform;
      {
        std::unique_lock lock(runtime->connection_status_mutex_);
        runtime->connection_host_names_[remote_id] = host_name;
        runtime->controller_platforms_[remote_id] = controller_platform;
        if (handler->incoming_history_) {
          auto& history = runtime->controller_history_[remote_id];
          auto& record = history.record;
          if (record.remote_host_name != host_name || record.platform != remote_action.i.platform) {
            record.remote_host_name = host_name;
            record.platform = remote_action.i.platform;
            if (history.store) runtime->QueueIncomingHistory(history);
          }
        }
        runtime->incoming_controllers_changed_ = true;
        if (source_id == runtime->control_data_label_) {
          if (remote_action.i.supports_cursor_image)
            runtime->cursor_image_controllers_.insert(remote_id);
          else
            runtime->cursor_image_controllers_.erase(remote_id);
          if (remote_action.i.supports_video_codec_status)
            runtime->codec_status_controllers_.insert(remote_id);
          else
            runtime->codec_status_controllers_.erase(remote_id);
        }
      }
      LOG_DEBUG("Remote hostname: [{}]", host_name);
      if (source_id == runtime->control_data_label_) {
        // Admit automatic privacy before the same hello can release capture.
        runtime->SetControllerPrivacySupport(
            remote_id, remote_action.i.supports_privacy_screen);
        runtime->ReceiveDisplayResolutionStartup(remote_id, handler,
            std::move(remote_action.preferred_display_resolutions));
#if defined(__APPLE__) || defined(_WIN32)
        if (controller_platform == HostPlatform::IOS ||
            controller_platform == HostPlatform::Android ||
            controller_platform == HostPlatform::HarmonyOS) {
          runtime->next_display_resolution_poll_ = 0;
          runtime->WakeRuntime();
        }
#endif
      }
      FreeRemoteAction(remote_action);
    }
  } else {
    if (remote_action.type == ControlType::audio_capture) {
      runtime->preview_subscriptions_.SetLegacyAudio(remote_id, remote_action.a);
      if (runtime->managed_host_frontend_ && !handler->IsDirect()) {
        if (remote_action.a) runtime->devices_.StartSpeakerCapturer();
        return;
      }
      // A negotiated subscription remains authoritative if a legacy capture
      // command arrives after it (e.g. when unmuting an inactive window).
      const auto subscription = runtime->preview_subscriptions_.Get(remote_id);
      const bool paused = subscription ? !subscription->audio : !remote_action.a;
      const int ret = MiniRtcSetAudioSendPaused(bound_peer, wire_id.data(),
                                         wire_id.size(), paused);
      if (remote_action.a)
        runtime->devices_.StartSpeakerCapturer();
      else if (ret != 0 && !runtime->preview_subscriptions_.WantsAudio(runtime->ConnectedControllers()))
        // On legacy transports stop shared capture only after the last listener.
        runtime->devices_.StopSpeakerCapturer();
    }
  }
}

InputOutcome GuiRuntime::ApplyRemoteInput(const std::string& remote_id,
                                  const RemoteAction& remote_action) {
  if (!IsAuthorizedController(remote_id)) return InputOutcome::ignored;
  if (remote_action.type == ControlType::mouse && remote_action.m.relative &&
      !HostSupportsRelativeMouse())
    return InputOutcome::ignored;
  if (remote_action.type == ControlType::text_input) {
    return keyboard_.ApplyRemoteText(remote_id, remote_action.text);
  }
#ifdef _WIN32
  const bool keyboard_input = remote_action.type == ControlType::keyboard ||
                              remote_action.type == ControlType::keyboard_state;
  if (!keyboard_input && privacy_.Engaged() &&
      !IsWindowsPrivacyDesktopAvailable())
    privacy_.SuspendForDesktop();
#endif
  if (remote_action.type == ControlType::service_command) {
    if (privacy_.Engaged()) {
      privacy_.Fail(
          "Security shortcut requested; privacy screen will turn off");
    }
#if _WIN32
    if (remote_action.c.flag == ServiceCommandFlag::send_sas) {
      pending_windows_service_sas_.store(true, std::memory_order_relaxed);
      return InputOutcome::applied;
    } else if (remote_action.c.flag == ServiceCommandFlag::lock_workstation) {
      if (!LockWorkStation()) {
        LOG_WARN("Remote lock workstation request failed, error={}",
                 GetLastError());
        return InputOutcome::failed;
      }
      return InputOutcome::applied;
    }
#elif defined(__OHOS__)
    if (!SendHarmonySystemShortcut(remote_action.c.flag)) {
      LOG_WARN(
          "Harmony system shortcut unsupported or unauthorized, command={}",
          static_cast<int>(remote_action.c.flag));
      return InputOutcome::failed;
    }
    return InputOutcome::applied;
#endif
    return InputOutcome::ignored;
  }

  const int display = selected_display_.load();
  if (remote_action.type == ControlType::touch_frame)
    return devices_.ApplyTouch(remote_id, remote_action, display);
  if (is_server_mode_ && remote_action.type == ControlType::mouse) {
    std::lock_guard lock(remote_pointer_input_mutex_);
    const auto now = std::chrono::steady_clock::now();
    auto [position, first] = last_remote_pointer_input_time_.try_emplace(remote_id, now);
    // Relative input has no predicted screen position. Its sender needs the
    // host's actual hotspot to point at menus while its own mouse is captured.
    position->second = remote_action.m.relative ? std::chrono::steady_clock::time_point{} : now;
    if (first) LOG_INFO("Remote pointer input received");
  }

  if (remote_action.type == ControlType::mouse) {
    return devices_.ApplyRemoteMouse(remote_id, remote_action.m.flag,
        [this, &remote_id, &remote_action, display] {
          return InjectRemoteMouse(remote_id, remote_action.m, display);
        });
  } else if (remote_action.type == ControlType::keyboard) {
    return keyboard_.ApplyRemoteEvent(remote_id, remote_action);
  } else if (remote_action.type == ControlType::keyboard_state) {
    return keyboard_.ApplyRemoteState(remote_id, remote_action);
  } else if (remote_action.type == ControlType::display_id) {
    if ((IsMacMobileSingleDisplayActive() || IsPhoneScreenActive()) && remote_action.d != 0) {
      return InputOutcome::applied;
    }
    const int ret = devices_.SwitchDisplay(remote_action.d);
    if (ret == 0) {
      selected_display_ = remote_action.d;
      return InputOutcome::applied;
    } else {
      LOG_WARN("Display switch skipped, invalid display_id={}",
               remote_action.d);
      return InputOutcome::failed;
    }
  }
  return InputOutcome::ignored;
}

InputOutcome GuiRuntime::InjectRemoteMouse(const std::string& remote_id,
                                          const Mouse& incoming, int display) {
  RemoteAction remote_action{};
  remote_action.type = ControlType::mouse;
  remote_action.m = incoming;
#if _WIN32
  auto& mouse = remote_action.m;
  POINT anchor{};
  const HWND locked = mouse.relative ? nullptr : GetLockedMouseWindow(anchor);
  bool translated = false;
  if (locked) {
    const auto displays = devices_.display_info_list();
    if (display < 0 || display >= static_cast<int>(displays.size())) return InputOutcome::failed;
    const auto& target = displays[display];
    if (anchor.x >= target.left && anchor.x < target.right &&
        anchor.y >= target.top && anchor.y < target.bottom) {
      if (!std::isfinite(mouse.x) || !std::isfinite(mouse.y)) return InputOutcome::failed;
      mouse = locked_mouse_motion_[remote_id].Translate(incoming, locked, target);
      translated = true;
    }
  }
  if (!translated) locked_mouse_motion_.erase(remote_id);
  if (is_server_mode_) {
    static const bool process_elevated = IsAdministratorProcess();
    std::string response;
    bool attempted_user_input = false;
    const bool delivered = DispatchDesktopInput(
        [&] {
          return PreferUserDesktopInput(
              IsCurrentSessionUserDesktopActive(), windows_consent_ui_.load(),
              local_service_available_.load(), process_elevated);
        },
        [&] {
          attempted_user_input = true;
          SetLastError(ERROR_SUCCESS);
          const bool sent = devices_.SendMouseCommand(remote_action, display);
          const DWORD error = GetLastError();
          const bool blocked =
              error == ERROR_ACCESS_DENIED || error == ERROR_GEN_FAILURE;
          return DesktopInputResult{
              sent, IsDesktopTransitionInputError(error) || blocked, blocked};
        },
        [&]() -> DesktopInputResult {
          int x = 0, y = 0;
          if (mouse.relative) {
            if (mouse.flag == MouseFlag::move) {
              if (!std::isfinite(mouse.dx) || !std::isfinite(mouse.dy)) return {};
              x = std::lround(std::clamp(mouse.dx, -kMaxRelativeMouseDelta,
                                         kMaxRelativeMouseDelta));
              y = std::lround(std::clamp(mouse.dy, -kMaxRelativeMouseDelta,
                                         kMaxRelativeMouseDelta));
            }
          } else if (!BuildAbsoluteMousePosition(devices_.display_info_list(), display,
                                                 mouse.x, mouse.y, &x, &y)) {
            LOG_WARN(
                "Secure desktop mouse injection skipped, invalid display "
                "mapping: display_index={}, x={}, y={}",
                display, remote_action.m.x, remote_action.m.y);
            return {};
          }

          int flag = static_cast<int>(mouse.flag);
          int wheel = mouse.s;
          if (mouse.wheel_delta != 0) {
            flag = mouse.flag == MouseFlag::wheel_vertical
                       ? kServicePreciseWheelVertical : kServicePreciseWheelHorizontal;
            wheel = mouse.wheel_delta;
          }
          response = devices_.SendServiceMouseCommand(x, y, wheel, flag, mouse.relative);
          auto json = nlohmann::json::parse(response, nullptr, false);
          const bool sent = json.is_object() && json.value("ok", false);
          static thread_local bool logged_service_input = false;
          if (sent && !logged_service_input) {
            logged_service_input = true;
            LOG_INFO("Secure desktop pointer injection succeeded: stage='{}', desktop='{}'",
                     WindowsInputStage(), json.value("desktop", ""));
          }
          const std::string error =
              json.is_object() ? json.value("error", "") : "";
          // An older service explicitly rejected the new command before injection.
          if (mouse.relative && !attempted_user_input && error == "unknown_command" &&
              PreferUserDesktopInput(IsCurrentSessionUserDesktopActive(),
                                     windows_consent_ui_.load()))
            return {devices_.SendMouseCommand(remote_action, display)};
          return {sent, IsDesktopInputSetupPending(error)};
        });
    if (!delivered && !response.empty()) {
      LogSecureDesktopInputBlocked(&last_local_secure_input_block_log_tick_,
                                   "local", WindowsInputStage().c_str());
      LOG_WARN(
          "Secure desktop mouse injection failed, x={}, y={}, wheel={}, "
          "flag={}, response={}",
          remote_action.m.x, remote_action.m.y, remote_action.m.s,
          static_cast<int>(remote_action.m.flag), response);
    }
    return delivered ? InputOutcome::applied : InputOutcome::failed;
  }
#endif
  uint64_t modifier_flags = 0;
#ifdef __APPLE__
  modifier_flags = keyboard_.RemotePointerModifierFlags(remote_id);
#endif
  return devices_.SendMouseCommand(remote_action, display, modifier_flags)
      ? InputOutcome::applied : InputOutcome::failed;
}

}  // namespace crossdesk

#include <jni.h>
#include <filesystem>
#include <android/native_window_jni.h>
#include <libyuv.h>
#include <minirtc.h>
#include <remote_action.h>
#include <app_version.h>
#include <stream_names.h>
#include <web_clipboard_protocol.h>
#include <display_stream_id.h>
#include <nlohmann/json.hpp>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hpke.h>
#include <array>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <stdexcept>
#include <thread>
#include <vector>
#include "controller_protocol.h"
#include <mobile_game_input.h>
#include <mobile_cursor_presentation.h>
#include "mobile_direct_connection.h"
#include "../../../libs/controller/include/mobile_device_trust.h"
#include "file_transfer_session.h"
#include "latest_frame_worker.h"
#include "video_picture.h"
#include "video_timing.h"

namespace {
using namespace crossdesk;
using nlohmann::json;
constexpr char kAndroidDeviceName[] = "YunDesk Android";
constexpr size_t kMaxMobileClipboardTextBytes = 2 * 1024 * 1024;
constexpr size_t kMaxInboundClipboardTextBytes = 4 * 1024 * 1024;
JavaVM* vm = nullptr;
struct Environment {
  JNIEnv* env = nullptr;
  bool attached = false;
  Environment() {
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
      attached = vm->AttachCurrentThread(&env, nullptr) == JNI_OK;
    }
  }
  ~Environment() { if (attached) vm->DetachCurrentThread(); }
};
std::string String(JNIEnv* env, jstring value) {
  if (!value) return {};
  const char* bytes = env->GetStringUTFChars(value, nullptr);
  std::string result = bytes ? bytes : "";
  if (bytes) env->ReleaseStringUTFChars(value, bytes);
  return result;
}
std::string ToHexBytes(const unsigned char* data, size_t len) {
  constexpr char kHex[] = "0123456789abcdef";
  std::string out(len * 2, '0');
  for (size_t i = 0; i < len; ++i) {
    out[2 * i] = kHex[data[i] >> 4];
    out[2 * i + 1] = kHex[data[i] & 15];
  }
  return out;
}
bool FromHexBytes(const std::string& hex, std::vector<unsigned char>& out) {
  if (hex.empty() || (hex.size() % 2) != 0) return false;
  out.resize(hex.size() / 2);
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  for (size_t i = 0; i < out.size(); ++i) {
    int hi = nib(hex[2 * i]), lo = nib(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<unsigned char>((hi << 4) | lo);
  }
  return true;
}
struct Session;
using android_controller::VideoPicture;
void RenderVideo(Session* s, VideoPicture picture);
struct CallbackContext {
  std::atomic<Session*> owner{nullptr};
  bool controller = false;
  std::atomic<int> last_signal_status{-1};
  CallbackContext(Session* s = nullptr, bool c = false)
      : owner(s), controller(c) {}
};

void ClearStandbyControllerForServer(const std::string& host, int port);
void SchedulePrewarmController(const std::string& host, int port,
                               const std::string& proxy,
                               const std::string& log_path,
                               const std::string& identity_login);

struct Session {
  jobject owner = nullptr;
  jmethodID event_method, audio_method, frame_method, cursor_method;
  mobile_controller::DirectConnection direct;
  MiniRtcPeerPtr* identity = nullptr;
  MiniRtcPeerPtr* controller = nullptr;
  CallbackContext identity_context{this, false};
  std::unique_ptr<CallbackContext> controller_ctx;
  std::string host, proxy, log_path, identity_login, controller_login, remote;
  std::unique_ptr<mobile_controller::DeviceTrustIdentity> trust;
  int port;
  std::atomic<bool> stopping{false};
  std::atomic<uint64_t> signal_generation{0};
  std::atomic<int> signal_status{-1};
  std::atomic<int> display{0};
  std::atomic<bool> surface_ready{false};
  std::atomic<bool> connected{false};
  std::atomic<int64_t> last_kf_req_ms{0};
  std::atomic<int64_t> last_host_kf_ms{0};
  std::atomic<uint64_t> video_generation{0};
  std::mutex render_mutex, cursor_mutex, unlock_mutex, clipboard_mutex, host_mutex;
  std::atomic<bool> host_enabled{false};
  std::atomic<bool> force_next_host_keyframe{false};
  std::string host_peer_id;
  std::string host_device_name = kAndroidDeviceName;
  int host_width = 576;
  int host_height = 1280;
  int host_nv12_w = 0;
  int host_nv12_h = 0;
  std::vector<uint8_t> host_nv12;
  web_clipboard::Assembler clipboard_assembler;
  web_clipboard::Assembler host_clipboard_assembler;

  void SendCachedHostFrameLocked(bool force_keyframe) {
    if (!identity || stopping || host_peer_id.empty() || host_nv12.empty() ||
        host_nv12_w <= 0 || host_nv12_h <= 0) {
      return;
    }
    const std::string stream_id = MakeDisplayStreamId(0);
    if (force_keyframe) {
      MiniRtcRequestVideoKeyFrame(identity, stream_id.c_str());
    }
    MiniRtcVideoFrame frame{};
    frame.data = reinterpret_cast<const char*>(host_nv12.data());
    frame.size = host_nv12.size();
    frame.width = static_cast<uint32_t>(host_nv12_w);
    frame.height = static_cast<uint32_t>(host_nv12_h);
    frame.captured_timestamp = MiniRtcGetSystemTimeMicros(identity);
    MiniRtcSendVideoFrame(identity, &frame, stream_id.c_str());
  }

  void SendHostInfo(const std::string& target_peer) {
    if (!identity || stopping || target_peer.empty()) return;
    std::string name;
    int w = 720, h = 1280;
    {
      std::lock_guard lock(host_mutex);
      name = host_device_name.empty() ? kAndroidDeviceName : host_device_name;
      w = host_width > 0 ? host_width : 720;
      h = host_height > 0 ? host_height : 1280;
    }
    std::vector<HostDisplay> displays;
    displays.push_back(HostDisplay{"Android", 0, 0, w, h});
    auto action = MakeHostInformation(name, displays, false, "1.6.0", HostPlatform::Android);
    action.i.supports_text_input = true;
    const std::string payload = action.to_json();
    FreeRemoteAction(action);
    MiniRtcSendReliableDataFrameToPeer(identity, payload.data(), payload.size(),
                                       kControlStream, target_peer.data(), target_peer.size());
  }
  std::optional<VideoPicture> early_picture;
  struct CachedUnlockChallenge {
    std::string pub_hex;
    std::string nonce_hex;
    bool lock_verified = false;
    std::chrono::steady_clock::time_point expires{};
  };
  std::string pending_unlock_secret;
  bool pending_unlock_require_verified = false;
  std::optional<CachedUnlockChallenge> cached_unlock_challenge;
  std::chrono::steady_clock::time_point last_auto_unlock_sent{};

  bool SealAndSendAutoUnlock(const std::string& secret,
                             const std::string& pub_hex,
                             const std::string& nonce_hex,
                             bool is_auto) {
    if (!controller || stopping || secret.empty()) return false;
    std::vector<unsigned char> pub_bytes;
    if (nonce_hex.size() != 32 || !FromHexBytes(pub_hex, pub_bytes) ||
        pub_bytes.size() != 32) {
      return false;
    }
    constexpr OSSL_HPKE_SUITE kSuite{
        OSSL_HPKE_KEM_ID_X25519, OSSL_HPKE_KDF_ID_HKDF_SHA256,
        OSSL_HPKE_AEAD_ID_AES_GCM_128};
    std::unique_ptr<OSSL_HPKE_CTX, decltype(&OSSL_HPKE_CTX_free)> hpke(
        OSSL_HPKE_CTX_new(OSSL_HPKE_MODE_BASE, kSuite, OSSL_HPKE_ROLE_SENDER,
                          nullptr, nullptr),
        OSSL_HPKE_CTX_free);
    std::array<unsigned char, 32> enc{};
    size_t enc_len = enc.size();
    size_t ct_len = OSSL_HPKE_get_ciphertext_size(kSuite, secret.size());
    std::vector<unsigned char> ct(ct_len);
    const std::string info = "yundesk.auto-unlock.v2:" + nonce_hex;
    if (!hpke ||
        OSSL_HPKE_encap(hpke.get(), enc.data(), &enc_len, pub_bytes.data(),
                        pub_bytes.size(),
                        reinterpret_cast<const unsigned char*>(info.data()),
                        info.size()) != 1 ||
        OSSL_HPKE_seal(hpke.get(), ct.data(), &ct_len, nullptr, 0,
                       reinterpret_cast<const unsigned char*>(secret.data()),
                       secret.size()) != 1) {
      return false;
    }
    ct.resize(ct_len);
    const std::string sealed = json{
        {"type", "yundesk_auto_unlock"},
        {"v", 2},
        {"auto", is_auto},
        {"nonce", nonce_hex},
        {"enc", ToHexBytes(enc.data(), enc_len)},
        {"ciphertext", ToHexBytes(ct.data(), ct.size())}}.dump();
    return MiniRtcSendReliableDataFrame(controller, sealed.data(),
                                        sealed.size(), kControlStream) == 0;
  }
  mobile_controller::MobileCursorPresentation cursor;
  RemoteCursorShape published_shape = RemoteCursorShape::default_cursor;

  std::shared_ptr<const CapturedCursorImage> published_bitmap;

  // Keep event submission ordered across RTC callbacks and local input.
  void PublishCursor() {
    const auto shape = cursor.Shape();
    const auto bitmap = cursor.Bitmap(shape);
    if (shape == published_shape && bitmap == published_bitmap) return;
    Environment scope;
    auto* env = scope.env;
    if (!env || stopping) return;
    jintArray colors = nullptr;
    if (bitmap) {
      std::vector<jint> argb(size_t(bitmap->width) * bitmap->height);
      for (size_t i = 0; i < argb.size(); ++i) {
        const auto* p = &bitmap->rgba[i * 4];
        argb[i] = static_cast<jint>((uint32_t(p[3]) << 24) | (uint32_t(p[0]) << 16) |
                                   (uint32_t(p[1]) << 8) | p[2]);
      }
      colors = env->NewIntArray(static_cast<jsize>(argb.size()));
      if (colors) env->SetIntArrayRegion(colors, 0, argb.size(), argb.data());
    }
    if (!env->ExceptionCheck())
      env->CallVoidMethod(owner, cursor_method, static_cast<jint>(shape), colors,
          bitmap ? static_cast<jint>(bitmap->width) : 0, bitmap ? static_cast<jint>(bitmap->height) : 0,
          bitmap ? bitmap->hotspot_x : 0, bitmap ? bitmap->hotspot_y : 0,
          bitmap ? cursor.DisplayScale(*bitmap) : 1.f);
    if (colors) env->DeleteLocalRef(colors);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return; }
    published_shape = shape;
    published_bitmap = bitmap;
  }
  void NotePointerInput() {
    std::lock_guard lock(cursor_mutex);
    cursor.NoteInput();
    PublishCursor();
  }
  ANativeWindow* window = nullptr;
  uint32_t width = 0, height = 0;
  uint64_t frame_id = 0;
  std::optional<VideoPicture> surface_picture;
  void DetachDecoderSurface() {
    if (surface_picture) surface_picture->RenderSurface(nullptr);
    surface_picture.reset();
  }
  mobile_controller::GameInput game;
  void GameEvent(int control, float x, float y, int binding) {
    game.Update(static_cast<mobile_controller::GameControl>(control), x, y, binding, game_pointer,
                [this](const RemoteAction& action) {
      Send(action.type == mouse ? kMouseStream : kKeyboardStream, action.to_json());
    });
  }
  std::set<int> pressed_keys;
  enum class ButtonState { up, absolute_down, relative_down };
  std::array<ButtonState, 3> buttons{};
  void TrackMouseButton(int flag, ButtonState down_state) {
    if (flag >= MouseFlag::left_down && flag <= MouseFlag::middle_up)
      buttons[(flag - 1) / 2] = (flag & 1) ? down_state : ButtonState::up;
  }
  mobile_controller::GamePointer game_pointer;
  android_controller::LatestFrameWorker<VideoPicture> renderer{
      [this](VideoPicture picture) { RenderVideo(this, std::move(picture)); }};
  std::atomic<bool> transfer_paused{false};
  android_controller::FileTransferSession files{
      [this](const char* stream, const char* data, size_t size) {
        return controller && !stopping
            ? MiniRtcSendReliableDataFrame(controller, data, size, stream) : -1;
      },
      [this](const std::string& name, double progress, bool sending, const std::string& path) {
        Event(10, {{"name", name}, {"progress", progress}, {"sending", sending}, {"path", path}});
      }};
  android_controller::FileTransferSession host_files{
      [this](const char* stream, const char* data, size_t size) {
        std::string peer;
        {
          std::lock_guard lock(host_mutex);
          peer = host_peer_id;
        }
        return (identity && !stopping && !peer.empty())
            ? MiniRtcSendReliableDataFrameToPeer(identity, data, size, stream,
                                                 peer.data(), peer.size())
            : -1;
      },
      [this](const std::string& name, double progress, bool sending, const std::string& path) {
        if (!sending) {
          Event(25, {{"name", name}, {"progress", progress}, {"path", path}});
        }
      }};

  void Event(int type, const char* data, size_t size) {
    const size_t max_bytes = (type == 6) ? kMaxInboundClipboardTextBytes : (1024 * 1024);
    if (stopping || size > max_bytes) return;
    Environment scope;
    if (!scope.env) return;
    jbyteArray bytes = scope.env->NewByteArray(static_cast<jsize>(size));
    if (!bytes) return;
    scope.env->SetByteArrayRegion(bytes, 0, size, reinterpret_cast<const jbyte*>(data));
    scope.env->CallVoidMethod(owner, event_method, type, bytes);
    scope.env->DeleteLocalRef(bytes);
    if (scope.env->ExceptionCheck()) scope.env->ExceptionClear();
  }
  void Event(int type, const json& value) {
    const std::string data = value.dump(-1, ' ', false, json::error_handler_t::replace); Event(type, data.data(), data.size());
  }
  void Send(const char* stream, const std::string& data) {
    if (controller && !stopping && !data.empty())
      MiniRtcSendReliableDataFrame(controller, data.data(), data.size(), stream);
  }
  void RequestKeyFrame(int64_t min_interval_ms) {
    if (!controller || stopping) return;
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    auto prev = last_kf_req_ms.load(std::memory_order_relaxed);
    if (min_interval_ms > 0 && now_ms - prev < min_interval_ms) return;
    if (!last_kf_req_ms.compare_exchange_strong(prev, now_ms, std::memory_order_relaxed)) {
      if (min_interval_ms > 0) return;
    }
    MiniRtcRequestVideoKeyFrame(controller, MakeDisplayStreamId(display.load()).c_str());
  }
  void Surface(JNIEnv* env, jobject surface) {
    std::optional<VideoPicture> replay;
    bool need_immediate_kf = false;
    {
      std::lock_guard<std::mutex> lock(render_mutex);
      const auto next_gen = ++video_generation;
      renderer.Clear();
      DetachDecoderSurface();
      if (window) ANativeWindow_release(window);
      window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
      surface_ready = window != nullptr;
      width = height = 0;
      if (window && early_picture) {
        replay = std::move(early_picture);
        early_picture.reset();
        replay->generation = next_gen;
      } else if (!window) {
        early_picture.reset();
      } else if (connected.load(std::memory_order_acquire)) {
        need_immediate_kf = true;
      }
    }
    if (replay) renderer.Submit(std::move(*replay));
    else if (need_immediate_kf) RequestKeyFrame(0);
  }
  ~Session() {
    // API calls and destruction share the Java RTC executor. Release any
    // delivered input even when queued Java key-up events were cancelled.
    if (controller) {
      GameEvent(static_cast<int>(mobile_controller::GameControl::reset), 0, 0, 0);
      for (int key : pressed_keys) {
        RemoteAction action{}; action.type = keyboard;
        action.k = {static_cast<size_t>(key), 0, false, key_up};
        Send(kKeyboardStream, action.to_json());
      }
      for (size_t button = 0; button < buttons.size(); ++button) {
        if (buttons[button] == ButtonState::up) continue;
        const auto flag = static_cast<MouseFlag>(MouseFlag::left_up + button * 2);
        if (buttons[button] == ButtonState::relative_down) {
          Send(kMouseStream, android_controller::RelativeMouseMessage(flag, 0, 0, 0));
        } else {
          RemoteAction action{};
          action.type = mouse;
          action.m = {game_pointer.x, game_pointer.y, 0, flag};
          Send(kMouseStream, action.to_json());
        }
      }
    }
    stopping = true;
    {
      std::lock_guard lock(unlock_mutex);
      if (!pending_unlock_secret.empty()) {
        OPENSSL_cleanse(pending_unlock_secret.data(), pending_unlock_secret.size());
        pending_unlock_secret.clear();
      }
      cached_unlock_challenge.reset();
    }
    {
      std::lock_guard lock(host_mutex);
      if (!host_nv12.empty()) {
        OPENSSL_cleanse(host_nv12.data(), host_nv12.size());
        host_nv12.clear();
        host_nv12.shrink_to_fit();
      }
      host_peer_id.clear();
    }
    renderer.Stop();
    if (controller) {
      if (controller_ctx) {
        controller_ctx->owner.store(nullptr, std::memory_order_release);
      }
      if (remote.find(':') != std::string::npos) direct.Stop();
      else MiniRtcLeaveConnection(controller, remote.c_str());
      MiniRtcDestroyPeer(&controller);
      controller_ctx.reset();
    }
    if (identity) {
      identity_context.owner.store(nullptr, std::memory_order_release);
      ClearStandbyControllerForServer(host, port);
      MiniRtcDestroyPeer(&identity);
    }
    Environment scope;
    Surface(scope.env, nullptr);
    if (scope.env) scope.env->DeleteGlobalRef(owner);
  }
};

void Signal(MiniRtcSignalStatus status, const char*, size_t, void* user) {
  auto* raw_ctx = static_cast<CallbackContext*>(user);
  if (!raw_ctx) return;
  if (raw_ctx->controller) {
    raw_ctx->last_signal_status.store(static_cast<int>(status),
                                      std::memory_order_release);
  }
  Session* owner = raw_ctx->owner.load(std::memory_order_acquire);
  if (!owner || owner->stopping) return;
  struct { Session* owner; bool controller; } stack_ctx{owner, raw_ctx->controller};
  auto* ctx = &stack_ctx;
  if (!ctx->controller && status == MiniRtcSignalStatus::MiniRtcSignalConnected &&
      !ctx->owner->stopping && ctx->owner->identity) {
    // Report after every identity login, including reconnects. The server
    // ignores client_info sent through the temporary C- controller peer.
    constexpr char info[] =
        R"({"type":"client_info","version":"android-native","platform":"android"})";
    MiniRtcSendSignalMessage(ctx->owner->identity, info, sizeof(info) - 1);
    SchedulePrewarmController(ctx->owner->host, ctx->owner->port,
                              ctx->owner->proxy, ctx->owner->log_path,
                              ctx->owner->identity_login);
  }
  if (!ctx->controller && ctx->owner->signal_status.exchange(status) != status)
    ++ctx->owner->signal_generation;
  const auto generation = ctx->owner->signal_generation.load();
  ctx->owner->Event(1, {{"controller", ctx->controller}, {"status", status}, {"generation", generation}});
}
void SignalMessage(const char* data, size_t size, void* user) {
  auto* raw_ctx = static_cast<CallbackContext*>(user);
  Session* owner = raw_ctx ? raw_ctx->owner.load(std::memory_order_acquire) : nullptr;
  if (!owner || owner->stopping || !data || !size || size > 1024 * 1024) return;
  struct { Session* owner; bool controller; } stack_ctx{owner, raw_ctx->controller};
  auto* ctx = &stack_ctx;
  const auto generation = ctx->owner->signal_generation.load();
  auto message = json::parse(data, data + size, nullptr, false);
  if (!message.is_object() || !message.contains("type") || !message["type"].is_string()) return;
  const auto type = message["type"].get<std::string>();
  if (ctx->controller) {
    if (type == "join_delivery" || message.value("error_code", "") == "REMOTE_UNRESPONSIVE")
      ctx->owner->Event(11, message);
    return;
  }
  if (type == "announcements" || type == "announcements_changed") ctx->owner->Event(8, data, size);
  else if (type == "presence" || type == "presence_update") {
    message["generation"] = generation;
    ctx->owner->Event(9, message);
  }
}
void Connection(MiniRtcConnectionStatus status, const char* remote_id, size_t remote_id_size, void* user) {
  auto* raw_ctx = static_cast<CallbackContext*>(user);
  Session* owner = raw_ctx ? raw_ctx->owner.load(std::memory_order_acquire) : nullptr;
  if (!owner || owner->stopping) return;
  struct { Session* owner; bool controller; } stack_ctx{owner, raw_ctx->controller};
  auto* ctx = &stack_ctx;
  if (ctx->controller) {
    if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      ctx->owner->connected = true;
      if (ctx->owner->surface_ready) ctx->owner->RequestKeyFrame(0);
    } else if (status != MiniRtcConnectionStatus::MiniRtcConnectionConnecting &&
               status != MiniRtcConnectionStatus::MiniRtcConnectionGathering) {
      ctx->owner->connected = false;
    }
    if (!ctx->owner->direct.Status(status)) ctx->owner->Event(2, {{"status", status}});
    return;
  }
  // Host mode (identity peer receiving incoming remote desktop connection)
  if (!ctx->owner->host_enabled) return;
  const std::string peer = (remote_id && remote_id_size) ? std::string(remote_id, remote_id_size) : std::string{};
  if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    ctx->owner->SendHostInfo(peer);
    ctx->owner->force_next_host_keyframe.store(true, std::memory_order_release);
    {
      std::lock_guard lock(ctx->owner->host_mutex);
      ctx->owner->host_peer_id = peer;
      ctx->owner->SendCachedHostFrameLocked(true);
    }
    ctx->owner->Event(20, {{"connected", true}, {"peer_id", peer}});
  } else if (status != MiniRtcConnectionStatus::MiniRtcConnectionConnecting &&
             status != MiniRtcConnectionStatus::MiniRtcConnectionGathering) {
    {
      std::lock_guard lock(ctx->owner->host_mutex);
      if (peer.empty() || ctx->owner->host_peer_id == peer) ctx->owner->host_peer_id.clear();
    }
    ctx->owner->host_files.CancelActive();
    ctx->owner->Event(20, {{"connected", false}, {"peer_id", peer}});
  }
}
void Network(const char* id, size_t size, MiniRtcTraversalMode mode,
             const MiniRtcNetTrafficStats* stats, const char*, size_t, void* user) {
  auto* raw_ctx = static_cast<CallbackContext*>(user);
  Session* owner = raw_ctx ? raw_ctx->owner.load(std::memory_order_acquire) : nullptr;
  if (!owner || owner->stopping) return;
  struct { Session* owner; bool controller; } stack_ctx{owner, raw_ctx->controller};
  auto* ctx = &stack_ctx;
  if (!ctx->controller && mode == MiniRtcTraversalUnknown && id && size) {
    const std::string provisioned(id, size);
    ctx->owner->Event(3, id, size);
    if (ctx->owner->signal_status.load() ==
        static_cast<int>(MiniRtcSignalStatus::MiniRtcSignalConnected)) {
      SchedulePrewarmController(ctx->owner->host, ctx->owner->port,
                                ctx->owner->proxy, ctx->owner->log_path,
                                provisioned);
    }
  } else if (ctx->controller && stats) {
    ctx->owner->Event(7, android_controller::NetworkReport(*stats, mode));
  }
}
void Data(const char* data, size_t size, const char* remote_id, size_t remote_id_size,
          const char* stream, size_t stream_size, void* user) {
  auto* raw_ctx = static_cast<CallbackContext*>(user);
  Session* owner = raw_ctx ? raw_ctx->owner.load(std::memory_order_acquire) : nullptr;
  if (!owner || owner->stopping || !data || !stream || size > kMaxClipboardBytes) return;
  struct { Session* owner; bool controller; } stack_ctx{owner, raw_ctx->controller};
  auto* ctx = &stack_ctx;
  const std::string name(stream, stream_size);
  if (!ctx->controller) {
    if (!ctx->owner->host_enabled) return;
    // Security gate: accept host input/file streams ONLY from the active authorized controller peer.
    {
      std::lock_guard lock(ctx->owner->host_mutex);
      if (ctx->owner->host_peer_id.empty()) return;
      if (remote_id && remote_id_size > 0 &&
          std::string_view(remote_id, remote_id_size) != ctx->owner->host_peer_id) {
        return;
      }
    }
    if (name == kFileStream) {
      ctx->owner->host_files.Receive(data, size);
      return;
    }
    if (name == kFileFeedbackStream) {
      ctx->owner->host_files.Ack(data, size);
      return;
    }
    if (name == kDataStream || name == kMouseStream || name == kKeyboardStream) {
      // Desktop controllers send absolute mouse moves/drags on kDataStream ("data"),
      // and clicks, wheel scrolls, keyboard events, and text_input on kKeyboardStream
      // ("keyboard") to preserve click-vs-modifier ordering, while mobile controllers
      // send pointer packets on kMouseStream ("mouse"). Route by payload content!
      if (size > 65536) return;
      auto j = json::parse(data, data + size, nullptr, false);
      if (j.is_object()) {
        if (j.contains("mouse")) {
          if (size <= 16384) ctx->owner->Event(21, data, size);
        } else if (j.contains("text") || j.contains("text_input")) {
          ctx->owner->Event(23, data, size);
        } else if (j.contains("keyboard")) {
          if (size <= 32768) ctx->owner->Event(22, data, size);
        }
      }
    } else if (name == kControlStream) {
      if (size > 65536) return;
      const std::string_view msg(data, size);
      if (msg.find("display_id") != std::string_view::npos ||
          msg.find("video_settings") != std::string_view::npos) {
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
        auto prev = ctx->owner->last_host_kf_ms.load(std::memory_order_relaxed);
        if (now_ms - prev >= 400 &&
            ctx->owner->last_host_kf_ms.compare_exchange_strong(prev, now_ms,
                                                                std::memory_order_relaxed)) {
          std::lock_guard lock(ctx->owner->host_mutex);
          ctx->owner->SendCachedHostFrameLocked(true);
        }
      }
      ctx->owner->Event(23, data, size);
    } else if (name == kClipboardStream) {
      constexpr std::string_view kImgPrefix = "\x01YUNDESK_IMG_PNG:";
      std::string assembled;
      if (size >= web_clipboard::kHeaderBytes &&
          web_clipboard::Read32(data) == web_clipboard::kText) {
        std::lock_guard lock(ctx->owner->clipboard_mutex);
        assembled = ctx->owner->host_clipboard_assembler.ReceiveText(
            std::string_view(data, size), kMaxInboundClipboardTextBytes);
        if (assembled.empty()) return;
      } else {
        {
          std::lock_guard lock(ctx->owner->clipboard_mutex);
          ctx->owner->host_clipboard_assembler.Cancel();
        }
        if (std::memchr(data, '\0', size) != nullptr) return;
        assembled.assign(data, size);
      }
      if (assembled.size() >= kImgPrefix.size() &&
          std::memcmp(assembled.data(), kImgPrefix.data(), kImgPrefix.size()) == 0) {
        // Inbound screenshot image via kClipboardStream is also delivered via SendClipboardImage on kFileStream;
        // ignore raw base64 prefix on text clipboard so "[图片]" or base64 never pollutes phone text clipboard.
        return;
      }
      ctx->owner->Event(24, assembled.data(), assembled.size());
    }
    return;
  }
  if (name == kFileStream) { ctx->owner->files.Receive(data, size); return; }
  if (name == kFileFeedbackStream) { ctx->owner->files.Ack(data, size); return; }
  if (name == kMouseStream || name == kCursorImageStream) {
    if (size > kMaxCursorImageBase64 + 1024) return;
    RemoteAction action{};
    if (action.from_json(std::string(data, size))) {
      if (action.type == ControlType::cursor_image) {
        std::lock_guard lock(ctx->owner->cursor_mutex);
        ctx->owner->cursor.Store(action.cursor_bitmap);
        ctx->owner->PublishCursor();
      } else if (name == kMouseStream && action.type == ControlType::cursor_state) {
        std::lock_guard lock(ctx->owner->cursor_mutex);
        if (ctx->owner->cursor.Observe(action.cs)) ctx->owner->PublishCursor();
      }
      FreeRemoteAction(action);
    }
    return;
  }
  if (name == kControlStream) {
    if (auto proof = ctx->owner->trust->ChallengeResponse(std::string_view(data, size),
            ctx->owner->controller_login.substr(2), kAndroidDeviceName)) {
      ctx->owner->Send(kControlStream, *proof);
      return;
    }
    auto fb = json::parse(data, data + size, nullptr, false);
    if (fb.is_object() && fb.contains("type") && fb["type"].is_string() &&
        fb["type"].get<std::string>() == "yundesk_terminal") {
      ctx->owner->Event(14, data, size);
      return;
    }
    if (fb.is_object() && fb.contains("type") && fb["type"].is_string() &&
        fb["type"].get<std::string>() == "file_browser") {
      const std::string op = (fb.contains("op") && fb["op"].is_string())
          ? fb["op"].get<std::string>() : std::string{};
      if (op == "prepare" && fb.contains("id")) {
        json reply{{"type", "file_browser"}, {"version", 1}, {"op", "reply"},
                   {"id", fb["id"]}, {"ok", true}};
        ctx->owner->Send(kControlStream, reply.dump());
        return;
      }
      ctx->owner->Event(12, data, size);
      return;
    }
    if (fb.is_object() && (fb.value("type", json{}) == "yundesk_display_orientation_status" ||
                           fb.value("type", json{}) == "yundesk_ime_status" ||
                           fb.value("type", json{}) == "yundesk_text_focus" ||
                           fb.value("type", json{}) == "yundesk_boot_status" ||
                           fb.value("type", json{}) == "yundesk_net_info" ||
                           fb.value("type", json{}) == "yundesk_wol_status" ||
                           fb.value("type", json{}) == "yundesk_lock_state")) {
      ctx->owner->Event(4, data, size);
      return;
    }
    if (android_controller::IsPhoneReply(fb)) {
      if (size <= android_controller::kMaxPhoneMessageBytes) ctx->owner->Event(4, data, size);
      return;
    }
    if (fb.is_object() && fb.value("type", json{}) == "yundesk_auto_unlock_skip") {
      std::lock_guard lock(ctx->owner->unlock_mutex);
      if (!ctx->owner->pending_unlock_secret.empty()) {
        OPENSSL_cleanse(ctx->owner->pending_unlock_secret.data(),
                        ctx->owner->pending_unlock_secret.size());
        ctx->owner->pending_unlock_secret.clear();
      }
      ctx->owner->pending_unlock_require_verified = false;
      return;
    }
    if (fb.is_object() && fb.value("type", json{}) == "yundesk_auto_unlock_challenge") {
      const std::string pub_hex = fb.value("pub", std::string{});
      const std::string nonce_hex = fb.value("nonce", std::string{});
      const bool lock_verified = fb.value("lock_verified", false);
      std::string secret;
      bool require_verified = false;
      bool skip_duplicate_auto = false;
      {
        std::lock_guard lock(ctx->owner->unlock_mutex);
        const auto now = std::chrono::steady_clock::now();
        if (ctx->owner->pending_unlock_secret.empty()) {
          if (nonce_hex.size() == 32 && pub_hex.size() == 64) {
            ctx->owner->cached_unlock_challenge = Session::CachedUnlockChallenge{
                pub_hex, nonce_hex, lock_verified,
                now + std::chrono::seconds(15)};
          }
          return;
        }
        secret.swap(ctx->owner->pending_unlock_secret);
        require_verified = ctx->owner->pending_unlock_require_verified;
        ctx->owner->pending_unlock_require_verified = false;
        ctx->owner->cached_unlock_challenge.reset();
        if (require_verified &&
            ctx->owner->last_auto_unlock_sent.time_since_epoch().count() != 0 &&
            (now - ctx->owner->last_auto_unlock_sent) <
                std::chrono::milliseconds(1500)) {
          skip_duplicate_auto = true;
        } else if (require_verified && lock_verified) {
          ctx->owner->last_auto_unlock_sent = now;
        }
      }
      struct CleanSecret {
        std::string& s;
        ~CleanSecret() {
          if (!s.empty()) OPENSSL_cleanse(s.data(), s.size());
        }
      } clean_secret{secret};
      if (secret.empty() || skip_duplicate_auto) return;
      if (require_verified && !lock_verified) {
        return;
      }
      ctx->owner->SealAndSendAutoUnlock(secret, pub_hex, nonce_hex,
                                        require_verified);
      return;
    }
    RemoteAction action{};
    if (action.from_json(std::string(data, size))) {
      if (action.type == ControlType::host_infomation) {
        std::lock_guard lock(ctx->owner->cursor_mutex);
        ctx->owner->cursor.platform = action.i.platform;
        ctx->owner->PublishCursor();
      }
      auto message = action.to_json();
      if (action.type != ControlType::host_infomation ||
          android_controller::CopyPhoneScreenVersion(fb, message))
        ctx->owner->Event(4, message.data(), message.size());
      FreeRemoteAction(action);
    }
  }
  if (name == kClipboardStream) {
    if (size > kMaxClipboardBytes) {
      std::lock_guard lock(ctx->owner->clipboard_mutex);
      ctx->owner->clipboard_assembler.Cancel();
      return;
    }
    constexpr std::string_view kImgPrefix = "\x01YUNDESK_IMG_PNG:";
    if (size >= web_clipboard::kHeaderBytes &&
        web_clipboard::Read32(data) == web_clipboard::kText) {
      std::string assembled;
      {
        std::lock_guard lock(ctx->owner->clipboard_mutex);
        assembled = ctx->owner->clipboard_assembler.ReceiveText(
            std::string_view(data, size), kMaxInboundClipboardTextBytes);
      }
      if (assembled.empty() ||
          (assembled.size() >= kImgPrefix.size() &&
           std::memcmp(assembled.data(), kImgPrefix.data(), kImgPrefix.size()) == 0)) {
        return;
      }
      ctx->owner->Event(6, assembled.data(), assembled.size());
    } else {
      {
        std::lock_guard lock(ctx->owner->clipboard_mutex);
        ctx->owner->clipboard_assembler.Cancel();
      }
      if (std::memchr(data, '\0', size) != nullptr) return;
      if (size >= kImgPrefix.size() &&
          std::memcmp(data, kImgPrefix.data(), kImgPrefix.size()) == 0) {
        return;
      }
      ctx->owner->Event(6, data, size);
    }
  }
}
void Audio(const char* data, size_t size, const char*, size_t,
           const char*, size_t, void* user) {
  auto* raw_ctx = static_cast<CallbackContext*>(user);
  auto* s = raw_ctx ? raw_ctx->owner.load(std::memory_order_acquire) : nullptr;
  if (!raw_ctx || !raw_ctx->controller || !s || s->stopping || !data || !size || size > 23040) return;
  Environment scope;
  if (!scope.env) return;
  auto bytes = scope.env->NewByteArray(size);
  if (!bytes) return;
  scope.env->SetByteArrayRegion(bytes, 0, size, reinterpret_cast<const jbyte*>(data));
  scope.env->CallVoidMethod(s->owner, s->audio_method, bytes);
  scope.env->DeleteLocalRef(bytes);
  if (scope.env->ExceptionCheck()) scope.env->ExceptionClear();
}
void Video(const MiniRtcVideoFrame* frame, const char*, size_t,
           const char* stream, size_t stream_size, void* user) {
  auto* raw_ctx = static_cast<CallbackContext*>(user);
  auto* s = raw_ctx ? raw_ctx->owner.load(std::memory_order_acquire) : nullptr;
  if (!raw_ctx || !raw_ctx->controller || !s || s->stopping) return;
  const auto generation = s->video_generation.load();
  if (!frame || !stream ||
      std::string(stream, stream_size) != MakeDisplayStreamId(s->display.load())) return;
  auto picture = VideoPicture::RetainOrCopy(*frame, generation);
  if (!picture) return;
  if (!s->surface_ready) {
    std::lock_guard<std::mutex> lock(s->render_mutex);
    if (!s->surface_ready) {
      // Retain only the single newest decoded frame (both MediaCodec Surface
      // tokens and CPU NV12) so an early keyframe arriving before TextureView
      // layout renders immediately when Surface attaches.
      s->early_picture = std::move(*picture);
      return;
    }
  }
  s->renderer.Submit(std::move(*picture));
}
void RenderVideo(Session* s, VideoPicture picture) {
  const auto w = picture.width, h = picture.height;
  std::lock_guard<std::mutex> lock(s->render_mutex);
  if (s->stopping || !s->window || picture.generation != s->video_generation) return;
  const bool size_changed = s->width != w || s->height != h;
  if (picture.IsSurface()) {
    if (picture.RenderSurface(s->window) != 0) {
      if (s->connected.load(std::memory_order_acquire) && s->width == 0) {
        s->RequestKeyFrame(0);
      }
      return;
    }
    // Keep a consumed token to detach the codec before Surface destruction,
    // monitor switching, or CPU rendering after a software fallback.
    s->surface_picture = picture;
  } else {
    const bool was_surface = s->surface_picture.has_value();
    s->DetachDecoderSurface();
    if ((size_changed || was_surface) &&
        ANativeWindow_setBuffersGeometry(s->window, w, h, WINDOW_FORMAT_RGBA_8888) != 0) return;
    ANativeWindow_Buffer buffer{};
    if (ANativeWindow_lock(s->window, &buffer, nullptr) != 0) return;
    const bool rendered = buffer.width == static_cast<int>(w) && buffer.height == static_cast<int>(h) &&
      libyuv::NV12ToABGR(picture.Y(), picture.YStride(), picture.UV(), picture.UVStride(),
                       static_cast<uint8_t*>(buffer.bits), buffer.stride * 4, w, h) == 0;
    if (ANativeWindow_unlockAndPost(s->window) != 0 || !rendered) return;
  }
  if (size_changed) {
    s->width = w; s->height = h;
    s->Event(5, {{"width", w}, {"height", h}, {"display_id", s->display.load()}});
  }
  // Measure through display submission, using MiniRTC's calibrated capture clock.
  const auto now = MiniRtcGetSystemTimeMicros(s->controller);
  const double latency = android_controller::VideoLatencyMilliseconds(
      picture.captured_us, picture.received_us, now);
  Environment scope;
  if (scope.env) {
    scope.env->CallVoidMethod(s->owner, s->frame_method, static_cast<jlong>(++s->frame_id), latency, static_cast<jint>(w), static_cast<jint>(h));
    if (scope.env->ExceptionCheck()) scope.env->ExceptionClear();
  }
}
MiniRtcParams Parameters(Session* s, bool controller) {
  MiniRtcParams p{};
  std::snprintf(p.signal_server_ip, sizeof(p.signal_server_ip), "%s", s->host.c_str());
  std::snprintf(p.log_path, sizeof(p.log_path), "%s", s->log_path.c_str());
  p.signal_server_port = s->port;
  p.hardware_acceleration = true;
  // MediaCodec returns retained Surface buffers; software fallback returns
  // pooled CPU NV12 with the same ownership contract.
  p.native_video_output = controller;
  p.turn_mode = MiniRtcTurnAutoUdpTcp;
  p.enable_srtp = true;
  p.video_content_type = MiniRtcVideoContentType::ScreenContent;
  const bool is_official =
      (s->host == "yundesk-pub.iyunci.cn" || s->host == "signal.iyunci.cn");
  p.video_quality = MiniRtcVideoQualityHigh;
  p.video_frame_rate = controller ? 60 : 45;
  p.video_degradation_preference =
      controller ? MiniRtcVideoDegradationPreference::MaintainResolution
                 : MiniRtcVideoDegradationPreference::Balanced;
  p.direct_start_bitrate_bps = 8000000;
  p.relay_start_bitrate_bps = is_official ? 2500000 : 4000000;
  p.on_signal_status = Signal; p.on_connection_status = Connection;
  p.on_signal_message = SignalMessage;
  p.on_net_status_report = Network; p.on_receive_data_buffer = Data;
  p.on_receive_video_frame = Video; p.on_receive_audio_buffer = Audio;
  p.user_id = (controller ? s->controller_login : s->identity_login).c_str();
  p.user_data = controller ? s->controller_ctx.get() : &s->identity_context;
  return p;
}

struct StandbyControllerSlot {
  std::mutex mutex;
  MiniRtcPeerPtr* peer = nullptr;
  std::unique_ptr<CallbackContext> ctx;
  std::string host;
  int port = 0;
  std::string proxy;
  std::string login;
  std::string log_path;
  bool building = false;
  uint64_t epoch = 0;

  ~StandbyControllerSlot() {
    if (ctx) ctx->owner.store(nullptr, std::memory_order_release);
    if (peer) MiniRtcDestroyPeer(&peer);
  }
};

StandbyControllerSlot& GlobalStandbyController() {
  static StandbyControllerSlot slot;
  return slot;
}

void RegisterControllerStreams(MiniRtcPeerPtr* peer) {
  MiniRtcAddAudioStream(peer, kAudioStream);
  MiniRtcAddDataStream(peer, kDataStream, false);
  for (const char* name : {kMouseStream, kKeyboardStream, kControlStream,
                           kCursorImageStream, kClipboardStream, kFileStream,
                           kFileFeedbackStream}) {
    MiniRtcAddDataStream(peer, name, true);
  }
}

void ClearStandbyControllerForServer(const std::string& host, int port) {
  MiniRtcPeerPtr* old_peer = nullptr;
  std::unique_ptr<CallbackContext> old_ctx;
  {
    auto& slot = GlobalStandbyController();
    std::lock_guard lock(slot.mutex);
    if (!host.empty() && (slot.host != host || slot.port != port) &&
        !slot.building && !slot.peer) {
      return;
    }
    ++slot.epoch;
    old_peer = slot.peer;
    slot.peer = nullptr;
    old_ctx = std::move(slot.ctx);
    slot.host.clear();
    slot.port = 0;
    slot.proxy.clear();
    slot.login.clear();
  }
  if (old_ctx) old_ctx->owner.store(nullptr, std::memory_order_release);
  if (old_peer) MiniRtcDestroyPeer(&old_peer);
}

void SchedulePrewarmController(const std::string& host, int port,
                               const std::string& proxy,
                               const std::string& log_path,
                               const std::string& identity_login) {
  const auto at = identity_login.find('@');
  const std::string base =
      at == std::string::npos ? identity_login : identity_login.substr(0, at);
  if (host.empty() || port <= 0 || base.empty()) return;
  const std::string desired_login = "C-" + base;
  uint64_t build_epoch = 0;
  {
    auto& slot = GlobalStandbyController();
    std::lock_guard lock(slot.mutex);
    if (slot.building) return;
    if (slot.peer && slot.ctx &&
        slot.host == host && slot.port == port &&
        slot.proxy == proxy && slot.login == desired_login) {
      const int st = slot.ctx->last_signal_status.load(std::memory_order_acquire);
      if (st != static_cast<int>(MiniRtcSignalStatus::MiniRtcSignalFailed) &&
          st != static_cast<int>(MiniRtcSignalStatus::MiniRtcSignalTlsCertError)) {
        return;
      }
    }
    slot.building = true;
    build_epoch = ++slot.epoch;
  }

  std::thread([host, port, proxy, log_path, desired_login, build_epoch]() {
    MiniRtcPeerPtr* stale_peer = nullptr;
    std::unique_ptr<CallbackContext> stale_ctx;
    {
      auto& slot = GlobalStandbyController();
      std::lock_guard lock(slot.mutex);
      stale_peer = slot.peer;
      slot.peer = nullptr;
      stale_ctx = std::move(slot.ctx);
    }
    if (stale_ctx) stale_ctx->owner.store(nullptr, std::memory_order_release);
    if (stale_peer) MiniRtcDestroyPeer(&stale_peer);

    auto ctx = std::make_unique<CallbackContext>(nullptr, true);
    MiniRtcParams p{};
    std::snprintf(p.signal_server_ip, sizeof(p.signal_server_ip), "%s",
                  host.c_str());
    std::snprintf(p.log_path, sizeof(p.log_path), "%s", log_path.c_str());
    p.signal_server_port = port;
    p.hardware_acceleration = true;
    p.native_video_output = true;
    p.turn_mode = MiniRtcTurnAutoUdpTcp;
    p.enable_srtp = true;
    p.video_content_type = MiniRtcVideoContentType::ScreenContent;
    const bool is_official =
        (host == "yundesk-pub.iyunci.cn" || host == "signal.iyunci.cn");
    p.video_quality = MiniRtcVideoQualityHigh;
    p.video_frame_rate = 60;
    p.video_degradation_preference =
        MiniRtcVideoDegradationPreference::MaintainResolution;
    p.direct_start_bitrate_bps = 8000000;
    p.relay_start_bitrate_bps = is_official ? 2500000 : 4000000;
    p.on_signal_status = Signal;
    p.on_connection_status = Connection;
    p.on_signal_message = SignalMessage;
    p.on_net_status_report = Network;
    p.on_receive_data_buffer = Data;
    p.on_receive_video_frame = Video;
    p.on_receive_audio_buffer = Audio;
    p.user_id = desired_login.c_str();
    p.user_data = ctx.get();

    MiniRtcPeerPtr* peer = MiniRtcCreatePeerWithSignalingProxy(
        &p, nullptr, MiniRtcVideoCodec::H264, proxy.c_str());
    bool ok = false;
    if (peer) {
      RegisterControllerStreams(peer);
      ok = (MiniRtcInit(peer) == 0);
    }
    if (!ok) {
      if (peer) MiniRtcDestroyPeer(&peer);
      auto& slot = GlobalStandbyController();
      std::lock_guard lock(slot.mutex);
      slot.building = false;
      return;
    }

    bool discard = false;
    {
      auto& slot = GlobalStandbyController();
      std::lock_guard lock(slot.mutex);
      slot.building = false;
      if (slot.epoch != build_epoch || slot.peer != nullptr) {
        discard = true;
      } else {
        slot.peer = peer;
        slot.ctx = std::move(ctx);
        slot.host = host;
        slot.port = port;
        slot.proxy = proxy;
        slot.login = desired_login;
        slot.log_path = log_path;
      }
    }
    if (discard) {
      ctx->owner.store(nullptr, std::memory_order_release);
      MiniRtcDestroyPeer(&peer);
    }
  }).detach();
}

Session* From(jlong handle) { return reinterpret_cast<Session*>(handle); }
} // namespace

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* java_vm, void*) {
  vm = java_vm;
  if (MiniRtcSetAndroidJavaVm(java_vm) != 0) return JNI_ERR;
  return JNI_VERSION_1_6;
}
#define JNI_METHOD(name) Java_cn_crossdesk_mobile_NativeSession_##name
extern "C" JNIEXPORT jstring JNICALL JNI_METHOD(nGenerateTrustKey)(JNIEnv* env, jclass) {
  try {
    auto seed = mobile_controller::DeviceTrustIdentity::GeneratePrivateKey();
    auto result = env->NewStringUTF(seed.c_str());
    mobile_controller::DeviceTrustIdentity::ClearSecret(seed);
    return result;
  } catch (const std::exception&) { return nullptr; }
}
extern "C" JNIEXPORT jstring JNICALL JNI_METHOD(nTrustInfo)(
    JNIEnv* env, jclass, jstring key, jstring device_id) {
  try {
    auto seed = String(env, key);
    // Clean the temporary JNI copy even when key validation fails.
    struct Clean { std::string& value; ~Clean() { mobile_controller::DeviceTrustIdentity::ClearSecret(value); } } clean{seed};
    mobile_controller::DeviceTrustIdentity trust(seed);
    const auto info = json{{"pairing", trust.PairingInfo(String(env, device_id), kAndroidDeviceName)},
                           {"fingerprint", trust.Fingerprint()}}.dump();
    return env->NewStringUTF(info.c_str());
  } catch (const std::exception&) { return nullptr; }
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nValidAppVersion)(
    JNIEnv* env, jclass, jstring version) {
  return version && env->GetStringUTFLength(version) < 64 &&
         crossdesk::IsValidAppVersion(String(env, version));
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nHasAppUpdate)(
    JNIEnv* env, jclass, jstring version, jbyteArray release_json) {
  if (!release_json) return false;
  const auto size = env->GetArrayLength(release_json);
  if (size <= 0 || size > 256 * 1024) return false;
  std::string data(size, '\0');
  env->GetByteArrayRegion(release_json, 0, size, reinterpret_cast<jbyte*>(data.data()));
  if (env->ExceptionCheck()) return false;
  const auto latest = crossdesk::ParseVersionInfoJSON(data);
  return latest && crossdesk::AvailableAppUpdate(String(env, version), *latest).has_value();
}
extern "C" JNIEXPORT jstring JNICALL JNI_METHOD(nCheckMobileUpdate)(
    JNIEnv* env, jclass, jstring version, jbyteArray release_json) {
  if (!version || !release_json) return nullptr;
  const auto size = env->GetArrayLength(release_json);
  if (size <= 0 || size > 256 * 1024) return nullptr;
  std::string data(size, '\0');
  env->GetByteArrayRegion(release_json, 0, size, reinterpret_cast<jbyte*>(data.data()));
  if (env->ExceptionCheck()) return nullptr;
  const auto result = crossdesk::CheckPlatformAppUpdate(
      String(env, version), data, "android-arm64");
  return result ? env->NewStringUTF(result->c_str()) : nullptr;
}
extern "C" JNIEXPORT jlong JNICALL JNI_METHOD(nCreate)(
    JNIEnv* env, jclass, jobject owner, jstring host, jint port, jstring identity,
    jstring log_path, jstring certificates, jstring trust_key, jboolean controller_only) {
  try {
    auto s = std::make_unique<Session>();
    s->owner = env->NewGlobalRef(owner);
    auto cls = env->GetObjectClass(owner);
    s->event_method = env->GetMethodID(cls, "onNativeEvent", "(I[B)V");
    s->cursor_method = env->GetMethodID(cls, "onNativeCursor", "(I[IIIIIF)V");
    s->audio_method = env->GetMethodID(cls, "onNativeAudio", "([B)V");
    s->frame_method = env->GetMethodID(cls, "onNativeVideoFrame", "(JDII)V");
    auto proxy_field = env->GetFieldID(cls, "signalingProxy", "Ljava/lang/String;");
    if (!proxy_field) return 0;
    auto proxy = static_cast<jstring>(env->GetObjectField(owner, proxy_field));
    if (!proxy || env->ExceptionCheck()) return 0;
    s->proxy = String(env, proxy);
    if (env->ExceptionCheck()) return 0;
    env->DeleteLocalRef(proxy);
    env->DeleteLocalRef(cls);
    s->host = String(env, host); s->port = port;
    s->identity_login = String(env, identity); s->log_path = String(env, log_path);
    auto seed = String(env, trust_key);
    struct Clean { std::string& value; ~Clean() { mobile_controller::DeviceTrustIdentity::ClearSecret(value); } } clean{seed};
    s->trust = std::make_unique<mobile_controller::DeviceTrustIdentity>(seed);
    // The bundle is exported from Android's default TrustManager, never the
    // build machine's certificate store. MiniRTC on Android explicitly
    // loads this path: OpenSSL's default loader ignores SSL_CERT_FILE in an
    // Android app process (AT_SECURE=1). Chain and hostname checks stay enabled.
    const auto bundle = String(env, certificates);
    // Always configure SSL_CERT_FILE when a trust bundle is provided so cross-server
    // controller sessions to TLS endpoints (e.g. yundesk-pub.iyunci.cn:443) work even
    // before the local identity peer has started.
    if (!bundle.empty()) {
      if (setenv("SSL_CERT_FILE", bundle.c_str(), 1) != 0 && !controller_only)
        throw std::runtime_error("Unable to configure Android trust bundle");
    } else if (!controller_only) {
      throw std::runtime_error("Unable to configure Android trust bundle");
    }
    // MiniRTC's diagnostic log includes login identities. Keep credentials
    // solely in Keystore-backed storage; do not persist its session logging.
    if (MiniRtcConfigureLogging(MiniRtcLogOff, nullptr, nullptr) != 0)
      throw std::runtime_error("Unable to configure MiniRTC logging");
    if (controller_only) return reinterpret_cast<jlong>(s.release());
    auto params = Parameters(s.get(), false);
    s->identity = MiniRtcCreatePeerWithSignalingProxy(&params, nullptr, MiniRtcVideoCodec::H264, s->proxy.c_str());
    if (s->identity) {
      MiniRtcAddVideoStream(s->identity, MakeDisplayStreamId(0).c_str());
      MiniRtcAddDataStream(s->identity, kDataStream, false);
      for (const char* name : {kMouseStream, kKeyboardStream, kControlStream,
                              kClipboardStream, kFileStream, kFileFeedbackStream}) {
        MiniRtcAddDataStream(s->identity, name, true);
      }
    }
    const auto announcement_cache = std::filesystem::path(s->log_path).parent_path() / "announcement_catalog";
    MiniRtcSetAnnouncementCacheDirectory(s->identity, announcement_cache.c_str());
    if (!s->identity || MiniRtcInit(s->identity) != 0) return 0;
    return reinterpret_cast<jlong>(s.release());
  } catch (const std::exception&) { return 0; }
}
extern "C" JNIEXPORT jstring JNICALL JNI_METHOD(normalizeProxy)(JNIEnv* env, jclass, jstring input) {
  const auto value = String(env, input);
  char url[MiniRtcSignalingProxyCapacity];
  if (MiniRtcNormalizeSignalingProxy(value.data(), value.size(), url, sizeof(url)) != 0) return nullptr;
  return env->NewStringUTF(url);
}
extern "C" JNIEXPORT jstring JNICALL JNI_METHOD(directEndpoint)(JNIEnv* env, jclass, jstring input) {
  auto endpoint = mobile_controller::DirectConnection::Endpoint(String(env, input));
  return env->NewStringUTF(endpoint.c_str());
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(isDomainEndpoint)(JNIEnv* env, jclass, jstring input) {
  return mobile_controller::DirectConnection::IsDomain(String(env, input));
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nConnect)(
    JNIEnv* env, jclass, jlong handle, jstring identity, jstring remote, jstring password, jstring expectedKey, jboolean saved) {
  auto* s = From(handle);
  if (!s || s->controller) return false;
  const std::string base_identity = String(env, identity);
  s->controller_login = "C-" + base_identity;
  s->remote = String(env, remote);
  const bool is_direct = s->remote.find(':') != std::string::npos;

  if (!is_direct) {
    MiniRtcPeerPtr* warm_peer = nullptr;
    std::unique_ptr<CallbackContext> warm_ctx;
    {
      auto& slot = GlobalStandbyController();
      std::lock_guard lock(slot.mutex);
      if (slot.peer && slot.ctx &&
          slot.host == s->host && slot.port == s->port &&
          slot.proxy == s->proxy && slot.login == s->controller_login) {
        const int st =
            slot.ctx->last_signal_status.load(std::memory_order_acquire);
        if (st != static_cast<int>(MiniRtcSignalStatus::MiniRtcSignalFailed) &&
            st != static_cast<int>(MiniRtcSignalStatus::MiniRtcSignalTlsCertError)) {
          warm_peer = slot.peer;
          slot.peer = nullptr;
          warm_ctx = std::move(slot.ctx);
          ++slot.epoch;
        }
      }
    }
    if (warm_peer && warm_ctx) {
      s->controller_ctx = std::move(warm_ctx);
      s->controller_ctx->owner.store(s, std::memory_order_release);
      s->controller = warm_peer;
      MiniRtcVerifySignal(s->controller);
      auto join = s->remote + "@" + String(env, password);
      const bool joined = MiniRtcJoinConnection(s->controller, join.c_str()) == 0;
      if (!join.empty()) OPENSSL_cleanse(join.data(), join.size());
      SchedulePrewarmController(s->host, s->port, s->proxy, s->log_path,
                                base_identity);
      return joined;
    }
  }

  s->controller_ctx = std::make_unique<CallbackContext>(s, true);
  auto params = Parameters(s, true);
  s->controller = MiniRtcCreatePeerWithSignalingProxy(&params, nullptr, MiniRtcVideoCodec::H264, s->proxy.c_str());
  if (!s->controller) {
    s->controller_ctx.reset();
    return false;
  }
  RegisterControllerStreams(s->controller);
  if (is_direct) {
    return s->direct.Start(s->controller, s->remote, String(env, password),
        String(env, expectedKey), saved, [s](MiniRtcConnectionStatus status, const std::string& detail) {
          s->Event(2, {{"status", status}, {"detail", detail}});
        });
  }
  if (MiniRtcInit(s->controller) != 0) return false;
  auto join = s->remote + "@" + String(env, password);
  const bool joined = MiniRtcJoinConnection(s->controller, join.c_str()) == 0;
  if (!join.empty()) OPENSSL_cleanse(join.data(), join.size());
  SchedulePrewarmController(s->host, s->port, s->proxy, s->log_path,
                            base_identity);
  return joined;
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nReady)(JNIEnv* env, jclass, jlong handle, jbyteArray preferences) {
  auto* s = From(handle); if (!s || !s->controller) return;
  auto action = MakeHostInformation(kAndroidDeviceName, {}, true, "1.6.0", HostPlatform::Android);
  action.i.supports_video_codec_status = true;
  action.i.supports_cursor_image = true;
  action.i.supports_chunked_clipboard_text = true;
  if (preferences && env->GetArrayLength(preferences) <= 65536) {
    std::string bytes(env->GetArrayLength(preferences), '\0');
    env->GetByteArrayRegion(preferences, 0, bytes.size(), reinterpret_cast<jbyte*>(bytes.data()));
    if (!env->ExceptionCheck())
      ParseDisplayResolutionPreferences(bytes, action.preferred_display_resolutions);
  }
  s->Send(kControlStream, mobile_controller::DeviceTrustIdentity::Advertise(action.to_json()));
  FreeRemoteAction(action);
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nTouch)(
    JNIEnv* env, jclass, jlong handle, jint display, jfloatArray values, jboolean pen) {
  auto* session = From(handle);
  if (!session || !values) return;
  const int count = env->GetArrayLength(values);
  float points[4 * kMaxTouchContacts];
  const int stride = pen ? 8 : 4;
  if ((pen && count != stride) || count % stride || count > 4 * kMaxTouchContacts) return;
  env->GetFloatArrayRegion(values, 0, count, points);
  RemoteAction frame{};
  frame.type = touch_frame;
  frame.touch_display = display;
  for (int i = 0; i < count; i += stride) {
    TouchContact p{int(points[i]), TouchPhase(int(points[i+1])), points[i+2], points[i+3]};
    if (pen) p.pen = PenSample{points[i+4], int(points[i+5]), int(points[i+6]), int(points[i+7])};
    frame.contacts.push_back(p);
  }
  session->Send(kMouseStream, frame.to_json());
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nPointer)(
    JNIEnv*, jclass, jlong handle, jfloat x, jfloat y, jint flag, jint wheel) {
  auto* s = From(handle); if (!s || flag < 0 || flag > 8) return;
  RemoteAction action{}; action.type = mouse;
  action.m = {std::clamp(x, 0.f, 1.f), std::clamp(y, 0.f, 1.f), wheel, static_cast<MouseFlag>(flag)};
  s->game_pointer.x = action.m.x; s->game_pointer.y = action.m.y;
  s->NotePointerInput();
  s->TrackMouseButton(flag, Session::ButtonState::absolute_down);
  s->Send(kMouseStream, action.to_json());
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nPointerWheelDelta)(
    JNIEnv*, jclass, jlong handle, jfloat x, jfloat y, jint flag, jint wheel_delta) {
  auto* s = From(handle); if (!s || (flag != 7 && flag != 8) || wheel_delta == 0) return;
  RemoteAction action{}; action.type = mouse;
  action.m = {std::clamp(x, 0.f, 1.f), std::clamp(y, 0.f, 1.f), 0,
              static_cast<MouseFlag>(flag), false, 0, 0,
              std::clamp<int>(wheel_delta, -3600, 3600)};
  s->game_pointer.x = action.m.x; s->game_pointer.y = action.m.y;
  s->NotePointerInput();
  s->Send(kMouseStream, action.to_json());
}
extern "C" JNIEXPORT jstring JNICALL JNI_METHOD(gameLayout)(JNIEnv* env, jclass, jbyteArray request) {
  if (!request || env->GetArrayLength(request) > 1024 * 1024) return nullptr;
  std::string bytes(env->GetArrayLength(request), '\0');
  env->GetByteArrayRegion(request, 0, bytes.size(), reinterpret_cast<jbyte*>(bytes.data()));
  return env->NewStringUTF(mobile_controller::UpdateGameLayout(bytes).c_str());
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nGameInput)(
    JNIEnv*, jclass, jlong handle, jint control, jfloat x, jfloat y, jint binding, jboolean relative) {
  if (auto* s = From(handle)) {
    s->game_pointer.relative = relative;
    s->GameEvent(control, x, y, binding);
  }
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nPointerRelative)(
    JNIEnv*, jclass, jlong handle, jint flag, jfloat dx, jfloat dy, jint wheel) {
  auto* s = From(handle); if (!s) return;
  const std::string message = android_controller::RelativeMouseMessage(flag, dx, dy, wheel);
  if (message.empty()) return;
  s->NotePointerInput();
  s->TrackMouseButton(flag, Session::ButtonState::relative_down);
  s->Send(kMouseStream, message);
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nKey)(JNIEnv*, jclass, jlong handle, jint key, jboolean down) {
  auto* s = From(handle); if (!s) return;
  RemoteAction action{}; action.type = keyboard;
  action.k = {static_cast<size_t>(key), 0, false, down ? key_down : key_up};
  if (down) s->pressed_keys.insert(key); else s->pressed_keys.erase(key);
  s->Send(kKeyboardStream, action.to_json());
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nText)(JNIEnv* env, jclass, jlong handle, jbyteArray bytes) {
  auto* s = From(handle); if (!s || !bytes) return;
  const auto size = env->GetArrayLength(bytes);
  if (size <= 0 || static_cast<size_t>(size) > kMaxTextInputBytes) return;
  RemoteAction action{}; action.type = text_input;
  action.text.resize(size);
  env->GetByteArrayRegion(bytes, 0, size, reinterpret_cast<jbyte*>(action.text.data()));
  if (env->ExceptionCheck() || action.text.find('\0') != std::string::npos) return;
  // Java supplies standard UTF-8, including supplementary Unicode characters.
  s->Send(kKeyboardStream, action.to_json());
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nSessionChat)(
    JNIEnv* env, jclass, jlong handle, jbyteArray json_bytes) {
  auto* s = From(handle);
  if (!s || !json_bytes) return JNI_FALSE;
  const auto size = env->GetArrayLength(json_bytes);
  if (size <= 0 || size > 196608) return JNI_FALSE;
  std::string raw(static_cast<size_t>(size), '\0');
  env->GetByteArrayRegion(json_bytes, 0, size, reinterpret_cast<jbyte*>(raw.data()));
  if (env->ExceptionCheck()) return JNI_FALSE;
  RemoteAction action{};
  if (!action.from_json(raw) || action.type != ControlType::session_chat) return JNI_FALSE;
  s->Send(kControlStream, action.to_json());
  return JNI_TRUE;
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nControl)(
    JNIEnv*, jclass, jlong handle, jint type, jint value) {
  auto* s = From(handle); if (!s) return;
  RemoteAction action{};
  if (type == display_id && value >= 0 && value < 8) {
    bool changed = false;
    bool need_kf = false;
    {
      std::lock_guard<std::mutex> lock(s->render_mutex);
      changed = (s->display.load() != value);
      if (changed) {
        s->display = value;
        ++s->video_generation;
        s->renderer.Clear();
        s->DetachDecoderSurface();
        s->width = s->height = 0;
        s->last_kf_req_ms.store(0, std::memory_order_relaxed);
      }
      need_kf = changed || s->width == 0;
    }
    action.type = display_id; action.d = value;
    s->Send(kControlStream, action.to_json());
    if (need_kf && s->controller && !s->stopping) {
      MiniRtcRequestVideoKeyFrame(s->controller, MakeDisplayStreamId(value).c_str());
    }
    return;
  } else if (type == audio_capture) {
    action.type = audio_capture; action.a = value != 0;
  } else return;
  s->Send(kControlStream, action.to_json());
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nVideoSettings)(
    JNIEnv*, jclass, jlong handle, jint quality, jint rate, jint preference, jlong request_id) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || request_id < 0 || request_id > UINT32_MAX) return false;
  const auto data = android_controller::VideoSettingsMessage(quality, rate, preference, static_cast<uint32_t>(request_id));
  if (data.empty()) return false;
  return MiniRtcSendReliableDataFrame(s->controller, data.data(), data.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nDisplayResolution)(
    JNIEnv* env, jclass, jlong handle, jint display_id, jstring display_key,
    jint width, jint height, jlong request_id) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || request_id <= 0 || request_id > UINT32_MAX) return false;
  const auto data = mobile_controller::DisplayResolutionMessage(
      display_id, String(env, display_key), width, height, static_cast<uint32_t>(request_id));
  return !data.empty() && MiniRtcSendReliableDataFrame(
      s->controller, data.data(), data.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nToggleRemoteDisplayOrientation)(
    JNIEnv*, jclass, jlong handle, jint display_id) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || display_id < 0 || display_id >= 8) return false;
  const std::string data = json{
      {"type", "yundesk_display_orientation"},
      {"display_id", display_id},
      {"mode", "toggle"}}.dump();
  return MiniRtcSendReliableDataFrame(
      s->controller, data.data(), data.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nAutoUnlock)(
    JNIEnv* env, jclass, jlong handle, jbyteArray password, jboolean require_verified) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || !password) return false;
  const auto size = env->GetArrayLength(password);
  if (size <= 0 || size > 256) return false;
  std::string pwd(size, '\0');
  struct CleanPwd {
    std::string& v;
    ~CleanPwd() {
      if (!v.empty()) OPENSSL_cleanse(v.data(), v.size());
    }
  } clean_pwd{pwd};
  env->GetByteArrayRegion(password, 0, size, reinterpret_cast<jbyte*>(pwd.data()));
  if (env->ExceptionCheck() || pwd.find('\0') != std::string::npos) return false;
  const bool is_auto = (require_verified == JNI_TRUE);
  std::optional<Session::CachedUnlockChallenge> immediate_challenge;
  {
    std::lock_guard lock(s->unlock_mutex);
    const auto now = std::chrono::steady_clock::now();
    if (is_auto &&
        s->last_auto_unlock_sent.time_since_epoch().count() != 0 &&
        (now - s->last_auto_unlock_sent) < std::chrono::milliseconds(1500)) {
      return true;
    }
    if (s->cached_unlock_challenge &&
        s->cached_unlock_challenge->expires > now &&
        (!is_auto || s->cached_unlock_challenge->lock_verified)) {
      immediate_challenge = std::move(s->cached_unlock_challenge);
      s->cached_unlock_challenge.reset();
      if (is_auto) {
        s->last_auto_unlock_sent = now;
      }
    } else {
      s->cached_unlock_challenge.reset();
      if (!s->pending_unlock_secret.empty()) {
        OPENSSL_cleanse(s->pending_unlock_secret.data(),
                        s->pending_unlock_secret.size());
      }
      s->pending_unlock_secret = pwd;
      s->pending_unlock_require_verified = is_auto;
    }
  }
  if (immediate_challenge) {
    return s->SealAndSendAutoUnlock(pwd, immediate_challenge->pub_hex,
                                    immediate_challenge->nonce_hex, is_auto);
  }
  const std::string req = json{{"type", "yundesk_auto_unlock_req"}}.dump();
  return MiniRtcSendReliableDataFrame(
      s->controller, req.data(), req.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nVerifyEd25519)(
    JNIEnv* env, jclass, jbyteArray payload, jstring sig_hex, jstring pub_key_hex) {
  if (!payload || !sig_hex || !pub_key_hex) return false;
  const auto len = env->GetArrayLength(payload);
  if (len <= 0 || len > 65536) return false;
  std::vector<unsigned char> msg(static_cast<size_t>(len));
  env->GetByteArrayRegion(payload, 0, len, reinterpret_cast<jbyte*>(msg.data()));
  if (env->ExceptionCheck()) return false;
  std::vector<unsigned char> sig, pub;
  if (!FromHexBytes(String(env, sig_hex), sig) || sig.size() != 64 ||
      !FromHexBytes(String(env, pub_key_hex), pub) || pub.size() != 32) {
    return false;
  }
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, pub.data(), pub.size()),
      EVP_PKEY_free);
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(
      EVP_MD_CTX_new(), EVP_MD_CTX_free);
  if (!key || !ctx) return false;
  return EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
         EVP_DigestVerify(ctx.get(), sig.data(), sig.size(), msg.data(), msg.size()) == 1;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nSecureAttention)(JNIEnv*, jclass, jlong handle) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping) return false;
  const auto data = android_controller::SecureAttentionMessage();
  return MiniRtcSendReliableDataFrame(s->controller, data.data(), data.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nPrivacy)(
    JNIEnv*, jclass, jlong handle, jint flag, jboolean block_input) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping) return false;
  const auto data = android_controller::PrivacyMessage(flag, block_input);
  return !data.empty() &&
      MiniRtcSendReliableDataFrame(s->controller, data.data(), data.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nFileDirectory)(JNIEnv* env, jclass, jlong handle, jstring directory) {
  auto* s = From(handle);
  if (s) {
    const auto dir = String(env, directory);
    s->files.SetDirectory(dir);
    s->host_files.SetDirectory(dir);
  }
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nSendFile)(JNIEnv* env, jclass, jlong handle, jstring path, jbyteArray name) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || !name) return false;
  const auto size = env->GetArrayLength(name);
  if (!size || size > UINT16_MAX) return false;
  std::string label(size, '\0');
  env->GetByteArrayRegion(name, 0, size, reinterpret_cast<jbyte*>(label.data()));
  s->transfer_paused.store(false, std::memory_order_release);
  return !env->ExceptionCheck() && s->files.Start(String(env, path), label);
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nPumpFiles)(JNIEnv*, jclass, jlong handle) {
  auto* s = From(handle);
  if (!s || s->stopping) return false;
  if (s->transfer_paused.load(std::memory_order_acquire)) {
    s->files.KeepAlive();
    return s->files.Sending();
  }
  for (int i = 0; i < 24 && s->files.Pump(); ++i) {}
  return s->files.Sending();
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nSetTransferPaused)(JNIEnv*, jclass, jlong handle, jboolean paused) {
  auto* s = From(handle);
  if (s && !s->stopping) s->transfer_paused.store(paused == JNI_TRUE, std::memory_order_release);
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nCancelTransfers)(JNIEnv*, jclass, jlong handle) {
  auto* s = From(handle);
  if (!s || s->stopping) return;
  s->transfer_paused.store(false, std::memory_order_release);
  s->files.CancelActive();
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nFileBrowserList)(
    JNIEnv* env, jclass, jlong handle, jint req_id, jstring path) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping) return false;
  const std::string payload = json{
      {"type", "file_browser"}, {"version", 1}, {"id", req_id},
      {"op", "list"}, {"path", path ? String(env, path) : std::string{}}}.dump();
  return MiniRtcSendReliableDataFrame(s->controller, payload.data(), payload.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nFileBrowserDownload)(
    JNIEnv* env, jclass, jlong handle, jint req_id, jstring path) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || !path) return false;
  const std::string p = String(env, path);
  if (p.empty()) return false;
  const std::string payload = json{
      {"type", "file_browser"}, {"version", 1}, {"id", req_id},
      {"op", "copy"}, {"paths", json::array({p})}, {"destination", "/mobile"}}.dump();
  return MiniRtcSendReliableDataFrame(s->controller, payload.data(), payload.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nTerminalSend)(
    JNIEnv* env, jclass, jlong handle, jstring payload_jstr) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || !payload_jstr) return false;
  const std::string payload = String(env, payload_jstr);
  if (payload.empty() || payload.size() > 32768) return false;
  return MiniRtcSendReliableDataFrame(s->controller, payload.data(), payload.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nPhoneMessage)(
    JNIEnv* env, jclass, jlong handle, jbyteArray data) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || !data) return false;
  const auto size = env->GetArrayLength(data);
  if (size <= 0 || static_cast<size_t>(size) > android_controller::kMaxPhoneMessageBytes) return false;
  std::string bytes(size, '\0');
  env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte*>(bytes.data()));
  if (env->ExceptionCheck() || !android_controller::IsPhoneRequest(bytes)) return false;
  return MiniRtcSendReliableDataFrame(s->controller, bytes.data(), bytes.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nDisplayMerge)(
    JNIEnv*, jclass, jlong handle, jboolean merged) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping) return false;
  const std::string payload =
      json{{"type", "yundesk_display_merge"}, {"merged", static_cast<bool>(merged)}}.dump();
  return MiniRtcSendReliableDataFrame(s->controller, payload.data(), payload.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nPauseMediaForHeadless)(
    JNIEnv*, jclass, jlong handle) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping) return false;
  const std::string payload = json{
      {"type", "deskhub_preview"},
      {"version", 2},
      {"request_id", 1},
      {"fps", 0},
      {"width", 320},
      {"height", 180},
      {"quality", 0},
      {"audio", false}}.dump();
  return MiniRtcSendReliableDataFrame(s->controller, payload.data(), payload.size(), kControlStream) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nAnnouncementRequest)(
    JNIEnv* env, jclass, jlong handle, jbyteArray data) {
  auto* s = From(handle);
  if (!s || !s->identity || s->stopping || !data) return false;
  const auto size = env->GetArrayLength(data);
  if (size <= 0 || size > 4096) return false;
  std::string bytes(size, '\0');
  env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte*>(bytes.data()));
  if (env->ExceptionCheck()) return false;
  auto message = json::parse(bytes, nullptr, false);
  if (!message.is_object() || !message.contains("type") ||
      !message["type"].is_string() || message["type"] != "announcements_list") return false;
  return MiniRtcSendSignalMessage(s->identity, bytes.data(), bytes.size()) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nPresenceRequest)(
    JNIEnv* env, jclass, jlong handle, jbyteArray data) {
  auto* s = From(handle);
  if (!s || !s->identity || s->stopping || !data) return false;
  const auto size = env->GetArrayLength(data);
  if (size <= 0 || size > 4096) return false;
  std::string bytes(size, '\0');
  env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte*>(bytes.data()));
  if (env->ExceptionCheck()) return false;
  auto message = json::parse(bytes, nullptr, false);
  if (!message.is_object() || !message.contains("type") || !message["type"].is_string() ||
      message["type"] != "recent_connections_presence" ||
      !message.contains("user_id") || !message["user_id"].is_string() ||
      !message.contains("devices") || !message["devices"].is_array() ||
      !message.contains("subscribe") || message["subscribe"] != true) return false;
  return MiniRtcSendSignalMessage(s->identity, bytes.data(), bytes.size()) == 0;
}
extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nClipboard)(
    JNIEnv* env, jclass, jlong handle, jbyteArray data) {
  auto* s = From(handle);
  if (!s || !s->controller || s->stopping || !data) return false;
  const auto size = env->GetArrayLength(data);
  if (size <= 0 || static_cast<size_t>(size) > kMaxMobileClipboardTextBytes) return false;
  std::string bytes(size, '\0');
  env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte*>(bytes.data()));
  if (env->ExceptionCheck() || bytes.find('\0') != std::string::npos) return false;
  const auto id = s->remote.find(':') == std::string::npos ? s->remote : s->direct.RemotePeerId();
  if (id.empty()) return false;
  if (bytes.size() <= web_clipboard::kChunkBytes) {
    return MiniRtcSendReliableDataFrameToPeer(
        s->controller, bytes.data(), bytes.size(), kClipboardStream, id.data(), id.size()) == 0;
  }
  return web_clipboard::SendText(
      bytes, 0, web_clipboard::kHeaderBytes + web_clipboard::kChunkBytes,
      [&](const std::string& frame) {
        return !s->stopping && s->controller &&
               MiniRtcSendReliableDataFrameToPeer(
                   s->controller, frame.data(), frame.size(), kClipboardStream,
                   id.data(), id.size()) == 0;
      },
      kMaxMobileClipboardTextBytes);
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nSurface)(JNIEnv* env, jclass, jlong handle, jobject surface) {
  if (auto* s = From(handle)) {
    s->Surface(env, surface);
    if (surface && s->controller && !s->stopping)
      s->RequestKeyFrame(0);
  }
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nRequestKeyFrame)(JNIEnv*, jclass, jlong handle) {
  if (auto* s = From(handle)) s->RequestKeyFrame(150);
}
extern "C" JNIEXPORT void JNICALL JNI_METHOD(nVerifySignaling)(JNIEnv*, jclass, jlong handle, jboolean after_background) {
  auto* session = From(handle);
  const auto verify = after_background ? MiniRtcResumeSignal : MiniRtcVerifySignal;
  if (session->identity) verify(session->identity);
  if (session->controller && session->remote.find(':') == std::string::npos)
    verify(session->controller);
}

extern "C" JNIEXPORT jboolean JNICALL JNI_METHOD(nSendHostClipboard)(
    JNIEnv* env, jclass, jlong handle, jbyteArray data) {
  auto* s = From(handle);
  if (!s || !s->identity || !s->host_enabled || s->stopping || !data) return false;
  const auto size = env->GetArrayLength(data);
  if (size <= 0 || static_cast<size_t>(size) > kMaxMobileClipboardTextBytes) return false;
  std::string bytes(size, '\0');
  env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte*>(bytes.data()));
  if (env->ExceptionCheck() || bytes.find('\0') != std::string::npos) return false;
  std::string peer;
  {
    std::lock_guard lock(s->host_mutex);
    peer = s->host_peer_id;
  }
  if (peer.empty()) return false;
  if (bytes.size() <= web_clipboard::kChunkBytes) {
    return MiniRtcSendReliableDataFrameToPeer(
               s->identity, bytes.data(), bytes.size(), kClipboardStream,
               peer.data(), peer.size()) == 0;
  }
  return web_clipboard::SendText(
      bytes, 0, web_clipboard::kHeaderBytes + web_clipboard::kChunkBytes,
      [&](const std::string& frame) {
        return !s->stopping && s->identity &&
               MiniRtcSendReliableDataFrameToPeer(
                   s->identity, frame.data(), frame.size(), kClipboardStream,
                   peer.data(), peer.size()) == 0;
      },
      kMaxMobileClipboardTextBytes);
}

extern "C" JNIEXPORT void JNICALL JNI_METHOD(nSetHostMode)(
    JNIEnv* env, jclass, jlong handle, jboolean enabled, jint width, jint height, jstring device_name) {
  auto* s = From(handle);
  if (!s || s->stopping) return;
  std::string peer;
  {
    std::lock_guard lock(s->host_mutex);
    if (width > 0) s->host_width = width;
    if (height > 0) s->host_height = height;
    if (device_name) {
      auto n = String(env, device_name);
      if (!n.empty()) s->host_device_name = std::move(n);
    }
    peer = s->host_peer_id;
    if (!enabled) {
      s->host_peer_id.clear();
      if (!s->host_nv12.empty()) {
        OPENSSL_cleanse(s->host_nv12.data(), s->host_nv12.size());
        s->host_nv12.clear();
        s->host_nv12.shrink_to_fit();
      }
      s->host_nv12_w = 0;
      s->host_nv12_h = 0;
    }
  }
  s->host_enabled = enabled;
  if (!enabled) {
    s->host_files.CancelActive();
    if (s->identity && !peer.empty()) {
      MiniRtcLeaveConnection(s->identity, peer.c_str());
    }
  } else if (!peer.empty()) {
    s->SendHostInfo(peer);
    std::lock_guard lock(s->host_mutex);
    s->SendCachedHostFrameLocked(true);
  }
}

extern "C" JNIEXPORT void JNICALL JNI_METHOD(nSendHostVideoRgba)(
    JNIEnv* env, jclass, jlong handle, jobject rgba_buffer, jint width, jint height, jint row_stride) {
  auto* s = From(handle);
  if (!s || !s->identity || !s->host_enabled || s->stopping || !rgba_buffer) return;
  auto* src = static_cast<const uint8_t*>(env->GetDirectBufferAddress(rgba_buffer));
  const jlong capacity = env->GetDirectBufferCapacity(rgba_buffer);
  const int w = width & ~1;
  const int h = height & ~1;
  if (!src || w <= 0 || h <= 0 || row_stride < w * 4 || capacity < static_cast<jlong>(row_stride) * h) return;

  std::lock_guard lock(s->host_mutex);
  const size_t nv12_size = static_cast<size_t>(w) * static_cast<size_t>(h) * 3 / 2;
  if (s->host_nv12.size() != nv12_size) s->host_nv12.resize(nv12_size);
  uint8_t* y_plane = s->host_nv12.data();
  uint8_t* uv_plane = y_plane + static_cast<size_t>(w) * static_cast<size_t>(h);
  if (libyuv::ABGRToNV12(src, row_stride, y_plane, w, uv_plane, w, w, h) != 0) return;
  s->host_nv12_w = w;
  s->host_nv12_h = h;
  if (s->host_peer_id.empty()) return;

  const bool force_kf = s->force_next_host_keyframe.exchange(false, std::memory_order_acq_rel);
  s->SendCachedHostFrameLocked(force_kf);
}

extern "C" JNIEXPORT void JNICALL JNI_METHOD(nResendCachedHostFrame)(
    JNIEnv*, jclass, jlong handle) {
  auto* s = From(handle);
  if (!s || !s->identity || !s->host_enabled || s->stopping) return;
  std::lock_guard lock(s->host_mutex);
  if (s->host_peer_id.empty()) return;
  const bool force_kf = s->force_next_host_keyframe.exchange(false, std::memory_order_acq_rel);
  s->SendCachedHostFrameLocked(force_kf);
}

extern "C" JNIEXPORT void JNICALL JNI_METHOD(nNotifyHostHint)(
    JNIEnv* env, jclass, jlong handle, jstring message) {
  auto* s = From(handle);
  if (!s || !s->identity || !s->host_enabled || s->stopping || !message) return;
  const std::string msg = String(env, message);
  if (msg.empty() || msg.size() > 120) return;
  std::string peer;
  {
    std::lock_guard lock(s->host_mutex);
    peer = s->host_peer_id;
  }
  if (peer.empty()) return;
  const std::string payload = json{{"type", "yundesk_ime_status"}, {"name", msg}}.dump();
  MiniRtcSendReliableDataFrameToPeer(s->identity, payload.data(), payload.size(),
                                     kControlStream, peer.data(), peer.size());
}

extern "C" JNIEXPORT void JNICALL JNI_METHOD(nDestroy)(JNIEnv*, jclass, jlong handle) { delete From(handle); }

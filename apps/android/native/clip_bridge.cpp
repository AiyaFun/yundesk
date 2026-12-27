// The clipboard sync engine (libs/clipsync) for ClipEngine.java.
//
// Texts and names cross as UTF-8 bytes: JNI strings use another encoding and
// break on emoji. Pictures and long texts cross as files or descriptors, so that
// they never fill the Java heap.
#include <fcntl.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "../../../libs/controller/include/mobile_device_trust.h"
#include "clipsync/clip_crypto.h"
#include "clipsync/clip_p2p.h"
#include "clipsync/clip_service.h"
#include "clipsync/tls_transport.h"
#include "official_service.h"
#include "official_service_account.h"
#include "private_file.h"
#ifdef __ANDROID__
#include <android/log.h>

#include "clip_p2p_peer.h"
#else  // A server that the tests on a computer play, see test/host.
crossdesk::clipsync::SignalPeerFactory HostPeers(const std::string& server);
std::string HostAccount();
#endif

namespace {
using crossdesk::mobile_controller::DeviceTrustIdentity;
using json = nlohmann::json;
namespace fs = std::filesystem;
using namespace crossdesk::clipsync;

// Events of ClipEngine.onEvent().
enum Event : jint {
  kApply = 1,
  kArrived,
  kTransfer,
  kDevices,
  kPairing,
  kJoined,
  kKeyChanged,
  kSkipped,
  kBusy,
  kBlocked,
  kSignIn,
};
// A longer text is handed over as a file: the clipboard passes everything it
// holds through a buffer of one megabyte that the whole process shares.
constexpr size_t kInlineText = 256 * 1024;

JavaVM* java_vm = nullptr;

struct Environment {
  JNIEnv* env = nullptr;
  bool attached = false;
  Environment() {
    if (java_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) return;
#ifdef __ANDROID__
    attached = java_vm->AttachCurrentThread(&env, nullptr) == JNI_OK;
#else  // The tests on a computer, see test/build_host.py.
    attached = java_vm->AttachCurrentThread(reinterpret_cast<void**>(&env), nullptr) == JNI_OK;
#endif
  }
  ~Environment() {
    if (attached) java_vm->DetachCurrentThread();
  }
};

std::string Text(JNIEnv* env, jstring value) {
  if (!value) return {};
  const char* bytes = env->GetStringUTFChars(value, nullptr);
  std::string result = bytes ? bytes : "";
  if (bytes) env->ReleaseStringUTFChars(value, bytes);
  return result;
}
std::string BytesOf(JNIEnv* env, jbyteArray value) {
  if (!value) return {};
  std::string result(static_cast<size_t>(env->GetArrayLength(value)), '\0');
  env->GetByteArrayRegion(value, 0, static_cast<jsize>(result.size()),
                          reinterpret_cast<jbyte*>(result.data()));
  return result;
}
jbyteArray ToJava(JNIEnv* env, const std::string& bytes) {
  auto result = env->NewByteArray(static_cast<jsize>(bytes.size()));
  if (result)
    env->SetByteArrayRegion(result, 0, static_cast<jsize>(bytes.size()),
                            reinterpret_cast<const jbyte*>(bytes.data()));
  return result;
}
std::string Dump(const json& value) {
  return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

// The engine may learn values that this file does not know yet.
template <size_t N, typename Value>
const char* NameOf(const char* const (&names)[N], Value value) {
  const auto index = static_cast<size_t>(value);
  return index < N ? names[index] : "unknown";
}

// A document of another app. Whoever opened it may be gone, and its permission
// with it, but the descriptor stays good.
class Descriptor : public FileSource {
 public:
  explicit Descriptor(int fd) : fd_(fd) {}
  ~Descriptor() override { close(fd_); }
  Descriptor(const Descriptor&) = delete;
  Descriptor& operator=(const Descriptor&) = delete;
  uint64_t Size() override {
    struct stat info {};
    return fstat(fd_, &info) == 0 ? static_cast<uint64_t>(info.st_size) : 0;
  }
  int64_t Modified() override {
    struct stat info {};
    if (fstat(fd_, &info) != 0) return -1;
    return int64_t(info.st_mtim.tv_sec) * 1000 + info.st_mtim.tv_nsec / 1000000;
  }
  size_t Read(uint64_t offset, char* data, size_t size) override {
    size_t done = 0;
    while (done < size) {
      const auto got = pread64(fd_, data + done, size - done, static_cast<off64_t>(offset + done));
      if (got < 0 && errno == EINTR) continue;
      if (got <= 0) break;
      done += static_cast<size_t>(got);
    }
    return done;
  }

 private:
  const int fd_;
};

json Describe(const Item& item) {
  static constexpr const char* kKinds[] = {"text", "image", "files"};
  static constexpr const char* kSources[] = {"copy", "screenshot", "recording"};
  return {{"id", item.id},
          {"stamp", item.stamp},
          {"kind", NameOf(kKinds, item.kind)},
          {"mime", item.mime},
          {"size", item.size},
          {"count", item.count},
          {"source", NameOf(kSources, item.source)},
          {"replaces", item.replaces},
          {"text", item.preview.text},
          {"width", item.preview.width},
          {"height", item.preview.height},
          {"duration", item.preview.duration_ms},
          {"names", item.preview.names}};
}
json Describe(const Device& device) {
  return {{"key", device.key},
          {"fingerprint", Fingerprint(device.key)},
          {"name", device.name},
          {"platform", device.platform},
          {"own", device.relation == Relation::Own},
          {"enabled", device.enabled}};
}
Preview PreviewOf(const json& info, std::string thumbnail) {
  Preview preview;
  preview.thumbnail = std::move(thumbnail);
  preview.width = info.value("width", 0u);
  preview.height = info.value("height", 0u);
  preview.duration_ms = info.value("duration", uint64_t{0});
  return preview;
}
Settings SettingsOf(const json& value) {
  Settings settings;
  settings.send[0] = settings.receive[0] = value.value("text", true);
  settings.send[1] = settings.receive[1] = value.value("images", true);
  settings.send[2] = settings.receive[2] = value.value("files", true);
  settings.fetch_images = value.value("fetch_images", settings.fetch_images);
  settings.fetch_files = value.value("fetch_files", settings.fetch_files);
  settings.memory = value.value("memory", settings.memory);
  settings.reserve = value.value("reserve", settings.reserve);
  settings.ping_ms = value.value("ping", settings.ping_ms);
  settings.inbox = value.value("inbox", "");
  return settings;
}
PeerInfo SelfOf(const json& value) {
  PeerInfo self;
  self.name = value.value("name", "Android");
  self.platform = "android";
  self.version = value.value("version", "");
  self.ids = value.value("ids", std::vector<std::string>{});
  return self;
}
const char* Extension(const Item& item) {
  if (item.kind == Kind::Text) return ".txt";
  static constexpr std::pair<const char*, const char*> kKnown[] = {
      {"image/jpeg", ".jpg"}, {"image/webp", ".webp"}, {"image/gif", ".gif"},
      {"image/heic", ".heic"}, {"image/tiff", ".tiff"}, {"image/bmp", ".bmp"}};
  for (const auto& [mime, extension] : kKnown)
    if (item.mime == mime) return extension;
  return ".png";
}

struct Engine : ClipObserver {
  jobject owner = nullptr;
  jmethodID event = nullptr;
  std::unique_ptr<DeviceTrustIdentity> identity;
  fs::path outbox;  // Pictures and long texts for other apps to read.
  std::unique_ptr<ClipService> service;
  std::string other_networks;  // The options in use.
  std::shared_ptr<std::atomic<bool>> resting = std::make_shared<std::atomic<bool>>(false);

  ~Engine() override {
    if (service) service->Stop();
    Environment scope;
    if (scope.env && owner) scope.env->DeleteGlobalRef(owner);
  }

  void Send(Event type, const json& message, const std::string* bytes = nullptr) {
    Environment scope;
    auto* env = scope.env;
    if (!env) return;
    auto text = ToJava(env, Dump(message));
    auto contents = text && bytes ? ToJava(env, *bytes) : nullptr;
    if (!env->ExceptionCheck()) env->CallVoidMethod(owner, event, type, text, contents);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (text) env->DeleteLocalRef(text);
    if (contents) env->DeleteLocalRef(contents);
  }

  void Apply(const Item& item, const Contents& contents) override {
    auto message = Describe(item);
    auto files = json::array();
    for (const auto& file : contents.files) files.push_back(file.string());
    if (contents.bytes) {
      if (item.kind == Kind::Text && contents.bytes->size() <= kInlineText) {
        message["files"] = std::move(files);
        return Send(kApply, message, contents.bytes.get());
      }
      const auto folder = outbox / item.id;
      const auto file = folder / ("clipboard-" + item.id.substr(0, 8) + Extension(item));
      std::error_code ec;
      fs::create_directories(folder, ec);
      std::ofstream output(file, std::ios::binary | std::ios::trunc);
      output.write(contents.bytes->data(), static_cast<std::streamsize>(contents.bytes->size()));
      output.close();
      if (!output) {
        fs::remove_all(folder, ec);
        return service->Applied(item.id, false);
      }
      files.push_back(file.string());
    }
    message["files"] = std::move(files);
    Send(kApply, message);
  }
  void ItemArrived(const Item& item, const std::string& device, bool fetching) override {
    auto message = Describe(item);
    message["device"] = device;
    message["fetching"] = fetching;
    Send(kArrived, message, item.preview.thumbnail.empty() ? nullptr : &item.preview.thumbnail);
  }
  void TransferChanged(const Transfer& transfer) override {
    static constexpr const char* kStates[] = {"waiting",   "receiving", "paused",
                                              "completed", "failed",    "cancelled"};
    static constexpr const char* kErrors[] = {"",        "unavailable", "changed",
                                              "damaged", "space",       "storage"};
    auto files = json::array();
    for (const auto& file : transfer.files) files.push_back(file.string());
    Send(kTransfer, {{"id", transfer.item},
                     {"files", std::move(files)},
                     {"state", NameOf(kStates, transfer.state)},
                     {"error", NameOf(kErrors, transfer.error)},
                     {"done", transfer.done},
                     {"total", transfer.total}});
  }
  void DevicesChanged(const std::vector<DeviceStatus>& devices) override {
    static constexpr const char* kStates[] = {"linked",     "off",      "key_changed", "background",
                                              "connecting", "not_found", "account_unreachable",
                                              "no_direct_path"};
    auto rows = json::array();
    for (const auto& status : devices) {
      auto row = Describe(status.device);
      row["state"] = NameOf(kStates, status.state);
      row["ids"] = status.ids;
      row["across"] = status.across_networks;
      rows.push_back(std::move(row));
    }
    Send(kDevices, {{"devices", std::move(rows)}});
  }
  void PairingChanged(const PairingStatus& status) override {
    auto nearby = json::array();
    for (const auto& candidate : status.nearby)
      nearby.push_back({{"instance", candidate.instance}, {"name", candidate.name}});
    Send(kPairing, {{"open", status.open},
                    {"nearby", std::move(nearby)},
                    {"peer", status.peer_name},
                    {"digits", status.digits},
                    {"confirmed", status.confirmed}});
  }
  void DeviceJoined(const Device& device) override { Send(kJoined, Describe(device)); }
  void DeviceKeyChanged(const Device& device) override { Send(kKeyChanged, Describe(device)); }
  void FilesSkipped(size_t count) override { Send(kSkipped, {{"count", count}}); }
  void BusyChanged(bool busy) override { Send(kBusy, {{"busy", busy}}); }
  void NetworkBlocked(bool blocked) override { Send(kBlocked, {{"blocked", blocked}}); }
  void SignInChanged(Carrier::SignIn state) override {
    static constexpr const char* kStates[] = {"off",         "idle",    "trying", "ready",
                                              "unreachable", "refused", "closed"};
    Send(kSignIn, {{"state", NameOf(kStates, state)}});
  }
};

struct Seed {
  std::string value;
  ~Seed() { DeviceTrustIdentity::ClearSecret(value); }
};
Engine* From(jlong handle) { return reinterpret_cast<Engine*>(handle); }

bool OfficialAllowed(const std::string& account) {
#ifdef __ANDROID__
  return crossdesk::MayUseOfficialRelay(account);
#else
  return crossdesk::MayUseOfficialRelay(account, Sha256Hex(HostAccount()));
#endif
}
void LogLine(const std::string& text) {
#ifdef __ANDROID__
  __android_log_print(ANDROID_LOG_WARN, "YunDeskClip", "%s", text.c_str());
#else
  (void)text;
#endif
}
#ifdef __ANDROID__
// What rtc_bridge.cpp does for a session. There may never have been one: after
// the phone was started only the service runs. Without the roots every TLS
// connection fails, and MiniRTC's own log would hold login identities.
bool PrepareMiniRtc(const std::string& certificates) {
  const char* known = getenv("SSL_CERT_FILE");
  if (!certificates.empty() && (!known || certificates != known) &&
      setenv("SSL_CERT_FILE", certificates.c_str(), 1) != 0)
    return false;
  return MiniRtcConfigureLogging(MiniRtcLogOff, nullptr, nullptr) == 0;
}
#endif
SignalPeerFactory PeersFor(const std::string& server, const json& options) {
#ifdef __ANDROID__
  static const auto worker = std::make_shared<crossdesk::ClipP2pWorker>();
  crossdesk::ClipP2pServer to;
  if (!SplitServer(server, to.host, to.port) || !PrepareMiniRtc(options.value("certificates", "")))
    return nullptr;
  to.proxy = options.value("proxy", "");
  to.log = [](const std::string& text) { LogLine("Other networks: " + text); };
  return crossdesk::MakeClipP2pPeers(std::move(to), worker);
#else
  (void)options;
  return HostPeers(server);
#endif
}
}  // namespace

#define CLIP_METHOD(type, name) \
  extern "C" JNIEXPORT type JNICALL Java_cn_crossdesk_mobile_ClipEngine_##name

// What the account's device list needs to know about this phone.
CLIP_METHOD(jbyteArray, nIdentity)(JNIEnv* env, jclass, jstring key) {
  try {
    Seed seed{Text(env, key)};
    const DeviceTrustIdentity identity(seed.value);
    return ToJava(env, Dump({{"public_key", identity.PublicKey()},
                             {"fingerprint", Fingerprint(identity.PublicKey())},
                             {"entry_key", Roster::PlaceholderKey("android", identity.PublicKey())},
                             {"entry_host", Roster::PlaceholderHost(identity.PublicKey())}}));
  } catch (const std::exception&) {
    return nullptr;
  }
}

// The user signed out while sync was off. Devices of that account must not be
// back when it is switched on again.
CLIP_METHOD(jboolean, nForgetOwn)(JNIEnv* env, jclass, jstring file) {
  try {
    const fs::path path = Text(env, file);
    std::error_code ec;
    if (!fs::exists(path, ec)) return true;
    Roster roster({}, [&](const std::string& text) { crossdesk::private_file::Write(path, text); });
    roster.Load(crossdesk::private_file::Read(path));
    roster.SignOut();
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

CLIP_METHOD(jlong, nCreate)(JNIEnv* env, jclass, jobject owner, jstring key, jbyteArray options) {
  try {
    if (env->GetJavaVM(&java_vm) != JNI_OK) return 0;
    const auto config = json::parse(BytesOf(env, options));
    auto engine = std::make_unique<Engine>();
    {
      Seed seed{Text(env, key)};
      engine->identity = std::make_unique<DeviceTrustIdentity>(seed.value);
    }
    auto type = env->GetObjectClass(owner);
    engine->event = env->GetMethodID(type, "onEvent", "(I[B[B)V");
    env->DeleteLocalRef(type);
    if (!engine->event) return 0;
    engine->owner = env->NewGlobalRef(owner);

    const fs::path roster = config.at("roster").get<std::string>();
    engine->outbox = config.at("outbox").get<std::string>();
    ClipService::Options start;
    const auto* identity = engine->identity.get();
    start.signer = {identity->PublicKey(),
                    [identity](std::string_view text) { return identity->Sign(text); }};
    start.self = SelfOf(config.at("self"));
    start.settings = SettingsOf(config.at("settings"));
    start.port = config.value("port", 0u);
    start.baseline = config.value("baseline", int64_t{0});
    std::error_code ec;
    fs::create_directories(roster.parent_path(), ec);
    fs::create_directories(engine->outbox, ec);
    fs::create_directories(start.settings.inbox, ec);
    crossdesk::private_file::EnsureDirectory(roster.parent_path());
    if (fs::exists(roster, ec)) start.saved_roster = crossdesk::private_file::Read(roster);
    start.save_roster = [roster](const std::string& text) {
      try {
        crossdesk::private_file::Write(roster, text);
      } catch (const std::exception&) {
        // The list is read from the account again; pairings of this run are lost.
      }
    };
    engine->service = std::make_unique<ClipService>(std::move(start), *engine);
    return reinterpret_cast<jlong>(engine.release());
  } catch (const std::exception&) {
    return 0;
  }
}
CLIP_METHOD(void, nDestroy)(JNIEnv*, jclass, jlong handle) { delete From(handle); }

CLIP_METHOD(void, nConfigure)(JNIEnv* env, jclass, jlong handle, jbyteArray settings) {
  const auto value = json::parse(BytesOf(env, settings), nullptr, false);
  if (value.is_object()) From(handle)->service->Configure(SettingsOf(value));
}
CLIP_METHOD(void, nSetSelf)(JNIEnv* env, jclass, jlong handle, jbyteArray self) {
  const auto value = json::parse(BytesOf(env, self), nullptr, false);
  if (value.is_object()) From(handle)->service->SetSelf(SelfOf(value));
}
CLIP_METHOD(void, nSetPaused)(JNIEnv*, jclass, jlong handle, jboolean paused) {
  From(handle)->service->SetPaused(paused);
}
// Null: signed out.
CLIP_METHOD(void, nSetAccount)(JNIEnv* env, jclass, jlong handle, jbyteArray list) {
  if (!list) return From(handle)->service->SignOut();
  const auto rows = json::parse(BytesOf(env, list), nullptr, false);
  if (!rows.is_array()) return;
  std::vector<Roster::AccountEntry> entries;
  for (const auto& row : rows)
    entries.push_back({row.value("device_key", ""), row.value("identity_key", ""),
                       row.value("device_name", ""), row.value("platform", ""),
                       row.value("meeting", "")});
  From(handle)->service->SetAccountDevices(std::move(entries));
}

CLIP_METHOD(void, nCopiedText)(JNIEnv* env, jclass, jlong handle, jbyteArray text, jlong at) {
  From(handle)->service->CopiedText(BytesOf(env, text), {}, at);
}
// Takes the descriptor over. False when nothing could be read from it.
CLIP_METHOD(jboolean, nCopiedImage)(JNIEnv* env, jclass, jlong handle, jint fd, jbyteArray info,
                                    jbyteArray thumbnail, jlong at) {
  std::string bytes;
  {
    struct Close {
      int fd;
      ~Close() { close(fd); }
    } close_later{fd};
    lseek(fd, 0, SEEK_SET);  // Whoever made the preview has read from it.
    std::string piece(256 * 1024, '\0');
    for (;;) {
      const auto got = read(fd, piece.data(), piece.size());
      if (got < 0 && errno == EINTR) continue;
      if (got < 0) return false;
      if (got == 0) break;
      bytes.append(piece, 0, static_cast<size_t>(got));
    }
  }
  const auto value = json::parse(BytesOf(env, info), nullptr, false);
  if (bytes.empty() || !value.is_object()) return false;
  From(handle)->service->CopiedImage(std::move(bytes), value.value("mime", "image/png"),
                                     PreviewOf(value, BytesOf(env, thumbnail)), Source::Copy, at);
  return true;
}
// Takes the descriptors over. They are read when another device asks for them.
CLIP_METHOD(void, nCopiedFiles)(JNIEnv* env, jclass, jlong handle, jintArray descriptors,
                                jbyteArray info, jbyteArray thumbnail, jlong at) {
  std::vector<jint> fds(static_cast<size_t>(env->GetArrayLength(descriptors)));
  env->GetIntArrayRegion(descriptors, 0, static_cast<jsize>(fds.size()), fds.data());
  const auto value = json::parse(BytesOf(env, info), nullptr, false);
  const auto names = value.is_object() ? value.value("names", std::vector<std::string>{})
                                       : std::vector<std::string>{};
  std::vector<NamedSource> files;
  for (size_t i = 0; i < fds.size(); ++i)
    files.push_back({i < names.size() ? names[i] : std::string{},
                     std::make_shared<Descriptor>(fds[i])});
  From(handle)->service->CopiedSources(
      std::move(files), PreviewOf(value.is_object() ? value : json::object(), BytesOf(env, thumbnail)),
      at);
}
CLIP_METHOD(void, nCopiedPrivately)(JNIEnv*, jclass, jlong handle) {
  From(handle)->service->CopiedPrivately();
}
CLIP_METHOD(void, nApplied)(JNIEnv* env, jclass, jlong handle, jstring item, jboolean ok) {
  From(handle)->service->Applied(Text(env, item), ok);
}

CLIP_METHOD(void, nFetch)(JNIEnv* env, jclass, jlong handle, jstring item) {
  From(handle)->service->Fetch(Text(env, item));
}
CLIP_METHOD(void, nCancel)(JNIEnv* env, jclass, jlong handle, jstring item) {
  From(handle)->service->Cancel(Text(env, item));
}

CLIP_METHOD(void, nEnableDevice)(JNIEnv* env, jclass, jlong handle, jstring key, jboolean on) {
  From(handle)->service->SetDeviceEnabled(Text(env, key), on);
}
CLIP_METHOD(void, nConfirmDevice)(JNIEnv* env, jclass, jlong handle, jstring key) {
  From(handle)->service->ConfirmDevice(Text(env, key));
}
CLIP_METHOD(void, nUnpair)(JNIEnv* env, jclass, jlong handle, jstring key) {
  From(handle)->service->Unpair(Text(env, key));
}
CLIP_METHOD(void, nOpenPairing)(JNIEnv*, jclass, jlong handle, jboolean open) {
  From(handle)->service->SetPairingOpen(open);
}
CLIP_METHOD(void, nPairWith)(JNIEnv* env, jclass, jlong handle, jstring instance) {
  From(handle)->service->PairWith(Text(env, instance));
}
CLIP_METHOD(void, nConfirmPairing)(JNIEnv*, jclass, jlong handle, jboolean same) {
  From(handle)->service->ConfirmPairing(same);
}
CLIP_METHOD(jboolean, nValidAddress)(JNIEnv* env, jclass, jstring address) {
  std::string host;
  unsigned port = 0;
  return ParseEndpoint(Text(env, address), host, port);
}
CLIP_METHOD(void, nAddAddress)(JNIEnv* env, jclass, jlong handle, jstring address) {
  const auto text = Text(env, address);
  std::string host;
  unsigned port = 0;
  if (!ParseEndpoint(text, host, port)) return;
  // Without a port, look at all that the other device may have chosen.
  const auto suffix = ":" + std::to_string(port);
  const bool given = text.size() > suffix.size() &&
                     text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
  for (unsigned i = 0; i < (given ? 1 : TlsNetwork::kPorts); ++i)
    From(handle)->service->AddAddress(FormatEndpoint(host, port + i));
}
CLIP_METHOD(void, nNetworkChanged)(JNIEnv*, jclass, jlong handle) {
  From(handle)->service->NetworkChanged();
}
// Between networks as well. Null for only the local one. The computer's server
// decides where to meet, see P2pFollower.
CLIP_METHOD(void, nSetOtherNetworks)(JNIEnv* env, jclass, jlong handle, jbyteArray options) {
  auto* engine = From(handle);
  const auto text = options ? BytesOf(env, options) : std::string{};
  if (text == engine->other_networks) return;
  engine->other_networks = text;
  const auto value = json::parse(text, nullptr, false);
  if (!value.is_object()) return engine->service->SetCarrier(nullptr);
  const bool allowed = OfficialAllowed(value.value("account", "")) ||
                       OfficialAllowed(value.value("uid", ""));
  engine->service->SetCarrier(std::make_unique<P2pFollower>(
      [allowed, value](const std::string& server) -> std::unique_ptr<Carrier> {
        std::string host;
        int port = 0;
        if (!SplitServer(server, host, port)) return nullptr;
        const bool official = crossdesk::IsOfficialServiceHost(host);
        if (official && !allowed) {
          LogLine("Other networks: the official service is not open to this account");
          return nullptr;
        }
        P2pNetwork::Options start;
        start.connect = PeersFor(server, value);
        if (!start.connect) {
          LogLine("Other networks: the connection cannot be set up");
          return nullptr;
        }
        start.server = server;
        start.relay_allowed = true;
        // The exception for one account does not extend to those it is paired with.
        start.own_only = official;
        start.listens = false;
        start.identity = std::make_shared<AssignedIdentity>(std::string{}, nullptr, nullptr);
        start.speed = std::make_shared<std::atomic<uint64_t>>(4'000'000);
        return std::make_unique<P2pNetwork>(std::move(start));
      },
      engine->resting));
}
CLIP_METHOD(jboolean, nOfficialAllowed)(JNIEnv* env, jclass, jbyteArray account) {
  return OfficialAllowed(BytesOf(env, account));
}
CLIP_METHOD(void, nRestOtherNetworks)(JNIEnv*, jclass, jlong handle, jboolean rest) {
  *From(handle)->resting = rest;
}
CLIP_METHOD(void, nRetry)(JNIEnv*, jclass, jlong handle) { From(handle)->service->Retry(); }

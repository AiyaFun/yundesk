// Two controllers in one process, each with a clipboard of its own and joined
// over the loopback interface. The rest of the application is replaced.
#include <openssl/evp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "clipboard_file_promise.h"
#include "clipsync/clip_crypto.h"
#include "clipsync/tls_transport.h"

// --- What stands in for the application -------------------------------------
#define _GUI_RUNTIME_H_
#define _CLIPBOARD_H_
#define _LAN_IDENTITY_H_
#define _RD_LOG_H_
#define SDL_clipboard_h_
#define LOG_INFO(...) ((void)0)
#define LOG_WARN(...) ((void)0)
#define LOG_ERROR(...) ((void)0)

struct Board {
  uint64_t change = 1;
  std::string text, image;
  std::vector<std::string> files;
  bool remote = false, restored = false, sensitive = false;
  std::shared_ptr<crossdesk::ClipboardFilePromise> offer;
  int reads = 0;
  void Set(std::string value) { Clear(), text = std::move(value); }
  void Clear() {
    text.clear(), image.clear(), files.clear(), offer.reset();
    remote = restored = sensitive = false;
    ++change;
  }
};
Board* board = nullptr;  // Of the computer whose turn it is.

bool SDL_HasClipboardText() { return !board->text.empty(); }
char* SDL_GetClipboardText() { ++board->reads; return strdup(board->text.c_str()); }
void SDL_free(void* memory) { std::free(memory); }

namespace crossdesk {
struct Clipboard {
  struct ImageData { std::string bytes, mime; };
  static uint64_t ChangeCount() { return board->change; }
  static bool IsRemoteWrite() { return board->remote; }
  static bool IsRestored() { return board->restored; }
  static bool IsSensitive() { return board->sensitive; }
  static bool HasImage() { return !board->image.empty(); }
  static const char* ReadAccess() { return "unknown"; }
  static std::optional<std::vector<std::string>> GetFiles(size_t limit = 128) {
    if (board->files.size() > limit) return std::nullopt;
    return board->files;
  }
  static std::optional<ImageData> GetImage() {
    if (board->image.empty()) return std::nullopt;
    return ImageData{board->image, "image/png"};
  }
  static bool SetFileOffer(std::shared_ptr<ClipboardFilePromise> offer) {
    board->Clear();
    board->offer = std::move(offer);
    board->files = {"/marker"};
    return true;
  }
  static bool OwnsFileOffer(const std::shared_ptr<ClipboardFilePromise>& offer) {
    return board->offer == offer;
  }
  static void ClearFileOffer() {
    if (board->offer) board->Clear();
  }
  static std::string GetImagePngBase64(size_t) { return clipsync::Base64(board->image); }
};
struct FakeClipboardController {
  uint64_t written = 0;
  bool suppressed = false;
  uint64_t last_write() const { return written; }
  bool returned = false;
  bool LocalSyncSuppressed() const { return suppressed; }
  bool BorrowReturned() const { return returned; }
  bool Done() { board->remote = true; written = board->change; return true; }
  bool SetLocalTextWithoutSync(std::string text, bool plain = false) {
    const std::string prefix = "\x01YUNDESK_IMG_PNG:";
    board->Clear();
    if (!plain && text.compare(0, prefix.size(), prefix) == 0)
      board->image = clipsync::Unbase64(text.substr(prefix.size()));
    else board->text = std::move(text);
    return Done();
  }
  bool SetLocalFilesWithoutSync(const std::vector<std::string>& files) {
    board->Clear();
    board->files = files;
    return Done();
  }
  bool SetLocalImageFileWithoutSync(const std::string& file) { return SetLocalFilesWithoutSync({file}); }
};
struct FakeConfig {
  std::string saved;
  std::string GetClipSyncSettings() const { return saved; }
  int SetClipSyncSettings(const std::string& json) { saved = json; return 0; }
};
struct FakePaths {
  std::filesystem::path root;
  std::filesystem::path GetConfigPath() { return root / "config"; }
  std::filesystem::path GetCachePath() { return root / "cache"; }
};
struct FakeIdentity {
  std::shared_ptr<EVP_PKEY> key{EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519"), EVP_PKEY_free};
  std::string PublicKey() const {
    std::string raw(32, '\0');
    size_t size = raw.size();
    EVP_PKEY_get_raw_public_key(key.get(), reinterpret_cast<unsigned char*>(raw.data()), &size);
    return clipsync::Hex(raw);
  }
  std::string Sign(std::string_view text) const {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    std::string signature(64, '\0');
    size_t length = signature.size();
    EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, key.get());
    EVP_DigestSign(context.get(), reinterpret_cast<unsigned char*>(signature.data()), &length,
                   reinterpret_cast<const unsigned char*>(text.data()), text.size());
    return clipsync::Hex(signature);
  }
};
class GuiRuntime {
 public:
  std::unique_ptr<FakeConfig> config_center_ = std::make_unique<FakeConfig>();
  std::unique_ptr<FakePaths> path_manager_ = std::make_unique<FakePaths>();
  std::unique_ptr<FakeIdentity> trusted_devices_ = std::make_unique<FakeIdentity>();
  FakeClipboardController clipboard_;
  bool unattended_host_ = false;
  char client_id_[10] = "";
  void WakeRuntime() {}
};
namespace lan {
struct Interface { std::string address; };
inline std::vector<Interface> LocalIpInterfaces() { return {{"127.0.0.1"}}; }
}  // namespace lan
}  // namespace crossdesk

#include "features/clipboard/clip_p2p_controller.h"
#include "features/clipboard/clip_preview.h"
namespace crossdesk {
// Other networks have tests of their own.
bool own_server = true;
struct ClipP2pController::State {
  int updates = 0;
};
ClipP2pController::ClipP2pController(GuiRuntime&, std::filesystem::path)
    : state_(std::make_unique<State>()) {}
ClipP2pController::~ClipP2pController() = default;
void ClipP2pController::Update(clipsync::ClipService&, const ClipSyncOptions&, bool) { ++state_->updates; }
void ClipP2pController::ServiceStopped() {}
bool ClipP2pController::Available(GuiRuntime&, const ClipSyncOptions&, bool allowed) {
  return own_server || allowed;
}
clipsync::Preview PreviewImage(const std::string&) { return {}; }
clipsync::Preview PreviewFile(const std::filesystem::path&) { return {}; }
void CompactImage(std::string&, std::string&) {}
}  // namespace crossdesk

#include "../src/gui/features/clipboard/clip_sync_controller.cpp"

using namespace crossdesk;
using namespace std::chrono_literals;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition << std::endl; \
      std::_Exit(1);                                                           \
    }                                                                          \
  } while (0)

struct Computer {
  Board clipboard;
  GuiRuntime runtime;
  ClipSyncController sync{runtime};
  explicit Computer(const std::string& name) {
    runtime.path_manager_->root =
        std::filesystem::temp_directory_path() / ("clip-controller-" + clipsync::RandomHex(6));
    std::filesystem::create_directories(runtime.path_manager_->root / "config");
    std::filesystem::create_directories(runtime.path_manager_->root / "cache");
    std::snprintf(runtime.client_id_, sizeof(runtime.client_id_), "%s", name.c_str());
    board = &clipboard;
    sync.Initialize();
  }
  ~Computer() {
    sync.Shutdown();
    std::error_code ec;
    std::filesystem::remove_all(runtime.path_manager_->root, ec);
  }
  void Tick() {
    board = &clipboard;
    sync.Tick(false);
  }
};
bool Wait(Computer& a, Computer& b, const std::function<bool()>& done, int ms = 10000) {
  for (int i = 0; i < ms / 5; ++i) {
    a.Tick(), b.Tick();
    if (done()) return true;
    std::this_thread::sleep_for(5ms);
  }
  return false;
}

int main(int argc, char** argv) {
  {
    ClipSyncOptions options;
    CHECK(!options.enabled && !ClipSyncOptions::Parse("").enabled);
    CHECK(!ClipSyncOptions::Parse(R"({"enabled":true,"text":7})").enabled);
    options.enabled = true;
    options.fetch_files = UINT64_MAX;
    options.addresses = {"[fe80::1%en0]:5"};
    CHECK(!options.other_networks && !options.official_sign_in);  // Off until asked for.
    options.other_networks = true;
    const auto again = ClipSyncOptions::Parse(options.Dump());
    CHECK(again.enabled && again.fetch_files == UINT64_MAX && again.addresses == options.addresses);
    CHECK(again.other_networks && !again.official_sign_in);
  }
  Computer a("111111111"), b("222222222");
  {
    // The official service is open to some accounts only, while they are signed in.
    own_server = false;
    CHECK(!a.sync.OtherNetworksAvailable());
    a.sync.SetAccountName("someone@example.com");
    CHECK(!a.sync.OtherNetworksAvailable());
    if (argc > 1) {  // Such an account, which is not written here.
      a.sync.SetAccountName(argv[1]);
      CHECK(a.sync.OtherNetworksAvailable());
    }
    a.sync.SetAccountName("");
    CHECK(!a.sync.OtherNetworksAvailable());
    own_server = true;
  }
  a.clipboard.Set("before the start");
  CHECK(!a.sync.Running());  // Off until the user turns it on.
  const std::vector<clipsync::Roster::AccountEntry> account = {
      {"mac", a.sync.public_key(), "Mac", "macos"}, {"pc", b.sync.public_key(), "PC", "windows"}};
  for (auto* computer : {&a, &b}) {
    board = &computer->clipboard;
    computer->sync.SetAccountDevices(account);
    ClipSyncOptions options;
    options.enabled = true;
    CHECK(computer->sync.SetOptions(options) && computer->sync.Running());
  }
  // Both cannot have the default port, so the second one is found by address.
  ClipSyncOptions options = b.sync.options();
  // Another program, or another run of this test, may have the first ones.
  for (unsigned i = 0; i < clipsync::TlsNetwork::kPorts; ++i)
    options.addresses.push_back("127.0.0.1:" +
                                std::to_string(clipsync::TlsNetwork::kDefaultPort + i));
  board = &b.clipboard;
  CHECK(b.sync.SetOptions(options));
  CHECK(Wait(a, b, [&] { return a.sync.Linked() && b.sync.Linked(); }));
  CHECK(b.sync.Covers("111111111") && a.sync.Covers("C-222222222") && !a.sync.Covers("333333333"));
  CHECK(b.clipboard.text.empty());  // What was copied before stays where it is.

  a.clipboard.Set("hello");
  CHECK(Wait(a, b, [&] { return b.clipboard.text == "hello"; }));
  const auto change = a.clipboard.change;
  Wait(a, b, [] { return false; }, 400);
  CHECK(a.clipboard.change == change);  // Nothing came back.
  b.clipboard.Set("data:image/png;base64,AAAA");  // A text, whatever it looks like.
  CHECK(Wait(a, b, [&] { return a.clipboard.text == "data:image/png;base64,AAAA"; }));

  a.clipboard.Clear();
  a.clipboard.image = "\x89PNG picture";
  CHECK(Wait(a, b, [&] { return b.clipboard.image == "\x89PNG picture"; }));

  // Chrome empties the clipboard and adds the picture once it is compressed.
  // Only the first of these counts as a change.
  a.clipboard.Clear();
  Wait(a, b, [] { return false; }, 400);
  CHECK(b.clipboard.image == "\x89PNG picture");
  a.clipboard.image = "\x89PNG late picture";
  CHECK(Wait(a, b, [&] { return b.clipboard.image == "\x89PNG late picture"; }));
  a.clipboard.Clear();
  Wait(a, b, [] { return false; }, 400);
  a.clipboard.text = "late text";
  CHECK(Wait(a, b, [&] { return b.clipboard.text == "late text"; }));
  const auto once = b.clipboard.change;
  Wait(a, b, [] { return false; }, 400);
  CHECK(b.clipboard.change == once);

  // A password stays here. So does what a remote control session has written.
  const auto reads = a.clipboard.reads;
  a.clipboard.Set("password");
  a.clipboard.sensitive = true;
  Wait(a, b, [] { return false; }, 400);
  CHECK(b.clipboard.text != "password" && a.clipboard.reads == reads);
  board = &a.clipboard;
  a.runtime.clipboard_.SetLocalTextWithoutSync("from a customer's computer", true);
  Wait(a, b, [] { return false; }, 400);
  CHECK(b.clipboard.text != "from a customer's computer");

  // Another feature borrows the clipboard and puts the contents back.
  a.runtime.clipboard_.suppressed = true;
  a.clipboard.Set("borrowed");
  Wait(a, b, [] { return false; }, 200);
  b.clipboard.Set("meanwhile");
  Wait(a, b, [] { return false; }, 200);
  a.clipboard.Set("as before");
  Wait(a, b, [] { return false; }, 200);
  CHECK(a.clipboard.text == "as before" && b.clipboard.text == "meanwhile");
  a.runtime.clipboard_.suppressed = false;
  CHECK(Wait(a, b, [&] { return a.clipboard.text == "meanwhile"; }));

  // The selection is read for a translation while the user copies it, twice. The
  // borrower leaves such a copy where it is, and it goes out like any other.
  for (const std::string copied : {"first selection", "second selection"}) {
    a.runtime.clipboard_.suppressed = true;
    a.runtime.clipboard_.returned = false;
    Wait(a, b, [] { return false; }, 200);
    a.clipboard.Set(copied);
    Wait(a, b, [] { return false; }, 200);
    CHECK(b.clipboard.text != copied);
    a.runtime.clipboard_.returned = true;
    a.runtime.clipboard_.suppressed = false;
    CHECK(Wait(a, b, [&] { return b.clipboard.text == copied; }, 3000));
  }
  // Without such a copy the earlier contents come back, and stay here.
  a.runtime.clipboard_.suppressed = true;
  a.runtime.clipboard_.returned = false;
  Wait(a, b, [] { return false; }, 200);
  a.clipboard.Set("put back");
  a.clipboard.restored = true;
  a.runtime.clipboard_.returned = true;
  a.runtime.clipboard_.suppressed = false;
  Wait(a, b, [] { return false; }, 400);
  CHECK(b.clipboard.text == "second selection");
  a.runtime.clipboard_.returned = false;

  // Files, with the card for them.
  const auto file = a.runtime.path_manager_->root / "报告.pdf";
  std::ofstream(file, std::ios::binary) << std::string(3'000'000, 'r');
  a.clipboard.Clear();
  a.clipboard.files = {file.string()};
  CHECK(Wait(a, b, [&] { return b.clipboard.files.size() == 1; }));
  CHECK(std::filesystem::file_size(b.clipboard.files[0]) == 3'000'000);
  CHECK(Wait(a, b, [&] { return !b.sync.cards().front().files.empty(); }));
  CHECK(b.sync.cards().front().item.preview.names.at(0) == "报告.pdf");
  CHECK(b.sync.cards().front().device == "Mac");

  // As many as the user likes.
  a.clipboard.Clear();
  for (int i = 0; i < 300; ++i) {
    const auto one = a.runtime.path_manager_->root / ("file " + std::to_string(i) + ".txt");
    std::ofstream(one) << i;
    a.clipboard.files.push_back(one.string());
  }
  CHECK(Wait(a, b, [&] { return b.clipboard.files.size() == 300; }));
  a.clipboard.Clear();
  a.clipboard.files = {file.string()};
  CHECK(Wait(a, b, [&] { return b.clipboard.files.size() == 1; }));

  // A large file is fetched when it is pasted, by a thread of the system.
  auto lazy = b.sync.options();
  lazy.fetch_files = 1000;
  board = &b.clipboard;
  CHECK(b.sync.SetOptions(lazy));
  ++a.clipboard.change;  // Copied again.
  CHECK(Wait(a, b, [&] { return b.clipboard.offer != nullptr; }));
  CHECK(b.clipboard.offer->entries().size() == 1 &&
        b.clipboard.offer->entries()[0].name == "报告.pdf");
  Wait(a, b, [] { return false; }, 300);
  CHECK(b.sync.cards().front().waiting && !b.sync.cards().front().transfer);
  std::shared_ptr<ClipboardFilePromise::Files> pasted;
  std::atomic<bool> done{false};
  std::thread paste([&, offer = b.clipboard.offer] { pasted = offer->Wait(), done = true; });
  CHECK(Wait(a, b, [&] { return done.load(); }));
  paste.join();
  CHECK(pasted && std::filesystem::file_size(pasted->paths.at(0)) == 3'000'000);
  // From now on the clipboard has the real file, for programs that need one.
  CHECK(Wait(a, b, [&] { return !b.clipboard.offer && b.clipboard.files == pasted->paths; }));
  // Copied again and replaced before anybody pasted it.
  ++a.clipboard.change;
  CHECK(Wait(a, b, [&] { return b.clipboard.offer != nullptr; }));
  const auto unused = b.clipboard.offer;
  a.clipboard.Set("instead");
  CHECK(Wait(a, b, [&] { return b.clipboard.text == "instead"; }));
  CHECK(!b.sync.OwnsClipboard());
  a.clipboard.Clear();
  a.clipboard.files = {file.string()};
  CHECK(Wait(a, b, [&] { return b.clipboard.offer != nullptr && b.clipboard.offer != unused; }));
  CHECK(!unused->valid());
  lazy.fetch_files = UINT64_MAX;
  board = &b.clipboard;
  CHECK(b.sync.SetOptions(lazy));

  // A recording replaces its first version once it has been edited.
  board = &a.clipboard;
  a.sync.CopyRecording(file.string(), false);
  CHECK(Wait(a, b, [&] {
    return b.sync.cards().front().item.source == clipsync::Source::Recording &&
           !b.sync.cards().front().files.empty();
  }));
  const auto first = b.sync.cards().front().item.id;
  Wait(a, b, [] { return false; }, 100);
  board = &a.clipboard;
  a.sync.CopyRecording(file.string(), true);
  CHECK(Wait(a, b, [&] { return b.sync.cards().front().item.replaces == first; }));

  // Paused: nothing goes out, not even afterwards.
  board = &a.clipboard;
  a.sync.Pause(0);
  a.clipboard.Set("during the pause");
  Wait(a, b, [] { return false; }, 300);
  board = &a.clipboard;
  a.sync.Resume();
  Wait(a, b, [] { return false; }, 500);
  CHECK(b.clipboard.text != "during the pause" && a.clipboard.text == "during the pause");

  // Signed out while it is switched off: own devices do not come back with it.
  board = &a.clipboard;
  auto off = a.sync.options();
  off.enabled = false;
  CHECK(a.sync.SetOptions(off) && !a.sync.Running() && a.sync.cards().empty());
  a.sync.SetAccountDevices(std::nullopt);
  off.enabled = true;
  CHECK(a.sync.SetOptions(off));
  Wait(a, b, [] { return false; }, 200);
  CHECK(a.sync.devices().empty() && !b.sync.Linked());
  std::cout << "clip sync controller tests passed" << std::endl;
}

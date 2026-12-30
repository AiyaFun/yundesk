#include "features/clipboard/clip_sync_controller.h"

#include <SDL3/SDL_clipboard.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <nlohmann/json.hpp>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <unistd.h>
#endif

#include "clipboard.h"
#include "clipsync/clip_crypto.h"
#include "features/clipboard/clip_p2p_controller.h"
#include "features/clipboard/clip_preview.h"
#include "filesystem_utf8.h"
#include "network/lan/lan_identity.h"
#include "official_service_account.h"
#include "private_file.h"
#include "rd_log.h"
#include "runtime/gui_runtime.h"

namespace crossdesk {
namespace {
using namespace clipsync;
constexpr int kMaxReads = 10, kMaxWrites = 20;
constexpr size_t kMaxCards = 5;
constexpr auto kLateContents = std::chrono::seconds(10);

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}
[[maybe_unused]] const char* StateName(DeviceStatus::State state) {
  switch (state) {
    case DeviceStatus::State::Linked: return "linked";
    case DeviceStatus::State::Connecting: return "connecting";
    case DeviceStatus::State::Off: return "switched off";
    case DeviceStatus::State::KeyChanged: return "has a new key, waits for the user";
    case DeviceStatus::State::AccountUnreachable: return "the account's list is out of date";
    case DeviceStatus::State::Background: return "in the background";
    case DeviceStatus::State::NoDirectPath: return "no direct path";
    default: return "not found";
  }
}
bool IsPicture(const std::filesystem::path& path) {
  auto extension = path.extension().string();
  for (auto& c : extension)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  for (const char* known : {".png", ".jpg", ".jpeg", ".webp", ".gif", ".bmp", ".heic"})
    if (extension == known) return true;
  return false;
}
}  // namespace

ClipSyncOptions ClipSyncOptions::Parse(const std::string& json) {
  ClipSyncOptions options;
  const auto root = nlohmann::json::parse(json, nullptr, false);
  if (!root.is_object()) return options;
  try {
    options.enabled = root.value("enabled", options.enabled);
    options.asked = root.value("asked", options.asked);
    options.text = root.value("text", options.text);
    options.images = root.value("images", options.images);
    options.files = root.value("files", options.files);
    options.previews = root.value("previews", options.previews);
    options.copy_recordings = root.value("copy_recordings", options.copy_recordings);
    options.fetch_files = root.value("fetch_files", options.fetch_files);
    options.save_dir = root.value("save_dir", options.save_dir);
    options.addresses = root.value("addresses", options.addresses);
    options.other_networks = root.value("other_networks", options.other_networks);
    options.official_sign_in = root.value("official_sign_in", options.official_sign_in);
  } catch (const nlohmann::json::exception&) {
    // A damaged setting must not switch it on.
    options = {};
  }
  return options;
}
std::string ClipSyncOptions::Dump() const {
  return nlohmann::json{{"enabled", enabled},
                        {"asked", asked},
                        {"text", text},
                        {"images", images},
                        {"files", files},
                        {"previews", previews},
                        {"copy_recordings", copy_recordings},
                        {"fetch_files", fetch_files},
                        {"save_dir", save_dir},
                        {"addresses", addresses},
                        {"other_networks", other_networks},
                        {"official_sign_in", official_sign_in}}
      .dump(-1, ' ', true);
}

// Encodes pictures and makes previews, one after another.
struct ClipSyncController::Worker {
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<std::function<void()>> tasks;
  bool stopping = false;
  std::thread thread{[this] {
    std::unique_lock lock(mutex);
    while (true) {
      wake.wait(lock, [this] { return stopping || !tasks.empty(); });
      if (stopping) return;
      auto task = std::move(tasks.front());
      tasks.pop_front();
      lock.unlock();
      task();
      task = {};
      lock.lock();
    }
  }};
  ~Worker() {
    {
      std::lock_guard lock(mutex);
      stopping = true;
    }
    wake.notify_all();
    thread.join();
  }
  void Post(std::function<void()> task) {
    {
      std::lock_guard lock(mutex);
      tasks.push_back(std::move(task));
    }
    wake.notify_one();
  }
};

const char* ClipSyncController::Platform() {
#if defined(_WIN32)
  return "windows";
#elif defined(__APPLE__)
  return "macos";
#else
  return "linux";
#endif
}
std::string ClipSyncController::ComputerName() {
  char name[256] = {};
  if (gethostname(name, sizeof(name) - 1) != 0 || !name[0]) return "YunDesk";
  std::string text(name);
  // "MacBook.local"
  if (text.size() > 6 && text.compare(text.size() - 6, 6, ".local") == 0)
    text.resize(text.size() - 6);
  return text;
}

ClipSyncController::ClipSyncController(GuiRuntime& owner) : owner_(owner) {}
ClipSyncController::~ClipSyncController() { Shutdown(); }

void ClipSyncController::Initialize() {
#if !defined(__OHOS__)
  options_ = ClipSyncOptions::Parse(owner_.config_center_->GetClipSyncSettings());
  roster_file_ = owner_.path_manager_->GetConfigPath() / "clip-sync" / "devices.json";
  inbox_ = owner_.path_manager_->GetCachePath() / "clip-sync" / "inbox";
  if (options_.enabled) Start();
#endif
}
void ClipSyncController::Shutdown() {
  Stop();
  p2p_.reset();
}

std::string ClipSyncController::public_key() const {
  return owner_.trusted_devices_ ? owner_.trusted_devices_->PublicKey() : std::string{};
}

Settings ClipSyncController::ServiceSettings() const {
  Settings settings;
  settings.send[0] = settings.receive[0] = options_.text;
  settings.send[1] = settings.receive[1] = options_.images;
  settings.send[2] = settings.receive[2] = options_.files;
  settings.fetch_images = std::numeric_limits<uint64_t>::max();
  settings.fetch_files = options_.fetch_files;
  settings.inbox = inbox_;
  return settings;
}

void ClipSyncController::Start() {
  if (service_ || owner_.unattended_host_) return;
  if (!owner_.trusted_devices_) {
    LOG_ERROR("Clipboard sync needs the identity of this device, which is unavailable");
    return;
  }
  try {
    std::error_code ec;
    private_file::EnsureDirectory(roster_file_.parent_path(), true);
    private_file::EnsureDirectory(inbox_.parent_path(), true);
    std::filesystem::create_directories(inbox_, ec);
    ClipService::Options options;
    const auto* identity = owner_.trusted_devices_.get();
    options.signer = {identity->PublicKey(),
                      [identity](std::string_view text) { return identity->Sign(text); }};
    options.self.name = ComputerName();
    options.self.platform = Platform();
    own_id_ = owner_.client_id_;
    if (!own_id_.empty()) options.self.ids = {own_id_};
    options.settings = ServiceSettings();
    if (std::filesystem::exists(roster_file_, ec))
      options.saved_roster = private_file::Read(roster_file_);
    options.save_roster = [file = roster_file_](const std::string& text) {
      try {
        private_file::Write(file, text);
      } catch (const std::exception& error) {
        LOG_ERROR("Cannot save the clipboard sync devices: {}", error.what());
      }
    };
    // What is on the clipboard now was copied before, and stays.
    options.baseline = NowMs();
#if !defined(__OHOS__)
    last_change_ = Clipboard::ChangeCount();
#endif
    worker_ = std::make_unique<Worker>();
    ClipObserver& observer = *this;
    service_ = std::make_unique<ClipService>(std::move(options), observer);
    if (!p2p_) p2p_ = std::make_unique<ClipP2pController>(owner_, roster_file_.parent_path());
  } catch (const std::exception& error) {
    LOG_ERROR("Cannot start clipboard sync: {}", error.what());
    service_.reset();
    worker_.reset();
    return;
  }
  {
    std::lock_guard lock(door_->mutex);
    door_->service = service_.get();
  }
  if (account_) service_->SetAccountDevices(*account_);
  for (const auto& address : options_.addresses) service_->AddAddress(address);
  if (paused_) service_->SetPaused(true);
  LOG_INFO("Clipboard sync started");
}

void ClipSyncController::Stop() {
  {
    std::lock_guard lock(door_->mutex);
    door_->service = nullptr;
  }
  DropOffer();
  worker_.reset();  // It uses the service.
  if (service_) {
    service_->Stop();
    service_.reset();
    if (p2p_) p2p_->ServiceStopped();
    LOG_INFO("Clipboard sync stopped");
  }
  {
    std::lock_guard lock(events_mutex_);
    events_.clear();
  }
  pending_.clear();
  saved_files_.clear();
  devices_.clear();
  cards_.clear();
  notices_.clear();
  pairing_ = {};
  network_blocked_ = false;
  sign_in_ = Carrier::SignIn::Off;
  self_meeting_.clear();
  ++revision_;
}

bool ClipSyncController::SetOptions(const ClipSyncOptions& options) {
  if (owner_.config_center_->SetClipSyncSettings(options.Dump()) != 0) return false;
  const auto previous = std::exchange(options_, options);
  ++revision_;
  if (!options_.enabled) {
    Stop();
    paused_ = false;
    return true;
  }
  if (!service_) {
    Start();
    return service_ != nullptr;
  }
  service_->Configure(ServiceSettings());
  for (const auto& address : options_.addresses)
    if (std::find(previous.addresses.begin(), previous.addresses.end(), address) ==
        previous.addresses.end())
      service_->AddAddress(address);
  return true;
}

void ClipSyncController::Pause(int minutes) {
  paused_ = true;
  resume_at_ = minutes > 0 ? std::chrono::steady_clock::now() + std::chrono::minutes(minutes)
                           : std::chrono::steady_clock::time_point{};
  if (service_) service_->SetPaused(true);
  ++revision_;
}
void ClipSyncController::Resume() {
  if (!std::exchange(paused_, false)) return;
#if !defined(__OHOS__)
  last_change_ = Clipboard::ChangeCount();  // Nothing from the pause goes out.
#endif
  if (service_) {
    service_->CopiedPrivately();
    service_->SetPaused(false);
  }
  ++revision_;
}

void ClipSyncController::SetAccountDevices(
    std::optional<std::vector<Roster::AccountEntry>> entries) {
  const bool signed_out = !entries;
  account_ = std::move(entries);
  if (!service_) {
    // Own devices must not come back when it is switched on again.
    std::error_code ec;
    if (signed_out && std::filesystem::exists(roster_file_, ec)) {
      try {
        Roster roster(public_key(), [this](const std::string& text) {
          private_file::Write(roster_file_, text);
        });
        roster.Load(private_file::Read(roster_file_));
        roster.SignOut();
      } catch (const std::exception& error) {
        LOG_ERROR("Cannot update the clipboard sync devices: {}", error.what());
      }
    }
    return;
  }
  if (account_) service_->SetAccountDevices(*account_);
  else service_->SignOut();
}

bool ClipSyncController::Covers(const std::string& remote_id) const {
  if (!service_ || paused_ || !options_.files) return false;
  // A controller appears under its ID with a prefix.
  const auto id = remote_id.compare(0, 2, "C-") == 0 ? remote_id.substr(2) : remote_id;
  return !id.empty() && std::any_of(devices_.begin(), devices_.end(), [&](const auto& device) {
    return device.state == DeviceStatus::State::Linked &&
           std::find(device.ids.begin(), device.ids.end(), id) != device.ids.end();
  });
}
bool ClipSyncController::OtherNetworksAvailable() const {
  return ClipP2pController::Available(owner_, options_, official_allowed_);
}
void ClipSyncController::SetAccountName(const std::string& name, const std::string& uid) {
  if (name == account_name_ && uid == account_uid_) return;
  account_name_ = name;
  account_uid_ = uid;
  const bool allowed = MayUseOfficialRelay(name) || MayUseOfficialRelay(uid);
  if (std::exchange(official_allowed_, allowed) != official_allowed_) ++revision_;
}
bool ClipSyncController::Linked() const {
  return std::any_of(devices_.begin(), devices_.end(), [](const auto& device) {
    return device.state == DeviceStatus::State::Linked;
  });
}

std::vector<ClipSyncController::Notice> ClipSyncController::TakeNotices() {
  return std::exchange(notices_, {});
}

void ClipSyncController::Tick(bool external_change) {
  if (!service_) return;
  if (paused_ && resume_at_ != std::chrono::steady_clock::time_point{} &&
      std::chrono::steady_clock::now() >= resume_at_)
    Resume();
  std::deque<std::function<void()>> events;
  {
    std::lock_guard lock(events_mutex_);
    events.swap(events_);
  }
  for (const auto& event : events) event();
  p2p_->Update(*service_, options_, official_allowed_);
  const auto now = std::chrono::steady_clock::now();
  if (external_change || now >= next_sample_) {
    next_sample_ = now + std::chrono::milliseconds(80);
    Sample(external_change);
  }
  ApplyPending();
  if (offer_ && !OwnsClipboard()) {
    // Something else is on the clipboard. A paste that has begun still gets its
    // files, so the offer stays for a moment after they have arrived.
    if (offer_until_ == std::chrono::steady_clock::time_point{}) {
      const bool running = std::any_of(cards_.begin(), cards_.end(), [&](const Card& card) {
        return card.item.id == offer_item_ && card.transfer &&
               (card.transfer->state == Transfer::State::Receiving ||
                card.transfer->state == Transfer::State::Waiting);
      });
      if (!running) offer_until_ = now + std::chrono::seconds(10);
    } else if (now >= offer_until_) {
      DropOffer();
    }
  }
  if (now >= next_look_) {
    next_look_ = now + std::chrono::seconds(5);
    WatchSurroundings();
  }
}

void ClipSyncController::WatchSurroundings() {
  std::string network;
  try {
    for (const auto& iface : lan::LocalIpInterfaces()) network += iface.address + ' ';
  } catch (const std::exception&) {
    return;
  }
  // Also after sleep, when the addresses are often gone for a moment.
  if (network != network_) {
    if (!std::exchange(network_, network).empty()) service_->NetworkChanged();
  }
  if (own_id_ != owner_.client_id_) {
    own_id_ = owner_.client_id_;
    PeerInfo self;
    self.name = ComputerName();
    self.platform = Platform();
    if (!own_id_.empty()) self.ids = {own_id_};
    service_->SetSelf(self);
  }
}

void ClipSyncController::Sample(bool external_change) {
#if !defined(__OHOS__)
  if (!service_ || paused_) return;
  const auto change = Clipboard::ChangeCount();
  if (owner_.clipboard_.LocalSyncSuppressed()) {
    // Another feature uses the clipboard for a moment and puts it back.
    borrowed_ = true;
    return;
  }
  // A borrower that has returned the clipboard marks what it puts back. Anything
  // else there was copied by the user in the meantime.
  if (std::exchange(borrowed_, false) && !owner_.clipboard_.BorrowReturned()) {
    if (change != last_change_) Skipped("another feature used the clipboard", change);
    last_change_ = change;
    return;
  }
  if (change && change == last_change_ && change == late_change_ &&
      std::chrono::steady_clock::now() < late_until_ &&
      (Clipboard::HasImage() || SDL_HasClipboardText())) {
    // The rest of a copy that was looked at too early.
    late_until_ = {};
    last_change_ = 0;
  }
  if (change ? change == last_change_ : !external_change) return;
  const auto finish = [&] {
    last_change_ = change;
    failed_reads_ = 0;
  };
  if (change && change == owner_.clipboard_.last_write()) {
    // From a remote control session. It is not this user's own copy.
    Skipped("it came from a remote control session", change);
    service_->CopiedPrivately();
    return finish();
  }
  // Remote text that is being typed, and the earlier contents put back after it.
  if (Clipboard::IsRemoteWrite() || Clipboard::IsRestored()) {
    Skipped("YunDesk wrote it", change);
    return finish();
  }
  if (Clipboard::IsSensitive()) {
    Skipped("its application marked it as private or temporary", change);
    service_->CopiedPrivately();
    return finish();
  }
  auto files = Clipboard::GetFiles(SIZE_MAX);
  if (!files) {
    // Its owner is still busy with it, usually only for a moment.
    if (++failed_reads_ <= kMaxReads) return;
    Skipped("the copied files cannot be read", change);
    service_->CopiedPrivately();
    return finish();
  }
  const auto copied_at = NowMs();
  if (!files->empty()) {
    if (!change && *files == own_files_) return finish();
    bool any_readable = false;
    for (const auto& file : *files) {
      std::error_code ec;
      const auto p = PathFromUtf8(file);
      if (std::filesystem::is_directory(p, ec)) {
        (void)std::filesystem::directory_iterator(p, ec);
        if (!ec) {
          any_readable = true;
          break;
        }
      } else if (!ec && std::ifstream(p, std::ios::binary).good()) {
        any_readable = true;
        break;
      }
    }
    if (any_readable) {
      ++copies_;
      LOG_INFO("ClipSync sampled {} file(s) (change={}, linked={})", files->size(), change,
               LinkedCount());
      std::vector<std::filesystem::path> paths;
      for (const auto& file : *files) paths.push_back(PathFromUtf8(file));
      recording_item_.clear();
      worker_->Post([service = service_.get(), paths = std::move(paths)] {
        auto preview = paths.size() == 1 ? PreviewFile(paths[0]) : Preview{};
        service->CopiedFiles(paths, std::move(preview), Source::Copy);
      });
      return finish();
    }
    // Unreadable file URLs (e.g. sandboxed macOS WeChat cache paths): fall
    // through to pasteboard image bytes when present, without leaking filenames
    // as plain text.
    if (!Clipboard::HasImage()) {
      Skipped("the system does not let YunDesk open the copied files", change);
      service_->CopiedPrivately();
      return finish();
    }
    LOG_INFO("ClipSync falling back to pasteboard image for {} unreadable file(s) (change={})",
             files->size(), change);
  }
#ifdef __APPLE__
  auto image = Clipboard::GetImage();
#else
  struct ImageData {
    std::string bytes, mime;
  };
  std::optional<ImageData> image;
  if (auto bytes = Unbase64(Clipboard::GetImagePngBase64(size_t{1} << 30)); bytes.size() > 4)
    image = ImageData{std::move(bytes), {}};
  if (image) image->mime = image->bytes[0] == '\x89' ? "image/png" : "image/jpeg";
#endif
  if (image) {
    ++copies_;
    LOG_INFO("ClipSync sampled image ({} bytes, mime={}, change={}, linked={})",
             image->bytes.size(), image->mime, change, LinkedCount());
    worker_->Post([service = service_.get(), image = std::move(*image), copied_at]() mutable {
      CompactImage(image.bytes, image.mime);
      auto preview = PreviewImage(image.bytes);
      service->CopiedImage(std::move(image.bytes), std::move(image.mime), std::move(preview),
                           Source::Copy, copied_at);
    });
    return finish();
  }
  if (!SDL_HasClipboardText()) {
    if (Clipboard::HasImage() && ++failed_reads_ <= kMaxReads) return;
    Skipped("it is neither text nor a picture nor files, or cannot be read", change);
    // On macOS an application empties the clipboard, which counts as the change,
    // and adds the contents later. Chrome compresses a picture in between.
    if (change && late_change_ != change) {
      late_change_ = change;
      late_until_ = std::chrono::steady_clock::now() + kLateContents;
    }
    service_->CopiedPrivately();  // Something that cannot be passed on.
    return finish();
  }
  char* text = SDL_GetClipboardText();
  if (!text || !*text) {
    SDL_free(text);
    if (++failed_reads_ <= kMaxReads) return;
    Skipped("the copied text is empty or cannot be read", change);
    return finish();
  }
  ++copies_;
  LOG_INFO("ClipSync sampled text ({} bytes, change={}, linked={})", std::strlen(text), change,
           LinkedCount());
  service_->CopiedText(text);
  SDL_free(text);
  finish();
#else
  (void)external_change;
#endif
}

// Whoever wonders why a copy did not arrive finds the reason in the log.
void ClipSyncController::Skipped(const char* why, uint64_t change) const {
#ifdef __APPLE__
  const char* access = Clipboard::ReadAccess();
#else
  const char* access = "unknown";
#endif
  LOG_INFO("ClipSync did not send a copy: {} (change={}, read access={})", why, change, access);
  (void)why, (void)change, (void)access;
}
size_t ClipSyncController::LinkedCount() const {
  return static_cast<size_t>(std::count_if(devices_.begin(), devices_.end(), [](const auto& d) {
    return d.state == DeviceStatus::State::Linked;
  }));
}

void ClipSyncController::ApplyPending() {
#if !defined(__OHOS__)
  while (!pending_.empty()) {
    auto& next = pending_.front();
    if (paused_ || owner_.clipboard_.LocalSyncSuppressed()) return;
    const auto copies = copies_;
    Sample();
    if (copies != copies_) {
      // The user has just copied something. That is newer.
      service_->Applied(next.item.id, false);
      pending_.pop_front();
      continue;
    }
    if (failed_reads_ && !next.attempts) return;  // Look at the new copy first.
    const bool ok = Write(next.item, next.contents);
    if (!ok && ++next.attempts < kMaxWrites) return;  // Held by another program.
    if (!ok) LOG_ERROR("Cannot write what was copied on another device to the clipboard");
    last_change_ = Clipboard::ChangeCount();
    service_->Applied(next.item.id, ok);
    pending_.pop_front();
  }
#endif
}

bool ClipSyncController::OwnsClipboard() const {
#if !defined(__OHOS__)
  return offer_ && Clipboard::OwnsFileOffer(offer_);
#else
  return false;
#endif
}

void ClipSyncController::DropOffer() {
#if !defined(__OHOS__)
  if (!offer_) return;
  Clipboard::ClearFileOffer();
  offer_->Cancel();
  offer_.reset();
  offer_item_.clear();
  offer_until_ = {};
  last_change_ = Clipboard::ChangeCount();
#endif
}

void ClipSyncController::OfferFiles(const Item& item, const std::vector<FileEntry>& entries) {
#if !defined(__OHOS__)
  if (!service_ || paused_ || cards_.empty() || cards_.front().item.id != item.id ||
      !cards_.front().waiting)
    return;
  const auto copies = copies_;
  Sample();
  if (copies != copies_ || owner_.clipboard_.LocalSyncSuppressed()) return;
  std::vector<ClipboardFilePromise::Entry> files;
  for (const auto& entry : entries) {
#ifndef __APPLE__
    // Only the macOS side can paste whole folders.
    if (entry.directory || entry.path.find('/') != std::string::npos) return;
#endif
    if (files.size() >= 4096) return;
    if (!entry.directory)
      files.push_back({static_cast<uint32_t>(files.size() + 1), entry.path, entry.size});
  }
  if (files.empty()) return;
  DropOffer();
  auto offer = std::make_shared<ClipboardFilePromise>(std::move(files));
  offer->SetRequest([door = door_, id = item.id] {
    std::lock_guard lock(door->mutex);
    if (door->service) door->service->Fetch(id);
  });
  if (!Clipboard::SetFileOffer(offer)) {
    LOG_WARN("Cannot offer the files of another device to the clipboard");
    offer->Cancel();
    return;
  }
  offer_ = std::move(offer);
  offer_item_ = item.id;
  offer_until_ = {};
  last_change_ = Clipboard::ChangeCount();
  own_files_ = Clipboard::GetFiles().value_or(std::vector<std::string>{});
#else
  (void)item, (void)entries;
#endif
}

std::vector<std::filesystem::path> ClipSyncController::PersistReceivedFiles(
    const std::string& item_id,
    const std::vector<std::filesystem::path>& source_files) {
  if (options_.save_dir.empty() || source_files.empty()) return source_files;
  if (auto it = saved_files_.find(item_id); it != saved_files_.end()) return it->second;

  const std::filesystem::path target_dir = PathFromUtf8(options_.save_dir);
  std::error_code ec;
  std::filesystem::create_directories(target_dir, ec);
  if (ec || !std::filesystem::is_directory(target_dir, ec)) {
    LOG_WARN("ClipSync save_dir unavailable ({}): {}", options_.save_dir, ec.message());
    return source_files;
  }

  std::vector<std::filesystem::path> persisted;
  persisted.reserve(source_files.size());
  for (const auto& src : source_files) {
    const auto name = src.filename();
    if (name.empty()) {
      persisted.push_back(src);
      continue;
    }
    std::filesystem::path dst = target_dir / name;
    if (std::filesystem::exists(dst, ec)) {
      const auto stem = name.stem().u8string();
      const auto ext = name.extension().u8string();
      for (int i = 1; i <= 999; ++i) {
        const auto suffix = " (" + std::to_string(i) + ")";
        std::string candidate(stem.begin(), stem.end());
        candidate += suffix;
        candidate.append(ext.begin(), ext.end());
        dst = target_dir / PathFromUtf8(candidate);
        if (!std::filesystem::exists(dst, ec)) break;
      }
    }
    ec.clear();
    std::filesystem::copy(src, dst, std::filesystem::copy_options::recursive, ec);
    if (ec) {
      LOG_WARN("ClipSync failed to save received file to {}: {}", PathUtf8(dst), ec.message());
      persisted.push_back(src);
    } else {
      persisted.push_back(dst);
    }
  }
  if (saved_files_.size() >= kMaxCards) saved_files_.clear();
  saved_files_[item_id] = persisted;
  return persisted;
}

bool ClipSyncController::Write(const Item& item, const Contents& contents) {
#if !defined(__OHOS__)
  own_files_.clear();
  if (!contents.files.empty()) {
    const auto effective_files = PersistReceivedFiles(item.id, contents.files);
    std::vector<std::string> paths;
    for (const auto& file : effective_files) paths.push_back(PathUtf8(file));
    for (auto& card : cards_)
      if (card.item.id == item.id) card.files = effective_files;
    // A picture can be pasted into a document as well as into a folder.
    if (paths.size() == 1 && IsPicture(effective_files[0]) &&
        owner_.clipboard_.SetLocalImageFileWithoutSync(paths[0])) {
      own_files_ = paths;
      return true;
    }
    if (!owner_.clipboard_.SetLocalFilesWithoutSync(paths)) return false;
    own_files_ = paths;
    return true;
  }
  if (!contents.bytes) return false;
  if (item.kind == Kind::Image)
    return owner_.clipboard_.SetLocalTextWithoutSync("\x01YUNDESK_IMG_PNG:" +
                                                     Base64(*contents.bytes));
  return owner_.clipboard_.SetLocalTextWithoutSync(*contents.bytes, true);
#else
  (void)item, (void)contents;
  return false;
#endif
}

void ClipSyncController::CopyRecording(const std::string& path, bool edited) {
#if !defined(__OHOS__)
  if (path.empty() || !owner_.clipboard_.SetLocalFilesWithoutSync({path})) return;
  last_change_ = Clipboard::ChangeCount();
  own_files_ = {path};
  if (!service_ || paused_) return;
  worker_->Post([this, service = service_.get(), file = PathFromUtf8(path), edited,
                 replaces = edited ? recording_item_ : std::string{}] {
    service->CopiedFiles({file}, PreviewFile(file), Source::Recording, replaces,
                         [this](std::string item) {
                           Queue([this, item] { recording_item_ = item; });
                         });
  });
#else
  (void)path, (void)edited;
#endif
}

// --- Called on the service's thread ----------------------------------------

void ClipSyncController::Queue(std::function<void()> event) {
  {
    std::lock_guard lock(events_mutex_);
    events_.push_back(std::move(event));
  }
  owner_.WakeRuntime();
}
void ClipSyncController::Apply(const Item& item, const Contents& contents) {
  Queue([this, item, contents] {
    // Only the newest matters. The service has already forgotten the others.
    pending_.clear();
    pending_.push_back({item, contents});
  });
}
void ClipSyncController::ItemArrived(const Item& item, const std::string& device, bool fetching) {
  Queue([this, item, device, fetching] {
    ++revision_;
    Card card;
    card.item = item;
    card.device = device;
    card.waiting = !fetching;
    card.changed = std::chrono::steady_clock::now();
    if (!item.replaces.empty())
      cards_.erase(std::remove_if(cards_.begin(), cards_.end(),
                                  [&](const Card& c) { return c.item.id == item.replaces; }),
                   cards_.end());
    cards_.push_front(std::move(card));
    if (cards_.size() > kMaxCards) cards_.pop_back();
    if (!fetching && item.kind == Kind::Files && service_) service_->List(item.id);
  });
}
void ClipSyncController::TransferChanged(const Transfer& transfer) {
  Queue([this, transfer] {
    ++revision_;
    for (auto& card : cards_) {
      if (card.item.id != transfer.item) continue;
      if (!card.transfer || card.transfer->state != transfer.state)
        card.changed = std::chrono::steady_clock::now();
      card.transfer = transfer;
      if (!transfer.files.empty()) {
        card.files = transfer.state == Transfer::State::Completed
                         ? PersistReceivedFiles(transfer.item, transfer.files)
                         : transfer.files;
      }
      card.waiting = transfer.state == Transfer::State::Failed ||
                     transfer.state == Transfer::State::Cancelled;
    }
    if (!offer_ || transfer.item != offer_item_) return;
    if (transfer.state == Transfer::State::Completed) {
      const auto effective_files = PersistReceivedFiles(transfer.item, transfer.files);
      auto files = std::make_shared<ClipboardFilePromise::Files>();
      for (const auto& file : effective_files) files->paths.push_back(PathUtf8(file));
      offer_->Resolve(std::move(files));
    } else if (transfer.state == Transfer::State::Failed ||
               transfer.state == Transfer::State::Cancelled) {
      offer_->Fail();
      DropOffer();
    }
  });
}
void ClipSyncController::FilesListed(const Item& item, const std::vector<FileEntry>& entries) {
  Queue([this, item, entries] { OfferFiles(item, entries); });
}
void ClipSyncController::DevicesChanged(const std::vector<DeviceStatus>& devices) {
  Queue([this, devices] {
    ++revision_;
    const auto before = std::exchange(devices_, devices);
    for (const auto& status : devices_) {
      if (std::any_of(before.begin(), before.end(), [&](const auto& old) {
            return old.device.key == status.device.key && old.state == status.state &&
                   old.across_networks == status.across_networks;
          }))
        continue;
      LOG_INFO("ClipSync device {} ({}): {}{}", Fingerprint(status.device.key).substr(0, 8),
               status.device.platform, StateName(status.state),
               status.across_networks ? ", across networks" : "");
    }
  });
}
void ClipSyncController::PairingChanged(const PairingStatus& status) {
  Queue([this, status] {
    ++revision_;
    pairing_ = status;
  });
}
void ClipSyncController::DeviceJoined(const Device& device) {
  Queue([this, device] {
    ++revision_;
    notices_.push_back({Notice::Kind::Joined, device.name, device.key, 0});
  });
}
void ClipSyncController::DeviceKeyChanged(const Device& device) {
  Queue([this, device] {
    ++revision_;
    notices_.push_back({Notice::Kind::KeyChanged, device.name, device.key, 0});
  });
}
void ClipSyncController::NetworkBlocked(bool blocked) {
  if (blocked) LOG_WARN("The system does not let clipboard sync use the local network");
  Queue([this, blocked] {
    ++revision_;
    network_blocked_ = blocked;
  });
}
void ClipSyncController::SignInChanged(Carrier::SignIn state) {
  Queue([this, state] {
    ++revision_;
    sign_in_ = state;
  });
}
void ClipSyncController::SelfMeetingChanged(const std::string& meeting) {
  Queue([this, meeting] {
    if (self_meeting_ == meeting) return;
    self_meeting_ = meeting;
    ++revision_;
  });
}
void ClipSyncController::FilesSkipped(size_t count) {
  Queue([this, count] {
    ++revision_;
    notices_.push_back({Notice::Kind::FilesSkipped, {}, {}, count});
  });
}

}  // namespace crossdesk

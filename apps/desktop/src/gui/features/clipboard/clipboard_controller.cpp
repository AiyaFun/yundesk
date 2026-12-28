#include "features/clipboard/clipboard_controller.h"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>

#include <cstring>
#include <shared_mutex>
#include <tuple>
#include <utility>

#include "rd_log.h"
#include "runtime/gui_runtime.h"
#include "web_clipboard_protocol.h"
#include "clipboard.h"

namespace crossdesk {
namespace {

bool ConnectedViewer(const gui_detail::RemoteSession& session) {
  return !session.closing_ && session.peer_ &&
         session.connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
}

ClipboardController::LocalUpdate PendingLocalUpdate() {
#if defined(__linux__) && !defined(__OHOS__)
  // Consume X11 notifications before enabling a recipient. Other active
  // recipients still need to see copies made while this device was paused.
  SDL_PumpEvents();
  SDL_Event event;
  bool changed = false;
  while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_CLIPBOARD_UPDATE,
                        SDL_EVENT_CLIPBOARD_UPDATE) > 0)
    changed |= !event.clipboard.owner;
  if (changed) return ClipboardController::LocalUpdate::ExternalChange;
#endif
  return ClipboardController::LocalUpdate::Check;
}

uint64_t CurrentChange() {
#ifdef __OHOS__
  return 0;
#else
  return Clipboard::ChangeCount();
#endif
}

// Windows rewrites line endings; that alone is not a different value.
bool SameText(std::string_view a, std::string_view b) {
  size_t i = 0, j = 0;
  const auto skip = [](std::string_view text, size_t& at) {
    if (at + 1 < text.size() && text[at] == '\r' && text[at + 1] == '\n') ++at;
  };
  while (true) {
    skip(a, i); skip(b, j);
    if (i == a.size() || j == b.size()) return i == a.size() && j == b.size();
    if (a[i++] != b[j++]) return false;
  }
}

constexpr int kMaxRemoteWriteFailures = 20;
constexpr int kMaxClipboardReadFailures = 10;
constexpr auto kLateContents = std::chrono::seconds(10);
constexpr auto kDuplicateCopyWindow = std::chrono::milliseconds(400);

} // namespace

struct ClipboardController::WebSession {
  std::weak_ptr<PeerEventHandler> events;
  web_clipboard::Assembler assembler;
  std::atomic<bool> ready{false};
};

ClipboardController::ClipboardController(GuiRuntime &owner) : owner_(owner) {}
ClipboardController::~ClipboardController() { Shutdown(); }

void ClipboardController::SetEventType(uint32_t event_type) {
  event_type_ = event_type;
}

uint32_t ClipboardController::event_type() const { return event_type_; }

void ClipboardController::Initialize(bool sync_enabled) {
  sampled_change_.reset();
  next_poll_ = {};
  last_text_.clear();
  pending_text_retry_.reset();
  pending_files_retry_ = false;
  deferred_local_session_.reset();
  last_files_.clear();
  local_files_ = false;
  deferred_file_session_.reset();

  sync_generation_.store(sync_enabled ? ++next_sync_generation_ : 0);
  events_enabled_.store(true, std::memory_order_release);
}

void ClipboardController::SetSyncEnabled(bool enabled) {
  if (enabled == (sync_generation_.load() != 0)) return;
  sampled_change_.reset();
  last_text_.clear();
  pending_text_retry_.reset();
  pending_files_retry_ = false;
  last_files_.clear();
  local_files_ = false;
  deferred_local_session_.reset();
  deferred_file_session_.reset();
  if (enabled) {
    const auto update = PendingLocalUpdate();
    sync_generation_.store(++next_sync_generation_);
    HandleLocalUpdate(update);
    return;
  }

  sync_generation_.store(0);
  ++clipboard_revision_;
  std::function<void(bool)> write;
  decltype(pending_reads_) reads;
  {
    std::lock_guard lock(pending_mutex_);
    pending_remote_text_.reset();
    paste_gate_.Reset();
    pending_allowed_ = {};
    write.swap(pending_complete_);
    reads.swap(pending_reads_);
    pending_files_.reset();
  }
  if (write) write(false);
  for (auto& read : reads) read(std::nullopt);

  // Keep the negotiated channels, but finish outstanding requests and discard
  // partially assembled writes before the next generation starts.
  std::vector<std::tuple<std::string, std::shared_ptr<WebSession>, uint32_t>> interrupted;
  {
    std::lock_guard lock(web_sessions_mutex_);
    for (const auto& [remote, session] : web_sessions_) {
      if (const auto request = session->assembler.Cancel())
        interrupted.emplace_back(remote, session, request);
    }
  }
  for (const auto& [remote, session, request] : interrupted) {
    if (WebSessionActive(remote, session)) {
      const auto reply = web_clipboard::Frame(web_clipboard::kRejected, request);
      owner_.SendControllerData(remote, reply.data(), reply.size(), web_clipboard::kStream);
    }
  }
  RevokeFileOffers();
}

void ClipboardController::SetDeviceSyncEnabled(const std::string& device, bool enabled) {
  if (enabled) HandleLocalUpdate(PendingLocalUpdate());
  std::vector<std::string> revoke;
  {
    std::unique_lock lock(owner_.remote_sessions_mutex_);
    for (const auto& [id, session] : owner_.remote_sessions_) {
      if (session->device_preference_key_ != device) continue;
      session->clipboard_sync_enabled_ = enabled;
      if (!enabled) {
        ++session->input_generation_;
        if (deferred_local_session_.lock() == session) deferred_local_session_.reset();
        if (deferred_file_session_.lock() == session) deferred_file_session_.reset();
        revoke.push_back(id);
      }
    }
  }
  for (const auto& id : revoke) RevokeSessionFileOffers(id);
  if (enabled) HandleLocalUpdate();
}

void ClipboardController::Shutdown() {
  sync_generation_.store(0);
  events_enabled_.store(false, std::memory_order_release);
  StopFiles();
  pending_text_retry_.reset();
  pending_files_retry_ = false;
  deferred_local_session_.reset();
  {
    std::lock_guard lock(web_sessions_mutex_);
    web_sessions_.clear();
  }
  std::lock_guard<std::mutex> lock(pending_mutex_);
  pending_remote_text_.reset();
  pending_complete_ = {};
  pending_allowed_ = {};
  pending_reads_.clear();
  paste_gate_.Suspend();
}

bool ClipboardController::WebSessionActive(
    const std::string& remote_id, const std::shared_ptr<WebSession>& session) {
  if (!session || !events_enabled_.load(std::memory_order_acquire) ||
      !owner_.IsAuthorizedController(remote_id)) return false;
  const auto events = session->events.lock();
  if (!events || events != owner_.ControllerEvents(remote_id) ||
      !events->DataAllowed()) return false;
  std::lock_guard lock(web_sessions_mutex_);
  const auto found = web_sessions_.find(remote_id);
  return found != web_sessions_.end() && found->second == session;
}

void ClipboardController::ForgetWeb(const std::string& remote_id) {
  std::lock_guard lock(web_sessions_mutex_);
  web_sessions_.erase(remote_id);
}

void ClipboardController::ReceiveWeb(const char* data, size_t size,
                                      const std::string& remote_id,
                                      PeerEventHandler* source) {
  namespace clip = web_clipboard;
  if (!events_enabled_.load(std::memory_order_acquire) || owner_.unattended_host_ ||
      !owner_.IsAuthorizedController(remote_id) || !data ||
      size < clip::kHeaderBytes || size > clip::kHeaderBytes + clip::kChunkBytes)
    return;
  const auto events = owner_.ControllerEvents(remote_id);
  if (!events || events.get() != source || !events->DataAllowed()) return;
  const auto kind = clip::Read32(data), request = clip::Read32(data + 4);
  const bool hello = kind == clip::kHello && !request && size == clip::kHeaderBytes &&
                     clip::Read32(data + 8) == clip::kVersion && !clip::Read32(data + 12);
  std::shared_ptr<WebSession> session;
  std::string message;
  const auto generation = sync_generation_.load();
  {
    std::lock_guard lock(web_sessions_mutex_);
    if (!events_enabled_.load(std::memory_order_relaxed)) return;
    auto found = web_sessions_.find(remote_id);
    if (hello) {
      // A new application handshake also invalidates unfinished writes from
      // an earlier channel on the same controller connection.
      session = std::make_shared<WebSession>();
      session->events = events;
      web_sessions_[remote_id] = session;
    } else {
      if (found == web_sessions_.end() || found->second->events.lock() != events) return;
      session = found->second;
    }
    if (!hello && kind != clip::kRead && kind != clip::kClear) {
      if (!session->ready.load(std::memory_order_acquire) ||
          kind != clip::kText || !request) return;
      if (generation && generation == sync_generation_.load())
        message = session->assembler.Receive(std::string_view(data, size));
    }
  }
  if (hello) {
    if (!WebSessionActive(remote_id, session)) return;
    const auto ready = clip::Frame(clip::kReady, 0, clip::kVersion);
    if (owner_.SendControllerData(remote_id, ready.data(), ready.size(),
                                  clip::kStream) == 0)
      session->ready.store(true, std::memory_order_release);
    return;
  }
  if ((kind == clip::kRead || kind == clip::kClear) &&
      (!session->ready.load(std::memory_order_acquire) || !request ||
       size != clip::kHeaderBytes)) return;
  if (!generation || generation != sync_generation_.load()) {
    // One rejection per write even if it spans multiple transport frames.
    if ((kind != clip::kText || !clip::Read32(data + 12) || !message.empty()) &&
        WebSessionActive(remote_id, session)) {
      const auto rejected = clip::Frame(clip::kRejected, request);
      owner_.SendControllerData(remote_id, rejected.data(), rejected.size(), clip::kStream);
    }
    return;
  }
  if (kind == clip::kRead) {
    const auto send = [this, remote_id, session](const std::string& frame) {
      return WebSessionActive(remote_id, session) &&
          owner_.SendControllerData(remote_id, frame.data(), frame.size(), clip::kStream) == 0;
    };
    if (!QueueRead(generation, [send, request](std::optional<std::string> text) {
      if (!text) send(clip::Frame(clip::kRejected, request));
      else if (text->empty()) send(clip::Frame(clip::kEmpty, request));
      else if (!clip::SendText(*text, request, 16 * 1024, send))
        send(clip::Frame(clip::kRejected, request));
    })) send(clip::Frame(clip::kRejected, request));
    return;
  }
  if (kind == clip::kClear) message = clip::Frame(clip::kText, request);
  if (message.empty()) return;
  const std::weak_ptr<WebSession> weak = session;
  auto allowed = [this, remote_id, weak] {
    return WebSessionActive(remote_id, weak.lock());
  };
  auto complete = [this, remote_id, request, allowed](bool applied) {
    if (!allowed()) return;
    const auto ack = clip::Frame(applied ? clip::kApplied : clip::kRejected, request);
    owner_.SendControllerData(remote_id, ack.data(), ack.size(), clip::kStream);
  };
  message.erase(0, clip::kHeaderBytes);
  if (!TryQueueRemoteText(generation, std::move(message), {}, complete, std::move(allowed)))
    complete(false);
}

int ClipboardController::SendToController(const std::string& remote_id,
                                          const std::string& text) {
  std::shared_ptr<WebSession> session;
  {
    std::lock_guard lock(web_sessions_mutex_);
    const auto found = web_sessions_.find(remote_id);
    if (found != web_sessions_.end()) session = found->second;
  }
  if (!session) {
    const auto events = owner_.ControllerEvents(remote_id);
    return SendNativeText(remote_id, events.get(), text, [&](std::string_view packet) {
      return owner_.SendControllerData(remote_id, packet.data(), packet.size(),
                                       owner_.clipboard_label_.c_str());
    });
  }
  if (text.size() > web_clipboard::kMaxTextBytes) {
    ReportTextError(remote_id, text.size(), web_clipboard::kMaxTextBytes);
    return 0;
  }
  if (!session->ready.load(std::memory_order_acquire)) return 0;
  // Framing belongs to CrossDesk. Keep each complete packet within 16 KiB.
  return web_clipboard::SendText(text, 0, 16 * 1024,
      [this, &remote_id, &session](const std::string& frame) {
        return WebSessionActive(remote_id, session) &&
               owner_.SendControllerData(remote_id, frame.data(), frame.size(),
                                        web_clipboard::kStream) == 0;
      }) ? 0 : -1;
}

void ClipboardController::ReceiveNativeText(const char* data, size_t size, const std::string& remote,
    PeerEventHandler& source, const std::shared_ptr<gui_detail::RemoteSession>& viewer) {
  const auto generation = sync_generation_.load();
  if (!generation || !data ||
      (viewer && (!viewer->clipboard_sync_enabled_ || viewer->view_only_ || !viewer->stream_window_open_)) ||
      (!viewer && !owner_.IsAuthorizedController(remote))) return;
  auto value = source.ClipboardText().Receive(remote, {data, size}, generation);
  if (value.text.empty()) {
    if (value.incomplete) paste_gate_.OnChunk(remote);
    else paste_gate_.OnTransferEnded(remote);
    return;
  }
  auto allowed = [this, remote, viewer, connection = value.connection] {
    return !connection.expired() &&
           (viewer ? (viewer->clipboard_sync_enabled_ && !viewer->view_only_ && viewer->stream_window_open_)
                   : owner_.IsAuthorizedController(remote));
  };
  TryQueueRemoteText(generation, std::move(value.text), viewer ? remote : std::string{},
                     {}, std::move(allowed));
  paste_gate_.OnTransferEnded(remote);
}

bool ClipboardController::TryQueueRemoteText(uint64_t generation, std::string text,
                                             const std::string& remote_id,
                                             std::function<void(bool)> complete,
                                             std::function<bool()> allowed) {
  if (!generation || !events_enabled_.load() || (text.empty() && !complete)) return false;
  const auto session =
      remote_id.empty() ? nullptr : owner_.FindRemoteSession(remote_id);
  const auto input_generation = session ? session->input_generation_.load() : 0;
  std::function<void(bool)> superseded;
  {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    if (generation != sync_generation_.load() || !events_enabled_.load() ||
        (!remote_id.empty() && (!session || !session->clipboard_sync_enabled_ ||
                                session->view_only_ || !session->stream_window_open_))) {
      return false;
    }
    // Only the newest clipboard value matters. Replacing it also bounds the
    // amount of memory a busy or malicious peer can queue.
    paste_gate_.OnQueued(text.size());
    pending_remote_text_ = std::move(text);
    remote_write_failures_ = 0;
    pending_remote_id_ = remote_id;
    pending_session_ = session;
    pending_generation_ = input_generation;
    superseded = std::move(pending_complete_);
    pending_complete_ = std::move(complete);
    pending_allowed_ = std::move(allowed);
  }
  if (superseded) superseded(false);

  SDL_Event event{};
  event.type = event_type_;
  if (event_type_ != 0 && !SDL_PushEvent(&event)) {
    // MainLoop also drains the pending value after its wait timeout.
    LOG_WARN("Failed to wake SDL loop for remote clipboard text: {}",
             SDL_GetError());
  }
  owner_.WakeRuntime();
  return true;
}

bool ClipboardController::QueueRead(uint64_t generation,
                                    std::function<void(std::optional<std::string>)> complete) {
  {
    std::lock_guard lock(pending_mutex_);
    if (generation != sync_generation_.load() || !events_enabled_.load() || pending_reads_.size() >= 32) return false;
    pending_reads_.push_back(std::move(complete));
  }
  SDL_Event event{};
  event.type = event_type_;
  if (event_type_) SDL_PushEvent(&event);
  owner_.WakeRuntime();
  return true;
}

void ClipboardController::ApplyPendingRemoteText() {
  if (!sync_generation_.load()) {
    return;
  }
  ApplyPendingWrite();
  ApplyPendingFiles();
  std::deque<std::function<void(std::optional<std::string>)>> reads;
  {
    std::lock_guard lock(pending_mutex_);
    reads.swap(pending_reads_);
  }
  if (!reads.empty()) {
    char* value = SDL_GetClipboardText();
    const std::optional<std::string> text = value ? std::optional<std::string>{value} : std::nullopt;
    SDL_free(value);
    for (auto& complete : reads) complete(text);
  }
}

void ClipboardController::ApplyPendingWrite() {
  std::optional<std::string> pending_text;
  std::string source_id;
  std::weak_ptr<gui_detail::RemoteSession> source_session;
  uint64_t generation = 0;
  uint64_t write = 0;
  std::function<void(bool)> complete;
  std::function<bool()> allowed;
  {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    pending_text.swap(pending_remote_text_);
    source_id.swap(pending_remote_id_);
    source_session.swap(pending_session_);
    generation = pending_generation_;
    complete.swap(pending_complete_);
    allowed.swap(pending_allowed_);
    write = paste_gate_.BeginWrite();
  }
  struct Written {
    ClipboardPasteGate& gate;
    uint64_t write;
    bool retrying = false;
    ~Written() { if (!retrying) gate.OnWritten(write); }
  } written_guard{paste_gate_, write};
  if (!source_id.empty()) {
    auto props = owner_.FindRemoteSession(source_id);
    if (!props || props != source_session.lock() ||
        !props->clipboard_sync_enabled_ || props->view_only_ ||
        !props->stream_window_open_ ||
        generation != props->input_generation_.load()) {
      if (complete) complete(false);
      return;
    }
  }
  if (!pending_text || (allowed && !allowed())) {
    if (complete) complete(false);
    return;
  }

  // Always apply remote writes: the local OS clipboard may have changed since
  // the last poll, even when the received text still matches last_text_.
  const bool written = SetLocalTextWithoutSync(*pending_text);
  if (!written) {
    // Another application may briefly hold the clipboard. Losing this value
    // would leave the previous one to be pasted, so try again on later ticks.
    std::lock_guard lock(pending_mutex_);
    if (pending_remote_text_ || !sync_generation_.load()) {
      // A newer value already superseded this one.
    } else if (++remote_write_failures_ < kMaxRemoteWriteFailures) {
      pending_remote_text_ = std::move(pending_text);
      pending_remote_id_ = std::move(source_id);
      pending_session_ = source_session;
      pending_generation_ = generation;
      pending_complete_ = std::move(complete);
      pending_allowed_ = std::move(allowed);
      written_guard.retrying = true;
      return;
    } else {
      LOG_ERROR("Giving up on a remote clipboard value after {} attempts",
                remote_write_failures_);
    }
  }
  if (complete) complete(written);
}

bool ClipboardController::SetLocalTextWithoutSync(std::string text, bool plain) {
  static constexpr std::string_view kYunDeskImagePrefix = "\x01YUNDESK_IMG_PNG:";
  static constexpr std::string_view kYunDeskImagePlainPrefix = "YUNDESK_IMG_PNG:";
  static constexpr std::string_view kDataPngPrefix = "data:image/png;base64,";
  static constexpr std::string_view kDataJpgPrefix = "data:image/jpeg;base64,";
  size_t image_prefix_len = 0;
  if (plain) {
    // Nothing to look for.
  } else if (text.size() > kYunDeskImagePrefix.size() &&
      text.compare(0, kYunDeskImagePrefix.size(), kYunDeskImagePrefix) == 0) {
    image_prefix_len = kYunDeskImagePrefix.size();
  } else if (text.size() > kYunDeskImagePlainPrefix.size() &&
             text.compare(0, kYunDeskImagePlainPrefix.size(), kYunDeskImagePlainPrefix) == 0) {
    image_prefix_len = kYunDeskImagePlainPrefix.size();
  } else if (text.size() > kDataPngPrefix.size() &&
             text.compare(0, kDataPngPrefix.size(), kDataPngPrefix) == 0 &&
             text.find('\n') == std::string::npos) {
    image_prefix_len = kDataPngPrefix.size();
  } else if (text.size() > kDataJpgPrefix.size() &&
             text.compare(0, kDataJpgPrefix.size(), kDataJpgPrefix) == 0 &&
             text.find('\n') == std::string::npos) {
    image_prefix_len = kDataJpgPrefix.size();
  }
  const bool is_image = image_prefix_len > 0;
  // An incoming remote image supersedes any in-flight eager file materialization;
  // only accompanying text/HTML metadata should yield to an eager file offer.
  if (is_image || !file_offer_ || !file_offer_eager_) {
    ClearFileOffer();
    materialized_files_.reset();
  }
  if (is_image) {
    const auto b64 = text.substr(image_prefix_len);
    if (!Clipboard::SetImagePngBase64(b64)) {
      LOG_ERROR("Failed to write clipboard image ({} bytes base64)", b64.size());
      return false;
    }
    LOG_INFO("Applied remote clipboard image ({} bytes base64)", b64.size());
#ifndef __OHOS__
    sampled_change_ = last_write_ = Clipboard::ChangeCount();
#endif
    last_text_ = std::move(text);
    last_text_from_remote_ = true;
    holds_local_copy_ = false;
    pending_text_retry_.reset();
    ++clipboard_revision_;
    last_files_.clear(); local_files_ = false;
    deferred_file_session_.reset();
    deferred_local_session_.reset();
    return true;
  }
  if (!SDL_SetClipboardText(text.c_str())) {
    const char* sdl_err = SDL_GetError();
#ifndef __OHOS__
    if (!Clipboard::SetText(text)) {
      LOG_ERROR("Failed to write clipboard text (SDL: {}, native fallback also failed)",
                sdl_err ? sdl_err : "unknown");
      return false;
    }
    LOG_WARN("SDL_SetClipboardText failed ({}), succeeded via native clipboard fallback",
             sdl_err ? sdl_err : "unknown");
#else
    LOG_ERROR("Failed to write clipboard text: {}", sdl_err ? sdl_err : "unknown");
    return false;
#endif
  }

  // Record the write AND updated ChangeCount before SDL delivers its event.
#ifndef __OHOS__
  sampled_change_ = last_write_ = Clipboard::ChangeCount();
#endif
  last_text_ = std::move(text);
  last_text_from_remote_ = true;
  holds_local_copy_ = false;
  // A value we failed to send earlier is older than this one.
  pending_text_retry_.reset();
  ++clipboard_revision_;
  last_files_.clear(); local_files_ = false;
  deferred_file_session_.reset();
  deferred_local_session_.reset();
  return true;
}

bool ClipboardController::SetLocalFilesWithoutSync(const std::vector<std::string>& paths) {
  if (paths.empty()) return false;
  ClearFileOffer();
  materialized_files_.reset();
  if (!Clipboard::SetFiles(paths)) {
    LOG_ERROR("Failed to write clipboard files");
    return false;
  }
  sampled_change_ = last_write_ = Clipboard::ChangeCount();
  last_files_ = paths;
  last_text_.clear();
  local_files_ = false;
  ++clipboard_revision_;
  deferred_file_session_.reset();
  deferred_local_session_.reset();
  return true;
}

bool ClipboardController::SetLocalImageFileWithoutSync(const std::string& path) {
  if (path.empty()) return false;
  ClearFileOffer();
  materialized_files_.reset();
  if (!Clipboard::SetImageFile(path)) {
    LOG_ERROR("Failed to write clipboard image file");
    return false;
  }
  sampled_change_ = last_write_ = Clipboard::ChangeCount();
  last_files_ = {path};
  last_text_.clear();
  local_files_ = false;
  ++clipboard_revision_;
  deferred_file_session_.reset();
  deferred_local_session_.reset();
  return true;
}

bool ClipboardController::HasLocalRecipient() {
  {
    std::shared_lock lock(owner_.remote_sessions_mutex_);
    for (const auto& [_, session] : owner_.remote_sessions_) {
      if (!session || !session->clipboard_sync_enabled_ || !ConnectedViewer(*session)) continue;
      // Keep clipboard sampling alive whenever an interactive StreamWindow is
      // open (even while an external screenshot tool steals window/mouse focus!).
      if (local_files_ || file_offer_ || session->clipboard_focused_) return true;
      if (session->stream_window_open_ && !session->view_only_) return true;
    }
  }
  for (const auto& id : owner_.ConnectedControllers())
    if (owner_.IsAuthorizedController(id)) return true;
  return false;
}

bool ClipboardController::LocalSyncSuppressed() const {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
             .count() < suppress_local_sync_until_ms_.load(std::memory_order_acquire);
}

void ClipboardController::SuppressLocalSyncFor(std::chrono::milliseconds duration) {
  const auto until = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count() + duration.count();
  borrow_returned_.store(false, std::memory_order_release);
  suppress_local_sync_until_ms_.store(until, std::memory_order_release);
}

bool ClipboardController::BeginBorrow() {
  HandleLocalUpdate();
#ifndef __OHOS__
  // Files offered by a peer are downloaded when they are pasted. The offer ends
  // with the first change of the clipboard and cannot be put back.
  if (file_offer_ && Clipboard::OwnsFileOffer(file_offer_->offer)) return false;
#endif
  // The end is always reported; the limit only covers a borrower that hangs.
  SuppressLocalSyncFor(std::chrono::seconds(3));
  borrow_ = Borrow{suppress_local_sync_until_ms_.load(std::memory_order_acquire),
                   sampled_change_.has_value(), holds_local_copy_};
  return true;
}

void ClipboardController::EndBorrow(uint64_t handled_change) {
  if (!borrow_) return;
  const Borrow borrow = *borrow_;
  borrow_.reset();
  // Somebody else may have asked for a longer pause in the meantime.
  int64_t until = borrow.suppressed_until_ms;
  if (suppress_local_sync_until_ms_.compare_exchange_strong(until, 0, std::memory_order_acq_rel))
    borrow_returned_.store(true, std::memory_order_release);
  if (!borrow.sampled) {
    sampled_change_.reset();
  } else if (sampled_change_) {
    sampled_change_ = handled_change;
    holds_local_copy_ = borrow.holds_local_copy;
  }
  next_poll_ = {};
}

void ClipboardController::HandleLocalUpdate(LocalUpdate update) {
  if (!sync_generation_.load()) return;
  const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now_ms < suppress_local_sync_until_ms_.load(std::memory_order_acquire)) {
#ifndef __OHOS__
    const uint64_t cur_change = Clipboard::ChangeCount();
    if (cur_change && sampled_change_ != cur_change) holds_local_copy_ = false;
    if (cur_change) sampled_change_ = cur_change;
#endif
    return;
  }
  if (!HasLocalRecipient()) {
    if (sampled_change_) {
      sampled_change_.reset();
      last_files_.clear();
      last_text_.clear();
      local_files_ = false;
      deferred_file_session_.reset();
      deferred_local_session_.reset();
      SendLocalFiles(true);
    }
    next_poll_ = {};
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  if (update == LocalUpdate::Poll && now < next_poll_) return;
  uint64_t change = 0;
#ifndef __OHOS__
  change = Clipboard::ChangeCount();
#endif
  // Fast lightweight sequence-number check (80 ms) so local copy -> remote paste feels instant.
  const auto poll_interval = change ? std::chrono::milliseconds(80) : std::chrono::seconds(2);
  next_poll_ = now + poll_interval;
#ifndef __OHOS__
  if (change && sampled_change_ == change && late_change_ == change && now < late_until_ &&
      (Clipboard::HasImage() || SDL_HasClipboardText())) {
    // The rest of a copy that was looked at too early.
    late_until_ = {};
    sampled_change_ = 0;
  }
#endif
  if (change && sampled_change_ == change) {
    if (local_files_) SendLocalFiles(false);
    else SendDeferredLocalText();
    return;
  }
  const bool initial_sample = !sampled_change_;
  holds_local_copy_ = false;  // Until the new contents have been recorded.
  bool baseline = initial_sample;
  bool restored = false;
#ifndef __OHOS__
  // Ignore pasteboard states written by our own remote-clipboard receiver
  // (e.g. SetImageFile's FileURL + PNG + TIFF) so changeCount bumps from IME
  // or clipboard managers never echo remote images back as local file copies.
  // The same goes for files that wait on another device of the user.
  if (Clipboard::IsRemoteWrite() || owner_.clip_sync_.OwnsClipboard()) {
    if (initial_sample) baseline_during_typing_ = true;
    sampled_change_ = change;
    return;
  }
  // The user's earlier contents returned after typing remote text. They are
  // the baseline if sampling started while the clipboard was borrowed.
  restored = Clipboard::IsRestored();
  if (restored && baseline_during_typing_) baseline = true;
  struct SampleCommitGuard {
    ClipboardController& self;
    uint64_t expected_change;
    ~SampleCommitGuard() {
      if (self.sampled_change_ == expected_change) {
        self.baseline_during_typing_ = false;
      }
    }
  } commit_guard{*this, change};
  if (file_offer_) {
    if (file_offer_eager_) {
      // Eager background download has not written to the local pasteboard yet;
      // keep it alive while also allowing genuine local file copies below if needed.
      if (change && sampled_change_ == change) return;
    } else if (Clipboard::OwnsFileOffer(file_offer_->offer)) {
      sampled_change_ = change;
      return;
    } else {
      ClearFileOffer();
      ++clipboard_revision_;
    }
  }
  auto snapshot = Clipboard::GetFiles();
  if (!snapshot) return;
  auto files = std::move(*snapshot);
  if (!files.empty()) {
    oversized_text_bytes_ = 0;
    if (file_offer_ && file_offer_eager_ && files == eager_pasteboard_files_) {
      // Pasteboard still holds the pre-existing files from before the eager
      // background download started (e.g. changeCount bumped by IME restore).
      sampled_change_ = change;
      return;
    }
    if (!baseline && files == last_files_) {
      if (restored && !local_files_) {
        sampled_change_ = change;
        return;
      }
      if (local_files_ && (restored || (now - last_files_copy_at_) < std::chrono::seconds(5))) {
        sampled_change_ = change;
        holds_local_copy_ = true;
        SendLocalFiles(false);
        return;
      }
    }
    const bool changed = files != last_files_ || change != sampled_change_ ||
        (change == 0 && update == LocalUpdate::ExternalChange);
    sampled_change_ = change;
    if (changed) {
      if (file_offer_) ClearFileOffer();
      if (!baseline) ++clipboard_revision_;
      delivered_to_.clear();
      last_files_ = std::move(files); last_text_.clear(); local_files_ = !baseline;
      if (local_files_) last_files_copy_at_ = now;
      deferred_local_session_.reset(); deferred_file_session_.reset();
    }
    holds_local_copy_ = true;
    if (!baseline) SendLocalFiles(changed);
    return;
  }
#endif
  if (!last_files_.empty()) {
    ++clipboard_revision_;
    last_files_.clear(); local_files_ = false; deferred_file_session_.reset();
    SendLocalFiles(true);
  }
  auto try_sync_image = [&]() -> bool {
    static constexpr std::string_view kYunDeskImagePrefix = "\x01YUNDESK_IMG_PNG:";
    if (change && change == sampled_change_) return false;
    // One value is queued at once, and MiniRTC refuses more than about 18 MB
    // per channel. Leave room for base64; larger images are recompressed.
    static constexpr size_t kMaxImageRawBytes = 12 * 1024 * 1024;
    const size_t max_raw = std::min<size_t>(
        kMaxImageRawBytes,
        (ClipboardTextChannels::kMaxTextBytes - kYunDeskImagePrefix.size()) / 4 * 3);
    std::string b64 = Clipboard::GetImagePngBase64(max_raw);
    if (b64.empty()) {
      // If GetImagePngBase64 returned empty while HasImage() is true:
      // - When real text is also present (e.g. Excel/Word rich-text copy), fall
      //   through and sync the text instead of reporting a bogus image error.
      // - Only report an image-size error when there is no text to fall back to.
      if (Clipboard::HasImage() && !Clipboard::HasText()) {
        if (RetryClipboardRead(change)) return true;
        sampled_change_ = change;
        if (!baseline) {
          ++clipboard_revision_;
          ReportTextError({}, max_raw, max_raw);
        }
        return true;
      }
      return false;
    }
    std::string payload;
    payload.reserve(kYunDeskImagePrefix.size() + b64.size());
    payload.append(kYunDeskImagePrefix);
    payload.append(b64);
    sampled_change_ = change;
    oversized_text_bytes_ = 0;
    holds_local_copy_ = true;
    // As for text: copying the same image again must reach a peer that missed
    // it or whose clipboard moved on, but one copy may notify several times.
    const bool copied_again = payload == last_text_ && change && !baseline && !restored &&
        !last_text_from_remote_ && now - last_text_sent_at_ >= kDuplicateCopyWindow;
    if (payload != last_text_ || copied_again) {
      last_text_ = std::move(payload);
      last_text_from_remote_ = false;
      last_text_sent_at_ = now;
      delivered_to_.clear();
      deferred_local_session_.reset();
      if (!baseline) {
        ++clipboard_revision_;
        std::set<std::string> desktop_remotes;
        {
          std::lock_guard lock(file_sessions_mutex_);
          for (const auto& [remote, s] : file_sessions_) desktop_remotes.insert(remote);
        }
        std::set<std::string> mobile_targets;
        for (const auto& id : owner_.ConnectedControllers()) {
          if (owner_.IsAuthorizedController(id) && !desktop_remotes.count(id)) {
            mobile_targets.insert(id);
          }
        }
        {
          std::shared_lock slock(owner_.remote_sessions_mutex_);
          for (const auto& [rid, viewer] : owner_.remote_sessions_) {
            if (!viewer || viewer->closing_ || viewer->view_only_ ||
                !viewer->stream_window_open_ || !viewer->clipboard_sync_enabled_ ||
                viewer->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected ||
                desktop_remotes.count(rid)) {
              continue;
            }
            std::lock_guard vlock(viewer->remote_version_mutex_);
            if (viewer->remote_platform_ == HostPlatform::Android ||
                viewer->remote_platform_ == HostPlatform::IOS) {
              mobile_targets.insert(rid);
            }
          }
        }
        LOG_INFO("Syncing local clipboard image ({} bytes base64)", b64.size());
        SendToPeers(last_text_, &mobile_targets);
        static std::mutex img_dedup_mutex;
        static std::unordered_map<std::string, std::pair<size_t, std::chrono::steady_clock::time_point>> recent_imgs;
        const size_t img_hash = std::hash<std::string>{}(last_text_);
        const auto img_now = std::chrono::steady_clock::now();
        for (const auto& id : mobile_targets) {
          {
            std::lock_guard dlock(img_dedup_mutex);
            if (recent_imgs.size() > 128) {
              std::erase_if(recent_imgs, [&](const auto& kv) {
                return (img_now - kv.second.second) >= std::chrono::seconds(30);
              });
            }
            const auto it = recent_imgs.find(id);
            if (it != recent_imgs.end() && it->second.first == img_hash &&
                (img_now - it->second.second) < std::chrono::seconds(5)) {
              LOG_INFO("Skipping duplicate mobile screenshot auto-push within 5s");
              continue;
            }
            recent_imgs[id] = {img_hash, img_now};
          }
          LOG_INFO("Auto-pushing copied image to mobile peer {}", id);
          if (!owner_.clip_sync_.Covers(id)) owner_.chat_.SendClipboardImage(id, true);
        }
      }
    }
    return true;
  };
  // Check clipboard image BEFORE text: screenshot tools (macOS, WeChat, Snipaste,
  // browsers) often populate both image data and text/HTML metadata simultaneously.
  if (try_sync_image()) return;
  if (!SDL_HasClipboardText()) {
    oversized_text_bytes_ = 0;
    sampled_change_ = change;
    // On macOS an application empties the clipboard, which counts as the change,
    // and adds the contents later. Chrome compresses a picture in between.
    if (!baseline && change && late_change_ != change) {
      late_change_ = change;
      late_until_ = now + kLateContents;
    }
    if (!last_text_.empty()) ++clipboard_revision_;
    last_text_.clear();
    deferred_local_session_.reset();
    return;
  }

  char *clipboard_text = SDL_GetClipboardText();
  if (!clipboard_text) {
    LOG_WARN("Failed to read local clipboard text: {}", SDL_GetError());
    return;
  }

  const size_t bytes = std::strlen(clipboard_text);
  if (bytes == 0) {
    SDL_free(clipboard_text);
    if (RetryClipboardRead(change)) return;
    oversized_text_bytes_ = 0;
    sampled_change_ = change;
    if (!last_text_.empty()) ++clipboard_revision_;
    last_text_.clear();
    deferred_local_session_.reset();
    return;
  }
  const bool new_copy = change ? change != sampled_change_ : update == LocalUpdate::ExternalChange;
  sampled_change_ = change;
  if (bytes > ClipboardTextChannels::kMaxTextBytes) {
    SDL_free(clipboard_text);
    if (!baseline && (new_copy || bytes != oversized_text_bytes_)) {
      ++clipboard_revision_;
      ReportTextError({}, bytes, ClipboardTextChannels::kMaxTextBytes);
    }
    oversized_text_bytes_ = bytes;
    last_text_.clear();
    deferred_local_session_.reset();
    return;
  }
  oversized_text_bytes_ = 0;
  std::string text(clipboard_text, bytes);
  SDL_free(clipboard_text);
  const bool retry = new_copy && text_notice_revision_ == clipboard_revision_.load();
  const bool same = SameText(text, last_text_);
  // Copying the same text again must refresh a peer whose clipboard moved on.
  // Never echo a peer's own value, and ignore repeated writes of one copy.
  const bool copied_again = same && change && new_copy && !baseline && !restored &&
      !last_text_from_remote_ && now - last_text_sent_at_ >= kDuplicateCopyWindow;
  holds_local_copy_ = !text.empty();
  if (same && !retry && !copied_again) {
    SendDeferredLocalText();
    return;
  }

  // Record the value before sending. Duplicate SDL notifications and a
  // remote write of the same value must not create a clipboard feedback loop.
  last_text_ = std::move(text);
  last_text_from_remote_ = false;
  last_text_sent_at_ = now;
  delivered_to_.clear();
  deferred_local_session_.reset();
  if (baseline) return;
  ++clipboard_revision_;
  if (last_text_.empty()) return;

  SendToPeers(last_text_);
}

// Leave this change unsampled for a few polls when the content cannot be read.
// Another process often holds the Windows clipboard right after a copy.
bool ClipboardController::RetryClipboardRead(uint64_t change) {
  if (!change) return false;
  if (failed_read_change_ != change) {
    failed_read_change_ = change;
    failed_reads_ = 0;
  }
  return ++failed_reads_ <= kMaxClipboardReadFailures;
}

void ClipboardController::SendDeferredLocalText() {
  const auto session = deferred_local_session_.lock();
  if (!session) {
    return;
  }

  std::shared_lock lock(owner_.remote_sessions_mutex_);
  const auto current = owner_.remote_sessions_.find(session->remote_id_);
  if (current == owner_.remote_sessions_.end() || current->second != session ||
      !ConnectedViewer(*session) || !session->clipboard_sync_enabled_ ||
      !session->stream_window_open_ || session->view_only_) {
    deferred_local_session_.reset();
    return;
  }
  if (!session->clipboard_focused_ && !session->last_focused_stream_) {
    return;
  }

  const int ret = SendToViewer(*session, last_text_);
  if (ret != 0) {
    ReportTextError(session->remote_id_, last_text_.size(), 0);
    return;
  }
  delivered_to_.insert(session->remote_id_);
  deferred_local_session_.reset();
}

void ClipboardController::SyncBeforePaste() {
  // Without a change counter each check rereads the contents; keep its pace.
  HandleLocalUpdate(CurrentChange() ? LocalUpdate::Check : LocalUpdate::Poll);
  owner_.clip_sync_.Sample();
}

bool ClipboardController::SendLocalCopyTo(const std::string& remote_id) {
  if (!sync_generation_.load()) return false;
  HandleLocalUpdate();
#ifndef __OHOS__
  // A value that came from a peer is not a local copy. It is already there.
  if (Clipboard::IsRemoteWrite()) return true;
#endif
  if (!holds_local_copy_) return false;
  if (delivered_to_.count(remote_id)) return true;
  const auto viewer = owner_.FindRemoteSession(remote_id);
  if (!viewer || !ConnectedViewer(*viewer) || viewer->view_only_ ||
      !viewer->clipboard_sync_enabled_ || !viewer->stream_window_open_)
    return false;
  if (!last_files_.empty()) {
    if (!OfferLocalFilesTo(remote_id)) return false;
  } else {
    if (last_text_.empty()) return false;
    std::shared_lock lock(owner_.remote_sessions_mutex_);
    if (SendToViewer(*viewer, last_text_) != 0) {
      ReportTextError(remote_id, last_text_.size(), 0);
      return false;
    }
  }
  delivered_to_.insert(remote_id);
  return true;
}

int ClipboardController::SendNativeText(const std::string& remote, PeerEventHandler* events,
    const std::string& text, const std::function<int(std::string_view)>& send) {
  if (!events) return -1;
  using Result = ClipboardTextChannels::SendResult;
  const auto result = events->ClipboardText().Send(remote, text,
      [&](std::string_view packet) { return send(packet) == 0; });
  if (result == Result::PeerLimit) ReportTextError(remote, text.size(), kMaxClipboardBytes);
  if (result == Result::TooLarge) ReportTextError({}, text.size(), ClipboardTextChannels::kMaxTextBytes);
  return result == Result::Failed ? -1 : 0;
}

int ClipboardController::SendToViewer(const gui_detail::RemoteSession& viewer,
                                     const std::string& text) {
  return SendNativeText(viewer.remote_id_, viewer.peer_events_.get(), text,
      [&](std::string_view packet) {
        return MiniRtcSendReliableDataFrame(viewer.peer_, packet.data(), packet.size(),
                                            viewer.clipboard_label_.c_str());
      });
}

void ClipboardController::OnSessionConnected(const std::string& remote_id) {
  if (!sync_generation_.load()) return;
  delivered_to_.erase(remote_id);  // The old connection may have lost it.
  const auto now = std::chrono::steady_clock::now();
  if (pending_text_retry_) {
    auto pending = std::move(*pending_text_retry_);
    pending_text_retry_.reset();
    // Never replay a value the user has since replaced.
    if (now - pending.created_at <= std::chrono::minutes(5) &&
        pending.change == CurrentChange() && !pending.payload.empty()) {
      LOG_INFO("Replaying pending clipboard payload ({} bytes) after reconnect to {}",
               pending.payload.size(), remote_id);
      SendToPeers(pending.payload);
    }
  }
  if (pending_files_retry_ && local_files_ && !last_files_.empty()) {
    pending_files_retry_ = false;
    LOG_INFO("Replaying pending clipboard file offer ({} files) after reconnect to {}",
             last_files_.size(), remote_id);
    SendLocalFiles(true);
  }
}

void ClipboardController::SendToPeers(
    const std::string& text, const std::set<std::string>* skip_controllers) {
  std::shared_lock lock(owner_.remote_sessions_mutex_);
  size_t open_stream_count = 0;
  for (const auto& [_, s] : owner_.remote_sessions_) {
    if (s && s->clipboard_sync_enabled_ && !s->view_only_ &&
        s->stream_window_open_ && ConnectedViewer(*s)) {
      ++open_stream_count;
    }
  }
  bool any_attempted = false;
  bool any_failed = false;
  for (const auto &[remote_id, props] : owner_.remote_sessions_) {
    if (skip_controllers && skip_controllers->count(remote_id)) {
      continue;
    }
    if (!props || !props->clipboard_sync_enabled_ || props->view_only_ ||
        !ConnectedViewer(*props)) {
      continue;
    }
    if (text.size() > 17 && text.compare(0, 17, "\x01YUNDESK_IMG_PNG:") == 0) {
      std::lock_guard vlock(props->remote_version_mutex_);
      if (props->remote_platform_ == HostPlatform::Android ||
          props->remote_platform_ == HostPlatform::IOS) {
        continue;
      }
    }
    // Eagerly deliver screenshots & text to the active open StreamWindow even
    // while an OS screenshot overlay or external app holds window focus!
    const bool active_target = props->clipboard_focused_ ||
        (props->stream_window_open_ &&
         (props->last_focused_stream_ || open_stream_count == 1));
    if (!active_target) {
      if (props->stream_window_open_) {
        deferred_local_session_ = props;
      }
      continue;
    }

    any_attempted = true;
    if (SendToViewer(*props, text) != 0) {
      any_failed = true;
      ReportTextError(remote_id, text.size(), 0);
    } else {
      delivered_to_.insert(remote_id);
    }
  }

  lock.unlock();
  for (const auto& id : owner_.ConnectedControllers()) {
    if (skip_controllers && skip_controllers->count(id)) continue;
    if (owner_.IsAuthorizedController(id)) {
      any_attempted = true;
      if (SendToController(id, text) != 0) {
        any_failed = true;
        ReportTextError(id, text.size(), 0);
      }
    }
  }

  if (any_failed || !any_attempted) {
    pending_text_retry_ = PendingTextRetry{text, std::chrono::steady_clock::now(), CurrentChange()};
  } else {
    pending_text_retry_.reset();
  }
}

void ClipboardController::ReportTextError(const std::string& remote, size_t bytes, size_t limit) {
  const auto revision = clipboard_revision_.load();
  std::lock_guard lock(file_progress_mutex_);
  if (text_notice_revision_ == revision) return;
  text_notice_revision_ = revision;
  LOG_WARN("Clipboard text not sent: bytes={}, limit={}", bytes, limit);
  Notification notice;
  notice.id = ++next_file_progress_id_;
  notice.started = notice.updated = std::chrono::steady_clock::now();
  notice.transfer.status = file_transfer::ReceiveStatus::Failed;
  notice.text_error = TextSyncError{remote, bytes, limit};
  text_notice_ = std::move(notice);
}

std::optional<ClipboardController::Notification> ClipboardController::NotificationSnapshot() {
  std::lock_guard lock(file_progress_mutex_);
  if (text_notice_) return text_notice_;
  return file_progress_;
}

void ClipboardController::DismissNotification(uint64_t id) {
  std::lock_guard lock(file_progress_mutex_);
  if (text_notice_ && text_notice_->id == id) {
    text_notice_.reset();
    return;
  }
  if (!file_progress_ || file_progress_->id != id) return;
  dismissed_file_progress_id_ = id;
  file_progress_.reset(); file_progress_session_.reset();
}

} // namespace crossdesk

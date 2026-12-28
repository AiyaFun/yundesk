/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-25
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CLIPBOARD_CONTROLLER_H_
#define _CLIPBOARD_CONTROLLER_H_

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include "clipboard.h"
#include "clipboard_file_transfer.h"
#include "clipboard_paste_gate.h"

namespace crossdesk::gui_detail {
struct RemoteSession;
}

namespace crossdesk {

class GuiRuntime;
class PeerEventHandler;

// Owns clipboard synchronization state and keeps feedback-loop prevention out
// of the main UI coordinator.
class ClipboardController {
public:
  explicit ClipboardController(GuiRuntime &owner);
  ~ClipboardController();

  void SetEventType(uint32_t event_type);
  uint32_t event_type() const;

  void Initialize(bool sync_enabled);
  // UI thread. Resume from the current OS clipboard without publishing it.
  void SetSyncEnabled(bool enabled);
  void SetDeviceSyncEnabled(const std::string& device, bool enabled);
  void Shutdown();
  void ReceiveNativeText(const char* data, size_t size, const std::string& remote,
                         PeerEventHandler& source,
                         const std::shared_ptr<gui_detail::RemoteSession>& viewer);
  void ApplyPendingRemoteText();
  // Input thread only: hold a paste shortcut back until this controller's
  // clipboard value is complete and written. Bounded wait.
  ClipboardPasteGate& paste_gate() { return paste_gate_; }
  // UI thread only. Write to the OS clipboard without broadcasting to peers.
  // `plain` text is written as it is, even if it looks like an encoded picture.
  bool SetLocalTextWithoutSync(std::string text, bool plain = false);
  bool SetLocalFilesWithoutSync(const std::vector<std::string>& paths);
  bool SetLocalImageFileWithoutSync(const std::string& path);
  enum class LocalUpdate { Poll, Check, ExternalChange };
  void HandleLocalUpdate(LocalUpdate update = LocalUpdate::Check);
  // UI thread, before a paste shortcut is sent to the remote side.
  void SyncBeforePaste();
  void OnSessionConnected(const std::string& remote_id);
  // UI thread. The user explicitly pastes the current local copy into this
  // viewer, even one made before it connected. False if it cannot be sent.
  bool SendLocalCopyTo(const std::string& remote_id);
  void SuppressLocalSyncFor(std::chrono::milliseconds duration);
  bool LocalSyncSuppressed() const;
  // The last pause was a borrow, and EndBorrow() has ended it.
  bool BorrowReturned() const { return borrow_returned_.load(std::memory_order_acquire); }
  // The clipboard's change count after the last write of this controller.
  uint64_t last_write() const { return last_write_; }
  // UI thread. Another feature needs the clipboard for a moment and puts the
  // contents back. Copies the user has made before are sent first; what happens
  // until the end is not. False if the contents could not be put back.
  bool BeginBorrow();
  // `handled_change` is the last change that sync does not have to look at. A
  // copy the user makes during or right after the borrowing comes later.
  void EndBorrow(uint64_t handled_change);
  void ReceiveWeb(const char* data, size_t size, const std::string& remote_id,
                   PeerEventHandler* source);
  void ForgetWeb(const std::string& remote_id);
  void RevokeSessionFileOffers(const std::string& remote_id);
  void SetFileSupport(const std::string& remote_id, PeerEventHandler* source, bool supported);
  void ReceiveFiles(const char* data, size_t size, const std::string& remote_id,
                    PeerEventHandler* source);
  struct TextSyncError {
    std::string remote;
    size_t bytes = 0, limit = 0;
  };
  struct Notification {
    uint64_t id = 0;
    ClipboardFileTransfer::ReceiveProgress transfer;
    std::chrono::steady_clock::time_point started, updated;
    Clipboard::FileOfferError offer_error = Clipboard::FileOfferError::NoError;
    std::optional<TextSyncError> text_error;
  };
  std::optional<Notification> NotificationSnapshot();
  void CancelFileReceive(uint64_t id);
  void SetFileTransferPaused(bool paused);
  void CancelActiveFileTransfers();
  void DismissNotification(uint64_t id);

private:
  struct WebSession;
  struct FileSession;
  bool FileSessionActive(const std::string& remote_id, const std::shared_ptr<FileSession>& session);
  void SendLocalFiles(bool changed);
  bool OfferLocalFilesTo(const std::string& remote_id);
  void ApplyPendingFiles();
  void StopFiles();
  void ClearFileOffer();
  void RevokeFileOffers();
  void ApplyPendingWrite();
  bool RetryClipboardRead(uint64_t change);
  bool TryQueueRemoteText(uint64_t generation, std::string text,
                          const std::string& remote_id, std::function<void(bool)> complete,
                          std::function<bool()> allowed);
  bool QueueRead(uint64_t generation, std::function<void(std::optional<std::string>)> complete);
  bool WebSessionActive(const std::string& remote_id,
                         const std::shared_ptr<WebSession>& session);
  int SendToController(const std::string& remote_id, const std::string& text);
  int SendNativeText(const std::string& remote, PeerEventHandler* events, const std::string& text,
                     const std::function<int(std::string_view)>& send);
  int SendToViewer(const gui_detail::RemoteSession& viewer, const std::string& text);
  void ReportTextError(const std::string& remote, size_t bytes, size_t limit);
  void SendToPeers(const std::string& text,
                   const std::set<std::string>* skip_controllers = nullptr);
  void SendDeferredLocalText();
  bool HasLocalRecipient();

  GuiRuntime &owner_;
  uint64_t last_write_ = 0;
  uint32_t event_type_ = 0;
  std::atomic<bool> events_enabled_{false};
  // Zero disables content. A fresh generation on resume rejects callbacks that
  // started before a pause, including a pause followed immediately by resume.
  std::atomic<uint64_t> sync_generation_{0};
  std::atomic<int64_t> suppress_local_sync_until_ms_{0};
  std::atomic<bool> borrow_returned_{false};
  struct Borrow {
    int64_t suppressed_until_ms = 0;
    bool sampled = false;
    bool holds_local_copy = false;
  };
  std::optional<Borrow> borrow_;  // UI thread only
  uint64_t next_sync_generation_ = 0;  // UI thread only
  std::mutex pending_mutex_;
  ClipboardPasteGate paste_gate_;
  int remote_write_failures_ = 0;      // Guarded by pending_mutex_.
  std::deque<std::function<void(std::optional<std::string>)>> pending_reads_;
  std::optional<std::string> pending_remote_text_;
  std::string pending_remote_id_;
  std::weak_ptr<gui_detail::RemoteSession> pending_session_;
  uint64_t pending_generation_ = 0;
  std::function<void(bool)> pending_complete_;
  std::function<bool()> pending_allowed_;
  std::string last_text_;
  // Whether last_text_ was written here by a peer rather than copied locally.
  bool last_text_from_remote_ = false;
  std::chrono::steady_clock::time_point last_text_sent_at_{};
  bool baseline_during_typing_ = false;
  // UI thread only. Whether last_text_ or last_files_ is the current local
  // copy, and the viewers which have received it.
  bool holds_local_copy_ = false;
  std::set<std::string> delivered_to_;
  // A change that had no contents yet, and until when they may still come.
  uint64_t late_change_ = 0;
  std::chrono::steady_clock::time_point late_until_{};
  uint64_t failed_read_change_ = 0;
  int failed_reads_ = 0;
  struct PendingTextRetry {
    std::string payload;
    std::chrono::steady_clock::time_point created_at;
    uint64_t change = 0;
  };
  std::optional<PendingTextRetry> pending_text_retry_;
  bool pending_files_retry_ = false;
  size_t oversized_text_bytes_ = 0;
  // UI thread only. Retain the destination of a local copy while its stream
  // window is unfocused; last_text_ holds the latest value to send on return.
  std::weak_ptr<gui_detail::RemoteSession> deferred_local_session_;
  std::mutex web_sessions_mutex_;
  std::unordered_map<std::string, std::shared_ptr<WebSession>> web_sessions_;
  std::mutex file_sessions_mutex_;
  std::unordered_map<std::string, std::shared_ptr<FileSession>> file_sessions_;
  std::atomic<uint64_t> clipboard_revision_{0};
  std::vector<std::string> last_files_;
  std::chrono::steady_clock::time_point last_files_copy_at_{};
  // No sample until the first eligible peer establishes a local baseline.
  std::optional<uint64_t> sampled_change_;
  std::chrono::steady_clock::time_point next_poll_{};
  bool local_files_ = false;
  bool file_offer_eager_ = false;
  std::vector<std::string> eager_pasteboard_files_;
  std::weak_ptr<gui_detail::RemoteSession> deferred_file_session_;
  struct PendingFiles {
    std::string remote;
    std::weak_ptr<FileSession> session;
    std::shared_ptr<ClipboardFilePromise> offer;
    uint64_t revision;
    uint32_t token;
  };
  std::optional<PendingFiles> pending_files_;
  std::optional<PendingFiles> file_offer_;
  struct ReadyMaterialized {
    std::shared_ptr<ClipboardFilePromise> offer;
    std::shared_ptr<ClipboardFilePromise::Files> files;
  };
  std::mutex materialized_mutex_;
  std::optional<ReadyMaterialized> ready_materialized_;
  std::shared_ptr<ClipboardFilePromise::Files> materialized_files_;  // UI thread only
  std::mutex file_progress_mutex_;
  std::atomic<uint64_t> next_file_progress_id_{0};
  uint64_t dismissed_file_progress_id_ = 0;
  std::optional<Notification> file_progress_, text_notice_;
  std::optional<uint64_t> text_notice_revision_;  // UI thread only
  std::weak_ptr<FileSession> file_progress_session_;
};

} // namespace crossdesk

#endif // _CLIPBOARD_CONTROLLER_H_

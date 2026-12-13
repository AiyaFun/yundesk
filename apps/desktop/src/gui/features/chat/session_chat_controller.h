#ifndef CROSSDESK_GUI_SESSION_CHAT_CONTROLLER_H_
#define CROSSDESK_GUI_SESSION_CHAT_CONTROLLER_H_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "remote_action.h"
#include "features/chat/video_recorder.h"

namespace crossdesk {

class GuiRuntime;

struct SessionChatItem {
  std::string id;
  std::string remote_id;
  bool outgoing = false;
  std::string kind;  // "text" | "image" | "file" | "video"
  std::string text;
  std::string file_name;
  std::string local_path;
  uint64_t file_size = 0;
  std::string timestamp;
  bool ready = true;
};

class SessionChatController {
 public:
  explicit SessionChatController(GuiRuntime& owner);
  ~SessionChatController() = default;

  // Send text message to peer; if auto_paste is true, peer writes to clipboard
  // and simulates Cmd/Ctrl+V into its focused dialog box.
  bool SendText(const std::string& remote_id, const std::string& text,
                bool auto_paste = false);

  // Send a local file/image/video to peer via kFileStream + kControlStream.
  // If kind_hint is "drop_paste", it is not shown as a chat bubble unless desired,
  // and triggers remote focus-click + clipboard write + Cmd/Ctrl+V.
  bool SendFile(const std::string& remote_id, const std::string& local_path,
                const std::string& kind_hint = "", bool auto_paste = false,
                bool has_drop_point = false, int drop_x = 0, int drop_y = 0);

  // Save current clipboard image to cache and send it via SendFile.
  bool SendClipboardImage(const std::string& remote_id, bool auto_paste = false);

  // Paste from current local clipboard (files -> image -> text) into session chat.
  bool SendFromClipboard(const std::string& remote_id, bool auto_paste = false);

  // Called from transport callback thread when ControlType::session_chat arrives.
  void OnRemoteMessage(const std::string& remote_id, const SessionChatMessage& msg);

  // Called from FileTransferManager when any incoming file finishes saving.
  void OnFileReceived(const std::string& remote_id, const std::string& file_name,
                      const std::string& saved_path, uint64_t file_size);

  // UI thread only. Executes any pending auto-paste actions safely.
  void Poll();

  // Drag-out from controlled stream window to local controller dialog.
  void BeginDragOutWatch(const std::string& remote_id, int left, int top, int width, int height);
  void CancelDragOutWatch(const std::string& remote_id);
  void SendTransferPause(const std::string& remote_id, bool paused);
  void SendTransferCancel(const std::string& remote_id);

  // Thread-safe snapshot of messages for a peer and revision counter for UI diffing.
  std::vector<SessionChatItem> ItemsFor(const std::string& remote_id) const;
  uint64_t Revision() const { return revision_.load(std::memory_order_acquire); }
  int UnreadCount(const std::string& remote_id) const;
  void MarkRead(const std::string& remote_id);
  void ClearPeer(const std::string& remote_id);

  // Local actions on an item (UI thread).
  bool CopyItemToClipboard(const std::string& remote_id, const std::string& item_id);
  bool PasteItemToRemote(const std::string& remote_id, const std::string& item_id);
  static bool OpenLocalPath(const std::string& path);
  static bool RevealLocalPath(const std::string& path);

  // Screen video recording -> automatic transfer & chat bubble.
  bool StartRecording(const std::string& remote_id, bool auto_paste = false);
  void StopRecording();
  bool IsRecording() const { return recorder_.IsRecording(); }
  int RecordingSeconds() const { return recorder_.ElapsedSeconds(); }
  std::string RecordingRemoteId() const;

  static std::string DetectKind(const std::string& path_or_name);
  static std::string FormatSize(uint64_t bytes);

 private:
  struct PendingAutoPaste {
    std::string kind;
    std::string text;
    std::string local_path;
    bool has_drop_point = false;
    int drop_x = 0;
    int drop_y = 0;
  };
  struct PendingFileExpectation {
    std::string item_id;
    std::string kind;
    std::string file_name;
    bool auto_paste = false;
    bool has_drop_point = false;
    int drop_x = 0;
    int drop_y = 0;
  };
  struct RecentReceivedFile {
    std::string file_name;
    std::string saved_path;
    uint64_t file_size = 0;
  };

  bool SendControlAction(const std::string& remote_id, const RemoteAction& action);
  void ExecuteAutoPaste(const PendingAutoPaste& task);
  void TriggerLocalDragOutExport(const std::string& remote_id);
  std::string NextMessageId();
  static std::string CurrentTimeLabel();

  struct DragOutState {
    enum class Phase { Idle, Watching, WaitingDrop, DropReady };
    Phase phase = Phase::Idle;
    std::string remote_id;
    int win_left = 0;
    int win_top = 0;
    int win_right = 0;
    int win_bottom = 0;
    int drop_x = 0;
    int drop_y = 0;
    std::chrono::steady_clock::time_point deadline{};
  };

  GuiRuntime& owner_;
  mutable std::mutex mutex_;
  std::unordered_map<std::string, std::vector<SessionChatItem>> history_;
  std::unordered_map<std::string, int> unread_;
  std::unordered_map<std::string, std::deque<PendingFileExpectation>> pending_files_;
  std::unordered_map<std::string, std::deque<RecentReceivedFile>> recent_received_;
  std::deque<PendingAutoPaste> pending_pastes_;
  std::deque<PendingAutoPaste> drag_out_deferred_pastes_;
  DragOutState drag_out_;
  struct CompletedRecording {
    std::string remote_id;
    std::string mp4_path;
    bool auto_paste = false;
  };
  std::deque<CompletedRecording> completed_recordings_;
  ScreenVideoRecorder recorder_;
  std::string recording_remote_id_;
  std::atomic<uint64_t> revision_{0};
  std::atomic<uint64_t> next_id_{1};
};

}  // namespace crossdesk

#endif

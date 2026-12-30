#ifndef CROSSDESK_GUI_FEATURES_CLIPBOARD_CLIP_SYNC_CONTROLLER_H_
#define CROSSDESK_GUI_FEATURES_CLIPBOARD_CLIP_SYNC_CONTROLLER_H_

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "clipboard_file_promise.h"
#include "clipsync/clip_service.h"

namespace crossdesk {

class GuiRuntime;
class ClipP2pController;

// What the user can choose. Saved as JSON in the configuration.
struct ClipSyncOptions {
  bool enabled = false;
  bool asked = false;  // The offer to turn it on was shown.
  bool text = true, images = true, files = true;
  bool previews = true;
  bool copy_recordings = true;  // A finished recording goes to the clipboard.
  // Files up to this size are fetched before they are pasted.
  uint64_t fetch_files = 256ull << 20;
  // Optional user-chosen folder where downloaded clipboard files are saved.
  std::string save_dir;
  std::vector<std::string> addresses;
  // Also between devices that are not on the same network.
  bool other_networks = false;
  // Lets the above work with the official service. It has no switch: whether a
  // device may sign in twice there, and how often, has to be cleared first.
  bool official_sign_in = false;

  static ClipSyncOptions Parse(const std::string& json);
  std::string Dump() const;
};

// Keeps this computer's clipboard the same as those of the user's other devices
// while YunDesk runs, with or without a remote control session. The clipboard
// of a session (ClipboardController) works as before next to it.
//
// UI thread only, except for the observer's callbacks.
class ClipSyncController : private clipsync::ClipObserver {
 public:
  // Something that was copied on another device, for the card.
  struct Card {
    clipsync::Item item;
    std::string device;
    bool waiting = false;  // Fetched only when the user asks for it.
    std::optional<clipsync::Transfer> transfer;
    std::chrono::steady_clock::time_point changed;
    std::vector<std::filesystem::path> files;
  };
  struct Notice {
    enum class Kind { Joined, KeyChanged, FilesSkipped } kind;
    std::string device, key;
    size_t count = 0;
  };

  explicit ClipSyncController(GuiRuntime& owner);
  ~ClipSyncController() override;

  void Initialize();
  void Shutdown();
  // From the UI timer. `external_change`: the system reported a new copy.
  void Tick(bool external_change);
  // Looks at the clipboard now, before a paste is sent to a remote computer.
  void Sample(bool external_change = false);

  const ClipSyncOptions& options() const { return options_; }
  bool SetOptions(const ClipSyncOptions& options);
  bool Running() const { return service_ != nullptr; }
  // Whether ClipSyncOptions::other_networks works with the server in use.
  bool OtherNetworksAvailable() const;
  // The address and server-issued UID that the account service has checked, or empty. Any time.
  void SetAccountName(const std::string& name, const std::string& uid = {});
  // How it goes with the server through which those devices are found.
  clipsync::Carrier::SignIn SignInState() const { return sign_in_; }
  // The official relay may be used, as this is the account of its operator.
  bool OfficialAllowed() const { return official_allowed_; }
  bool Paused() const { return paused_; }
  // Zero minutes: until it is resumed.
  void Pause(int minutes);
  void Resume();

  static const char* Platform();
  static std::string ComputerName();

  // The account's list, or nothing when signed out.
  void SetAccountDevices(std::optional<std::vector<clipsync::Roster::AccountEntry>> entries);
  std::string public_key() const;
  const std::string& self_meeting() const { return self_meeting_; }

  const std::vector<clipsync::DeviceStatus>& devices() const { return devices_; }
  const clipsync::PairingStatus& pairing() const { return pairing_; }
  // The system keeps YunDesk off the local network.
  bool NetworkRefused() const { return network_blocked_; }
  // Newest first.
  const std::deque<Card>& cards() const { return cards_; }
  std::vector<Notice> TakeNotices();
  // Goes up whenever one of the above has changed.
  uint64_t revision() const { return revision_; }
  clipsync::ClipService* service() { return service_.get(); }
  // This device gets the files over its own link. A session need not send them.
  bool Covers(const std::string& remote_id) const;
  bool Linked() const;
  // The clipboard holds files that are fetched when they are pasted.
  bool OwnsClipboard() const;

  // Puts a finished recording on the clipboard and passes it on. An edited
  // version takes the place of the first one.
  void CopyRecording(const std::string& path, bool edited);

 private:
  struct Worker;
  struct Pending {
    clipsync::Item item;
    clipsync::Contents contents;
    int attempts = 0;
  };

  void Start();
  void Stop();
  void WatchSurroundings();
  clipsync::Settings ServiceSettings() const;
  void ApplyPending();
  bool Write(const clipsync::Item& item, const clipsync::Contents& contents);
  void OfferFiles(const clipsync::Item& item, const std::vector<clipsync::FileEntry>& entries);
  void DropOffer();
  void Queue(std::function<void()> event);

  void Apply(const clipsync::Item& item, const clipsync::Contents& contents) override;
  void ItemArrived(const clipsync::Item& item, const std::string& device, bool fetching) override;
  void TransferChanged(const clipsync::Transfer& transfer) override;
  void FilesListed(const clipsync::Item& item,
                   const std::vector<clipsync::FileEntry>& entries) override;
  void DevicesChanged(const std::vector<clipsync::DeviceStatus>& devices) override;
  void PairingChanged(const clipsync::PairingStatus& status) override;
  void DeviceJoined(const clipsync::Device& device) override;
  void DeviceKeyChanged(const clipsync::Device& device) override;
  void FilesSkipped(size_t count) override;
  void NetworkBlocked(bool blocked) override;
  void SignInChanged(clipsync::Carrier::SignIn state) override;
  void SelfMeetingChanged(const std::string& meeting) override;

  void Skipped(const char* why, uint64_t change) const;
  size_t LinkedCount() const;

  GuiRuntime& owner_;
  ClipSyncOptions options_;
  std::filesystem::path roster_file_, inbox_;
  std::string account_name_;
  std::string account_uid_;
  std::string self_meeting_;
  bool official_allowed_ = false;  // For this account.
  std::unique_ptr<ClipP2pController> p2p_;  // Outlives the service.
  std::unique_ptr<clipsync::ClipService> service_;
  std::unique_ptr<Worker> worker_;
  std::optional<std::vector<clipsync::Roster::AccountEntry>> account_;
  bool paused_ = false;
  std::chrono::steady_clock::time_point resume_at_{};

  uint64_t last_change_ = 0;
  int failed_reads_ = 0;
  // A change that had no contents yet, and until when they may still come.
  uint64_t late_change_ = 0;
  std::chrono::steady_clock::time_point late_until_{};
  uint64_t copies_ = 0;  // Made on this computer since the start.
  bool borrowed_ = false;
  std::chrono::steady_clock::time_point next_sample_{}, next_look_{};
  std::string network_, own_id_;
  std::vector<std::string> own_files_;  // What was written here, for Linux.
  std::string recording_item_;

  // Files that are fetched when they are pasted. A paste asks for them on a
  // thread of the system, so it reaches the service through this.
  struct Door {
    std::mutex mutex;
    clipsync::ClipService* service = nullptr;
  };
  std::shared_ptr<Door> door_ = std::make_shared<Door>();
  std::shared_ptr<ClipboardFilePromise> offer_;
  std::string offer_item_;
  std::chrono::steady_clock::time_point offer_until_{};  // Once it is replaced.

  std::vector<std::filesystem::path> PersistReceivedFiles(
      const std::string& item_id,
      const std::vector<std::filesystem::path>& source_files);

  std::deque<Pending> pending_;
  std::unordered_map<std::string, std::vector<std::filesystem::path>> saved_files_;
  std::vector<clipsync::DeviceStatus> devices_;
  clipsync::PairingStatus pairing_;
  bool network_blocked_ = false;
  clipsync::Carrier::SignIn sign_in_ = clipsync::Carrier::SignIn::Off;
  std::deque<Card> cards_;
  std::vector<Notice> notices_;
  uint64_t revision_ = 0;

  std::mutex events_mutex_;
  std::deque<std::function<void()>> events_;
};

}  // namespace crossdesk

#endif

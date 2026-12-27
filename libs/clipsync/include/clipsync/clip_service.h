#ifndef CROSSDESK_CLIPSYNC_CLIP_SERVICE_H_
#define CROSSDESK_CLIPSYNC_CLIP_SERVICE_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "clipsync/clip_carrier.h"
#include "clipsync/clip_discovery.h"
#include "clipsync/clip_files.h"
#include "clipsync/clip_hub.h"
#include "clipsync/clip_roster.h"

namespace crossdesk::clipsync {

struct DeviceStatus {
  enum class State {
    Linked,
    Off,         // Switched off for this device.
    KeyChanged,  // Waits for Confirm().
    Background,  // A phone that syncs again when it is opened.
    Connecting,
    NotFound,    // Not on this network, switched off or not running.
    AccountUnreachable,
    NoDirectPath,  // On another network, and no connection to it comes about.
  };
  Device device;
  State state = State::NotFound;
  std::string endpoint;
  std::vector<std::string> ids;  // PeerInfo::ids of a linked device.
  bool across_networks = false;  // Linked, but not over the local network.
};
struct PairingStatus {
  struct Candidate {
    std::string instance, name;
  };
  bool open = false;
  std::vector<Candidate> nearby;
  std::string peer_name, digits;  // Set while the digits are compared.
  bool confirmed = false;         // This side said yes and waits for the other.
};

// Called on the service's thread. Hand over to the UI thread and return.
class ClipObserver {
 public:
  virtual ~ClipObserver() = default;
  // Answer with ClipService::Applied().
  virtual void Apply(const Item& item, const Contents& contents) = 0;
  virtual void ItemArrived(const Item& item, const std::string& device, bool fetching) = 0;
  virtual void TransferChanged(const Transfer& transfer) = 0;
  virtual void FilesListed(const Item&, const std::vector<FileEntry>&) {}  // After List().
  virtual void DevicesChanged(const std::vector<DeviceStatus>& devices) = 0;
  virtual void PairingChanged(const PairingStatus& status) = 0;
  virtual void DeviceJoined(const Device& device) = 0;      // New in the account.
  virtual void DeviceKeyChanged(const Device& device) = 0;
  // The system keeps this program off the local network. See Discovery.
  virtual void NetworkBlocked(bool) {}
  virtual void FilesSkipped(size_t count) = 0;  // Links and unreadable files.
  // Progress of what was copied here, for each device that asks for it.
  virtual void DeliveryChanged(const Delivery& delivery) { (void)delivery; }
  // Fetch() has brought something that is not the newest copy any more. It does
  // not go to the clipboard by itself.
  virtual void Received(const Item& item, const Contents& contents) { (void)item, (void)contents; }
  // Contents are moving, in either direction. A phone must stay awake for it.
  virtual void BusyChanged(bool) {}
  // Whether devices on other networks can be looked for. Off without a carrier.
  virtual void SignInChanged(Carrier::SignIn) {}
  // This device's own cross-network meeting point, when listening on a carrier.
  virtual void SelfMeetingChanged(const std::string& meeting) { (void)meeting; }
};

// Everything between the system clipboard and the network, on a thread of its
// own. All functions return at once and may be called from any thread.
class ClipService {
 public:
  struct Options {
    Signer signer;
    PeerInfo self;
    Settings settings;
    std::string saved_roster;
    std::function<void(const std::string&)> save_roster;  // On the service's thread.
    unsigned port = 0;  // Zero: the default one.
    bool listen = true;    // Phones that stop in the background only dial.
    bool discover = true;
    int64_t baseline = 0;  // See Hub::SetBaseline().
  };
  ClipService(Options options, ClipObserver& observer);
  ~ClipService();
  // Says goodbye and ends the thread. No callback comes after it, and none is
  // running. Call it before letting go of the pointer that callbacks use.
  void Stop();

  void Configure(const Settings& settings);
  void SetSelf(const PeerInfo& self);
  // Nothing is sent or received until it is resumed. Links end.
  void SetPaused(bool paused);
  void SetAccountDevices(std::vector<Roster::AccountEntry> entries);
  void SignOut();

  void CopiedText(std::string text, Preview preview = {}, int64_t copied_at = 0);
  void CopiedImage(std::string bytes, std::string mime, Preview preview, Source source,
                   int64_t copied_at = 0);
  void CopiedFiles(std::vector<std::filesystem::path> paths, Preview preview, Source source,
                   std::string replaces = {}, std::function<void(std::string item)> done = {});
  // Files that are not read by their path.
  void CopiedSources(std::vector<NamedSource> files, Preview preview, int64_t copied_at = 0);
  void CopiedPrivately();
  void Applied(const std::string& item, bool ok);

  void Fetch(const std::string& item);
  // Names and sizes of files that wait for Fetch(). See ClipObserver::FilesListed().
  void List(const std::string& item);
  void Pause(const std::string& item, bool paused);
  void Cancel(const std::string& item);

  void SetDeviceEnabled(const std::string& key, bool enabled);
  void ConfirmDevice(const std::string& key);
  void Unpair(const std::string& key);
  void SetPairingOpen(bool open);
  // An instance from PairingStatus::nearby, or "address:port" of a device that
  // cannot be discovered and waits for a pairing as well.
  void PairWith(const std::string& instance);
  void ConfirmPairing(bool same);
  // For networks that keep devices from finding each other, and for VPNs.
  void AddAddress(const std::string& endpoint);

  // How to reach the devices that the local network does not lead to, or null
  // for not at all. Replaces the previous one and ends its connections.
  void SetCarrier(std::unique_ptr<Carrier> carrier);

  void NetworkChanged();
  // Try unreachable devices again now: the user looks at the list.
  void Retry();
  // Tell the others that this device stops until it is opened again.
  void EnterBackground();
  void LeaveBackground();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace crossdesk::clipsync

#endif

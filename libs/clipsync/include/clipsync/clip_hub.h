#ifndef CROSSDESK_CLIPSYNC_CLIP_HUB_H_
#define CROSSDESK_CLIPSYNC_CLIP_HUB_H_

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "clipsync/clip_handshake.h"
#include "clipsync/clip_types.h"

namespace crossdesk::clipsync {

// One ordered, encrypted connection that delivers whole frames. It never calls
// the hub from within these functions.
class Transport {
 public:
  virtual ~Transport() = default;
  virtual void Send(std::string frame) = 0;
  virtual size_t Queued() const = 0;  // Bytes that have not left yet.
  virtual void Close() = 0;  // After sending what is queued.
  virtual bool Initiator() const = 0;
  // Hash of the key that protects this connection, as both ends see it.
  virtual const std::string& Binding() const = 0;
  virtual std::string Endpoint() const { return {}; }  // Dialled address.
  // False while the path runs through the official relay or is unknown. Nothing
  // that was copied may be sent then, not even a preview.
  virtual bool MayCarryContents() const { return true; }
  virtual size_t MaxPayload() const { return 256 * 1024; }
  // Contents wait in the hub while more than this is queued here.
  virtual size_t HighWater() const { return 4u << 20; }
  // Not on the local network. Of two connections to a device, the other is kept.
  virtual bool AcrossNetworks() const { return false; }
};

struct Settings {
  bool send[3] = {true, true, true};     // By Kind.
  bool receive[3] = {true, true, true};
  // Contents up to these sizes are fetched at once, larger ones when they are
  // pasted or opened. These are not limits: any size can be transferred.
  uint64_t fetch_images = UINT64_MAX;
  uint64_t fetch_files = 256ull << 20;
  // Larger texts and pictures are received as a file instead of in memory.
  uint64_t memory = 512ull << 20;
  uint64_t reserve = 2ull << 30;  // Disk space an automatic download leaves free.
  uint64_t files_per_second = 0;  // Zero: as fast as possible.
  int64_t catch_up_ms = 10 * 60 * 1000;
  int64_t ping_ms = 15000;
  std::filesystem::path inbox;  // Private cache for received files.
};

struct Contents {
  Bytes bytes;                                // Text or picture.
  std::vector<std::filesystem::path> files;  // Top-level files and folders.
};

struct Transfer {
  enum class State { Waiting, Receiving, Paused, Completed, Failed, Cancelled };
  enum class Error { None, Unavailable, Changed, Damaged, NoSpace, Storage };
  std::string item;
  State state = State::Waiting;
  Error error = Error::None;
  uint64_t done = 0, total = 0;
  std::vector<std::filesystem::path> files;  // Completed: see Contents::files.
};

// Contents of a copy made here on their way to one other device. That device
// asks for them, so nothing is reported until it does.
struct Delivery {
  std::string item, key;
  uint64_t done = 0, total = 0;
  bool completed = false;  // Everything has left this device.
  bool active = true;      // False once it is completed or no longer asked for.
};

struct LinkInfo {
  std::string key, fingerprint;
  PeerInfo peer;
  bool contents_allowed = true;
  bool across_networks = false;
};

// Called on the hub's thread.
class Host {
 public:
  virtual ~Host() = default;
  virtual int64_t Now() = 0;  // Wall clock, milliseconds.
  // Put this on the system clipboard and report back with Hub::Applied().
  virtual void Apply(const Item& item, const Contents& contents) = 0;
  // Something was copied on another device. With `fetching` the contents are on
  // their way; without it they wait for Hub::Fetch().
  virtual void ItemArrived(const Item& item, bool fetching) = 0;
  virtual void TransferChanged(const Transfer& transfer) = 0;
  virtual void Listed(const Item&, const std::vector<FileEntry>&) {}  // After List().
  virtual void LinksChanged() = 0;
  virtual void LinkReady(const LinkInfo& link, const std::string& endpoint) = 0;
  // `digits` are to be compared; empty ends the comparison.
  virtual void PairingChanged(int link, const PeerInfo& peer, const std::string& digits) = 0;
  virtual void Paired(const std::string& key, const PeerInfo& peer) = 0;
  // The last link to a device ended. `why` is what it said, or empty: "unpair",
  // "background" for a phone that stops syncing until it is opened again.
  virtual void LinkEnded(const std::string& key, const std::string& why) = 0;
  virtual void DeliveryChanged(const Delivery& delivery) { (void)delivery; }
  // Contents that were fetched although something newer is on the clipboard.
  virtual void Received(const Item& item, const Contents& contents) { (void)item, (void)contents; }
  // A linked device has another PeerInfo::meeting than before.
  virtual void MeetingChanged(const std::string& key, const std::string& meeting) {
    (void)key, (void)meeting;
  }
};

// Keeps the clipboards of all linked devices the same. Every device sends its
// own copies to every other device; nothing received is ever passed on.
//
// The newest copy wins on every device. Contents are pulled by the receiver, so
// an interrupted download goes on where it stopped, over a new link as well.
// Not thread-safe: one thread owns a hub, its links and its files.
class Hub {
 public:
  Hub(Host& host, Signer signer, PeerInfo self,
      std::function<bool(const std::string& key)> allowed);
  ~Hub();

  void Configure(const Settings& settings);
  void SetSelf(PeerInfo self);
  void SetPairingOpen(bool open) { pairing_open_ = open; }
  // Closes links to devices that may no longer take part.
  void RosterChanged();

  int Attach(std::shared_ptr<Transport> transport,
             Handshake::Purpose purpose = Handshake::Purpose::Link, std::string expected_key = {});
  void Receive(int link, std::string_view frame);
  void Closed(int link);
  // `reason` tells the other side why, for example "background".
  void Disconnect(const std::string& key, const std::string& reason);
  void DisconnectAll(const std::string& reason);
  void ConfirmPairing(int link, bool same);

  // What the clipboard held before this hub started. Nothing older replaces it.
  void SetBaseline(int64_t stamp);
  // Returns the ID, or nothing if this copy is not shared.
  std::string Copied(LocalCopy copy);
  // The clipboard changed to something that must stay on this device, or that is
  // not known yet. Copied() with the returned time completes the latter.
  int64_t CopiedPrivately();
  void Applied(const std::string& item, bool ok);

  bool Fetch(const std::string& item);
  // Asks for the names and sizes of the files only. See Host::Listed().
  bool List(const std::string& item);
  void Pause(const std::string& item, bool paused);
  void Cancel(const std::string& item);
  std::optional<Contents> Find(const std::string& item) const;

  // Call often while Busy(), otherwise about once a second.
  void Tick();
  bool Busy() const;

  std::vector<LinkInfo> Links() const;
  bool Linked(const std::string& key) const;

 private:
  struct Link;
  struct Download;
  struct Offer {
    Item item;
    std::shared_ptr<const LocalCopy> copy;
    std::set<std::string> peers;  // Who was told about it. Nobody else may read it.
  };
  struct Sending;
  struct Order {
    int64_t stamp = INT64_MIN;
    std::string origin;
    bool operator<(const Order& other) const {
      return stamp != other.stamp ? stamp < other.stamp : origin < other.origin;
    }
  };

  void SendJson(Link& link, const nlohmann::json& message);
  void TellPace(Link& link);
  void Drop(int id, const std::string& why = {});
  void End(int id, const std::string& why);
  void Ready(Link& link);
  void Opened(Link& link);
  void ContinueAll(const std::vector<std::string>& items);
  void Offered(Link& link, const nlohmann::json& message);
  void Announce(Link& link, Offer& offer, bool catch_up);
  void Serve(Link& link, const nlohmann::json& message);
  void ServeManifest(Link& link, const nlohmann::json& message);
  void Pump(Link& link);
  bool PumpOne(Link& link, Sending& sending);
  void Deliver(Link& link, const Item& item, uint64_t done, bool all);
  void ReportDeliveries(Link& link);
  Link* LinkTo(const std::string& key);
  void Start(Item item, const std::string& key, bool automatic);
  void Continue(Download& download);
  void TakeManifest(Link& link, const nlohmann::json& message);
  void TakeData(Link& link, std::string_view frame);
  void TakeHash(Link& link, std::string_view frame);
  bool OpenNext(Download& download);
  bool FinishFile(Download& download);
  void Finish(Download& download);
  void Fail(Download& download, Transfer::Error error);
  void Report(Download& download, bool force = true);
  void Supersede();
  void Remember(const std::string& id);
  void CleanInbox(int64_t now);

  Host& host_;
  const Signer signer_;
  const std::string fingerprint_;
  PeerInfo self_;
  const std::function<bool(const std::string&)> allowed_;
  Settings settings_;
  bool pairing_open_ = false;

  int next_link_ = 1;
  std::map<int, std::unique_ptr<Link>> links_;
  std::vector<std::unique_ptr<Link>> retired_;  // Freed on the next Tick().

  Order current_;           // What the system clipboard holds.
  std::string current_id_;  // Empty for something that is not shared.
  Order pending_;           // The newest item that is still being fetched.
  std::string pending_id_;
  std::deque<Offer> offers_;  // Copies made here, newest first.
  std::map<std::string, std::unique_ptr<Download>> downloads_;
  std::map<std::string, Contents> received_;
  std::map<std::string, std::pair<Item, std::string>> waiting_;  // Offered, not fetched.
  std::deque<std::string> waiting_order_;
  struct Listing {
    int link = 0;
    std::vector<FileEntry> entries;
  };
  std::map<std::string, Listing> listings_;
  std::deque<std::string> seen_order_;
  std::set<std::string> seen_;
  std::map<std::string, int64_t> expiring_;  // Inbox folders and when to delete them.
  uint32_t next_transfer_ = 1;
  double file_budget_ = 0;
  int64_t budget_at_ = 0;
};

}  // namespace crossdesk::clipsync

#endif

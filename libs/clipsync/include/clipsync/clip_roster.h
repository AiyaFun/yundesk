#ifndef CROSSDESK_CLIPSYNC_CLIP_ROSTER_H_
#define CROSSDESK_CLIPSYNC_CLIP_ROSTER_H_

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crossdesk::clipsync {

// Own devices are signed in to the same account and need no pairing. Every
// other device takes part only after both sides have confirmed a pairing.
enum class Relation { Own, Paired };

struct Device {
  std::string key;  // Ed25519 public key, 64 hex digits.
  std::string name;
  std::string platform;
  Relation relation = Relation::Own;
  bool enabled = true;     // The user's switch for this device.
  bool suspended = false;  // Its key changed; waits for the user's confirmation.
  std::string account_key;               // The account's name for an own device.
  std::vector<std::string> addresses;    // Last endpoints that worked, newest first.
  std::string meeting = {};              // PeerInfo::meeting, as it was told last.
};

// Which devices may exchange clipboards with this one. It has nothing to do
// with the list of devices that may control this computer.
class Roster {
 public:
  // An account that cannot be reached is trusted from the copy for this long.
  static constexpr int64_t kOwnLifetimeMs = 72LL * 3600 * 1000;
  static constexpr size_t kMaxDevices = 256;
  static constexpr size_t kMaxAddresses = 5;

  // One device as the account service lists it.
  struct AccountEntry {
    std::string device_key, identity_key, name, platform, meeting = {};
  };
  struct Changes {
    std::vector<Device> added;        // New own devices, already taking part.
    std::vector<Device> key_changed;  // Suspended until Confirm().
    bool list_changed = false;
  };

  explicit Roster(std::string own_key, std::function<void(const std::string&)> save = {});
  // Saved text of an earlier run. Unreadable text leaves the list empty.
  void Load(std::string_view saved);

  Changes UpdateOwn(const std::vector<AccountEntry>& entries, int64_t now_ms);
  // Own devices stop at once and do not turn into paired ones.
  void SignOut();
  bool AddPaired(Device device);
  void Remove(const std::string& key);
  void SetEnabled(const std::string& key, bool enabled);
  void Confirm(const std::string& key);
  void RememberAddress(const std::string& key, const std::string& endpoint);
  void RememberMeeting(const std::string& key, const std::string& meeting);

  // The device if it may exchange clipboards right now.
  std::optional<Device> Allowed(const std::string& key, int64_t now_ms) const;
  std::optional<Device> Find(const std::string& key) const;
  std::vector<Device> List() const;
  bool OwnListStale(int64_t now_ms) const;

  // An account entry carries the key in a field of its own, or, on a service
  // that drops unknown fields, inside the name of a placeholder entry. Entries
  // that one device saved for another carry neither, so they never count.
  static std::string EntryKey(const AccountEntry& entry);
  static std::string EntryPlatform(const AccountEntry& entry);
  static std::string PlaceholderKey(const std::string& platform, const std::string& key);
  static std::string PlaceholderHost(const std::string& key);

 private:
  void Save() const;
  const std::string own_key_;
  const std::function<void(const std::string&)> save_;
  std::map<std::string, Device> devices_;
  int64_t refreshed_ms_ = 0;
};

}  // namespace crossdesk::clipsync

#endif

#include "clipsync/clip_roster.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>

#include "clipsync/clip_crypto.h"

namespace crossdesk::clipsync {
namespace {
constexpr std::string_view kPlaceholder = "clip1-";

std::string Label(std::string text, size_t limit = 128) {
  text = CleanUtf8(text);
  text.erase(std::remove_if(text.begin(), text.end(),
                            [](unsigned char c) { return c < 32 || c == 127; }),
             text.end());
  if (text.size() > limit) {
    text.resize(limit);
    // Do not leave half a character behind.
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xc0) == 0x80)
      text.pop_back();
    if (!text.empty() && static_cast<unsigned char>(text.back()) >= 0xc0) text.pop_back();
  }
  return text;
}
}  // namespace

Roster::Roster(std::string own_key, std::function<void(const std::string&)> save)
    : own_key_(std::move(own_key)), save_(std::move(save)) {}

void Roster::Load(std::string_view saved) {
  devices_.clear();
  refreshed_ms_ = 0;
  const auto root = nlohmann::json::parse(saved, nullptr, false);
  if (!root.is_object() || root.value("version", nlohmann::json{}) != 1) return;
  try {
    refreshed_ms_ = root.value("refreshed", int64_t{0});
    for (const auto& row : root.at("devices")) {
      Device device;
      device.key = row.at("key").get<std::string>();
      if (!IsHex(device.key, 32) || device.key == own_key_ || devices_.size() >= kMaxDevices)
        continue;
      device.name = Label(row.value("name", ""));
      device.platform = Label(row.value("platform", ""), 32);
      device.relation = row.at("relation") == "paired" ? Relation::Paired : Relation::Own;
      device.enabled = row.value("enabled", true);
      device.suspended = row.value("suspended", false);
      device.account_key = row.value("account_key", "");
      device.meeting = row.value("meeting", "");
      for (const auto& address : row.value("addresses", nlohmann::json::array()))
        if (device.addresses.size() < kMaxAddresses)
          device.addresses.push_back(address.get<std::string>());
      devices_[device.key] = std::move(device);
    }
  } catch (const nlohmann::json::exception&) {
    devices_.clear();
    refreshed_ms_ = 0;
  }
}

void Roster::Save() const {
  if (!save_) return;
  auto rows = nlohmann::json::array();
  for (const auto& [key, device] : devices_)
    rows.push_back({{"key", key},
                    {"name", device.name},
                    {"platform", device.platform},
                    {"relation", device.relation == Relation::Paired ? "paired" : "own"},
                    {"enabled", device.enabled},
                    {"suspended", device.suspended},
                    {"account_key", device.account_key},
                    {"addresses", device.addresses},
                    {"meeting", device.meeting}});
  save_(nlohmann::json{{"version", 1}, {"refreshed", refreshed_ms_}, {"devices", rows}}.dump(2));
}

std::string Roster::EntryKey(const AccountEntry& entry) {
  if (IsHex(entry.identity_key, 32)) return entry.identity_key;
  if (entry.device_key.compare(0, kPlaceholder.size(), kPlaceholder) != 0) return {};
  const auto dash = entry.device_key.find('-', kPlaceholder.size());
  if (dash == std::string::npos) return {};
  auto text = entry.device_key.substr(dash + 1);
  if (text.size() != 43) return {};  // 32 bytes without padding.
  std::replace(text.begin(), text.end(), '-', '+');
  std::replace(text.begin(), text.end(), '_', '/');
  const auto key = Unbase64(text + "=");
  return key.size() == 32 ? Hex(key) : std::string{};
}
std::string Roster::EntryPlatform(const AccountEntry& entry) {
  if (entry.device_key.compare(0, kPlaceholder.size(), kPlaceholder) != 0) return entry.platform;
  const auto end = entry.device_key.find('-', kPlaceholder.size());
  return entry.device_key.substr(kPlaceholder.size(), end - kPlaceholder.size());
}
std::string Roster::PlaceholderKey(const std::string& platform, const std::string& key) {
  // Shorter than hex: a service may well keep only 64 characters of a name.
  auto text = Base64(Unhex(key));
  text.erase(text.find_last_not_of('=') + 1);
  std::replace(text.begin(), text.end(), '+', '-');
  std::replace(text.begin(), text.end(), '/', '_');
  return std::string(kPlaceholder) + platform + "-" + text;
}
std::string Roster::PlaceholderHost(const std::string& key) {
  // One host per device: lists are merged by device number and host.
  return "clip-" + Fingerprint(key).substr(0, 24) + ".invalid";
}

Roster::Changes Roster::UpdateOwn(const std::vector<AccountEntry>& entries, int64_t now_ms) {
  Changes changes;
  std::map<std::string, std::string> known;  // account key -> device key
  for (const auto& [key, device] : devices_)
    if (device.relation == Relation::Own && !device.account_key.empty())
      known[device.account_key] = key;

  // A device may have two entries. Only the one that exists for the clipboard
  // has the address, and the service lists them in any order.
  std::map<std::string, std::string> meetings;
  for (const auto& entry : entries)
    if (!entry.meeting.empty()) meetings.emplace(EntryKey(entry), entry.meeting);

  std::set<std::string> present;
  for (const auto& entry : entries) {
    const auto key = EntryKey(entry);
    if (key.empty() || key == own_key_ || !present.insert(key).second) continue;
    const auto name = Label(entry.name), platform = Label(EntryPlatform(entry), 32);
    const auto met = meetings.find(key);
    const auto meeting = met == meetings.end() ? std::string{} : met->second;
    const auto found = devices_.find(key);
    if (found != devices_.end() && found->second.relation == Relation::Own) {
      auto& device = found->second;
      const bool meeting_changed = !meeting.empty() && device.meeting != meeting;
      if (device.name != name || device.platform != platform ||
          device.account_key != entry.device_key || meeting_changed) {
        device.name = name;
        device.platform = platform;
        device.account_key = entry.device_key;
        if (meeting_changed) device.meeting = meeting;
        changes.list_changed = true;
      }
      continue;
    }
    if (found == devices_.end() && devices_.size() >= kMaxDevices) continue;
    Device device;
    device.key = key;
    device.name = name;
    device.platform = platform;
    device.account_key = entry.device_key;
    if (found != devices_.end()) {
      // A paired device signed in to this account. The pairing ends with it.
      device.enabled = found->second.enabled;
      device.addresses = found->second.addresses;
      device.meeting = found->second.meeting;
    }
    if (!meeting.empty()) device.meeting = meeting;
    const auto previous = known.find(entry.device_key);
    device.suspended = previous != known.end() && previous->second != key &&
                       !entry.device_key.empty();
    changes.list_changed = true;
    (device.suspended ? changes.key_changed : changes.added).push_back(device);
    devices_[key] = std::move(device);
  }
  for (auto it = devices_.begin(); it != devices_.end();) {
    if (it->second.relation == Relation::Own && !present.count(it->first)) {
      it = devices_.erase(it);
      changes.list_changed = true;
    } else {
      ++it;
    }
  }
  // Refreshing the age alone need not rewrite the file every time.
  const bool save = changes.list_changed || now_ms - refreshed_ms_ > 3600 * 1000 ||
                    now_ms < refreshed_ms_;
  refreshed_ms_ = now_ms;
  if (save) Save();
  return changes;
}

void Roster::SignOut() {
  for (auto it = devices_.begin(); it != devices_.end();)
    it = it->second.relation == Relation::Own ? devices_.erase(it) : std::next(it);
  refreshed_ms_ = 0;
  Save();
}

bool Roster::AddPaired(Device device) {
  if (!IsHex(device.key, 32) || device.key == own_key_) return false;
  const auto found = devices_.find(device.key);
  if (found != devices_.end() && found->second.relation == Relation::Own) return true;
  if (found == devices_.end() && devices_.size() >= kMaxDevices) return false;
  device.relation = Relation::Paired;
  device.enabled = true;
  device.suspended = false;
  device.account_key.clear();
  device.name = Label(device.name);
  device.platform = Label(device.platform, 32);
  devices_[device.key] = std::move(device);
  Save();
  return true;
}

void Roster::Remove(const std::string& key) {
  if (devices_.erase(key)) Save();
}
void Roster::SetEnabled(const std::string& key, bool enabled) {
  const auto found = devices_.find(key);
  if (found == devices_.end() || found->second.enabled == enabled) return;
  found->second.enabled = enabled;
  Save();
}
void Roster::Confirm(const std::string& key) {
  const auto found = devices_.find(key);
  if (found == devices_.end() || !found->second.suspended) return;
  found->second.suspended = false;
  Save();
}
void Roster::RememberAddress(const std::string& key, const std::string& endpoint) {
  const auto found = devices_.find(key);
  if (found == devices_.end() || endpoint.empty()) return;
  auto& list = found->second.addresses;
  if (!list.empty() && list.front() == endpoint) return;
  list.erase(std::remove(list.begin(), list.end(), endpoint), list.end());
  list.insert(list.begin(), endpoint);
  if (list.size() > kMaxAddresses) list.resize(kMaxAddresses);
  Save();
}

void Roster::RememberMeeting(const std::string& key, const std::string& meeting) {
  const auto found = devices_.find(key);
  if (found == devices_.end() || found->second.meeting == meeting) return;
  found->second.meeting = meeting;
  Save();
}

bool Roster::OwnListStale(int64_t now_ms) const {
  // A clock that was set back must not extend the lifetime.
  return now_ms - refreshed_ms_ > kOwnLifetimeMs || now_ms + 3600 * 1000 < refreshed_ms_;
}
std::optional<Device> Roster::Allowed(const std::string& key, int64_t now_ms) const {
  auto device = Find(key);
  if (!device || !device->enabled || device->suspended ||
      (device->relation == Relation::Own && OwnListStale(now_ms)))
    return std::nullopt;
  return device;
}
std::optional<Device> Roster::Find(const std::string& key) const {
  const auto found = devices_.find(key);
  return found == devices_.end() ? std::nullopt : std::optional<Device>(found->second);
}
std::vector<Device> Roster::List() const {
  std::vector<Device> result;
  for (const auto& [key, device] : devices_) result.push_back(device);
  return result;
}

}  // namespace crossdesk::clipsync

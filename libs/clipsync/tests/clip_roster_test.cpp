#include "clipsync/clip_roster.h"

#include <cstdlib>
#include <iostream>

#include "clipsync/clip_crypto.h"

using namespace crossdesk::clipsync;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition << std::endl; \
      std::exit(1);                                                            \
    }                                                                          \
  } while (0)

int main() {
  const std::string me(64, '0'), mac(64, '1'), pc(64, '2'), friend_pc(64, '3'), new_mac(64, '4');
  std::string saved;
  Roster roster(me, [&](const std::string& text) { saved = text; });
  const int64_t now = 1'800'000'000'000;

  // Entries that a device saved for others are no own devices, whatever they
  // are called, and neither is this device itself.
  auto changes = roster.UpdateOwn({{"dev-me", me, "me", "macos"},
                                   {"dev-mac", mac, "My\nMac", "macos"},
                                   {"saved-123456789@host:443", "", "customer", "desktop"},
                                   {"saved-1@h:1", "nonsense", "customer", "desktop"},
                                   {Roster::PlaceholderKey("windows", pc), "", "PC", "clip"}},
                                  now);
  CHECK(changes.added.size() == 2 && changes.key_changed.empty() && roster.List().size() == 2);
  CHECK(roster.Allowed(mac, now)->name == "MyMac" && roster.Allowed(pc, now));
  CHECK(roster.Find(pc)->platform == "windows" && roster.Find(mac)->platform == "macos");
  CHECK(!roster.Allowed(friend_pc, now) && !roster.Allowed(me, now));
  CHECK(Roster::PlaceholderHost(pc) != Roster::PlaceholderHost(mac));

  // Any key survives the trip through an entry's name, which stays short. A
  // name that was cut off is no key.
  for (const auto& key : {me, mac, std::string(64, 'f'), "fb" + std::string(60, 'e') + "ff",
                          std::string("00ff10fbefbe3ff7a1") + std::string(46, '7')}) {
    for (const std::string platform : {"macos", "windows", "android", "harmony"}) {
      const auto name = Roster::PlaceholderKey(platform, key);
      CHECK(name.size() <= 64 && name.find_first_of("+/=") == std::string::npos);
      CHECK(Roster::EntryKey({name, "", "", "clip"}) == key);
      CHECK(Roster::EntryPlatform({name, "", "", "clip"}) == platform);
      CHECK(Roster::EntryKey({name.substr(0, name.size() - 1), "", "", "clip"}).empty());
    }
  }
  CHECK(Roster::EntryKey({"clip1-", "", "", ""}).empty());
  CHECK(Roster::EntryKey({"clip1-macos-" + std::string(43, '!'), "", "", ""}).empty());

  // The saved copy works without the account service, but not for ever.
  Roster later(me);
  later.Load(saved);
  CHECK(later.Allowed(mac, now + 71LL * 3600 * 1000));
  CHECK(!later.Allowed(mac, now + 73LL * 3600 * 1000));
  CHECK(!later.Allowed(mac, now - 2LL * 3600 * 1000));  // The clock was set back.
  for (const auto* broken : {"", "{", "[]", R"({"version":1})", R"({"version":2,"devices":[]})",
                             R"({"version":1,"devices":[{"key":5}]})"}) {
    later.Load(broken);
    CHECK(later.List().empty());
  }

  // A reinstalled device has a new key and waits for the user.
  changes = roster.UpdateOwn({{"dev-mac", new_mac, "Mac", "macos"}}, now + 1);
  CHECK(changes.key_changed.size() == 1 && !roster.Allowed(new_mac, now) && !roster.Find(mac));
  CHECK(!roster.Find(pc));  // No longer in the account.
  roster.Confirm(new_mac);
  CHECK(roster.Allowed(new_mac, now + 1));
  changes = roster.UpdateOwn({{"dev-mac", new_mac, "Mac", "macos"}}, now + 2);
  CHECK(!changes.list_changed && roster.Allowed(new_mac, now + 2));

  // A device has two entries: the usual one, and one that only carries what the
  // clipboard needs. The address counts wherever it is, in either order.
  const auto carrier = Roster::PlaceholderKey("macos", mac);
  const Roster::AccountEntry usual{"dev-mac", mac, "Mac", "macos"},
      extra{carrier, "", "Mac", "clip", "{\"server\":\"s\"}"};
  for (const auto& entries : {std::vector{usual, extra}, std::vector{extra, usual}}) {
    Roster both(me);
    CHECK(both.UpdateOwn(entries, now).added.size() == 1 && both.List().size() == 1);
    CHECK(both.Find(mac)->meeting == extra.meeting);
    CHECK(!both.UpdateOwn(entries, now).list_changed);
    // It also arrives when the device has been known without it.
    Roster known(me);
    known.UpdateOwn({usual}, now);
    CHECK(known.Find(mac)->meeting.empty() && known.UpdateOwn(entries, now).list_changed);
    CHECK(known.Find(mac)->meeting == extra.meeting);
  }

  // Paired devices do not depend on the account.
  Device other;
  other.key = friend_pc;
  other.name = "Friend";
  CHECK(roster.AddPaired(other) && !roster.AddPaired({}));
  roster.SetEnabled(friend_pc, false);
  CHECK(!roster.Allowed(friend_pc, now));
  roster.SetEnabled(friend_pc, true);
  roster.SignOut();
  CHECK(roster.List().size() == 1 && roster.Allowed(friend_pc, now + 1000LL * 24 * 3600 * 1000));
  // Signing in to the same account makes it an own device. Signing out again
  // does not bring the pairing back.
  changes = roster.UpdateOwn({{"dev-friend", friend_pc, "Friend", "windows"}}, now);
  CHECK(roster.Find(friend_pc)->relation == Relation::Own);
  CHECK(roster.AddPaired(other) && roster.Find(friend_pc)->relation == Relation::Own);
  roster.SignOut();
  CHECK(roster.List().empty());

  roster.AddPaired(other);
  for (int i = 0; i < 9; ++i) roster.RememberAddress(friend_pc, "10.0.0." + std::to_string(i) + ":1");
  roster.RememberAddress(friend_pc, "10.0.0.6:1");
  const auto addresses = roster.Find(friend_pc)->addresses;
  CHECK(addresses.size() == 5 && addresses[0] == "10.0.0.6:1" && addresses[1] == "10.0.0.8:1");
  std::cout << "clip roster tests passed" << std::endl;
}

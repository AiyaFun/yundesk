#ifndef CROSSDESK_CLIPSYNC_CLIP_DISCOVERY_H_
#define CROSSDESK_CLIPSYNC_CLIP_DISCOVERY_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace crossdesk::clipsync {

inline constexpr char kServiceType[] = "_yundesk-clip._tcp";

// What this device tells its local network. No name, account or device number:
// `tag` means something only to devices that already know the public key.
struct Advert {
  unsigned port = 0;
  std::string instance;  // Random, new for every run.
  std::string nonce, tag;
  // Only while the user pairs a new device, so that the other user can pick it.
  std::string pairing_name;
};
struct Nearby {
  std::string instance, nonce, tag, pairing_name;
  std::vector<std::string> addresses;  // With "%interface" for link-local ones.
  unsigned port = 0;
};

std::string DiscoveryTag(const std::string& public_key, const std::string& nonce);

// Finds other devices with DNS service discovery. Callbacks come from a thread
// of the implementation.
class Discovery {
 public:
  struct Callbacks {
    std::function<void(Nearby)> found;  // Again whenever something changed.
    std::function<void(std::string instance)> lost;
    // The system does not let this program use the local network, or does again.
    // Without that permission dialling a local address fails as well.
    std::function<void(bool blocked)> blocked;
  };
  virtual ~Discovery() = default;
  // An empty port advertises nothing and only looks for others.
  virtual void Update(const Advert& advert) = 0;
  // Ask again now, for example after the network changed.
  virtual void Refresh() = 0;
};
// Null where this platform has no implementation.
std::unique_ptr<Discovery> CreateDiscovery(const Advert& advert, Discovery::Callbacks callbacks);

}  // namespace crossdesk::clipsync

#endif

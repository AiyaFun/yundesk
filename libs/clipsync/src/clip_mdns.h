#ifndef CROSSDESK_CLIPSYNC_CLIP_MDNS_H_
#define CROSSDESK_CLIPSYNC_CLIP_MDNS_H_

// The part of multicast DNS (RFC 6762, 6763) that service discovery needs.

#include <asio/io_context.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "clipsync/clip_discovery.h"

namespace crossdesk::clipsync::mdns {

constexpr uint16_t kA = 1, kPtr = 12, kTxt = 16, kSrv = 33, kAny = 255;

struct Question {
  std::string name;
  uint16_t type = 0;
  bool unicast = false;
};
struct Record {
  std::string name;  // Lower case, labels joined by '.', without the final one.
  uint16_t type = 0;
  uint32_t ttl = 0;
  std::string target;  // PTR and SRV.
  uint16_t port = 0;
  std::string data;    // TXT as sent; A as four bytes.
};
struct Message {
  bool response = false;
  std::vector<Question> questions;
  std::vector<Record> records;
};

// Nothing for a malformed packet. Record types not listed above are skipped.
std::optional<Message> Parse(std::string_view packet);

std::string Query(const std::vector<Question>& questions);
// Everything about this device in one packet. A TTL of zero says goodbye.
std::string Announcement(const Advert& advert, const std::string& host,
                         const std::string& ipv4, uint32_t ttl);
std::string TextValue(std::string_view text, std::string_view name);

}  // namespace crossdesk::clipsync::mdns

namespace crossdesk::clipsync {
// How packets reach the other devices. The tests join ports in memory.
class MulticastPort {
 public:
  // `source_port` is where an answer goes that is meant for the sender alone.
  using Receiver = std::function<void(std::string_view packet, unsigned source_port,
                                      const std::function<void(const std::string&)>& reply)>;
  virtual ~MulticastPort() = default;
  // All functions are called on the thread of `io`, and so is the receiver.
  virtual void Open(Receiver receiver) = 0;
  virtual void Close() = 0;
  // Looks for new interfaces.
  virtual void Refresh() = 0;
  // Sends one packet per interface, made for that interface's IPv4 address of
  // four bytes. False if the system refused all of them.
  virtual bool Send(const std::function<std::string(const std::string& address)>& make) = 0;
  // Answers of others come only if they are asked for with the unicast bit.
  virtual bool Shared() const = 0;
};
std::unique_ptr<MulticastPort> CreateMulticastPort(asio::io_context& io);

// Used where the system offers nothing suitable. Compiled everywhere, so that
// its tests can run next to the system's implementation.
std::unique_ptr<Discovery> CreateMulticastDiscovery(
    const Advert& advert, Discovery::Callbacks callbacks,
    std::unique_ptr<MulticastPort> (*port)(asio::io_context&) = &CreateMulticastPort);
}  // namespace crossdesk::clipsync

#endif

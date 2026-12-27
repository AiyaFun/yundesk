// macOS and iOS: the system's own DNS service discovery.
#include "clipsync/clip_discovery.h"

#if defined(__APPLE__)

#include <arpa/inet.h>
#include <dns_sd.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

// For a test build that has to say what the system answers.
#ifdef CLIPSYNC_TRACE
#define TRACE(...) (std::fprintf(stderr, "  bonjour " __VA_ARGS__), std::fputc('\n', stderr))
#else
#define TRACE(...) ((void)0)
#endif

namespace crossdesk::clipsync {
namespace {

// kDNSServiceErr_PolicyDenied, which older SDKs do not name.
constexpr DNSServiceErrorType kPolicyDenied = -65570;

class BonjourDiscovery : public Discovery {
 public:
  BonjourDiscovery(const Advert& advert, Callbacks callbacks)
      : callbacks_(std::move(callbacks)), wanted_(advert) {
    if (pipe(pipe_) != 0) pipe_[0] = pipe_[1] = -1;
    for (const int fd : pipe_)
      if (fd >= 0) fcntl(fd, F_SETFL, O_NONBLOCK), fcntl(fd, F_SETFD, FD_CLOEXEC);
    thread_ = std::thread([this] { Run(); });
  }
  ~BonjourDiscovery() override {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
    }
    Wake();
    thread_.join();
    for (const int fd : pipe_)
      if (fd >= 0) close(fd);
  }
  void Update(const Advert& advert) override {
    {
      std::lock_guard lock(mutex_);
      wanted_ = advert;
    }
    Wake();
  }
  void Refresh() override {
    {
      std::lock_guard lock(mutex_);
      restart_ = true;
    }
    Wake();
  }

 private:
  // One service of another device, with the requests that follow its changes.
  struct Peer {
    BonjourDiscovery* owner = nullptr;
    Nearby nearby;
    uint32_t interface = 0;
    std::string host;
    bool changed = false;  // Since it was last told.
    DNSServiceRef resolve = nullptr, address = nullptr;
    ~Peer() {
      if (address) DNSServiceRefDeallocate(address);
      if (resolve) DNSServiceRefDeallocate(resolve);
    }
  };

  void Wake() {
    const char byte = 0;
    if (pipe_[1] >= 0) (void)!write(pipe_[1], &byte, 1);
  }

  void Run() {
    while (true) {
      std::optional<Advert> advert;
      bool restart = false;
      {
        std::lock_guard lock(mutex_);
        if (stopping_) break;
        advert.swap(wanted_);
        restart = std::exchange(restart_, false);
      }
      if (advert) advert_ = *advert;
      if (restart || failed_) Close();
      if (!connection_) {
        Open();
      } else if (advert) {
        Announce();
      }
      pollfd fds[2] = {{pipe_[0], POLLIN, 0},
                       {connection_ ? DNSServiceRefSockFD(connection_) : -1, POLLIN, 0}};
      // Without a connection the system service is restarting: try again soon.
      if (poll(fds, connection_ ? 2 : 1, connection_ && !failed_ ? -1 : 2000) < 0) continue;
      char drain[64];
      while (read(pipe_[0], drain, sizeof(drain)) > 0) {}
      if (!connection_ || !fds[1].revents) continue;
      if (const auto error = DNSServiceProcessResult(connection_); error != kDNSServiceErr_NoError) {
        TRACE("connection failed: %d", static_cast<int>(error));
        failed_ = true;
      }
      // Only now, and not when a callback comes without the "more coming" flag:
      // on a shared connection that flag speaks for all requests together, so
      // the last answer for one device may well have it.
      TellChanges();
    }
    Close();
  }

  void Open() {
    failed_ = false;
    if (DNSServiceCreateConnection(&connection_) != kDNSServiceErr_NoError) {
      connection_ = nullptr;
      return;
    }
    DNSServiceRef browse = connection_;
    if (DNSServiceBrowse(&browse, kDNSServiceFlagsShareConnection, 0, kServiceType, nullptr,
                         &OnBrowse, this) == kDNSServiceErr_NoError)
      browse_ = browse;
    else
      failed_ = true;
    Announce();
  }
  void Close() {
    for (auto& [name, peer] : peers_) callbacks_.lost(peer->nearby.instance);
    peers_.clear();
    if (register_) DNSServiceRefDeallocate(register_);
    if (browse_) DNSServiceRefDeallocate(browse_);
    if (connection_) DNSServiceRefDeallocate(connection_);
    register_ = browse_ = connection_ = nullptr;
    registered_port_ = 0;
    failed_ = false;
  }

  std::string Text() const {
    std::string text;
    const auto add = [&](const std::string& value) {
      if (value.size() > 255) return;
      text += static_cast<char>(value.size());
      text += value;
    };
    add("v=1");
    add("n=" + advert_.nonce);
    add("t=" + advert_.tag);
    if (!advert_.pairing_name.empty()) add("p=" + advert_.pairing_name.substr(0, 200));
    return text;
  }
  void Announce() {
    if (!connection_) return;
    const auto text = Text();
    if (register_ && registered_port_ == advert_.port) {
      if (DNSServiceUpdateRecord(register_, nullptr, 0, static_cast<uint16_t>(text.size()),
                                 text.data(), 0) == kDNSServiceErr_NoError)
        return;
    }
    if (register_) DNSServiceRefDeallocate(register_);
    register_ = nullptr;
    registered_port_ = 0;
    if (!advert_.port) return;
    DNSServiceRef service = connection_;
    if (DNSServiceRegister(&service, kDNSServiceFlagsShareConnection, 0, advert_.instance.c_str(),
                           kServiceType, nullptr, nullptr,
                           htons(static_cast<uint16_t>(advert_.port)),
                           static_cast<uint16_t>(text.size()), text.data(), &OnRegister,
                           this) == kDNSServiceErr_NoError) {
      register_ = service;
      registered_port_ = advert_.port;
    }
  }

  static void DNSSD_API OnRegister(DNSServiceRef, DNSServiceFlags, DNSServiceErrorType error,
                                   const char*, const char*, const char*, void* context) {
    TRACE("registered: %d", static_cast<int>(error));
    // The first sign that it is allowed: there may be nobody else to find.
    static_cast<BonjourDiscovery*>(context)->Blocked(error == kPolicyDenied);
  }
  void Blocked(bool blocked) {
    if (blocked == blocked_) return;
    blocked_ = blocked;
    if (callbacks_.blocked) callbacks_.blocked(blocked);
  }

  static void DNSSD_API OnBrowse(DNSServiceRef, DNSServiceFlags flags, uint32_t interface,
                                 DNSServiceErrorType error, const char* name, const char* type,
                                 const char* domain, void* context) {
    auto* self = static_cast<BonjourDiscovery*>(context);
    TRACE("browse: %d %s on %u flags %x", static_cast<int>(error), name ? name : "", interface, flags);
    self->Blocked(error == kPolicyDenied);
    if (error != kDNSServiceErr_NoError) {
      self->failed_ = true;  // Asks again soon: the user may be reading the question.
      return;
    }
    if (self->advert_.instance == name) return;
    // The same service seen on Wi-Fi and Ethernet is two results.
    const auto key = std::string(name) + "/" + std::to_string(interface);
    if (!(flags & kDNSServiceFlagsAdd)) {
      if (!self->peers_.erase(key)) return;
      const auto same = std::any_of(self->peers_.begin(), self->peers_.end(), [&](const auto& p) {
        return p.second->nearby.instance == name;
      });
      if (!same) self->callbacks_.lost(name);
      return;
    }
    if (self->peers_.size() >= 256 || self->peers_.count(key)) return;
    auto peer = std::make_unique<Peer>();
    peer->owner = self;
    peer->interface = interface;
    peer->nearby.instance = name;
    DNSServiceRef resolve = self->connection_;
    const auto status = DNSServiceResolve(&resolve, kDNSServiceFlagsShareConnection, interface, name,
                                          type, domain, &OnResolve, peer.get());
    if (status != kDNSServiceErr_NoError) {
      TRACE("resolve refused: %d", static_cast<int>(status));
      return;
    }
    peer->resolve = resolve;
    self->peers_[key] = std::move(peer);
  }

  static std::string Value(const unsigned char* text, uint16_t size, const char* name) {
    uint8_t length = 0;
    const void* value = TXTRecordGetValuePtr(size, text, name, &length);
    return value ? std::string(static_cast<const char*>(value), length) : std::string{};
  }

  static void DNSSD_API OnResolve(DNSServiceRef, DNSServiceFlags, uint32_t,
                                  DNSServiceErrorType error, const char*, const char* host,
                                  uint16_t port, uint16_t size, const unsigned char* text,
                                  void* context) {
    auto* peer = static_cast<Peer*>(context);
    TRACE("resolved: %d %s on %u at %s port %u", static_cast<int>(error),
          peer->nearby.instance.c_str(), peer->interface, host ? host : "", ntohs(port));
    if (error != kDNSServiceErr_NoError) return;
    peer->changed = true;
    peer->nearby.nonce = Value(text, size, "n");
    peer->nearby.tag = Value(text, size, "t");
    peer->nearby.pairing_name = Value(text, size, "p");
    peer->nearby.port = ntohs(port);
    if (peer->address && peer->host == host) return;
    if (peer->address) DNSServiceRefDeallocate(peer->address);
    peer->address = nullptr;
    peer->nearby.addresses.clear();
    peer->host = host;
    DNSServiceRef address = peer->owner->connection_;
    const auto status = DNSServiceGetAddrInfo(
        &address, kDNSServiceFlagsShareConnection, peer->interface,
        kDNSServiceProtocol_IPv4 | kDNSServiceProtocol_IPv6, host, &OnAddress, peer);
    if (status == kDNSServiceErr_NoError) peer->address = address;
    else TRACE("addresses refused: %d", static_cast<int>(status));
  }

  static void DNSSD_API OnAddress(DNSServiceRef, DNSServiceFlags flags, uint32_t,
                                  DNSServiceErrorType error, const char*,
                                  const struct sockaddr* address, uint32_t, void* context) {
    auto* peer = static_cast<Peer*>(context);
    TRACE("address: %d for %s on %u flags %x", static_cast<int>(error),
          peer->nearby.instance.c_str(), peer->interface, flags);
    if (error != kDNSServiceErr_NoError || !address) return;
    char text[NI_MAXHOST] = {};
    const socklen_t size = address->sa_family == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in);
    if (getnameinfo(address, size, text, sizeof(text), nullptr, 0, NI_NUMERICHOST) != 0) return;
    auto& list = peer->nearby.addresses;
    list.erase(std::remove(list.begin(), list.end(), text), list.end());
    if (flags & kDNSServiceFlagsAdd)
      // IPv4 first: it is what most home networks route without surprises.
      list.insert(address->sa_family == AF_INET ? list.begin() : list.end(), text);
    peer->changed = true;
  }

  void TellChanges() {
    for (auto& [key, peer] : peers_)
      if (std::exchange(peer->changed, false)) Tell(*peer);
  }
  // Joins what every interface knows about a device.
  void Tell(const Peer& changed) {
    if (changed.nearby.nonce.empty() || changed.nearby.tag.empty() || !changed.nearby.port) return;
    Nearby nearby = changed.nearby;
    for (const auto& [key, peer] : peers_)
      if (peer.get() != &changed && peer->nearby.instance == nearby.instance)
        for (const auto& address : peer->nearby.addresses)
          if (std::find(nearby.addresses.begin(), nearby.addresses.end(), address) ==
              nearby.addresses.end())
            nearby.addresses.push_back(address);
    if (!nearby.addresses.empty()) callbacks_.found(std::move(nearby));
  }

  const Callbacks callbacks_;
  std::mutex mutex_;
  std::optional<Advert> wanted_;
  bool stopping_ = false, restart_ = false;
  int pipe_[2] = {-1, -1};
  std::thread thread_;
  // The thread's own.
  Advert advert_;
  unsigned registered_port_ = 0;
  bool failed_ = false, blocked_ = false;
  DNSServiceRef connection_ = nullptr, browse_ = nullptr, register_ = nullptr;
  std::map<std::string, std::unique_ptr<Peer>> peers_;
};

}  // namespace

std::unique_ptr<Discovery> CreateDiscovery(const Advert& advert, Discovery::Callbacks callbacks) {
  return std::make_unique<BonjourDiscovery>(advert, std::move(callbacks));
}

}  // namespace crossdesk::clipsync

#endif  // __APPLE__

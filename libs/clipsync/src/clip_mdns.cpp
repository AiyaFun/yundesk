#include "clip_mdns.h"

#include <algorithm>
#include <array>
#include <asio/io_context.hpp>
#include <asio/ip/multicast.hpp>
#include <asio/ip/udp.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/executor_work_guard.hpp>
#include <chrono>
#include <map>
#include <set>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include "clipsync/clip_crypto.h"

namespace crossdesk::clipsync {
namespace mdns {
namespace {
constexpr uint16_t kInternet = 1, kFlush = 0x8000;

unsigned Word(std::string_view p, size_t at) {
  return (unsigned(static_cast<unsigned char>(p[at])) << 8) | static_cast<unsigned char>(p[at + 1]);
}
void Put16(std::string& out, unsigned value) {
  out += static_cast<char>(value >> 8);
  out += static_cast<char>(value);
}
void Put32(std::string& out, uint32_t value) {
  Put16(out, value >> 16);
  Put16(out, value & 0xffff);
}
void PutName(std::string& out, const std::string& name) {
  for (size_t at = 0; at < name.size();) {
    const auto dot = std::min(name.find('.', at), name.size());
    out += static_cast<char>(dot - at);
    out.append(name, at, dot - at);
    at = dot + 1;
  }
  out += '\0';
}
bool ReadName(std::string_view p, size_t& pos, std::string& name) {
  name.clear();
  size_t at = pos, end = 0;
  for (int steps = 0; steps < 128 && at < p.size(); ++steps) {
    const auto size = static_cast<unsigned char>(p[at++]);
    if (!size) {
      pos = end ? end : at;
      return true;
    }
    if ((size & 0xc0) == 0xc0) {
      if (at >= p.size()) return false;
      const size_t target = ((size & 63u) << 8) | static_cast<unsigned char>(p[at]);
      if (!end) end = at + 1;
      if (target >= at - 1) return false;  // Only backwards, so it always ends.
      at = target;
      continue;
    }
    if (size > 63 || size > p.size() - at || name.size() + size > 254) return false;
    if (!name.empty()) name += '.';
    for (unsigned i = 0; i < size; ++i) {
      const char c = p[at + i];
      // A dot inside a label would look like a separator.
      name += c == '.' ? '_' : c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    }
    at += size;
  }
  return false;
}
void PutRecord(std::string& out, const std::string& name, uint16_t type, bool unique, uint32_t ttl,
               const std::string& data) {
  PutName(out, name);
  Put16(out, type);
  Put16(out, kInternet | (unique ? kFlush : 0));
  Put32(out, ttl);
  Put16(out, static_cast<unsigned>(data.size()));
  out += data;
}
}  // namespace

std::optional<Message> Parse(std::string_view p) {
  if (p.size() < 12 || (Word(p, 2) & 0x7800)) return std::nullopt;
  Message message;
  message.response = (Word(p, 2) & 0x8000) != 0;
  const unsigned questions = Word(p, 4), records = Word(p, 6) + Word(p, 8) + Word(p, 10);
  size_t at = 12;
  for (unsigned i = 0; i < questions; ++i) {
    Question question;
    if (!ReadName(p, at, question.name) || p.size() - at < 4) return std::nullopt;
    question.type = static_cast<uint16_t>(Word(p, at));
    question.unicast = (Word(p, at + 2) & kFlush) != 0;
    at += 4;
    message.questions.push_back(std::move(question));
  }
  for (unsigned i = 0; i < records; ++i) {
    Record record;
    if (!ReadName(p, at, record.name) || p.size() - at < 10) return std::nullopt;
    record.type = static_cast<uint16_t>(Word(p, at));
    const bool internet = (Word(p, at + 2) & ~kFlush) == kInternet;
    record.ttl = (uint32_t(Word(p, at + 4)) << 16) | Word(p, at + 6);
    const size_t size = Word(p, at + 8);
    at += 10;
    if (size > p.size() - at) return std::nullopt;
    size_t inside = at;
    bool known = internet;
    if (record.type == kPtr) {
      if (!ReadName(p, inside, record.target)) return std::nullopt;
    } else if (record.type == kSrv) {
      inside += 6;
      if (size < 7 || !ReadName(p, inside, record.target)) return std::nullopt;
      record.port = static_cast<uint16_t>(Word(p, at + 4));
    } else if (record.type == kTxt || (record.type == kA && size == 4)) {
      record.data = std::string(p.substr(at, size));
    } else {
      known = false;
    }
    at += size;
    if (known) message.records.push_back(std::move(record));
  }
  return message;
}

std::string Query(const std::vector<Question>& questions) {
  std::string packet(12, '\0');
  packet[5] = static_cast<char>(questions.size());
  for (const auto& question : questions) {
    PutName(packet, question.name);
    Put16(packet, question.type);
    Put16(packet, kInternet | (question.unicast ? kFlush : 0));
  }
  return packet;
}

std::string Announcement(const Advert& advert, const std::string& host, const std::string& ipv4,
                         uint32_t ttl) {
  const auto type = std::string(kServiceType) + ".local";
  const auto instance = advert.instance + "." + type;
  std::string text;
  const auto add = [&](const std::string& value) {
    if (value.size() > 255) return;
    text += static_cast<char>(value.size());
    text += value;
  };
  add("v=1");
  add("n=" + advert.nonce);
  add("t=" + advert.tag);
  if (!advert.pairing_name.empty()) add("p=" + advert.pairing_name.substr(0, 200));
  std::string packet(12, '\0');
  packet[2] = static_cast<char>(0x84);  // An authoritative answer.
  packet[7] = 4;
  std::string target, service;
  PutName(target, instance);
  Put32(service, 0);
  Put16(service, advert.port);
  PutName(service, host);
  PutRecord(packet, type, kPtr, false, ttl, target);
  PutRecord(packet, instance, kSrv, true, ttl, service);
  PutRecord(packet, instance, kTxt, true, ttl, text);
  PutRecord(packet, host, kA, true, ttl, ipv4);
  return packet;
}

std::string TextValue(std::string_view text, std::string_view name) {
  for (size_t at = 0; at < text.size();) {
    const auto size = static_cast<unsigned char>(text[at++]);
    if (size > text.size() - at) break;
    const auto entry = text.substr(at, size);
    if (entry.size() > name.size() && entry[name.size()] == '=' && entry.substr(0, name.size()) == name)
      return std::string(entry.substr(name.size() + 1));
    at += size;
  }
  return {};
}
}  // namespace mdns

namespace {
using Udp = asio::ip::udp;
using Address4 = asio::ip::address_v4;
using Error = asio::error_code;
using Clock = std::chrono::steady_clock;
constexpr uint32_t kTtl = 120;
const Udp::endpoint kGroup(asio::ip::make_address_v4("224.0.0.251"), 5353);

std::vector<Address4> LocalAddresses() {
  std::set<Address4> result;
#ifdef _WIN32
  ULONG size = 32 * 1024;
  std::string buffer;
  ULONG status = ERROR_BUFFER_OVERFLOW;
  for (int i = 0; i < 3 && status == ERROR_BUFFER_OVERFLOW; ++i) {
    buffer.resize(size);
    status = GetAdaptersAddresses(
        AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
        nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
  }
  if (status != NO_ERROR) return {};
  for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter;
       adapter = adapter->Next) {
    if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
        (adapter->Flags & IP_ADAPTER_NO_MULTICAST))
      continue;
    for (auto* unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next)
      if (unicast->Address.lpSockaddr->sa_family == AF_INET)
        result.insert(Address4(ntohl(
            reinterpret_cast<sockaddr_in*>(unicast->Address.lpSockaddr)->sin_addr.s_addr)));
  }
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return {};
  for (auto* item = list; item; item = item->ifa_next)
    if (item->ifa_addr && item->ifa_addr->sa_family == AF_INET && (item->ifa_flags & IFF_UP) &&
        (item->ifa_flags & IFF_MULTICAST) && !(item->ifa_flags & IFF_LOOPBACK) &&
        !(item->ifa_flags & IFF_POINTOPOINT))
      result.insert(
          Address4(ntohl(reinterpret_cast<sockaddr_in*>(item->ifa_addr)->sin_addr.s_addr)));
  freeifaddrs(list);
#endif
  return {result.begin(), result.end()};
}

// One IPv4 socket on port 5353, which is shared with the system's own responder.
class SocketPort : public MulticastPort {
 public:
  explicit SocketPort(asio::io_context& io) : socket_(io) {}
  void Open(Receiver receiver) override {
    receiver_ = std::move(receiver);
    Error error;
    socket_.open(Udp::v4(), error);
    if (error) return;
    socket_.set_option(asio::socket_base::reuse_address(true), error);
#if !defined(_WIN32) && defined(SO_REUSEPORT)
    const int on = 1;
    ::setsockopt(socket_.native_handle(), SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on));
#endif
    socket_.bind({Address4::any(), 5353}, error);
    if (error) {
      // Somebody insists on the port. Asking still works: answers to another
      // port come back directly. Others then find this device by its queries.
      socket_.bind({Address4::any(), 0}, error);
      shared_ = false;
    }
    socket_.set_option(asio::ip::multicast::hops(255), error);
    socket_.set_option(asio::ip::multicast::enable_loopback(true), error);
    Refresh();
    Receive();
  }
  void Close() override {
    closed_ = true;
    Error ignored;
    socket_.close(ignored);
  }
  void Refresh() override {
    addresses_ = LocalAddresses();
    for (const auto& address : addresses_) {
      Error ignored;  // Already a member after the first time.
      socket_.set_option(asio::ip::multicast::join_group(kGroup.address().to_v4(), address), ignored);
    }
  }
  bool Send(const std::function<std::string(const std::string&)>& make) override {
    bool refused = false, sent = false;
    for (const auto& address : addresses_) {
      Error error;
      socket_.set_option(asio::ip::multicast::outbound_interface(address), error);
      if (!error) socket_.send_to(asio::buffer(make(Raw(address))), kGroup, 0, error);
      sent = sent || !error;
      // Only this is a refusal. An interface that has just gone away also fails.
      refused = refused || error == std::errc::operation_not_permitted ||
                error == std::errc::permission_denied;
    }
    return sent || !refused;
  }
  bool Shared() const override { return shared_; }

 private:
  static std::string Raw(const Address4& address) {
    const auto bytes = address.to_bytes();
    return std::string(bytes.begin(), bytes.end());
  }
  void Receive() {
    if (closed_ || !socket_.is_open()) return;
    socket_.async_receive_from(asio::buffer(buffer_), sender_, [this](const Error& error, size_t size) {
      if (closed_ || error == asio::error::operation_aborted) return;
      if (!error)
        receiver_({buffer_.data(), size}, sender_.port(), [this](const std::string& packet) {
          Error ignored;
          socket_.send_to(asio::buffer(packet), sender_, 0, ignored);
        });
      Receive();
    });
  }
  Udp::socket socket_;
  Receiver receiver_;
  std::vector<Address4> addresses_;
  std::array<char, 9000> buffer_{};
  Udp::endpoint sender_;
  bool closed_ = false, shared_ = true;
};

class MulticastDiscovery : public Discovery {
 public:
  MulticastDiscovery(const Advert& advert, Callbacks callbacks,
                     std::unique_ptr<MulticastPort> (*port)(asio::io_context&))
      : callbacks_(std::move(callbacks)),
        advert_(advert),
        host_("yd-" + RandomHex(6) + ".local"),
        type_(std::string(kServiceType) + ".local"),
        port_(port(io_)),
        timer_(io_) {
    asio::post(io_, [this] {
      port_->Open([this](std::string_view packet, unsigned source,
                         const std::function<void(const std::string&)>& reply) {
        if (stopping_) return;
        if (const auto message = mdns::Parse(packet))
          message->response ? Learn(*message) : Answer(*message, source, reply);
      });
      Tick();
    });
    work_.emplace(asio::make_work_guard(io_));
    thread_ = std::thread([this] { io_.run(); });
  }
  ~MulticastDiscovery() override {
    asio::post(io_, [this] {
      if (advert_.port) Announce(0);
      stopping_ = true;
      port_->Close();
      timer_.cancel();
      work_.reset();
    });
    thread_.join();
  }
  void Update(const Advert& advert) override {
    asio::post(io_, [this, advert] {
      if (advert_.port && !advert.port) Announce(0);
      advert_ = advert;
      announcements_ = 2;
      Soon();
    });
  }
  void Refresh() override {
    asio::post(io_, [this] {
      queries_ = 0;
      announcements_ = 2;
      port_->Refresh();
      Soon();
    });
  }

 private:
  struct Peer {
    uint16_t port = 0;
    std::string host, text;
    Clock::time_point until;
    Nearby told;
  };

  void SendAll(const std::function<std::string(const std::string&)>& make) {
    const bool blocked = !port_->Send(make);
    if (blocked == blocked_) return;
    blocked_ = blocked;
    if (callbacks_.blocked) callbacks_.blocked(blocked);
  }
  void Announce(uint32_t ttl) {
    if (!advert_.port) return;
    SendAll([&](const std::string& address) {
      return mdns::Announcement(advert_, host_, address, ttl);
    });
  }

  void Answer(const mdns::Message& message, unsigned source,
              const std::function<void(const std::string&)>& reply) {
    if (!advert_.port) return;
    const auto instance = advert_.instance + "." + type_;
    const bool mine = std::any_of(
        message.questions.begin(), message.questions.end(), [&](const mdns::Question& q) {
          return (q.name == type_ && (q.type == mdns::kPtr || q.type == mdns::kAny)) ||
                 q.name == instance || q.name == host_;
        });
    if (!mine) return;
    const auto now = Clock::now();
    if (source != 5353) {
      // A simple resolver that does not listen to the group.
      const auto addresses = LocalAddresses();
      if (addresses.empty()) return;
      const auto bytes = addresses.front().to_bytes();
      return reply(mdns::Announcement(advert_, host_, std::string(bytes.begin(), bytes.end()), 10));
    }
    if (now - answered_ < std::chrono::milliseconds(250)) {
      announcements_ = std::max(announcements_, 1);
      return Soon();
    }
    answered_ = now;
    Announce(kTtl);
  }

  void Learn(const mdns::Message& message) {
    // Service discovery is for this link. Somebody farther away is not on it.
    const auto now = Clock::now();
    const auto suffix = "." + type_;
    std::set<std::string> changed, missing;
    const auto peer = [&](const std::string& name) -> Peer* {
      if (name.size() <= suffix.size() ||
          name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
        return nullptr;
      const auto instance = name.substr(0, name.size() - suffix.size());
      if (instance == advert_.instance || (!peers_.count(instance) && peers_.size() >= 256))
        return nullptr;
      changed.insert(instance);
      return &peers_[instance];
    };
    for (const auto& record : message.records) {
      if (record.type == mdns::kPtr && record.name == type_) {
        if (!record.ttl) Lose(record.target.substr(0, record.target.size() - std::min(suffix.size(), record.target.size())));
        else if (auto* p = peer(record.target); p && p->until == Clock::time_point{})
          p->until = now + std::chrono::seconds(20);
      } else if (record.type == mdns::kSrv && record.ttl) {
        if (auto* p = peer(record.name)) {
          p->port = record.port;
          p->host = record.target;
          p->until = now + std::chrono::seconds(std::min<uint32_t>(record.ttl, 4500) + 10);
        }
      } else if (record.type == mdns::kTxt && record.ttl) {
        if (auto* p = peer(record.name)) p->text = record.data;
      }
    }
    for (const auto& record : message.records) {
      if (record.type != mdns::kA) continue;
      const auto wanted = std::any_of(peers_.begin(), peers_.end(), [&](const auto& entry) {
        return entry.second.host == record.name;
      });
      if (!wanted) continue;
      Address4::bytes_type bytes;
      std::copy_n(reinterpret_cast<const unsigned char*>(record.data.data()), 4, bytes.begin());
      const auto address = Address4(bytes).to_string();
      auto& list = hosts_[record.name];
      list.erase(std::remove(list.begin(), list.end(), address), list.end());
      if (record.ttl && list.size() < 16) list.insert(list.begin(), address);
      for (const auto& [instance, p] : peers_)
        if (p.host == record.name) changed.insert(instance);
    }
    std::vector<mdns::Question> ask;
    for (const auto& instance : changed) {
      const auto found = peers_.find(instance);
      if (found == peers_.end()) continue;
      auto& p = found->second;
      if (!p.port || p.text.empty()) {
        ask.push_back({instance + suffix, mdns::kAny, !port_->Shared()});
        continue;
      }
      const auto host = hosts_.find(p.host);
      if (host == hosts_.end() || host->second.empty()) {
        ask.push_back({p.host, mdns::kA, !port_->Shared()});
        continue;
      }
      Nearby nearby;
      nearby.instance = instance;
      nearby.port = p.port;
      nearby.nonce = mdns::TextValue(p.text, "n");
      nearby.tag = mdns::TextValue(p.text, "t");
      nearby.pairing_name = mdns::TextValue(p.text, "p");
      nearby.addresses = host->second;
      if (nearby.nonce.empty() || nearby.tag.empty()) continue;
      if (nearby.nonce == p.told.nonce && nearby.pairing_name == p.told.pairing_name &&
          nearby.port == p.told.port &&
          std::is_permutation(nearby.addresses.begin(), nearby.addresses.end(),
                              p.told.addresses.begin(), p.told.addresses.end()))
        continue;
      p.told = nearby;
      callbacks_.found(std::move(nearby));
    }
    if (!ask.empty() && ask.size() <= 32 && now - asked_ > std::chrono::milliseconds(500)) {
      asked_ = now;
      SendAll([&](const std::string&) { return mdns::Query(ask); });
    }
  }
  void Lose(const std::string& instance) {
    const auto found = peers_.find(instance);
    if (found == peers_.end()) return;
    const bool told = !found->second.told.instance.empty();
    peers_.erase(found);
    if (told) callbacks_.lost(instance);
  }

  void Soon() {
    timer_.cancel();
    Schedule(std::chrono::milliseconds(50));
  }
  void Schedule(Clock::duration pause) {
    if (stopping_) return;
    timer_.expires_after(pause);
    timer_.async_wait([this](const Error& error) {
      if (!error && !stopping_) Tick();
    });
  }
  void Tick() {
    const auto now = Clock::now();
    std::vector<std::string> gone;
    for (const auto& [instance, peer] : peers_)
      if (now > peer.until) gone.push_back(instance);
    for (const auto& instance : gone) Lose(instance);
    for (auto it = hosts_.begin(); it != hosts_.end();)
      it = std::any_of(peers_.begin(), peers_.end(),
                       [&](const auto& p) { return p.second.host == it->first; })
               ? std::next(it)
               : hosts_.erase(it);

    if (now >= next_query_ || queries_ < 3) {
      if (queries_ >= 3 || !queries_) port_->Refresh();  // Interfaces come and go.
      SendAll([&](const std::string&) {
        return mdns::Query({{type_, mdns::kPtr, !port_->Shared()}});
      });
      ++queries_;
      next_query_ = now + std::chrono::seconds(60);
    }
    if (announcements_ > 0 || now >= next_announcement_) {
      Announce(kTtl);
      answered_ = now;
      if (announcements_ > 0) --announcements_;
      next_announcement_ = now + std::chrono::seconds(kTtl / 2);
    }
    Schedule(announcements_ > 0 || queries_ < 3 ? std::chrono::milliseconds(1000)
                                                : std::chrono::milliseconds(10000));
  }

  const Callbacks callbacks_;
  Advert advert_;
  const std::string host_, type_;
  asio::io_context io_{1};
  std::optional<asio::executor_work_guard<asio::io_context::executor_type>> work_;
  const std::unique_ptr<MulticastPort> port_;
  asio::steady_timer timer_;
  std::thread thread_;
  std::map<std::string, Peer> peers_;
  std::map<std::string, std::vector<std::string>> hosts_;
  int queries_ = 0, announcements_ = 2;
  Clock::time_point next_query_, next_announcement_, answered_, asked_;
  bool stopping_ = false, blocked_ = false;
};
}  // namespace

std::unique_ptr<MulticastPort> CreateMulticastPort(asio::io_context& io) {
  return std::make_unique<SocketPort>(io);
}
std::unique_ptr<Discovery> CreateMulticastDiscovery(
    const Advert& advert, Discovery::Callbacks callbacks,
    std::unique_ptr<MulticastPort> (*port)(asio::io_context&)) {
  return std::make_unique<MulticastDiscovery>(advert, std::move(callbacks), port);
}
#if !defined(__APPLE__)
std::unique_ptr<Discovery> CreateDiscovery(const Advert& advert, Discovery::Callbacks callbacks) {
  return CreateMulticastDiscovery(advert, std::move(callbacks));
}
#endif

}  // namespace crossdesk::clipsync

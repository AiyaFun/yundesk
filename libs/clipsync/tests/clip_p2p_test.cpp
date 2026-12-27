// Connections between networks, over a signaling server that lives in memory.
#include "clipsync/clip_p2p.h"

#include <openssl/evp.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <list>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>

#include "../src/p2p_connection.h"
#include "../src/secure_lanes.h"
#include "clipsync/clip_crypto.h"
#include "clipsync/clip_service.h"
#include "clipsync/tls_transport.h"

using namespace crossdesk::clipsync;
namespace fs = std::filesystem;
using Lane = SignalPeer::Lane;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition << std::endl; \
      std::_Exit(1);                                                           \
    }                                                                          \
  } while (0)

namespace {

constexpr char kServer[] = "server.example:9099";

Signer NewSigner() {
  std::shared_ptr<EVP_PKEY> key(EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519"), EVP_PKEY_free);
  std::string raw(32, '\0');
  size_t size = raw.size();
  EVP_PKEY_get_raw_public_key(key.get(), reinterpret_cast<unsigned char*>(raw.data()), &size);
  return {Hex(raw), [key](std::string_view text) {
            std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(),
                                                                            EVP_MD_CTX_free);
            std::string signature(64, '\0');
            size_t length = signature.size();
            EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, key.get());
            EVP_DigestSign(context.get(), reinterpret_cast<unsigned char*>(signature.data()),
                           &length, reinterpret_cast<const unsigned char*>(text.data()),
                           text.size());
            return Hex(signature);
          }};
}

// --- Encryption ------------------------------------------------------------

void Encryption() {
  SecureLanes a(true), b(false);
  CHECK(!a.ready() && a.binding().empty());
  CHECK(!a.Agree(std::string(31, 'x')));
  CHECK(!a.Agree(a.public_key()));  // Its own message sent back.
  CHECK(a.Agree(b.public_key()) && b.Agree(a.public_key()));
  CHECK(a.binding().size() == 64 && a.binding() == b.binding());
  CHECK(!a.Agree(b.public_key()));  // Only once.

  const std::string text = "what was copied";
  const auto one = a.Seal(1, 's', text), two = a.Seal(1, 's', text), three = a.Seal(1, 's', "");
  CHECK(one.size() == text.size() + SecureLanes::kOverhead && one != two);
  CHECK(one.find("copied") == std::string::npos);
  CHECK(b.Open(1, 's', one) == text);
  CHECK(b.Open(1, 's', two) == text);
  CHECK(b.Open(1, 's', three) == std::string{});
  CHECK(a.Open(1, 's', b.Seal(1, 's', text)) == text);

  const auto fails = [](const std::function<bool(SecureLanes&, SecureLanes&)>& attack) {
    SecureLanes from(true), to(false);
    CHECK(from.Agree(to.public_key()) && to.Agree(from.public_key()));
    CHECK(!attack(from, to));
  };
  fails([](auto& from, auto& to) {  // Changed.
    auto sealed = from.Seal(0, 's', "text");
    sealed[1] ^= 1;
    return to.Open(0, 's', sealed).has_value();
  });
  fails([](auto& from, auto& to) {  // Repeated.
    const auto sealed = from.Seal(0, 's', "text");
    CHECK(to.Open(0, 's', sealed));
    return to.Open(0, 's', sealed).has_value();
  });
  fails([](auto& from, auto& to) {  // One left out.
    from.Seal(0, 's', "first");
    return to.Open(0, 's', from.Seal(0, 's', "second")).has_value();
  });
  fails([](auto& from, auto& to) {  // Moved to the other lane.
    return to.Open(1, 's', from.Seal(0, 's', "text")).has_value();
  });
  fails([](auto& from, auto& to) {  // Another context.
    return to.Open(0, 't', from.Seal(0, 's', "text")).has_value();
  });
  fails([](auto& from, auto&) {  // Sent back to where it came from.
    return from.Open(0, 's', from.Seal(0, 's', "text")).has_value();
  });
  fails([](auto& from, auto&) {  // Another key.
    SecureLanes other(false), stranger(true);
    CHECK(other.Agree(stranger.public_key()));
    return other.Open(0, 's', from.Seal(0, 's', "text")).has_value();
  });

  // Keys that would give everybody the same secret.
  SecureLanes c(true);
  CHECK(!c.Agree(std::string(32, '\0')));
  // Somebody in the middle has to use keys of their own, so the two ends sign
  // different bindings and the handshake fails.
  SecureLanes left(true), right(false), to_left(false), to_right(true);
  CHECK(left.Agree(to_left.public_key()) && to_left.Agree(left.public_key()));
  CHECK(right.Agree(to_right.public_key()) && to_right.Agree(right.public_key()));
  CHECK(left.binding() != right.binding());
}

// --- One connection --------------------------------------------------------

int64_t clock_ms = 1'000'000;

// Two ends and what is on its way between them. Messages arrive in order.
struct Pair {
  struct End {
    std::unique_ptr<P2pConnection> connection;
    std::deque<std::pair<Lane, std::string>> in;
    std::vector<std::string> frames;
    size_t sent = 0;
    int refuse = 0;
    bool broken = false;
  } ends[2];

  Pair(bool relay_a, bool relay_b) {
    for (int side = 0; side < 2; ++side) {
      P2pConnection::Below below;
      below.now = [] { return clock_ms; };
      below.spend = [](size_t) { return true; };
      below.send = [this, side](Lane lane, std::string_view bytes) {
        CHECK(!bytes.empty() && bytes.size() <= SignalPeer::kMaxMessage);
        auto& end = ends[side];
        if (end.refuse > 0) return --end.refuse, false;
        end.sent += bytes.size();
        ends[1 - side].in.push_back({lane, std::string(bytes)});
        return true;
      };
      ends[side].connection =
          std::make_unique<P2pConnection>(side == 0, side ? relay_b : relay_a, std::move(below));
    }
  }
  P2pConnection& operator[](int side) { return *ends[side].connection; }
  void Run() {
    for (bool moved = true; moved;) {
      moved = false;
      for (auto& end : ends) {
        end.connection->Flush();
        while (!end.in.empty()) {
          moved = true;
          const auto [lane, bytes] = std::move(end.in.front());
          end.in.pop_front();
          if (!end.connection->Receive(lane, bytes, [&](std::string_view frame) {
                end.frames.emplace_back(frame);
              }))
            end.broken = true;
        }
      }
    }
  }
  void Routes(Route a, Route b) {
    (*this)[0].SetRoute(a);
    (*this)[1].SetRoute(b);
    Run();
  }
};

std::string Noise(size_t size) {
  std::string text(size, '\0');
  uint32_t state = 7;
  for (auto& c : text) c = static_cast<char>((state = state * 1664525 + 1013904223) >> 24);
  return text;
}

void NothingBeforeTheRouteIsKnown() {
  Pair pair(false, false);
  pair[0].Send("early");
  pair.Run();
  pair.Routes(Route::Unknown, Route::Unknown);
  CHECK(!pair.ends[0].sent && !pair.ends[1].sent);
  // One end alone is not enough either: it says who it is, and no more.
  pair[0].SetRoute(Route::Direct);
  pair.Run();
  CHECK(pair.ends[0].sent == 34 && !pair.ends[1].sent);
  CHECK(!pair[0].MayCarryContents() && !pair[1].MayCarryContents());
  pair[1].SetRoute(Route::Direct);
  pair.Run();
  CHECK(pair[0].MayCarryContents() && pair[1].MayCarryContents());
  CHECK(pair[0].Binding() == pair[1].Binding() && pair[0].Binding().size() == 64);
  CHECK(pair.ends[1].frames == std::vector<std::string>{"early"});
}

void FramesOfAnySize() {
  Pair pair(false, false);
  pair.Routes(Route::Direct, Route::Direct);
  std::vector<std::string> sent;
  for (const size_t size : {1, 4, 8188, 8192, 8193, 100'000, 4 << 20}) {
    sent.push_back(Noise(size));
    pair[0].Send(sent.back());
  }
  pair[1].Send("the other way");
  pair.ends[0].refuse = 5;  // Offered again, in the same order.
  for (int i = 0; i < 10; ++i) pair.Run();
  CHECK(pair.ends[1].frames == sent && pair.ends[0].frames.size() == 1);
  CHECK(!pair[0].Queued() && !pair.ends[0].broken && !pair.ends[1].broken);
}

void RelayStopsItAtOnce() {
  for (const bool own_end_sees_it : {true, false}) {
    Pair pair(false, false);
    pair.Routes(Route::Direct, Route::Direct);
    const auto file = Noise(3 << 20);
    pair[0].Send(file);
    CHECK(pair[0].Queued() > 0 && pair.ends[0].sent > 0);
    if (own_end_sees_it) {
      const auto sent = pair.ends[0].sent;
      pair[0].SetRoute(Route::Relay);
      CHECK(!pair[0].MayCarryContents() && pair[0].forbidden());
      pair.Run();
      pair[0].Send("more");
      clock_ms += 1000;
      pair[0].SetRoute(Route::Relay);
      pair.Run();
      CHECK(pair.ends[0].sent == sent);
    } else {
      // Only the other end can know that its packets go through a relay. It
      // cannot say so, because that would go through the relay as well: it hangs
      // up, and until then its silence closes the gate here.
      pair[1].SetRoute(Route::Relay);
      const auto sent = pair.ends[1].sent;
      CHECK(pair[1].forbidden() && !pair[1].MayCarryContents());
      for (int i = 0; i < 4; ++i) {
        clock_ms += 1000;
        pair[0].SetRoute(Route::Direct);
        pair[1].SetRoute(Route::Relay);
        pair.Run();
      }
      CHECK(!pair[0].MayCarryContents() && pair.ends[1].sent == sent);
    }
    CHECK(pair.ends[1].frames.empty());
  }
}

void StaleRouteHoldsEverythingBack() {
  Pair pair(false, false);
  pair.Routes(Route::Direct, Route::Direct);
  const auto file = Noise(1 << 20);
  pair[0].Send(file);
  clock_ms += P2pConnection::kFreshMs + 1;
  const auto sent = pair.ends[0].sent;
  CHECK(!pair[0].MayCarryContents());
  pair[0].Flush();
  pair[0].SetRoute(Route::Direct);  // This end is sure again, the other is not.
  CHECK(!pair[0].MayCarryContents() && pair.ends[0].sent < sent + 64);
  CHECK(pair[0].Queued() > 0);
  pair[1].SetRoute(Route::Direct);
  pair.Run();
  CHECK(pair[0].MayCarryContents());
  // It goes on where it stopped. Nothing was lost.
  CHECK(pair.ends[1].frames == std::vector<std::string>{file});
}

void OwnServersMayRelay() {
  Pair both(true, true);
  both.Routes(Route::Relay, Route::Relay);
  both[0].Send("text");
  both.Run();
  CHECK(both[0].MayCarryContents() && !both[0].forbidden() && both.ends[1].frames.size() == 1);
  // One end takes the server for the official one.
  Pair one(true, false);
  one.Routes(Route::Relay, Route::Relay);
  one[0].Send("text");
  one.Run();
  CHECK(!one[0].MayCarryContents() && one[1].forbidden() && !one.ends[1].sent);
  CHECK(one.ends[1].frames.empty());
  Pair unknown(true, true);
  unknown.Routes(Route::Unknown, Route::Relay);
  CHECK(!unknown[0].MayCarryContents() && !unknown[1].MayCarryContents());
}

void DamagedMessagesEndIt() {
  for (int kind = 0; kind < 4; ++kind) {
    Pair pair(false, false);
    pair.Routes(Route::Direct, Route::Direct);
    pair[0].Send("text");
    auto& in = pair.ends[1].in;
    CHECK(in.size() == 1);
    if (kind == 0) in[0].second.back() ^= 1;
    if (kind == 1) in.pop_front(), pair[0].Send("next");
    if (kind == 2) in.push_back(in[0]);
    if (kind == 3) in[0] = {Lane::Data, "text"};  // Not sealed at all.
    pair.Run();
    CHECK(pair.ends[1].broken);
  }
}

// The way between two devices: everything queues in front of its slowest part.
struct Bottleneck {
  double bytes_per_ms;
  int64_t delay_ms;
  double free_at = 0;
  std::deque<std::tuple<double, Lane, std::string>> packets;
  void Send(Lane lane, std::string_view bytes) {
    free_at = std::max(free_at, static_cast<double>(clock_ms)) + bytes.size() / bytes_per_ms;
    packets.emplace_back(free_at + static_cast<double>(delay_ms), lane, bytes);
  }
  double Waiting() const { return std::max(0.0, free_at - static_cast<double>(clock_ms)); }
};

struct FlowResult {
  double bytes_per_ms;
  double longest_wait;
  size_t most_queued;
};
FlowResult SendOver(double bytes_per_ms, int64_t delay_ms, size_t size, uint64_t limit = 0) {
  Bottleneck ways[2] = {{bytes_per_ms, delay_ms, 0, {}}, {bytes_per_ms, delay_ms, 0, {}}};
  std::unique_ptr<P2pConnection> ends[2];
  double budget = 0;
  for (int side = 0; side < 2; ++side) {
    P2pConnection::Below below;
    below.now = [] { return clock_ms; };
    below.spend = [&](size_t bytes) {
      if (!limit) return true;
      if (budget <= 0) return false;
      budget -= static_cast<double>(bytes);
      return true;
    };
    below.send = [&ways, side](Lane lane, std::string_view bytes) {
      ways[side].Send(lane, bytes);
      return true;
    };
    ends[side] = std::make_unique<P2pConnection>(side == 0, false, std::move(below));
  }
  const auto began = clock_ms;
  size_t offered = 0, arrived = 0, most = 0;
  double longest = 0;
  while (arrived < size) {
    CHECK(clock_ms - began < 600'000);
    if ((clock_ms - began) % 1000 == 0)
      for (auto& end : ends) end->SetRoute(Route::Direct);
    while (offered < size && ends[0]->Queued() < ends[0]->HighWater()) {
      ends[0]->Send(std::string(std::min(ends[0]->MaxPayload(), size - offered), 'x'));
      offered += std::min(ends[0]->MaxPayload(), size - offered);
    }
    for (int side = 0; side < 2; ++side) {
      auto& packets = ways[1 - side].packets;
      while (!packets.empty() && std::get<0>(packets.front()) <= static_cast<double>(clock_ms)) {
        const auto [at, lane, bytes] = std::move(packets.front());
        packets.pop_front();
        CHECK(ends[side]->Receive(lane, bytes,
                                  [&](std::string_view frame) { arrived += frame.size(); }));
      }
      if (clock_ms % 20 == 0) ends[side]->Flush();
    }
    size_t queued = 0;
    for (const auto& packet : ways[0].packets) queued += std::get<2>(packet).size();
    most = std::max(most, queued);
    if (clock_ms - began > 3000) longest = std::max(longest, ways[0].Waiting());
    if (limit) budget = std::min(limit / 10.0, budget + limit / 1000.0);
    ++clock_ms;
  }
  return {static_cast<double>(size) / static_cast<double>(clock_ms - began), longest, most};
}

void FlowControl() {
  // MiniRTC's channel refuses more than 16384 segments of 1126 bytes.
  constexpr size_t kRefused = 16384 * 1126;
  for (const auto& [speed, delay] : {std::pair{250.0, 15}, {1000.0, 10}, {2500.0, 40}, {600.0, 100}}) {
    const auto result = SendOver(speed, delay, static_cast<size_t>(speed) * 12'000);
    std::cout << "flow: " << speed << " KB/s, " << 2 * delay << " ms: used "
              << static_cast<int>(100 * result.bytes_per_ms / speed) << "%, waited at most "
              << static_cast<int>(result.longest_wait) << " ms, "
              << result.most_queued / 1024 << " KiB on the way\n";
    CHECK(result.most_queued <= FlowWindow::kMost + 64 * 1024);
    CHECK(result.most_queued < kRefused / 10);
    CHECK(result.bytes_per_ms > 0.6 * speed);
    // Remote control on the same line waits behind this.
    CHECK(result.longest_wait < 120);
  }
  const auto limited = SendOver(5000, 10, 5'000'000, 1'000'000);
  CHECK(limited.bytes_per_ms < 1100 && limited.bytes_per_ms > 800);

  FlowWindow window;
  CHECK(!window.Acked(1, 0));  // More than was ever sent.
}

// --- When to try again -----------------------------------------------------

void Backoff() {
  constexpr int64_t kMinute = 60'000;
  int64_t now = 1'000'000;
  P2pBackoff away;
  CHECK(away.Due(now));
  for (const int64_t wait : {30'000, 60'000, 120'000, 300'000, 900'000, 1'800'000, 1'800'000}) {
    away.Began(now);
    away.Away(now);
    CHECK(away.at() == now + wait && !away.Due(now + wait - 1) && away.Due(now + wait));
    now += wait;
  }
  CHECK(!away.failing());
  away.AnotherNetwork(now + kMinute);
  CHECK(away.Due(now + kMinute));

  P2pBackoff failed;
  for (const int64_t wait : {int64_t{30'000}, kMinute, P2pBackoff::kRest, P2pBackoff::kRest}) {
    failed.Began(now);
    failed.Failed(now);
    CHECK(failed.at() == now + wait && failed.failing());
    now += wait;
  }
  // The other device comes back: one attempt, and then it rests again.
  failed.Began(now);
  failed.Failed(now);
  now += 10 * kMinute;
  failed.Returned(now);
  CHECK(failed.Due(now));
  failed.Began(now);
  failed.Failed(now);
  CHECK(!failed.Due(now + P2pBackoff::kRest - 1));
  // Another network starts over, but two attempts keep their distance.
  failed.AnotherNetwork(now + 1000);
  CHECK(!failed.failing() && !failed.Due(now + 29'999) && failed.Due(now + 30'000));
  failed.NotBefore(now + kMinute);
  CHECK(!failed.Due(now + kMinute - 1) && failed.Due(now + kMinute));
}

void Identity() {
  std::vector<std::string> saved;
  const auto save = [&](const std::string& text) { saved.push_back(text); };
  const auto main = [](const std::string& id) { return id == "111111111"; };
  AssignedIdentity identity({}, save, main);
  CHECK(identity.Listener().empty() && identity.Address().empty());
  CHECK(identity.Dialer().size() == 11 && identity.Dialer().rfind("C-x", 0) == 0);
  // The number for remote control must never be used, whatever the server says.
  CHECK(!identity.Accepted("111111111@secret") && identity.Address().empty());
  CHECK(!identity.Accepted("222222222"));  // Nobody could join without the password.
  CHECK(identity.Accepted("222222222@secret") && identity.Address() == "222222222@secret");
  CHECK(identity.Accepted("222222222") && identity.Listener() == "222222222@secret");
  CHECK(saved == std::vector<std::string>{"222222222@secret"});
  identity.Rejected();
  identity.Rejected();
  CHECK(identity.Accepted("222222222"));  // It was a passing fault.
  for (int i = 0; i < 3; ++i) identity.Rejected();
  CHECK(identity.Listener().empty() && saved.back().empty());
  CHECK(AssignedIdentity("111111111@x", {}, main).Listener().empty());
}

// The address comes with a password. Strangers do not get it while the digits
// are still being compared, and nobody before having proved who they are.
void AddressIsForFriends() {
  for (const auto purpose : {Handshake::Purpose::Pair, Handshake::Purpose::Link}) {
    const Signer keys[] = {NewSigner(), NewSigner()};
    std::unique_ptr<Handshake> ends[2];
    for (int side = 0; side < 2; ++side) {
      Handshake::Config config;
      config.signer = keys[side];
      config.self.name = "Computer";
      config.self.meeting = "secret address";
      config.allowed = [](const std::string&) { return true; };
      config.now = [] { return clock_ms; };
      config.pairing_open = true;
      ends[side] = std::make_unique<Handshake>(std::move(config), side == 0, "binding", purpose);
    }
    int seen = 0, message = 0;
    auto messages = ends[0]->Begin();
    for (int side = 1; !messages.empty(); side = 1 - side, ++message) {
      Handshake::Messages replies;
      for (const auto& each : messages) {
        const bool secret = each.dump().find("secret address") != std::string::npos;
        // Only "auth" and "ready", which follow a valid signature.
        CHECK(!secret || message >= 2);
        seen += secret;
        ends[side]->Handle(each, replies);
      }
      messages = std::move(replies);
    }
    const bool link = purpose == Handshake::Purpose::Link;
    CHECK(seen == (link ? 2 : 0) && ends[0]->peer().meeting == (link ? "secret address" : ""));
    CHECK(ends[0]->state() == (link ? Handshake::State::Ready : Handshake::State::Comparing));
  }
}

// --- A signaling server ----------------------------------------------------

class Server {
 public:
  struct Station : SignalPeer {
    Server& server;
    const Config config;
    Events events;
    std::string id;
    std::vector<std::string> watched;
    Station(Server& s, Config c, Events e) : server(s), config(std::move(c)), events(std::move(e)) {}
    ~Station() override { server.Leave(*this); }
    bool Join(const std::string& target) override { return server.Join(*this, target); }
    bool Send(const std::string& remote, Lane lane, std::string_view bytes) override {
      return server.Pass(*this, remote, lane, bytes);
    }
    void Disconnect(const std::string& remote) override { server.Cut(*this, remote); }
    void Watch(const std::vector<std::string>& ids) override {
      std::lock_guard lock(server.mutex);
      watched = ids;
      if (!server.answers_presence) return;
      for (const auto& other : ids) events.presence(other, server.stations.count(other) != 0);
    }
  };
  struct Link {
    Station *caller, *callee;
    Route route[2];
    size_t bytes = 0;
  };

  std::recursive_mutex mutex;
  std::map<std::string, Station*> stations;
  std::map<std::string, std::string> passwords;  // By number.
  std::list<Link> links;
  int next = 200'000'001;

  // How it behaves.
  bool up = true, answers_presence = true, connects = true;
  SignalPeer::SignOut down_as = SignalPeer::SignOut::Lost;
  std::string assign_instead;
  Route route = Route::Direct;
  std::function<void(std::string&, Lane, bool to_callee)> spoil;

  // What it saw.
  int sign_ins = 0, joins = 0, set_up = 0;
  size_t relayed = 0, passed = 0;
  bool asked_for_relay = false;
  std::set<std::string> joined;

  SignalPeerFactory Factory() {
    return [this](SignalPeer::Config config, SignalPeer::Events events) -> std::unique_ptr<SignalPeer> {
      std::lock_guard lock(mutex);
      ++sign_ins;
      asked_for_relay |= config.relay;
      auto station = std::make_unique<Station>(*this, std::move(config), std::move(events));
      if (!up) return station->events.signed_out(down_as), std::move(station);
      const auto& login = station->config.login;
      std::string answer = login.substr(0, login.find('@'));
      if (station->config.listener && login.empty()) {
        answer = assign_instead.empty() ? std::to_string(next++) : assign_instead;
        passwords[answer] = "pw" + answer;
        station->id = answer;
        answer += "@" + passwords[answer];
      } else if (station->config.listener && login != answer + "@" + passwords[answer]) {
        return station->events.signed_out(SignalPeer::SignOut::UnknownName), std::move(station);
      } else {
        station->id = answer;
      }
      CHECK(!stations.count(station->id));  // It would throw the other one out.
      stations[station->id] = station.get();
      station->events.signed_in(answer);
      Tell(station->id, true);
      return station;
    };
  }
  // The statistics that MiniRTC reports every second.
  void Pulse() {
    std::lock_guard lock(mutex);
    for (auto& link : links) {
      link.caller->events.route(link.callee->id, link.route[0]);
      link.callee->events.route(link.caller->id, link.route[1]);
    }
  }
  void SetRoutes(Route caller, Route callee) {
    std::lock_guard lock(mutex);
    for (auto& link : links) link.route[0] = caller, link.route[1] = callee;
    Pulse();
  }
  size_t Links() {
    std::lock_guard lock(mutex);
    return links.size();
  }
  template <typename T>
  T Get(T Server::*member) {
    std::lock_guard lock(mutex);
    return this->*member;
  }

 private:
  void Tell(const std::string& id, bool online) {
    if (!answers_presence) return;
    for (const auto& [name, station] : stations)
      for (const auto& watched : station->watched)
        if (watched == id) station->events.presence(id, online);
  }
  void Leave(Station& station) {
    std::lock_guard lock(mutex);
    const auto found = stations.find(station.id);
    if (found == stations.end() || found->second != &station) return;
    stations.erase(found);
    for (auto link = links.begin(); link != links.end();) {
      auto* other = link->caller == &station ? link->callee
                    : link->callee == &station ? link->caller : nullptr;
      if (other) other->events.ended(station.id, SignalPeer::End::Closed, 0);
      link = other ? links.erase(link) : std::next(link);
    }
    Tell(station.id, false);
  }
  bool Join(Station& station, const std::string& target) {
    std::lock_guard lock(mutex);
    ++joins;
    const auto id = target.substr(0, target.find('@'));
    joined.insert(id);
    const auto found = stations.find(id);
    if (found == stations.end()) return station.events.ended(id, SignalPeer::End::Away, 0), true;
    if (target != id + "@" + passwords[id])
      return station.events.ended(id, SignalPeer::End::Refused, 0), true;
    ++set_up;
    station.events.opened(id);
    found->second->events.opened(station.id);
    if (!connects) {
      station.events.ended(id, SignalPeer::End::Closed, 0);
      found->second->events.ended(station.id, SignalPeer::End::Closed, 0);
      return true;
    }
    links.push_back({&station, found->second, {route, route}, 0});
    station.events.route(id, route);
    found->second->events.route(station.id, route);
    return true;
  }
  Link* Between(Station& station, const std::string& remote) {
    for (auto& link : links)
      if ((link.caller == &station && link.callee->id == remote) ||
          (link.callee == &station && link.caller->id == remote))
        return &link;
    return nullptr;
  }
  bool Pass(Station& station, const std::string& remote, Lane lane, std::string_view bytes) {
    std::lock_guard lock(mutex);
    CHECK(bytes.size() <= SignalPeer::kMaxMessage);
    auto* link = Between(station, remote);
    if (!link) return false;
    const bool to_callee = link->caller == &station;
    if (link->route[to_callee ? 0 : 1] == Route::Relay && !station.config.relay) return false;
    if (link->route[0] == Route::Relay || link->route[1] == Route::Relay) relayed += bytes.size();
    passed += bytes.size();
    std::string copy(bytes);
    if (spoil) spoil(copy, lane, to_callee);
    (to_callee ? link->callee : link->caller)->events.data(station.id, lane, std::move(copy));
    return true;
  }
  void Cut(Station& station, const std::string& remote) {
    std::lock_guard lock(mutex);
    auto* link = Between(station, remote);
    if (!link) return;
    auto* other = link->caller == &station ? link->callee : link->caller;
    other->events.ended(station.id, SignalPeer::End::Closed, 0);
    links.remove_if([&](const Link& each) { return &each == link; });
  }
};

// --- Who signs in and calls, and when --------------------------------------

struct Site {
  Server& server;
  std::vector<std::function<void()>> tasks;
  std::vector<std::shared_ptr<Transport>> opened;
  std::vector<std::string> keys;
  int closed = 0;
  std::string saved;
  std::unique_ptr<Carrier> network;
  std::vector<Carrier::Device> devices;

  explicit Site(Server& s, bool relay = false, std::string address = {}, bool own_only = false,
                bool listen = true)
      : server(s), saved(address) {
    P2pNetwork::Options options;
    options.server = kServer;
    options.relay_allowed = relay;
    options.own_only = own_only;
    options.listens = listen;
    options.connect = server.Factory();
    options.identity = std::make_shared<AssignedIdentity>(
        saved, [this](const std::string& text) { saved = text; },
        [](const std::string& id) { return id == "111111111"; });
    options.clock = [] { return clock_ms; };
    network = std::make_unique<P2pNetwork>(std::move(options));
    Start();
  }
  void Start() {
    Carrier::Callbacks callbacks;
    callbacks.post = [this](std::function<void()> task) { tasks.push_back(std::move(task)); };
    callbacks.opened = [this](std::shared_ptr<Transport> transport, int, const std::string& key) {
      opened.push_back(std::move(transport));
      keys.push_back(key);
    };
    callbacks.frame = [](int, std::string_view) {};
    callbacks.closed = [this](int) { ++closed; };
    network->Start(std::move(callbacks));
  }
};
std::string Meeting(bool relay, const std::string& address) {
  return R"({"server":")" + std::string(kServer) + '"' + (relay ? R"(,"relay":true)" : "") +
         (address.empty() ? "" : R"(,"join":")" + address + '"') + "}";
}
// Lets time pass, a second at a time.
void Pass(Server& server, std::vector<Site*> sites, int64_t ms) {
  const auto until = clock_ms + ms;
  do {
    server.Pulse();
    for (int i = 0; i < 4; ++i)
      for (auto* site : sites) {
        for (auto& task : std::exchange(site->tasks, {})) task();
        site->network->SetDevices(site->devices);
        site->network->Tick();
      }
    clock_ms += 1000;
  } while (clock_ms < until);
}

void SignsInOnlyWhenNeeded() {
  Server server;
  Site caller(server), callee(server);
  Pass(server, {&caller, &callee}, 10'000);
  CHECK(server.sign_ins == 0);  // Nobody to reach.

  // The two are next to each other. The one that will be called gets its address.
  callee.devices = {{"caller", caller.network->Meeting(), true, true}};
  caller.devices = {{"callee", callee.network->Meeting(), false, true}};
  Pass(server, {&caller, &callee}, 5'000);
  CHECK(server.sign_ins == 1 && callee.saved == "200000001@pw200000001");
  CHECK(callee.network->Meeting().find("200000001@pw200000001") != std::string::npos);
  CHECK(caller.network->Meeting().find("join") == std::string::npos);
  Pass(server, {&caller, &callee}, 120'000);
  CHECK(server.stations.empty() && server.sign_ins == 1);  // And signs off again.

  // Now they are apart.
  callee.devices[0].nearby = false;
  caller.devices = {{"callee", callee.network->Meeting(), false, false}};
  Pass(server, {&caller, &callee}, 60'000);
  CHECK(server.sign_ins == 3 && server.links.size() == 1);
  CHECK(caller.opened.size() == 1 && callee.opened.size() == 1);
  CHECK(caller.keys[0] == "callee" && callee.keys[0].empty());
  CHECK(caller.opened[0]->Initiator() && !callee.opened[0]->Initiator());
  CHECK(caller.opened[0]->Binding() == callee.opened[0]->Binding());
  CHECK(caller.opened[0]->MayCarryContents() && callee.opened[0]->MayCarryContents());
  CHECK(!server.asked_for_relay && !server.relayed);
  CHECK(server.joins == 1 && server.joined.count("111111111") == 0);
  caller.network->Linked("callee");
  Pass(server, {&caller, &callee}, 3600'000);
  CHECK(server.sign_ins == 3 && server.joins == 1);  // Stays as it is.

  // Together again: the hub closes the connection, and both sign off.
  caller.devices[0].nearby = callee.devices[0].nearby = true;
  caller.opened[0]->Close();
  Pass(server, {&caller, &callee}, 120'000);
  CHECK(server.stations.empty() && caller.closed == 1 && callee.closed == 1);

  // A device on another server is out of reach.
  caller.devices = {{"other", R"({"server":"elsewhere:9099","join":"300000000@x"})", false, false},
                    {"odd", "not json", false, false}};
  Pass(server, {&caller, &callee}, 60'000);
  CHECK(server.sign_ins == 3 && server.joins == 1);
}

void CallsOnlyWhoIsThere() {
  Server server;
  Site caller(server), callee(server, false, "200000009@pw200000009");
  server.passwords["200000009"] = "pw200000009";
  caller.devices = {{"callee", callee.network->Meeting(), false, false}};
  Pass(server, {&caller}, 3600'000);
  CHECK(server.sign_ins == 1 && server.joins == 0);  // One sign-in that waits.
  callee.devices = {{"caller", caller.network->Meeting(), true, false}};
  Pass(server, {&caller, &callee}, 5'000);
  CHECK(server.joins == 1 && server.links.size() == 1);
  // After a reconnect the server has to be asked again. The link stays.
  auto& station = *server.stations.at(server.links.front().caller->id);
  station.watched.clear();
  station.events.signed_in(station.id);
  Pass(server, {&caller, &callee}, 2'000);
  CHECK(station.watched == std::vector<std::string>{"200000009"} && server.links.size() == 1);

  // A server that does not say who is there: ask, less and less often.
  Server silent;
  silent.answers_presence = false;
  Site alone(silent);
  alone.devices = caller.devices;
  Pass(silent, {&alone}, 24 * 3600'000);
  CHECK(silent.sign_ins == 1 && silent.joins >= 48 && silent.joins <= 54);
  CHECK(silent.set_up == 0);
}

void GivesUpWhereNoWayLeads() {
  Server server;
  server.connects = false;
  server.passwords["200000009"] = "pw200000009";
  Site caller(server), callee(server, false, "200000009@pw200000009");
  caller.devices = {{"callee", callee.network->Meeting(), false, false}};
  callee.devices = {{"caller", caller.network->Meeting(), true, false}};
  Pass(server, {&caller, &callee}, 5 * 3600'000);
  CHECK(server.set_up == 3);  // Three times, then not for six hours.
  CHECK(caller.network->StateOf("callee") == Carrier::State::NoPath);
  Pass(server, {&caller, &callee}, 2 * 3600'000);
  CHECK(server.set_up == 4);
  // Another network is a new chance.
  server.connects = true;
  caller.network->NetworkChanged();
  Pass(server, {&caller, &callee}, 40'000);
  CHECK(server.set_up == 5 && server.links.size() == 1);

  // The server is down for a day.
  server.links.clear();
  Server down;
  down.up = false;
  Site lost(down);
  lost.devices = caller.devices;
  Pass(down, {&lost}, 24 * 3600'000);
  CHECK(down.sign_ins >= 48 && down.sign_ins <= 54);
}

void OfficialRelayCarriesNothing() {
  // The route is a relay from the start, or becomes one for either end.
  for (int kind = 0; kind < 3; ++kind) {
    Server server;
    server.passwords["200000009"] = "pw200000009";
    if (!kind) server.route = Route::Relay;
    Site caller(server), callee(server, false, "200000009@pw200000009");
    caller.devices = {{"callee", callee.network->Meeting(), false, false}};
    callee.devices = {{"caller", caller.network->Meeting(), true, false}};
    Pass(server, {&caller, &callee}, 5'000);
    if (kind) {
      CHECK(server.links.size() == 1 && caller.opened.size() == 1);
      caller.opened[0]->Send(Noise(2 << 20));
      CHECK(caller.opened[0]->Queued() > 0);
      server.connects = false;
      server.SetRoutes(kind == 1 ? Route::Relay : Route::Direct,
                       kind == 2 ? Route::Relay : Route::Direct);
      // The end that sees it hangs up as soon as it hears of it.
      auto& first = kind == 1 ? caller : callee;
      for (auto& task : std::exchange(first.tasks, {})) task();
    }
    Pass(server, {&caller, &callee}, 60'000);
    CHECK(server.links.empty() && server.relayed == 0);
    CHECK(caller.closed == (kind ? 1 : 0));
  }
  // A server of the user's own may do it.
  Server own;
  own.route = Route::Relay;
  own.passwords["200000009"] = "pw200000009";
  Site caller(own, true), callee(own, true, "200000009@pw200000009");
  caller.devices = {{"callee", callee.network->Meeting(), false, false}};
  callee.devices = {{"caller", caller.network->Meeting(), true, false}};
  Pass(own, {&caller, &callee}, 5'000);
  CHECK(own.asked_for_relay && caller.opened.size() == 1 && caller.opened[0]->MayCarryContents());
}

// It is not enough that one end may use a relay.
void BothEndsMustAllowTheRelay() {
  for (const bool caller_may : {true, false}) {
    Server server;
    server.route = Route::Relay;
    server.passwords["200000009"] = "pw200000009";
    Site caller(server, caller_may), callee(server, !caller_may, "200000009@pw200000009");
    caller.devices = {{"callee", callee.network->Meeting(), false, false, true}};
    callee.devices = {{"caller", caller.network->Meeting(), true, false, true}};
    Pass(server, {&caller, &callee}, 120'000);
    CHECK(!server.sign_ins && !server.relayed);
    // One that has been told something else hangs up as soon as it hears.
    auto told = Meeting(caller_may, "200000009@pw200000009");
    caller.devices[0].meeting = told;
    callee.devices[0].meeting = Meeting(!caller_may, "");
    Pass(server, {&caller, &callee}, 60'000);
    CHECK(server.set_up && server.links.empty());
    CHECK(caller.opened.empty() && callee.opened.empty());
    CHECK(server.relayed < 1000);  // Keys, if anything.
  }
  // The first test builds said nothing about it. They are left alone.
  Server old;
  old.passwords["200000009"] = "pw200000009";
  Site phone(old, true, {}, false, false), computer(old, true, "200000009@pw200000009");
  phone.devices = {{"computer", Meeting(false, "200000009@pw200000009"), false, false, true}};
  computer.devices = {{"phone", Meeting(false, ""), true, false, true}};
  Pass(old, {&phone, &computer}, 60'000);
  CHECK(!old.sign_ins);
  // The end that may not says so while the way is still a direct one.
  int64_t now = 1000;
  P2pConnection::Below below;
  std::vector<std::pair<Lane, std::string>> to_a, to_b;
  below.now = [&] { return now; };
  below.spend = [](size_t) { return true; };
  below.send = [&](Lane lane, std::string_view bytes) { return to_b.push_back({lane, std::string(bytes)}), true; };
  P2pConnection a(true, true, below);
  below.send = [&](Lane lane, std::string_view bytes) { return to_a.push_back({lane, std::string(bytes)}), true; };
  P2pConnection b(false, false, below);
  a.SetRoute(Route::Direct);
  b.SetRoute(Route::Direct);
  for (int i = 0; i < 4; ++i) {
    for (auto& [lane, bytes] : std::exchange(to_a, {})) CHECK(a.Receive(lane, bytes, [](auto) {}));
    for (auto& [lane, bytes] : std::exchange(to_b, {})) CHECK(b.Receive(lane, bytes, [](auto) {}));
  }
  CHECK(a.MayCarryContents() && !a.forbidden());
  to_a.clear(), to_b.clear();
  a.SetRoute(Route::Relay);
  a.Send("contents");
  a.Flush();
  CHECK(a.forbidden() && !a.MayCarryContents() && to_b.empty());
}

// The one account that may use the official relay does so among its own devices.
void PairedDevicesAreLeftOut() {
  Server server;
  server.route = Route::Relay;
  server.passwords["200000009"] = "pw200000009";
  Site caller(server, true, {}, true), callee(server, true, "200000009@pw200000009", true);
  caller.devices = {{"callee", callee.network->Meeting(), false, false, false}};
  callee.devices = {{"caller", caller.network->Meeting(), true, false, false}};
  Pass(server, {&caller, &callee}, 120'000);
  CHECK(!server.sign_ins);
  caller.devices[0].own = callee.devices[0].own = true;
  Pass(server, {&caller, &callee}, 5'000);
  CHECK(caller.opened.size() == 1 && caller.opened[0]->MayCarryContents());
  // Signed out: the carrier is taken away.
  caller.network->Stop();
  const auto relayed = server.relayed;
  for (auto& task : std::exchange(callee.tasks, {})) task();
  Pass(server, {&callee}, 60'000);
  CHECK(server.links.empty() && server.relayed == relayed);
}

void PhonesOnlyCall() {
  Server server;
  Site phone(server, false, {}, false, false), other(server, false, {}, false, false);
  phone.devices = {{"other", other.network->Meeting(), true, false}};
  other.devices = {{"phone", phone.network->Meeting(), false, false}};
  Pass(server, {&phone, &other}, 3600'000);
  CHECK(!server.sign_ins);
}

// A phone whose screen goes dark and is lit again, many times a day.
void RestsInTheDark() {
  using SignIn = Carrier::SignIn;
  Server server;
  server.passwords["200000009"] = "pw200000009";
  const auto resting = std::make_shared<std::atomic<bool>>(false);
  Site phone(server, false, {}, false, false), callee(server, false, "200000009@pw200000009");
  phone.network = std::make_unique<P2pFollower>(
      [&](const std::string& name) {
        P2pNetwork::Options options;
        options.server = name;
        options.listens = false;
        options.connect = server.Factory();
        options.identity = std::make_shared<AssignedIdentity>(std::string{}, nullptr, nullptr);
        options.clock = [] { return clock_ms; };
        return std::make_unique<P2pNetwork>(std::move(options));
      },
      resting);
  phone.Start();
  phone.devices = {{"callee", callee.network->Meeting(), false, false}};
  callee.devices = {{"phone", Meeting(false, ""), true, false}};
  CHECK(phone.network->SignInState() == SignIn::Idle);
  Pass(server, {&phone, &callee}, 5'000);
  CHECK(server.links.size() == 1 && phone.network->SignInState() == SignIn::Ready);
  const auto meeting = phone.network->Meeting();
  *resting = true;
  Pass(server, {&phone, &callee}, 12 * 3600'000);
  CHECK(server.links.empty() && server.sign_ins == 2 && server.stations.size() == 1);
  CHECK(phone.network->Meeting() == meeting);  // The computer still waits for it.
  const auto lit = [&] {
    *resting = false;
    phone.network->Retry();
  };
  lit();
  Pass(server, {&phone, &callee}, 5'000);
  CHECK(server.links.size() == 1);
  // A way that does not exist is not looked for each time.
  *resting = true;
  Pass(server, {&phone, &callee}, 60'000);
  server.connects = false;
  server.set_up = 0;
  lit();
  Pass(server, {&phone, &callee}, 3600'000);
  CHECK(server.set_up >= 3 && server.set_up <= 4);
  server.set_up = 0;
  for (int i = 0; i < 60; ++i) {
    *resting = true;
    Pass(server, {&phone, &callee}, 5'000);
    lit();
    Pass(server, {&phone, &callee}, 5'000);
  }
  CHECK(server.set_up <= 4);  // Ten minutes, five between two attempts.
}

void SaysWhatIsWrong() {
  using SignIn = Carrier::SignIn;
  for (const auto why : {SignalPeer::SignOut::Lost, SignalPeer::SignOut::Refused}) {
    Server server;
    server.passwords["200000009"] = "pw200000009";
    server.up = false;
    server.down_as = why;
    Site phone(server, false, {}, false, false);
    phone.devices = {{"callee", Meeting(false, "200000009@pw200000009"), false, false}};
    Pass(server, {&phone}, 20'000);
    CHECK(phone.network->SignInState() ==
          (why == SignalPeer::SignOut::Lost ? SignIn::Unreachable : SignIn::Refused));
    // Less and less often. The user looking at it does not make up for a refusal.
    const auto before = server.sign_ins;
    for (int i = 0; i < 20; ++i) phone.network->Retry(), Pass(server, {&phone}, 1'000);
    CHECK(server.sign_ins <= before + 1);
    Pass(server, {&phone}, 6 * 3600'000);
    CHECK(server.sign_ins < 20);
    server.up = true;
    Pass(server, {&phone}, 1900'000);
    CHECK(phone.network->SignInState() == SignIn::Ready);
  }
}

void NeverTakesTheMainNumber() {
  Server server;
  server.assign_instead = "111111111";
  Site callee(server);
  callee.devices = {{"caller", callee.network->Meeting(), true, false}};
  Pass(server, {&callee}, 24 * 3600'000);
  CHECK(server.sign_ins == 1 && server.stations.empty() && callee.saved.empty());
  CHECK(callee.network->Meeting().find("111111111") == std::string::npos);
}

void StopsAndStartsAgain() {
  Server server;
  server.passwords["200000009"] = "pw200000009";
  Site caller(server), callee(server, false, "200000009@pw200000009");
  const std::vector<Carrier::Device> to{{"callee", callee.network->Meeting(), false, false}},
      from{{"caller", caller.network->Meeting(), true, false}};
  caller.devices = to, callee.devices = from;
  Pass(server, {&caller, &callee}, 5'000);
  CHECK(server.links.size() == 1);
  caller.tasks.push_back([] {});
  caller.network->Stop();
  CHECK(server.links.empty() && server.stations.size() == 1 && caller.closed == 0);
  const auto late = std::exchange(caller.tasks, {});
  for (const auto& task : late) task();  // Nothing of the old run comes through.
  caller.opened[0]->Send("too late");
  CHECK(!caller.opened[0]->MayCarryContents());
  caller.Start();
  Pass(server, {&caller, &callee}, 60'000);
  CHECK(server.links.size() == 1 && caller.opened.size() == 2);
}

// --- Whole services --------------------------------------------------------

bool Wait(const std::function<bool()>& done, int seconds = 20) {
  for (int i = 0; i < seconds * 200; ++i) {
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

// Others may run this test at the same time, and a service whose port is taken
// moves to the next one. Below the range that systems hand out by themselves.
unsigned NewPort() {
  static unsigned next = 20000 + std::random_device{}() % 25000;
  return next += 2 * TlsNetwork::kPorts;
}

struct Computer : ClipObserver {
  Signer signer = NewSigner();
  std::string name;
  fs::path folder = fs::temp_directory_path() / ("clip-p2p-" + RandomHex(8));
  std::mutex mutex;
  std::string text, saved, address, meeting;
  std::string platform = "test";
  std::vector<fs::path> files;
  std::vector<DeviceStatus> devices;
  Transfer transfer;
  std::string arrived;  // The ID of the last item.
  std::vector<FileEntry> listed;
  std::unique_ptr<ClipService> service;
  std::shared_ptr<std::atomic<uint64_t>> speed = std::make_shared<std::atomic<uint64_t>>(0);
  std::atomic<int64_t> later = 0;  // Added to the time that the network sees.

  explicit Computer(std::string label) : name(std::move(label)) { fs::create_directories(folder); }
  ~Computer() override {
    Stop();
    std::error_code ec;
    fs::remove_all(folder, ec);
  }
  void Stop() {
    if (service) service->Stop();
    service.reset();
  }
  void Start(unsigned port, Server* server, bool relay = false) {
    ClipService::Options options;
    options.signer = signer;
    options.self.name = name;
    options.self.platform = platform;
    options.settings.inbox = folder / "inbox";
    options.settings.reserve = 0;
    options.saved_roster = saved;
    options.save_roster = [this](const std::string& value) {
      std::lock_guard lock(mutex);
      saved = value;
    };
    options.port = port;
    options.listen = port != 0;
    options.discover = false;
    service = std::make_unique<ClipService>(std::move(options), *this);
    if (!server) return;
    P2pNetwork::Options p2p;
    p2p.server = kServer;
    p2p.relay_allowed = relay;
    p2p.connect = server->Factory();
    p2p.identity = std::make_shared<AssignedIdentity>(
        address, [this](const std::string& value) { address = value; }, nullptr);
    p2p.speed = speed;
    p2p.grace_ms = 200;
    p2p.clock = [this] {
      return later + std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    if (platform != "android") return service->SetCarrier(std::make_unique<P2pNetwork>(std::move(p2p)));
    // A phone goes where the computer is, and only calls others.
    p2p.listens = false;
    service->SetCarrier(std::make_unique<P2pFollower>([p2p](const std::string& where) {
      auto options = p2p;
      options.server = where;
      return std::make_unique<P2pNetwork>(std::move(options));
    }));
  }
  void SelfMeetingChanged(const std::string& value) override {
    std::lock_guard lock(mutex);
    meeting = value;
  }
  void Apply(const Item& item, const Contents& contents) override {
    {
      std::lock_guard lock(mutex);
      if (contents.bytes) text = *contents.bytes;
      files = contents.files;
    }
    service->Applied(item.id, true);
  }
  void ItemArrived(const Item& item, const std::string&, bool) override {
    std::lock_guard lock(mutex);
    arrived = item.id;
  }
  void FilesListed(const Item&, const std::vector<FileEntry>& entries) override {
    std::lock_guard lock(mutex);
    listed = entries;
  }
  void TransferChanged(const Transfer& value) override {
    std::lock_guard lock(mutex);
    transfer = value;
  }
  void DevicesChanged(const std::vector<DeviceStatus>& value) override {
    std::lock_guard lock(mutex);
    devices = value;
  }
  void PairingChanged(const PairingStatus&) override {}
  void DeviceJoined(const Device&) override {}
  void DeviceKeyChanged(const Device&) override {}
  void FilesSkipped(size_t) override {}

  template <typename T>
  T Get(T Computer::*member) {
    std::lock_guard lock(mutex);
    return this->*member;
  }
  bool Linked(bool across) {
    std::lock_guard lock(mutex);
    return devices.size() == 1 && devices[0].state == DeviceStatus::State::Linked &&
           devices[0].across_networks == across;
  }
};
std::string Read(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), {}};
}

void ServicesOnDifferentNetworks() {
  Server server;
  std::atomic<bool> done = false;
  std::thread pulse([&] {
    while (!done) {
      server.Pulse();
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  });
  {
    Computer a("Desk"), b("Laptop");
    const auto know = [&] {
      a.service->SetAccountDevices({{"account-b", b.signer.public_key, "Laptop", "test"}});
      b.service->SetAccountDevices({{"account-a", a.signer.public_key, "Desk", "test"}});
    };
    // They meet on one network and tell each other how to meet without it.
    const auto port = NewPort();
    a.Start(NewPort(), &server);
    b.Start(port, &server);
    know();
    a.service->AddAddress("127.0.0.1:" + std::to_string(port));
    CHECK(Wait([&] { return a.Linked(false) && b.Linked(false); }));
    CHECK(Wait([&] {
      return (a.Get(&Computer::saved) + b.Get(&Computer::saved)).find("@pw") != std::string::npos;
    }));
    CHECK(server.Links() == 0 && server.Get(&Server::sign_ins) == 1);
    a.Stop();
    b.Stop();

    // Later each is somewhere else.
    a.Start(0, &server);
    b.Start(0, &server);
    CHECK(Wait([&] { return a.Linked(true) && b.Linked(true); }));
    a.service->CopiedText("from another network");
    CHECK(Wait([&] { return b.Get(&Computer::text) == "from another network"; }));
    b.service->CopiedText("and back");
    CHECK(Wait([&] { return a.Get(&Computer::text) == "and back"; }));
    const auto data = Noise(6 << 20);
    fs::create_directories(a.folder / "out");
    std::ofstream(a.folder / "out" / "film.mov", std::ios::binary) << data;
    a.service->CopiedFiles({a.folder / "out" / "film.mov"}, {}, Source::Copy);
    CHECK(Wait([&] { return b.Get(&Computer::files).size() == 1; }, 40));
    CHECK(Read(b.Get(&Computer::files)[0]) == data);
    {
      std::lock_guard lock(server.mutex);
      CHECK(!server.relayed && !server.asked_for_relay);
    }

    // A large file is only listed until somebody pastes it.
    Settings later;
    later.inbox = b.folder / "inbox";
    later.reserve = 0;
    later.fetch_files = 1000;
    b.service->Configure(later);
    const auto before_copy = b.Get(&Computer::arrived);
    a.service->CopiedFiles({a.folder / "out" / "film.mov"}, {}, Source::Copy);
    CHECK(Wait([&] { return b.Get(&Computer::arrived) != before_copy; }));
    b.service->List(b.Get(&Computer::arrived));
    CHECK(Wait([&] { return b.Get(&Computer::listed).size() == 1; }));
    CHECK(b.Get(&Computer::listed)[0].path == "film.mov" &&
          b.Get(&Computer::listed)[0].size == data.size());
    CHECK(b.Get(&Computer::transfer).item != b.Get(&Computer::arrived));
    b.service->Fetch(b.Get(&Computer::arrived));
    CHECK(Wait([&] {
      const auto transfer = b.Get(&Computer::transfer);
      return transfer.item == b.Get(&Computer::arrived) &&
             transfer.state == Transfer::State::Completed && transfer.files.size() == 1;
    }, 40));
    CHECK(Read(b.Get(&Computer::transfer).files[0]) == data);
    later.fetch_files = 256ull << 20;
    b.service->Configure(later);

    // The way turns into a relay in the middle of a file. Not one byte of
    // anything goes through it, and the rest arrives over the next direct way.
    a.speed->store(2'000'000);
    b.speed->store(2'000'000);
    {
      std::lock_guard lock(b.mutex);
      b.files.clear();
      b.transfer = {};
    }
    std::ofstream(a.folder / "out" / "other.mov", std::ios::binary) << data << "!";
    a.service->CopiedFiles({a.folder / "out" / "other.mov"}, {}, Source::Copy);
    // Blocks of 4 MiB are checked and kept one by one.
    CHECK(Wait([&] { return b.Get(&Computer::transfer).done > (4 << 20) + (256 << 10); }));
    {
      std::lock_guard lock(server.mutex);
      server.route = Route::Relay;
      server.connects = false;
      for (auto& link : server.links) link.route[0] = link.route[1] = Route::Unknown;
      server.relayed = 0;
    }
    server.SetRoutes(Route::Relay, Route::Relay);
    CHECK(Wait([&] { return server.Links() == 0; }));
    CHECK(Wait([&] { return !a.Linked(true) && !b.Linked(true); }));
    CHECK(b.Get(&Computer::transfer).state == Transfer::State::Waiting);
    {
      std::lock_guard lock(server.mutex);
      server.route = Route::Direct;
      server.connects = true;
    }
    const auto before = server.Get(&Server::passed);
    a.speed->store(0);
    a.later += 40'000, b.later += 40'000;  // They wait half a minute.
    CHECK(Wait([&] { return b.Get(&Computer::files).size() == 1; }, 40));
    CHECK(Read(b.Get(&Computer::files)[0]) == data + "!");
    CHECK(server.Get(&Server::passed) - before < (2 << 20) + (256 << 10));
    CHECK(!server.Get(&Server::relayed));
  }
  done = true;
  pulse.join();
}

void LocalNetworkWins() {
  Server server;
  std::atomic<bool> done = false;
  std::thread pulse([&] {
    while (!done) {
      server.Pulse();
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  });
  {
    Computer a("Desk"), b("Laptop");
    server.passwords["200000008"] = "pw200000008";
    server.passwords["200000009"] = "pw200000009";
    a.address = "200000008@pw200000008";
    b.address = "200000009@pw200000009";
    const auto roster = [](const Computer& other) {
      return R"({"version":1,"refreshed":4000000000000,"devices":[{"key":")" +
             other.signer.public_key + R"(","name":")" + other.name +
             R"(","relation":"paired","meeting":"{\"server\":\")" + kServer +
             R"(\",\"join\":\")" + other.address + R"(\"}"}]})";
    };
    a.saved = roster(b);
    b.saved = roster(a);
    const auto port = NewPort();
    a.Start(NewPort(), &server);
    b.Start(port, &server);
    CHECK(Wait([&] { return a.Linked(true) && b.Linked(true); }));
    a.service->AddAddress("127.0.0.1:" + std::to_string(port));
    CHECK(Wait([&] { return a.Linked(false) && b.Linked(false); }));
    CHECK(Wait([&] { return server.Links() == 0; }));
    a.service->CopiedText("over the local network");
    CHECK(Wait([&] { return b.Get(&Computer::text) == "over the local network"; }));
    CHECK(a.Linked(false) && b.Linked(false));

    // Switched off: the other one forgets the address.
    a.service->SetCarrier(nullptr);
    CHECK(Wait([&] { return b.Get(&Computer::saved).find("200000008") == std::string::npos; }));
  }
  done = true;
  pulse.join();
}

void StrangersAndImpostorsGetNothing() {
  Server server;
  std::atomic<bool> done = false;
  std::thread pulse([&] {
    while (!done) {
      server.Pulse();
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  });
  // Somebody between the two replaces the keys with keys of their own. The
  // messages can be read there, but the handshake does not go through.
  SecureLanes to_caller(false), to_callee(true);
  bool saw_handshake = false;
  const auto reseal = [&](std::string& bytes, Lane which, bool from_caller) {
    auto& in = from_caller ? to_caller : to_callee;
    auto& out = from_caller ? to_callee : to_caller;
    if (bytes[0] == 1) {
      CHECK(in.Agree(bytes.substr(2)));
      bytes = bytes.substr(0, 2) + out.public_key();
      return;
    }
    const int lane = which == Lane::Control ? 0 : 1;
    const auto plain = in.Open(lane, 2, std::string_view(bytes).substr(1));
    CHECK(plain);
    saw_handshake |= plain->find("nonce") != std::string::npos;
    CHECK(plain->find("secret text") == std::string::npos);
    bytes = bytes[0] + out.Seal(lane, 2, *plain);
  };
  {
    Computer a("Desk"), b("Laptop");
    server.passwords["200000008"] = "pw200000008";
    server.passwords["200000009"] = "pw200000009";
    a.address = "200000008@pw200000008";
    b.address = "200000009@pw200000009";
    const auto roster = [](const Computer& other) {
      return R"({"version":1,"refreshed":0,"devices":[{"key":")" + other.signer.public_key +
             R"(","name":"x","relation":"paired","meeting":"{\"server\":\")" + kServer +
             R"(\",\"join\":\")" + other.address + R"(\"}"}]})";
    };
    a.saved = roster(b);
    b.saved = roster(a);
    server.spoil = reseal;
    a.Start(0, &server);
    b.Start(0, &server);
    a.service->CopiedText("secret text");
    CHECK(Wait([&] { return server.Get(&Server::set_up) == 1 && server.Links() == 0; }));
    CHECK(!a.Linked(true) && !b.Linked(true) && b.Get(&Computer::text).empty());
    std::lock_guard lock(server.mutex);
    CHECK(saw_handshake);
  }
  done = true;
  pulse.join();
}

}  // namespace

// The phone's side: whatever server the computer is on, and one at a time.
// A phone that has never been on the network of the computer. All it has is the
// account's list, in which the computer's usual entry comes first.
void PhoneKnowsOnlyTheList() {
  Server server;
  std::atomic<bool> done = false;
  std::thread pulse([&] {
    while (!done) {
      server.Pulse();
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  });
  {
    Computer mac("Mac mini"), phone("Phone");
    mac.platform = "macos";
    phone.platform = "android";
    mac.Start(0, &server, true);
    phone.Start(0, &server, true);
    mac.service->SetAccountDevices(
        {{"dev-phone", phone.signer.public_key, "Phone", "android"},
         {Roster::PlaceholderKey("android", phone.signer.public_key), "", "Phone", "clip"}});
    // It signs in although it does not know where the phone is, and says so.
    CHECK(Wait([&] { return mac.Get(&Computer::meeting).find("@pw") != std::string::npos; }));
    phone.service->SetAccountDevices(
        {{"dev-mac", mac.signer.public_key, "Mac mini", "macos"},
         {Roster::PlaceholderKey("macos", mac.signer.public_key), mac.signer.public_key, "Mac mini",
          "clip", mac.Get(&Computer::meeting)}});
    CHECK(Wait([&] { return mac.Linked(true) && phone.Linked(true); }));

    mac.service->CopiedText("from the Mac");
    CHECK(Wait([&] { return phone.Get(&Computer::text) == "from the Mac"; }));
    const auto picture = Noise(300'000);
    mac.service->CopiedImage(picture, "image/png", {}, Source::Copy);
    CHECK(Wait([&] { return phone.Get(&Computer::text) == picture; }));
    const auto data = Noise(3 << 20);
    std::ofstream(mac.folder / "film.mov", std::ios::binary) << data;
    mac.service->CopiedFiles({mac.folder / "film.mov"}, {}, Source::Copy);
    CHECK(Wait([&] { return phone.Get(&Computer::files).size() == 1; }));
    CHECK(Read(phone.Get(&Computer::files)[0]) == data);
  }
  done = true;
  pulse.join();
}

void PhonesFollowTheComputer() {
  struct Inner : Carrier {
    std::string server;
    std::vector<std::string>* log;
    Callbacks callbacks;
    std::vector<Device> devices;
    void Start(Callbacks c) override { callbacks = std::move(c); log->push_back("start " + server); }
    void Stop() override { log->push_back("stop " + server); }
    void SetDevices(std::vector<Device> d) override { devices = std::move(d); }
    void Linked(const std::string&) override {}
    void NetworkChanged() override {}
    void Tick() override {}
    bool Busy() const override { return false; }
    std::string Meeting() const override { return "at " + server; }
    State StateOf(const std::string&) const override { return State::NoPath; }
  };
  std::vector<std::string> log;
  Inner* inner = nullptr;
  std::vector<int> closed;
  const auto resting = std::make_shared<std::atomic<bool>>(false);
  P2pFollower phone([&](const std::string& server) -> std::unique_ptr<Carrier> {
    if (server == "official:443") return nullptr;
    auto made = std::make_unique<Inner>();
    made->server = server, made->log = &log;
    inner = made.get();
    return made;
  }, resting);
  Carrier::Callbacks callbacks;
  callbacks.opened = [](std::shared_ptr<Transport>, int, const std::string&) {};
  callbacks.closed = [&](int id) { closed.push_back(id); };
  phone.Start(callbacks);
  const auto at = [](const std::string& key, const std::string& server, bool calls = false) {
    return Carrier::Device{key, R"({"server":")" + server + R"(","join":"1@2"})", calls, false};
  };
  phone.SetDevices({});
  CHECK(log.empty() && phone.Meeting().empty() && phone.StateOf("a") == Carrier::State::Idle);
  CHECK(phone.SignInState() == Carrier::SignIn::Idle);
  phone.SetDevices({at("tablet", "c:1", true), at("a", "a:1"), at("b", "b:1")});
  CHECK(log == std::vector<std::string>{"start a:1"} && phone.Meeting() == "at a:1");
  CHECK(inner->devices.size() == 3);
  inner->callbacks.opened(nullptr, 7, "a");
  // A dark screen ends the connections, but not what the others know.
  *resting = true;
  phone.SetDevices({at("a", "a:1")});
  phone.SetDevices({at("a", "a:1")});
  CHECK(log.back() == "stop a:1" && log.size() == 2 && closed == std::vector<int>{7});
  CHECK(phone.Meeting() == "at a:1" && phone.StateOf("a") == Carrier::State::Idle);
  *resting = false;
  phone.SetDevices({at("a", "a:1")});
  CHECK(log.back() == "start a:1" && log.size() == 3);
  log = {"start a:1"}, closed.clear();
  inner->callbacks.opened(nullptr, 7, "a");
  // It stays as long as somebody is there.
  phone.SetDevices({at("b", "b:1"), at("a", "a:1")});
  CHECK(log.size() == 1 && closed.empty());
  phone.SetDevices({at("b", "b:1")});
  CHECK((log == std::vector<std::string>{"start a:1", "stop a:1", "start b:1"}) && closed == std::vector<int>{7});
  // Nothing at all goes to a server that is not allowed.
  phone.SetDevices({at("c", "official:443")});
  CHECK(log.back() == "stop b:1" && phone.Meeting().empty() && !phone.Busy());
  CHECK(phone.SignInState() == Carrier::SignIn::Closed);
  phone.Stop();
  std::string host;
  int port = 0;
  CHECK(SplitServer("example.com:9099", host, port) && host == "example.com" && port == 9099);
  CHECK(SplitServer("example.com:443/a/b:1", host, port) && host == "example.com/a/b:1" && port == 443);
  for (const auto* bad : {"", ":1", "example.com", "example.com:", "example.com:x", "e:0", "e:65536", "e:123456"})
    CHECK(!SplitServer(bad, host, port));
}

int main(int argc, char** argv) {
  const std::pair<const char*, void (*)()> tests[] = {
      {"encryption", Encryption},
      {"route", NothingBeforeTheRouteIsKnown},
      {"frames", FramesOfAnySize},
      {"relay", RelayStopsItAtOnce},
      {"stale", StaleRouteHoldsEverythingBack},
      {"own", OwnServersMayRelay},
      {"damaged", DamagedMessagesEndIt},
      {"flow", FlowControl},
      {"backoff", Backoff},
      {"identity", Identity},
      {"address", AddressIsForFriends},
      {"signin", SignsInOnlyWhenNeeded},
      {"presence", CallsOnlyWhoIsThere},
      {"giveup", GivesUpWhereNoWayLeads},
      {"official", OfficialRelayCarriesNothing},
      {"both", BothEndsMustAllowTheRelay},
      {"paired", PairedDevicesAreLeftOut},
      {"phones", PhonesOnlyCall},
      {"rest", RestsInTheDark},
      {"trouble", SaysWhatIsWrong},
      {"number", NeverTakesTheMainNumber},
      {"restart", StopsAndStartsAgain},
      {"services", ServicesOnDifferentNetworks},
      {"local", LocalNetworkWins},
      {"list", PhoneKnowsOnlyTheList},
      {"follow", PhonesFollowTheComputer},
      {"impostor", StrangersAndImpostorsGetNothing},
  };
  for (const auto& [name, test] : tests) {
    if (argc > 1 && std::string(argv[1]) != name) continue;
    const auto began = std::chrono::steady_clock::now();
    test();
    std::cout << name << " passed in "
              << std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - began).count()
              << " ms" << std::endl;
  }
  std::cout << "clip p2p tests passed\n";
}

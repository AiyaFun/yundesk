#include "clipsync/clip_p2p.h"

#include <chrono>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <utility>

#include "clipsync/clip_crypto.h"
#include "p2p_connection.h"

namespace crossdesk::clipsync {
namespace {
constexpr int64_t kSignInMs = 60'000;    // Then the server does not answer.
constexpr int64_t kIdleMs = 60'000;      // Nobody needs the sign-in any longer.
constexpr int64_t kPresenceMs = 5'000;   // Older servers may not answer at all.
constexpr int64_t kSetUpMs = 30'000;     // From the call to the first secure message.
constexpr int64_t kSteadyMs = 60'000;    // What lasted this long did work.
constexpr size_t kMaxCallers = 16;
constexpr size_t kMaxMeeting = 512;

struct MeetingPoint {
  std::string server, address;  // No address: this device only calls others.
  bool relay = false;           // It may use relays.
};
std::string Encode(const MeetingPoint& point) {
  nlohmann::json json{{"server", point.server}};
  if (!point.address.empty()) json["join"] = point.address;
  if (point.relay) json["relay"] = true;
  return json.dump(-1, ' ', true, nlohmann::json::error_handler_t::replace);
}
MeetingPoint Decode(const std::string& text) {
  MeetingPoint point;
  const auto json = nlohmann::json::parse(text, nullptr, false);
  if (text.size() > kMaxMeeting || !json.is_object()) return point;
  const auto field = [&](const char* name) {
    const auto found = json.find(name);
    return found != json.end() && found->is_string() ? found->get<std::string>() : std::string{};
  };
  point.server = field("server");
  point.address = field("join");
  const auto relay = json.find("relay");
  point.relay = relay != json.end() && relay->is_boolean() && relay->get<bool>();
  // It goes to the server as it is.
  for (const unsigned char c : point.address)
    if (c <= ' ' || c >= 127) point.address.clear();
  return point;
}
std::string IdOf(const std::string& address) { return address.substr(0, address.find('@')); }
}  // namespace

// --- AssignedIdentity ------------------------------------------------------

AssignedIdentity::AssignedIdentity(std::string saved, std::function<void(const std::string&)> save,
                                   std::function<bool(const std::string&)> forbidden)
    : saved_(std::move(saved)),
      guest_("C-x" + RandomHex(4)),
      save_(std::move(save)),
      forbidden_(std::move(forbidden)) {
  if (forbidden_ && forbidden_(IdOf(saved_))) saved_.clear();
}
bool AssignedIdentity::Accepted(const std::string& identity) {
  rejected_ = 0;
  const auto id = IdOf(identity);
  if (id.empty() || (forbidden_ && forbidden_(id))) return false;
  // Only the first sign-in brings the password along.
  if (id == IdOf(saved_)) return true;
  if (identity.size() == id.size()) return false;
  saved_ = identity;
  if (save_) save_(saved_);
  return true;
}
void AssignedIdentity::Rejected() {
  // It may be a passing fault of the server, and new names are not free.
  if (++rejected_ < 3 || saved_.empty()) return;
  rejected_ = 0;
  saved_.clear();
  if (save_) save_(saved_);
}

// --- P2pBackoff ------------------------------------------------------------

int64_t P2pBackoff::Step() const {
  const auto count = std::min<size_t>(static_cast<size_t>(away_ + failed_), std::size(kSteps));
  return kSteps[count ? count - 1 : 0];
}
void P2pBackoff::Away(int64_t now) {
  ++away_;
  at_ = now + Step();
}
void P2pBackoff::Failed(int64_t now) {
  ++failed_;
  at_ = now + (failed_ >= kTries ? kRest : Step());
}
void P2pBackoff::Succeeded(int64_t now) {
  away_ = failed_ = 0;
  at_ = Soonest(now);
}
void P2pBackoff::AnotherNetwork(int64_t now) {
  away_ = failed_ = 0;
  at_ = Soonest(now);
}

// --- P2pNetwork ------------------------------------------------------------

struct P2pNetwork::Impl {
  struct Station {
    const bool listener;
    std::unique_ptr<SignalPeer> peer;
    uint64_t serial = 0;  // Events of an earlier peer are not for this one.
    bool signed_in = false, needed = false;
    std::optional<SignalPeer::SignOut> trouble;  // Why the last attempt failed.
    int64_t since = 0;    // Sign-in began, or succeeded.
    int64_t needed_at = 0;
    P2pBackoff retry;
  };
  // One device that this one connects to.
  struct Call {
    P2pBackoff retry;
    std::string remote;     // The ID that is being joined.
    int64_t joined_at = 0;  // Zero: no attempt is running.
    int connection = 0;
    std::optional<bool> online;
  };
  struct Entry {
    bool listener = false;
    std::string remote, key;
    std::shared_ptr<P2pConnection> link;
    int64_t since = 0, linked_at = 0;
    bool opened = false;
  };

  Options options;
  Callbacks callbacks;
  std::shared_ptr<char> alive;  // Tasks of an earlier run find it gone.
  Station listener{true, {}, 0, false, false, {}, 0, 0, {}},
      dialer{false, {}, 0, false, false, {}, 0, 0, {}};
  std::vector<Device> devices;
  std::map<std::string, Call> calls;  // By the key of the device.
  std::map<int, Entry> connections;
  std::vector<std::string> watched;
  int next_id = 1;
  bool blocked = false;  // The server gave out a name that must not be used.
  double budget = 0;
  int64_t budget_at = 0;

  explicit Impl(Options o) : options(std::move(o)) {
    if (!options.clock)
      options.clock = [] {
        // Never zero, which means "not yet" here.
        return 1 + std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                       .count();
      };
  }
  int64_t Now() const { return options.clock(); }

  // --- Signing in ---

  SignalPeer::Events Listen(Station& station) {
    // Runs a task on the service's thread, unless the sign-in it belongs to is
    // over by then. It is called from other threads and has copies of its own.
    const auto to = [&station, post = callbacks.post, run = std::weak_ptr<char>(alive),
                     serial = station.serial](auto task) {
      post([&station, run, serial, task = std::move(task)] {
        if (run.lock() && station.serial == serial) task();
      });
    };
    SignalPeer::Events events;
    events.signed_in = [this, &station, to](std::string identity) {
      to([this, &station, identity] { SignedIn(station, identity); });
    };
    events.signed_out = [this, &station, to](SignalPeer::SignOut why) {
      to([this, &station, why] { SignedOut(station, why); });
    };
    events.opened = [this, &station, to](std::string remote) {
      to([this, &station, remote] { Opened(station, remote); });
    };
    events.ended = [this, &station, to](std::string remote, SignalPeer::End end, int retry_after) {
      to([this, &station, remote, end, retry_after] { Ended(station, remote, end, retry_after); });
    };
    events.route = [this, &station, to](std::string remote, Route route) {
      to([this, &station, remote, route] {
        if (const int id = Find(station, remote)) {
          connections[id].link->SetRoute(route);
          Advance(id);
        }
      });
    };
    events.data = [this, &station, to](std::string remote, SignalPeer::Lane lane, std::string bytes) {
      to([this, &station, remote, lane, bytes = std::move(bytes)] {
        Received(station, remote, lane, bytes);
      });
    };
    events.presence = [this, &station, to](std::string id, bool online) {
      to([this, &station, id, online] {
        if (auto* call = station.listener ? nullptr : CallTo(id)) {
          // The first answer after signing in says nothing about a move.
          if (online && (call->online == false || (!call->online && !call->retry.failing())))
            call->retry.Returned(Now());
          call->online = online;
        }
      });
    };
    return events;
  }

  void Attend(Station& station, bool needed) {
    const auto now = Now();
    station.needed = needed;
    if (needed) station.needed_at = now;
    if (station.peer) {
      if (!station.signed_in && now - station.since > kSignInMs) return SignedOut(station, SignalPeer::SignOut::Lost);
      if (needed || now - station.needed_at < kIdleMs) return;
      for (const auto& [id, entry] : connections)
        if (entry.listener == station.listener) return;
      return SignOff(station);
    }
    if (!needed || !station.retry.Due(now)) return;
    station.retry.Began(now);
    station.since = now;
    ++station.serial;
    SignalPeer::Config config;
    config.listener = station.listener;
    config.login = station.listener ? options.identity->Listener() : options.identity->Dialer();
    config.relay = options.relay_allowed;
    station.peer = options.connect(config, Listen(station));
    if (!station.peer) SignedOut(station, SignalPeer::SignOut::Lost);
  }
  // Ends the sign-in and everything that was made through it.
  void SignOff(Station& station) {
    ++station.serial;
    std::vector<int> ids;
    for (const auto& [id, entry] : connections)
      if (entry.listener == station.listener) ids.push_back(id);
    for (const int id : ids) Close(id, false);
    station.peer.reset();
    station.signed_in = false;
    if (station.listener) return;
    watched.clear();
    for (auto& [key, call] : calls) {
      call.online.reset();
      call.joined_at = 0;
    }
  }
  void SignedIn(Station& station, const std::string& identity) {
    // The peer may reconnect by itself. Connections survive that, but the
    // server has forgotten whom this device asked about.
    if (!station.listener) watched.clear();
    if (station.signed_in) return;
    if (station.listener && !options.identity->Accepted(identity)) {
      blocked = true;
      return SignOff(station);
    }
    station.signed_in = true;
    station.trouble.reset();
    station.since = Now();
  }
  void SignedOut(Station& station, SignalPeer::SignOut why) {
    const auto now = Now();
    station.trouble = why;
    if (why == SignalPeer::SignOut::UnknownName && station.listener) options.identity->Rejected();
    if (std::exchange(station.signed_in, false) && now - station.since > kSteadyMs)
      station.retry.Succeeded(now);
    station.retry.Away(now);
    SignOff(station);
  }

  // --- Calling others ---

  // The device uses the same server under the same conditions.
  bool Fits(const Device& device, const MeetingPoint& point) const {
    return point.server == options.server && point.relay == options.relay_allowed &&
           (device.own || !options.own_only);
  }
  // What to join in order to reach a device.
  std::string Target(const Device& device) const {
    const auto point = Decode(device.meeting);
    return Fits(device, point) ? point.address : std::string{};
  }
  Call* CallTo(const std::string& remote) {
    for (const auto& device : devices)
      if (!device.calls && IdOf(Target(device)) == remote)
        if (const auto call = calls.find(device.key); call != calls.end()) return &call->second;
    return nullptr;
  }
  void Dial() {
    const auto now = Now();
    if (!dialer.signed_in) return;
    std::vector<std::string> ids;
    for (const auto& device : devices)
      if (!device.calls && !device.nearby)
        if (auto id = IdOf(Target(device)); !id.empty()) ids.push_back(std::move(id));
    if (ids != watched) {
      watched = ids;
      if (!ids.empty()) dialer.peer->Watch(ids);
    }
    for (const auto& device : devices) {
      const auto target = device.calls || device.nearby ? std::string{} : Target(device);
      if (target.empty()) continue;
      auto& call = calls[device.key];
      if (call.connection || call.joined_at || call.online == false || !call.retry.Due(now) ||
          (!call.online && now - dialer.since < kPresenceMs))
        continue;
      call.remote = IdOf(target);
      call.joined_at = now;
      call.retry.Began(now);
      if (!dialer.peer->Join(target)) Settle(device.key, 0, SignalPeer::End::Away);
    }
  }
  // An attempt or a connection to this device is over.
  void Settle(const std::string& key, int64_t linked_at, SignalPeer::End end) {
    const auto found = calls.find(key);
    if (found == calls.end()) return;
    auto& call = found->second;
    const auto now = Now();
    call.joined_at = 0;
    call.connection = 0;
    if (linked_at && now - linked_at >= kSteadyMs) call.retry.Succeeded(now);
    else if (linked_at || end == SignalPeer::End::Away) call.retry.Away(now);
    else call.retry.Failed(now);
  }

  // --- Connections ---

  int Find(const Station& station, const std::string& remote) const {
    for (const auto& [id, entry] : connections)
      if (entry.listener == station.listener && entry.remote == remote) return id;
    return 0;
  }
  void Opened(Station& station, const std::string& remote) {
    if (const int old = Find(station, remote)) Close(old, false);
    Entry entry;
    entry.listener = station.listener;
    entry.remote = remote;
    entry.since = Now();
    const int id = next_id++;
    if (station.listener) {
      size_t callers = 0;
      for (const auto& [other, open] : connections) callers += open.listener;
      if (callers >= kMaxCallers) return station.peer->Disconnect(remote);
    } else {
      for (auto& [key, call] : calls)
        if (call.joined_at && call.remote == remote) {
          entry.key = key;
          call.connection = id;
          call.joined_at = 0;
        }
      if (entry.key.empty()) return station.peer->Disconnect(remote);
    }
    P2pConnection::Below below;
    below.now = options.clock;
    below.spend = [this](size_t bytes) { return Spend(bytes); };
    below.send = [&station, remote](SignalPeer::Lane lane, std::string_view bytes) {
      return station.peer->Send(remote, lane, bytes);
    };
    entry.link = std::make_shared<P2pConnection>(!station.listener, options.relay_allowed,
                                                 std::move(below));
    connections[id] = std::move(entry);
  }
  void Ended(Station& station, const std::string& remote, SignalPeer::End end, int retry_after) {
    const auto wait = [&](const std::string& key) {
      if (const auto call = calls.find(key); retry_after > 0 && call != calls.end())
        call->second.retry.NotBefore(Now() + retry_after * 1000LL);
    };
    if (const int id = Find(station, remote)) {
      const auto key = connections[id].key;
      Close(id, true);
      return wait(key);
    }
    if (station.listener) return;
    for (auto& [key, call] : calls) {
      if (!call.joined_at || call.remote != remote) continue;
      // It has gone since the server said that it was there.
      if (end == SignalPeer::End::Away) call.online.reset();
      Settle(key, 0, end);
      wait(key);
    }
  }
  void Received(Station& station, const std::string& remote, SignalPeer::Lane lane,
                const std::string& bytes) {
    const int id = Find(station, remote);
    if (!id) return;
    const auto link = connections[id].link;
    if (!link->Receive(lane, bytes,
                       [&](std::string_view frame) { callbacks.frame(id, frame); }))
      return Close(id, true);
    Advance(id);
  }
  void Advance(int id) {
    const auto found = connections.find(id);
    if (found == connections.end()) return;
    auto& entry = found->second;
    const auto link = entry.link;
    if (link->forbidden() || (!link->agreed() && Now() - entry.since > kSetUpMs))
      return Close(id, true);
    link->Flush();
    if (link->finished()) return Close(id, false);
    if (link->agreed() && !std::exchange(entry.opened, true)) callbacks.opened(link, id, entry.key);
  }
  // `failed`: not because one of the two ends wanted it.
  void Close(int id, bool failed) {
    const auto found = connections.find(id);
    if (found == connections.end()) return;
    const auto entry = std::move(found->second);
    connections.erase(found);
    entry.link->Detach();
    auto& station = entry.listener ? listener : dialer;
    if (station.peer) station.peer->Disconnect(entry.remote);
    if (!entry.key.empty())
      Settle(entry.key, entry.linked_at,
             failed ? SignalPeer::End::Closed : SignalPeer::End::Away);
    if (entry.opened) callbacks.closed(id);
  }

  bool Spend(size_t bytes) {
    const auto speed = options.speed ? options.speed->load() : 0;
    if (!speed) return true;
    const auto now = Now();
    budget = std::min(static_cast<double>(speed) / 10,
                      budget + static_cast<double>(speed) * static_cast<double>(now - budget_at) / 1000);
    budget_at = now;
    if (budget <= 0) return false;
    budget -= static_cast<double>(bytes);
    return true;
  }
};

P2pNetwork::P2pNetwork(Options options) : impl_(std::make_unique<Impl>(std::move(options))) {}
P2pNetwork::~P2pNetwork() { Stop(); }
int64_t P2pNetwork::GraceMs() const { return impl_->options.grace_ms; }

void P2pNetwork::Start(Callbacks callbacks) {
  impl_->callbacks = std::move(callbacks);
  impl_->alive = std::make_shared<char>();
}
void P2pNetwork::Stop() {
  auto& i = *impl_;
  if (!i.alive) return;
  // Goodbyes that are waiting go to MiniRTC now. Whether they arrive is luck,
  // but the server tells the other end as well.
  for (auto& [id, entry] : i.connections) entry.link->Flush();
  i.alive.reset();
  i.callbacks.closed = [](int) {};
  i.SignOff(i.dialer);
  i.SignOff(i.listener);
  i.callbacks = {};
  i.devices.clear();
}

void P2pNetwork::SetDevices(std::vector<Device> devices) {
  auto& i = *impl_;
  for (const auto& old : i.devices)
    for (const auto& device : devices)
      if (device.key == old.key && device.meeting != old.meeting)
        if (const auto call = i.calls.find(device.key);
            call != i.calls.end() && !call->second.connection && !call->second.joined_at)
          i.calls.erase(call);  // It has another address. What failed before does not matter.
  i.devices = std::move(devices);
  for (auto call = i.calls.begin(); call != i.calls.end();) {
    const bool known = std::any_of(i.devices.begin(), i.devices.end(),
                                   [&](const Device& device) { return device.key == call->first; });
    call = known || call->second.connection || call->second.joined_at ? std::next(call)
                                                                      : i.calls.erase(call);
  }
}
void P2pNetwork::Linked(const std::string& key) {
  const auto call = impl_->calls.find(key);
  if (call == impl_->calls.end()) return;
  const auto entry = impl_->connections.find(call->second.connection);
  if (entry != impl_->connections.end()) entry->second.linked_at = impl_->Now();
}
void P2pNetwork::NetworkChanged() {
  auto& i = *impl_;
  const auto now = i.Now();
  // The old addresses are gone, and with them the ways that were found.
  for (auto* station : {&i.dialer, &i.listener}) {
    i.SignOff(*station);
    station->retry.AnotherNetwork(now);
    station->trouble.reset();
  }
  for (auto& [key, call] : i.calls) call.retry.AnotherNetwork(now);
}

void P2pNetwork::Tick() {
  auto& i = *impl_;
  if (!i.alive) return;
  const auto now = i.Now();
  std::vector<int> ids;
  for (const auto& [id, entry] : i.connections) ids.push_back(id);
  for (const int id : ids) i.Advance(id);
  for (auto& [key, call] : i.calls)
    if (call.joined_at && now - call.joined_at > kSetUpMs) {
      i.dialer.peer->Disconnect(call.remote);
      i.Settle(key, 0, SignalPeer::End::Closed);
    }

  bool listen = false, dial = false;
  for (const auto& device : i.devices) {
    if (device.calls) {
      // The other device has to know the address before the two are apart,
      // or be an own device that will learn it through the account's list.
      listen |= (device.meeting.empty() && device.own) ||
                (i.Fits(device, Decode(device.meeting)) &&
                 (!device.nearby || i.options.identity->Address().empty()));
    } else {
      dial |= !device.nearby && !i.Target(device).empty();
    }
  }
  i.Attend(i.listener, i.options.listens && listen && !i.blocked);
  i.Attend(i.dialer, dial);
  i.Dial();
}

bool P2pNetwork::Busy() const {
  return std::any_of(impl_->connections.begin(), impl_->connections.end(),
                     [](const auto& entry) { return entry.second.link->Busy(); });
}
std::string P2pNetwork::Meeting() const {
  return Encode({impl_->options.server,
                 impl_->blocked || !impl_->options.listens ? std::string{}
                                                          : impl_->options.identity->Address(),
                 impl_->options.relay_allowed});
}
Carrier::SignIn P2pNetwork::SignInState() const {
  if (impl_->blocked) return SignIn::Refused;
  auto worst = SignIn::Idle;
  for (const auto* station : {&impl_->listener, &impl_->dialer}) {
    if (!station->needed) continue;
    const auto state = station->signed_in ? SignIn::Ready
                       : !station->trouble ? SignIn::Trying
                       : *station->trouble == SignalPeer::SignOut::Lost ? SignIn::Unreachable
                                                                        : SignIn::Refused;
    // Trying is worse than Ready, and the rest is in order.
    const auto rank = [](SignIn each) {
      return each == SignIn::Ready ? 1 : each == SignIn::Trying ? 2 : static_cast<int>(each) * 2;
    };
    if (worst == SignIn::Idle || rank(state) > rank(worst)) worst = state;
  }
  return worst;
}
void P2pNetwork::Retry() {
  auto& i = *impl_;
  const auto now = i.Now();
  for (auto* station : {&i.dialer, &i.listener})
    // A server that says no is not asked more often.
    if (!station->peer && station->trouble.value_or(SignalPeer::SignOut::Lost) == SignalPeer::SignOut::Lost)
      station->retry.Nudge(now);
  for (auto& [key, call] : i.calls)
    if (!call.connection && !call.joined_at) call.retry.Nudge(now);
}
Carrier::State P2pNetwork::StateOf(const std::string& key) const {
  const auto call = impl_->calls.find(key);
  if (call == impl_->calls.end()) return State::Idle;
  if (call->second.joined_at || call->second.connection) return State::Calling;
  return call->second.retry.failing() ? State::NoPath : State::Idle;
}

// --- P2pFollower -----------------------------------------------------------

bool SplitServer(const std::string& server, std::string& host_and_path, int& port) {
  const auto path = std::min(server.find('/'), server.size());
  const auto colon = server.rfind(':', path);
  if (!colon || colon == std::string::npos || path - colon < 2 || path - colon > 6) return false;
  port = 0;
  for (auto i = colon + 1; i < path; ++i) {
    if (server[i] < '0' || server[i] > '9') return false;
    port = port * 10 + (server[i] - '0');
  }
  host_and_path = server.substr(0, colon) + server.substr(path);
  return port > 0 && port <= 65535;
}

void P2pFollower::Start(Callbacks callbacks) {
  callbacks_ = std::move(callbacks);
  running_ = true;
}
void P2pFollower::Stop() {
  running_ = false;
  if (active_) inner_->Stop();
  active_ = false;
  open_.clear();
  callbacks_ = {};
}
void P2pFollower::Quiet() {
  if (!std::exchange(active_, false)) return;
  inner_->Stop();
  // That is silent, but the service still has the connections.
  for (const int id : std::exchange(open_, {})) callbacks_.closed(id);
}
void P2pFollower::SetDevices(std::vector<Device> devices) {
  if (!running_) return;
  // A phone cannot be called, so devices that call are of no use.
  std::string server;
  for (const auto& device : devices) {
    if (device.calls) continue;
    const auto found = Decode(device.meeting).server;
    if (found.empty()) continue;
    if (found == server_) {
      server = found;
      break;
    }
    if (server.empty()) server = found;
  }
  if (server != server_) {
    Quiet();
    server_ = server;
    inner_ = server.empty() ? nullptr : make_(server);
  }
  if (resting_ && *resting_) return Quiet();
  if (!inner_) return;
  if (!std::exchange(active_, true)) {
    auto callbacks = callbacks_;
    callbacks.opened = [this](std::shared_ptr<Transport> transport, int id, const std::string& key) {
      open_.insert(id);
      callbacks_.opened(std::move(transport), id, key);
    };
    callbacks.closed = [this](int id) {
      if (open_.erase(id)) callbacks_.closed(id);
    };
    inner_->Start(std::move(callbacks));
  }
  inner_->SetDevices(std::move(devices));
}

}  // namespace crossdesk::clipsync

#ifndef CROSSDESK_CLIPSYNC_CLIP_P2P_H_
#define CROSSDESK_CLIPSYNC_CLIP_P2P_H_

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "clipsync/clip_carrier.h"

namespace crossdesk::clipsync {

// The way that the packets of a connection take, as one end sees it.
enum class Route { Unknown, Direct, Relay };

// One sign-in to a signaling server, and the connections made through it. This
// is all that has to be written for a platform; the desktop does it with
// MiniRTC (clip_p2p_peer.h), and tests with a fake.
//
// It must be a peer of its own, apart from remote control: whoever connects to
// it can exchange clipboards and nothing else.
class SignalPeer {
 public:
  // Both are reliable and keep the order. Control is not held up by Data.
  enum class Lane { Control, Data };
  enum class End {
    Closed,   // It was up and ended, or it could not be set up.
    Away,     // The other device is not signed in.
    Refused,  // The server does not let this device through.
  };
  enum class SignOut {
    Lost,         // The server cannot be reached, or the connection to it broke.
    Refused,      // The server answered that this device may not sign in.
    UnknownName,  // The same, because it does not accept the identity.
  };
  struct Config {
    std::string login;      // "id@password", or empty to be given an identity.
    bool listener = false;  // Others connect here, rather than this side to them.
    // Whether relay servers may be used. False keeps them out of this end; the
    // other end does the same, and both watch the route all the same.
    bool relay = false;
  };
  // Called from any thread, but never from within a call to the peer that the
  // receiver would have to wait for.
  struct Events {
    // With the password if the server has just given one out.
    std::function<void(std::string identity)> signed_in;
    std::function<void(SignOut why)> signed_out;  // All connections are gone as well.
    // Negotiations have begun. Comes before anything else about `remote`.
    std::function<void(std::string remote)> opened;
    // Also for a Join() that came to nothing. `retry_after` in seconds, or zero.
    std::function<void(std::string remote, End end, int retry_after)> ended;
    std::function<void(std::string remote, Route route)> route;  // At least every second.
    std::function<void(std::string remote, Lane lane, std::string bytes)> data;
    std::function<void(std::string id, bool online)> presence;
  };

  virtual ~SignalPeer() = default;  // Signs out. No event comes after it.
  // `target` is "id@password". False: not signed in.
  virtual bool Join(const std::string& target) = 0;
  // False: not taken, because it is not up yet or too much is queued. Offer the
  // same bytes again later. At most kMaxMessage bytes. Once `remote` is known to
  // be reached through a relay nothing is taken unless Config::relay is set,
  // from that moment and not only after the event has been dealt with.
  static constexpr size_t kMaxMessage = 64 * 1024;
  virtual bool Send(const std::string& remote, Lane lane, std::string_view bytes) = 0;
  virtual void Disconnect(const std::string& remote) = 0;
  // Asks once which of these are signed in, and to be told about changes.
  virtual void Watch(const std::vector<std::string>& ids) = 0;
};
using SignalPeerFactory =
    std::function<std::unique_ptr<SignalPeer>(SignalPeer::Config, SignalPeer::Events)>;

// Under which names this device signs in. Everything that depends on what the
// signaling server permits is in here, so that it can be replaced when the
// server offers something better, such as names made from the devices' keys.
class P2pIdentity {
 public:
  virtual ~P2pIdentity() = default;
  // To be called by others. Empty: ask the server for a new name.
  virtual std::string Listener() = 0;
  // To call others.
  virtual std::string Dialer() = 0;
  // The server accepted a listener. False if this name must not be used.
  virtual bool Accepted(const std::string& identity) = 0;
  // The server does not know the listener's name any more.
  virtual void Rejected() = 0;
  // What other devices join. Empty until there is a name.
  virtual std::string Address() const = 0;
};

// Works with the servers of today: the listener gets a number and a password of
// its own the way a new installation does, and keeps them; the dialer is a guest
// with a random name, as when remote control goes to another server.
class AssignedIdentity : public P2pIdentity {
 public:
  // `forbidden` are the numbers under which this device is remote controlled.
  // Signing in with one of them again would take it off the air.
  AssignedIdentity(std::string saved, std::function<void(const std::string&)> save,
                   std::function<bool(const std::string& id)> forbidden);
  std::string Listener() override { return saved_; }
  std::string Dialer() override { return guest_; }
  bool Accepted(const std::string& identity) override;
  void Rejected() override;
  std::string Address() const override { return saved_; }

 private:
  std::string saved_;
  const std::string guest_;
  const std::function<void(const std::string&)> save_;
  const std::function<bool(const std::string&)> forbidden_;
  int rejected_ = 0;
};

// When to try again. Being signed off is normal and only slows the attempts
// down, from half a minute to half an hour. A connection that fails although
// both ends are there will not work the next time either, unless one of them has
// moved to another network: after three such failures it is tried every six hours.
class P2pBackoff {
 public:
  static constexpr int64_t kSteps[] = {30'000, 60'000, 120'000, 300'000, 900'000, 1'800'000};
  static constexpr int64_t kRest = 6LL * 3600 * 1000;
  static constexpr int kTries = 3;

  bool Due(int64_t now) const { return now >= at_; }
  int64_t at() const { return at_; }
  bool failing() const { return failed_ > 0; }

  void Began(int64_t now) { last_ = now; }
  void Away(int64_t now);
  void Failed(int64_t now);
  void Succeeded(int64_t now);
  void AnotherNetwork(int64_t now);
  // The other device has signed in again and may have moved. Worth one attempt.
  void Returned(int64_t now) { at_ = std::min(at_, Soonest(now)); }
  // Somebody waits for it. Being signed off does not count any more, but a way
  // that does not exist is not tried again at once.
  void Nudge(int64_t now) {
    away_ = 0;
    at_ = std::min(at_, failed_ ? std::max(now, last_ + kSteps[3]) : Soonest(now));
  }
  void NotBefore(int64_t at) { at_ = std::max(at_, at); }

 private:
  // Two attempts are never closer together than the first step.
  int64_t Soonest(int64_t now) const { return last_ ? std::max(now, last_ + kSteps[0]) : now; }
  int64_t Step() const;
  int away_ = 0, failed_ = 0;
  int64_t at_ = 0, last_ = 0;
};

// Connections between devices on different networks. Everything runs on the
// thread of the ClipService that it is given to.
//
// Two devices connect only if both may use relays, or if neither may: one end
// with a relay is enough to lead the packets of both through it. So each says
// which it is in Meeting().
class P2pNetwork : public Carrier {
 public:
  struct Options {
    std::string server;  // "host:port". Devices on another one cannot be reached.
    // Only for a server of the user's own. The relay of the official service
    // must not carry a single byte, and a server that cannot be told counts as
    // official: leave it off then.
    bool relay_allowed = false;
    // Reach only devices of the same account.
    bool own_only = false;
    SignalPeerFactory connect;
    std::shared_ptr<P2pIdentity> identity;
    // For all connections together, in bytes per second; zero for no limit.
    // May be changed at any time, for example while remote control is in use.
    std::shared_ptr<std::atomic<uint64_t>> speed;
    std::function<int64_t()> clock;  // Milliseconds that never go back.
    int64_t grace_ms = 10'000;
    bool listens = true;  // False for a phone, which only calls others.
  };
  explicit P2pNetwork(Options options);
  ~P2pNetwork() override;

  void Start(Callbacks callbacks) override;
  void Stop() override;
  void SetDevices(std::vector<Device> devices) override;
  void Linked(const std::string& key) override;
  void NetworkChanged() override;
  void Tick() override;
  bool Busy() const override;
  std::string Meeting() const override;
  State StateOf(const std::string& key) const override;
  SignIn SignInState() const override;
  void Retry() override;
  int64_t GraceMs() const override;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// For phones: goes to the server on which a computer can be reached, so that
// nothing has to be set up on the phone. One server at a time.
class P2pFollower : public Carrier {
 public:
  // Null if clipboards must not use this server.
  using Make = std::function<std::unique_ptr<Carrier>(const std::string& server)>;
  // While `resting` is set there are no connections, but other devices still
  // learn where to meet this one. May be changed at any time.
  explicit P2pFollower(Make make, std::shared_ptr<const std::atomic<bool>> resting = {})
      : make_(std::move(make)), resting_(std::move(resting)) {}
  ~P2pFollower() override { Stop(); }

  void Start(Callbacks callbacks) override;
  void Stop() override;
  void SetDevices(std::vector<Device> devices) override;
  void Linked(const std::string& key) override { if (inner_) inner_->Linked(key); }
  void NetworkChanged() override { if (active_) inner_->NetworkChanged(); }
  void Tick() override { if (active_) inner_->Tick(); }
  bool Busy() const override { return active_ && inner_->Busy(); }
  std::string Meeting() const override { return inner_ ? inner_->Meeting() : std::string{}; }
  State StateOf(const std::string& key) const override {
    return active_ ? inner_->StateOf(key) : State::Idle;
  }
  SignIn SignInState() const override {
    return active_ ? inner_->SignInState()
           : !server_.empty() && !inner_ ? SignIn::Closed : SignIn::Idle;
  }
  void Retry() override { if (inner_) inner_->Retry(); }

 private:
  void Quiet();
  const Make make_;
  const std::shared_ptr<const std::atomic<bool>> resting_;
  Callbacks callbacks_;
  bool running_ = false, active_ = false;  // The latter: inner_ is started.
  std::string server_;
  std::unique_ptr<Carrier> inner_;
  std::set<int> open_;
};
// "host:port/path" as P2pNetwork::Options::server has it. False if it is not.
bool SplitServer(const std::string& server, std::string& host_and_path, int& port);

}  // namespace crossdesk::clipsync

#endif

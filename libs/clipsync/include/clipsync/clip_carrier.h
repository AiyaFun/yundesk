#ifndef CROSSDESK_CLIPSYNC_CLIP_CARRIER_H_
#define CROSSDESK_CLIPSYNC_CLIP_CARRIER_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "clipsync/clip_hub.h"

namespace crossdesk::clipsync {

// Another way to reach devices that the local network does not lead to. The
// service calls every function on its own thread and wants every callback there.
class Carrier {
 public:
  struct Device {
    std::string key;
    std::string meeting;  // The other device's Meeting(), as it was told last.
    bool calls = false;   // It connects to this device, not the other way round.
    // The local network leads to it. No connection is wanted, but it may have to
    // learn how to reach this device before the two are apart.
    bool nearby = false;
    bool own = false;  // Of the same account.
  };
  struct Callbacks {
    // Runs a task on the service's thread. May be called from any thread.
    std::function<void(std::function<void()>)> post;
    // `key` is the device that was called, or empty if somebody called here.
    std::function<void(std::shared_ptr<Transport>, int id, const std::string& key)> opened;
    std::function<void(int id, std::string_view frame)> frame;
    std::function<void(int id)> closed;  // Exactly once for every opened one.
  };
  enum class State { Idle, Calling, NoPath };
  // How it goes with the server that helps devices find each other.
  enum class SignIn {
    Off,
    Idle,         // Nobody has to be reached.
    Trying,
    Ready,
    Unreachable,  // No answer, or it hung up. Tried again later.
    Refused,      // It answered, and does not let this device in. Tried again later.
    Closed,       // Clipboards may not use this server.
  };

  virtual ~Carrier() = default;
  virtual void Start(Callbacks callbacks) = 0;
  // Ends all connections. No callback comes after it. May be started again.
  virtual void Stop() = 0;
  virtual void SetDevices(std::vector<Device> devices) = 0;
  // A connection to this device has proved who it is.
  virtual void Linked(const std::string& key) = 0;
  virtual void NetworkChanged() = 0;
  virtual void Tick() = 0;          // About once a second, often while Busy().
  virtual bool Busy() const = 0;
  virtual std::string Meeting() const = 0;  // Tells other devices how to get here.
  virtual State StateOf(const std::string& key) const = 0;
  virtual SignIn SignInState() const { return SignIn::Idle; }
  // The user looks at the device again. Worth an attempt before the next one is
  // due, unless it has just failed.
  virtual void Retry() {}
  // How long the local network has to find a device before this is used.
  virtual int64_t GraceMs() const { return 10'000; }
};

}  // namespace crossdesk::clipsync

#endif

#include "clip_p2p_peer.h"

#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <shared_mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace crossdesk {
namespace {
using clipsync::Route;
using clipsync::SignalPeer;

constexpr char kControlStream[] = "clip_control";
// MiniRTC treats streams with this beginning as bulk data, which yields to others.
constexpr char kDataStream[] = "clipboard_link";

std::string Text(const nlohmann::json& message, const char* name) {
  const auto found = message.find(name);
  return found != message.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

// What MiniRTC's callbacks work on. It lives until the peer has been destroyed.
struct Core {
  ClipP2pServer server;
  SignalPeer::Config config;
  ClipP2pServer::Exchange exchange;
  MiniRtcParams params{};
  std::atomic<MiniRtcPeerPtr*> peer{nullptr};

  // Held in shared mode while an event is delivered, so that nobody gets one
  // after the peer was given up.
  std::shared_mutex delivery;
  SignalPeer::Events events;
  bool open = true;

  std::mutex mutex;
  std::string identity;             // As the server gave it, with the password.
  SignalPeer::SignOut failure = SignalPeer::SignOut::Lost;
  std::set<std::string> known;      // Remotes that `opened` was called for.
  std::set<std::string> relayed;    // Those that nothing may be sent to.

  void Log(const std::string& text) const {
    if (server.log) server.log(text);
  }
  template <typename Deliver>
  void Tell(Deliver deliver) {
    std::shared_lock lock(delivery);
    if (open) deliver(events);
  }
  void Begin(const std::string& remote) {
    {
      std::lock_guard lock(mutex);
      if (remote.empty() || !known.insert(remote).second) return;
      relayed.erase(remote);
    }
    Tell([&](auto& to) { to.opened(remote); });
  }
  void Finish(const std::string& remote, SignalPeer::End end, int retry_after = 0) {
    {
      std::lock_guard lock(mutex);
      known.erase(remote);
      relayed.erase(remote);
    }
    Tell([&](auto& to) { to.ended(remote, end, retry_after); });
  }

  static Core& From(void* context) { return *static_cast<Core*>(context); }

  static void OnSignalStatus(MiniRtcSignalStatus status, const char* id, size_t size,
                             void* context) {
    auto& core = From(context);
    switch (status) {
      case MiniRtcSignalConnected: {
        std::string identity(id, size);
        {
          std::lock_guard lock(core.mutex);
          if (core.identity.compare(0, size, identity) == 0 && !core.identity.empty())
            identity = core.identity;
          core.failure = SignalPeer::SignOut::Lost;
        }
        return core.Tell([&](auto& to) { to.signed_in(identity); });
      }
      case MiniRtcSignalConnecting:
      case MiniRtcSignalReconnecting:
        return;
      default: {
        SignalPeer::SignOut why;
        {
          std::lock_guard lock(core.mutex);
          why = std::exchange(core.failure, SignalPeer::SignOut::Lost);
          core.known.clear();
        }
        if (why == SignalPeer::SignOut::Lost)
          core.Log("the connection to the server ended, status " +
                   std::to_string(static_cast<int>(status)));
        core.Tell([&](auto& to) { to.signed_out(why); });
      }
    }
  }

  static int OnSignalExchange(MiniRtcSignalExchangeStage stage, const char* message, size_t size,
                              char* response, size_t capacity, void* context) {
    auto& core = From(context);
    if (stage == MiniRtcSignalExchangeStage::IncomingMessage) {
      const auto json = nlohmann::json::parse(message, message + size, nullptr, false);
      if (json.is_object() && Text(json, "type") == "login" && Text(json, "status") == "fail") {
        // Only a code goes to the log. A server might repeat the name.
        auto code = Text(json, "error_code");
        if (code.empty() || code.size() > 64 ||
            code.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") != std::string::npos)
          code = "no code";
        core.Log("the server refused to sign this device in: " + code);
        std::lock_guard lock(core.mutex);
        core.failure = code == "AUTHENTICATION_FAILED" ? SignalPeer::SignOut::UnknownName
                                                       : SignalPeer::SignOut::Refused;
      }
    }
    if (!core.exchange) return 0;  // Nothing to add.
    try {
      return core.exchange(stage, message, size, response, capacity);
    } catch (const std::exception&) {
      return -1;  // Signing in fails.
    }
  }

  static void OnSignalMessage(const char* message, size_t size, void* context) {
    auto& core = From(context);
    const auto json = nlohmann::json::parse(message, message + size, nullptr, false);
    if (!json.is_object()) return;
    const auto type = Text(json, "type");
    const auto online = [&](const nlohmann::json& device) {
      if (!device.is_object()) return;
      const auto id = Text(device, "id");
      const auto state = device.find("online");
      if (!id.empty() && state != device.end() && state->is_boolean())
        core.Tell([&](auto& to) { to.presence(id, state->template get<bool>()); });
    };
    if (type == "presence_update") return online(json);
    if (type == "presence") {
      if (const auto list = json.find("devices"); list != json.end() && list->is_array())
        for (const auto& device : *list) online(device);
    } else if (type == "user_join_transmission" && Text(json, "status") == "failed") {
      // The status that follows says less, and is ignored.
      const auto target = Text(json, "transmission_id");
      const auto failure = MiniRtcParseJoinFailure(message, size);
      core.Finish(target.substr(0, target.find('@')),
                  failure.kind == MiniRtcJoinFailureKind::NoSuchTransmission ||
                          failure.kind == MiniRtcJoinFailureKind::RemoteUnavailable ||
                          failure.kind == MiniRtcJoinFailureKind::Busy
                      ? SignalPeer::End::Away
                      : SignalPeer::End::Refused,
                  failure.retry_after);
    }
  }

  static void OnConnectionStatus(MiniRtcConnectionStatus status, const char* id, size_t size,
                                 void* context) {
    auto& core = From(context);
    const std::string remote(id, size);
    switch (status) {
      case MiniRtcConnectionConnecting:
      case MiniRtcConnectionGathering:
      case MiniRtcConnectionConnected:
        return core.Begin(remote);
      default:
        return core.Finish(remote, SignalPeer::End::Closed);
    }
  }

  static void OnNetStatus(const char* id, size_t size, MiniRtcTraversalMode mode,
                          const MiniRtcNetTrafficStats* stats, const char* remote_id,
                          size_t remote_size, void* context) {
    auto& core = From(context);
    const std::string remote(remote_id, remote_size);
    const std::string_view own(id, size);
    if (own.substr(0, own.find('@')) == remote) {
      // The report about signing in. Only this one has the password.
      std::lock_guard lock(core.mutex);
      core.identity = own;
      return;
    }
    // Addresses are there only once a direct way has been chosen.
    const auto route = mode == MiniRtcTraversalRelay || (stats && stats->relay_protocol[0])
                           ? Route::Relay
                       : mode == MiniRtcTraversalP2P && stats && stats->local_endpoint[0] &&
                               stats->remote_endpoint[0]
                           ? Route::Direct
                           : Route::Unknown;
    {
      std::lock_guard lock(core.mutex);
      if (!core.known.count(remote)) return;
      if (route == Route::Relay && !core.config.relay) core.relayed.insert(remote);
      else core.relayed.erase(remote);
    }
    core.Tell([&](auto& to) { to.route(remote, route); });
  }

  static void OnData(const char* data, size_t size, const char* remote_id, size_t remote_size,
                     const char* stream, size_t stream_size, void* context) {
    auto& core = From(context);
    std::string remote(remote_id, remote_size);
    const std::string_view name(stream, stream_size);
    const bool control = name == kControlStream;
    if (!control && name != kDataStream) return;
    {
      std::lock_guard lock(core.mutex);
      if (!core.known.count(remote)) return;
    }
    core.Tell([&](auto& to) {
      to.data(std::move(remote), control ? SignalPeer::Lane::Control : SignalPeer::Lane::Data,
              std::string(data, size));
    });
  }

  // On the worker.
  void Create() {
    std::snprintf(params.signal_server_ip, sizeof(params.signal_server_ip), "%s",
                  server.host.c_str());
    params.signal_server_port = server.port;
    params.turn_mode = config.relay ? server.turn_mode : MiniRtcTurnDisabled;
    params.enable_srtp = true;  // Older ones do without, so clipsync has its own.
    params.disable_receiver_padding_probing = true;
    params.on_signal_status = OnSignalStatus;
    params.on_signal_message = OnSignalMessage;
    params.on_connection_status = OnConnectionStatus;
    params.on_net_status_report = OnNetStatus;
    params.on_receive_data_buffer = OnData;
    params.on_signal_exchange = OnSignalExchange;
    params.user_id = config.login.c_str();
    params.user_data = this;
    auto* created = MiniRtcCreatePeerWithSignalingProxy(
        &params, server.log_directory.c_str(), MiniRtcVideoCodec::H264Only, server.proxy.c_str());
    if (!created) {
      Log("the connection could not be set up");
      return Tell([](auto& to) { to.signed_out(SignalPeer::SignOut::Lost); });
    }
    MiniRtcAddDataStream(created, kControlStream, true);
    MiniRtcAddDataStream(created, kDataStream, true);
    peer = created;
    MiniRtcInit(created);
  }
  void Destroy() {
    if (auto* old = peer.exchange(nullptr)) MiniRtcDestroyPeer(&old);
  }
};

class MiniRtcSignalPeer : public SignalPeer {
 public:
  MiniRtcSignalPeer(const ClipP2pServer& server, std::shared_ptr<ClipP2pWorker> worker,
                    Config config, Events events)
      : worker_(std::move(worker)), core_(std::make_shared<Core>()) {
    core_->server = server;
    core_->events = std::move(events);
    if (config.listener && server.login) core_->exchange = server.login();
    core_->config = std::move(config);
    worker_->Post([core = core_] { core->Create(); });
  }
  ~MiniRtcSignalPeer() override {
    {
      std::unique_lock lock(core_->delivery);
      core_->open = false;
      core_->events = {};
    }
    worker_->Post([core = core_] { core->Destroy(); });
  }

  bool Join(const std::string& target) override {
    auto* peer = core_->peer.load();
    return peer && MiniRtcJoinConnection(peer, target.c_str()) == 0;
  }
  bool Send(const std::string& remote, Lane lane, std::string_view bytes) override {
    auto* peer = core_->peer.load();
    if (!peer) return false;
    {
      std::lock_guard lock(core_->mutex);
      if (!core_->known.count(remote) || core_->relayed.count(remote)) return false;
    }
    return MiniRtcSendReliableDataFrameToPeer(
               peer, bytes.data(), bytes.size(),
               lane == Lane::Control ? kControlStream : kDataStream, remote.data(),
               remote.size()) == 0;
  }
  void Disconnect(const std::string& remote) override {
    auto* peer = core_->peer.load();
    if (!peer) return;
    // Not MiniRtcLeaveConnection(), which ends all connections of the peer.
    const auto own = OwnId();
    MiniRtcDisconnectPeerConnection(peer, (core_->config.listener ? own : remote).c_str(),
                                    remote.c_str());
  }
  void Watch(const std::vector<std::string>& ids) override {
    auto* peer = core_->peer.load();
    if (!peer) return;
    const auto message = nlohmann::json{{"type", "recent_connections_presence"},
                                        {"user_id", OwnId()},
                                        {"devices", ids},
                                        {"subscribe", true}}
                             .dump();
    MiniRtcSendSignalMessage(peer, message.data(), message.size());
  }

 private:
  std::string OwnId() const {
    std::lock_guard lock(core_->mutex);
    return core_->identity.substr(0, core_->identity.find('@'));
  }
  const std::shared_ptr<ClipP2pWorker> worker_;
  const std::shared_ptr<Core> core_;
};
}  // namespace

struct ClipP2pWorker::State {
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<std::function<void()>> tasks;
  bool stopping = false;
  std::thread thread;
};
ClipP2pWorker::ClipP2pWorker() : state_(std::make_unique<State>()) {
  state_->thread = std::thread([state = state_.get()] {
    std::unique_lock lock(state->mutex);
    while (true) {
      state->wake.wait(lock, [state] { return state->stopping || !state->tasks.empty(); });
      if (state->tasks.empty()) return;  // Everything is finished first.
      auto task = std::move(state->tasks.front());
      state->tasks.pop_front();
      lock.unlock();
      task();
      task = {};
      lock.lock();
    }
  });
}
ClipP2pWorker::~ClipP2pWorker() {
  {
    std::lock_guard lock(state_->mutex);
    state_->stopping = true;
  }
  state_->wake.notify_all();
  state_->thread.join();
}
void ClipP2pWorker::Post(std::function<void()> task) {
  {
    std::lock_guard lock(state_->mutex);
    state_->tasks.push_back(std::move(task));
  }
  state_->wake.notify_one();
}

std::string ClipP2pServerName(const std::string& host, int port) {
  MiniRtcSignalServerAddress address{};
  if (MiniRtcParseSignalServerAddress(host.data(), host.size(), &address) != 0) return {};
  std::string name = address.host;
  for (auto& c : name)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  return name + ":" + std::to_string(address.port ? address.port : port) + address.target;
}

clipsync::SignalPeerFactory MakeClipP2pPeers(ClipP2pServer server,
                                             std::shared_ptr<ClipP2pWorker> worker) {
  return [server = std::move(server), worker = std::move(worker)](
             SignalPeer::Config config, SignalPeer::Events events) -> std::unique_ptr<SignalPeer> {
    return std::make_unique<MiniRtcSignalPeer>(server, worker, std::move(config),
                                               std::move(events));
  };
}

}  // namespace crossdesk

// The adapter to MiniRTC, linked against functions of its own instead of the
// library, to see what it asks for and what it makes of the callbacks.
#include "../minirtc/clip_p2p_peer.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <thread>
#include <vector>

using namespace crossdesk;
using clipsync::Route;
using clipsync::SignalPeer;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition << std::endl; \
      std::_Exit(1);                                                           \
    }                                                                          \
  } while (0)

// --- MiniRTC ---------------------------------------------------------------

struct MiniRtcPeer {
  MiniRtcParams params;
  MiniRtcVideoCodec codec;
  std::string proxy;
  std::map<std::string, bool> data;
  int media = 0;
  std::vector<std::string> joined, messages;
  std::vector<std::pair<std::string, std::string>> disconnected;
  std::vector<std::pair<std::string, std::string>> sent;  // Stream and bytes.
};
namespace {
std::atomic<MiniRtcPeer*> current{nullptr};
std::atomic<int> initialized{0}, destroyed{0};
int send_result = 0;
}  // namespace

extern "C" {
MiniRtcPeerPtr* MiniRtcCreatePeerWithSignalingProxy(const MiniRtcParams* params, const char*,
                                                    MiniRtcVideoCodec codec, const char* proxy) {
  auto* peer = new MiniRtcPeer{*params, codec, proxy, {}, 0, {}, {}, {}, {}};
  current = peer;
  return peer;
}
int MiniRtcAddDataStream(MiniRtcPeerPtr* peer, const char* name, bool reliable) {
  peer->data[name] = reliable;
  return 0;
}
int MiniRtcInit(MiniRtcPeerPtr*) { return ++initialized, 0; }
void MiniRtcDestroyPeer(MiniRtcPeerPtr** peer) {
  current = nullptr;
  delete *peer;
  *peer = nullptr;
  ++destroyed;
}
int MiniRtcJoinConnection(MiniRtcPeerPtr* peer, const char* target) {
  peer->joined.push_back(target);
  return 0;
}
int MiniRtcDisconnectPeerConnection(MiniRtcPeerPtr* peer, const char* transmission,
                                    const char* remote) {
  peer->disconnected.push_back({transmission, remote});
  // The real one calls back from within.
  peer->params.on_connection_status(MiniRtcConnectionClosed, remote, std::strlen(remote),
                                    peer->params.user_data);
  return 0;
}
int MiniRtcSendReliableDataFrameToPeer(MiniRtcPeerPtr* peer, const char* data, size_t size,
                                       const char* stream, const char*, size_t) {
  if (send_result == 0) peer->sent.push_back({stream, std::string(data, size)});
  return send_result;
}
int MiniRtcSendSignalMessage(MiniRtcPeerPtr* peer, const char* message, size_t size) {
  peer->messages.emplace_back(message, size);
  return 0;
}
int MiniRtcParseSignalServerAddress(const char*, size_t, MiniRtcSignalServerAddress*) { return -1; }
MiniRtcJoinFailure MiniRtcParseJoinFailure(const char* message, size_t size) {
  const auto json = nlohmann::json::parse(message, message + size);
  const auto code = json.value("error_code", "");
  return {code == "REMOTE_UNAVAILABLE"         ? MiniRtcJoinFailureKind::RemoteUnavailable
          : code == "AUTHENTICATION_THROTTLED" ? MiniRtcJoinFailureKind::Throttled
                                               : MiniRtcJoinFailureKind::AuthenticationFailed,
          MiniRtcConnectionFailed, json.value("retry_after", 0)};
}
}

// --- The application -------------------------------------------------------

namespace {
struct Log {
  std::mutex mutex;
  std::vector<std::string> lines;
  void Add(std::string line) {
    std::lock_guard lock(mutex);
    lines.push_back(std::move(line));
  }
  std::vector<std::string> Take() {
    std::lock_guard lock(mutex);
    return std::exchange(lines, {});
  }
  SignalPeer::Events Events() {
    SignalPeer::Events events;
    events.signed_in = [this](std::string id) { Add("in " + id); };
    events.signed_out = [this](SignalPeer::SignOut why) {
      Add("out " + std::to_string(static_cast<int>(why)));
    };
    events.opened = [this](std::string remote) { Add("opened " + remote); };
    events.ended = [this](std::string remote, SignalPeer::End end, int after) {
      Add("ended " + remote + " " + std::to_string(static_cast<int>(end)) + " " +
          std::to_string(after));
    };
    events.route = [this](std::string remote, Route route) {
      Add("route " + remote + " " + std::to_string(static_cast<int>(route)));
    };
    events.data = [this](std::string remote, SignalPeer::Lane lane, std::string bytes) {
      Add("data " + remote + " " + std::to_string(static_cast<int>(lane)) + " " + bytes);
    };
    events.presence = [this](std::string id, bool online) {
      Add("presence " + id + (online ? " on" : " off"));
    };
    return events;
  }
};
using Lines = std::vector<std::string>;

struct Call {
  MiniRtcPeer& peer;
  void Signal(MiniRtcSignalStatus status, const std::string& id) {
    peer.params.on_signal_status(status, id.data(), id.size(), peer.params.user_data);
  }
  void Status(MiniRtcConnectionStatus status, const std::string& remote) {
    peer.params.on_connection_status(status, remote.data(), remote.size(), peer.params.user_data);
  }
  void Net(const std::string& own, MiniRtcTraversalMode mode, const std::string& remote,
           const char* local = "", const char* far = "", const char* relay = "") {
    MiniRtcNetTrafficStats stats{};
    std::snprintf(stats.local_endpoint, sizeof(stats.local_endpoint), "%s", local);
    std::snprintf(stats.remote_endpoint, sizeof(stats.remote_endpoint), "%s", far);
    std::snprintf(stats.relay_protocol, sizeof(stats.relay_protocol), "%s", relay);
    peer.params.on_net_status_report(own.data(), own.size(), mode, &stats, remote.data(),
                                     remote.size(), peer.params.user_data);
  }
  void Data(const std::string& remote, const std::string& stream, const std::string& bytes) {
    peer.params.on_receive_data_buffer(bytes.data(), bytes.size(), remote.data(), remote.size(),
                                       stream.data(), stream.size(), peer.params.user_data);
  }
  void Message(const std::string& json) {
    peer.params.on_signal_message(json.data(), json.size(), peer.params.user_data);
  }
};
void WaitFor(const std::atomic<int>& counter, int value) {
  for (int i = 0; i < 2000 && counter < value; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(counter == value);
}
}  // namespace

int main() {
  Log log;
  int exchanges = 0;
  char answer[64];
  {
    ClipP2pServer server;
    server.host = "server.example";
    server.port = 9099;
    server.proxy = "http://proxy.example:8080";
    server.turn_mode = MiniRtcTurnForceTcp;
    server.login = [&exchanges]() -> ClipP2pServer::Exchange {
      return [&exchanges](MiniRtcSignalExchangeStage, const char*, size_t, char*, size_t) {
        return ++exchanges, 0;
      };
    };
    Lines told;
    server.log = [&told](const std::string& text) { told.push_back(text); };
    const auto connect = MakeClipP2pPeers(server, std::make_shared<ClipP2pWorker>());

    // --- One that others call, with the official service ---
    auto listener = connect({"", true, false}, log.Events());
    WaitFor(initialized, 1);
    Call call{*current.load()};
    const auto& params = call.peer.params;
    CHECK(!params.use_cfg_file && std::string(params.signal_server_ip) == "server.example" &&
          params.signal_server_port == 9099 && call.peer.proxy == "http://proxy.example:8080");
    CHECK(params.turn_mode == MiniRtcTurnDisabled && params.enable_srtp);
    // Data and nothing else: no capture, no codec, no probing for video.
    CHECK(call.peer.data == (std::map<std::string, bool>{{"clip_control", true},
                                                         {"clipboard_link", true}}));
    CHECK(!params.hardware_acceleration && !params.on_receive_video_frame &&
          !params.on_receive_audio_buffer && params.disable_receiver_padding_probing);
    CHECK(params.on_signal_exchange && std::string(params.user_id).empty());

    CHECK(!listener->Send("C-x1", SignalPeer::Lane::Data, "too early"));
    call.Signal(MiniRtcSignalConnecting, "");
    const std::string failure =
        R"({"type":"login","status":"fail","error_code":"AUTHENTICATION_FAILED"})";
    char response[64];
    params.on_signal_exchange(MiniRtcSignalExchangeStage::IncomingMessage, failure.data(),
                              failure.size(), response, sizeof(response), params.user_data);
    CHECK(exchanges == 1);
    call.Signal(MiniRtcSignalFailed, "");
    CHECK((log.Take() == Lines{"out 2"}));
    // The report about signing in is the only one with the password.
    call.Net("200000001@secret", MiniRtcTraversalUnknown, "200000001");
    call.Signal(MiniRtcSignalConnected, "200000001");
    CHECK((log.Take() == Lines{"in 200000001@secret"}));

    // Nothing is known about a remote before negotiations begin.
    call.Data("C-x1", "clipboard_link", "stray");
    call.Net("200000001", MiniRtcTraversalP2P, "C-x1", "1.1.1.1:1", "2.2.2.2:2");
    CHECK(log.Take().empty());
    call.Status(MiniRtcConnectionConnecting, "C-x1");
    call.Status(MiniRtcConnectionGathering, "C-x1");
    call.Status(MiniRtcConnectionConnected, "C-x1");
    CHECK((log.Take() == Lines{"opened C-x1"}));

    // A direct way is one whose addresses are known, whatever the mode says.
    call.Net("200000001", MiniRtcTraversalP2P, "C-x1");
    call.Net("200000001", MiniRtcTraversalP2P, "C-x1", "1.1.1.1:1", "2.2.2.2:2");
    call.Net("200000001", MiniRtcTraversalUnknown, "C-x1", "1.1.1.1:1", "2.2.2.2:2");
    CHECK((log.Take() == Lines{"route C-x1 0", "route C-x1 1", "route C-x1 0"}));
    CHECK(listener->Send("C-x1", SignalPeer::Lane::Control, "c") &&
          listener->Send("C-x1", SignalPeer::Lane::Data, "d"));
    CHECK((call.peer.sent == std::vector<std::pair<std::string, std::string>>{
                                 {"clip_control", "c"}, {"clipboard_link", "d"}}));
    send_result = -2;
    CHECK(!listener->Send("C-x1", SignalPeer::Lane::Data, "refused"));
    send_result = 0;
    call.Data("C-x1", "clip_control", "c");
    call.Data("C-x1", "clipboard_link", "d");
    call.Data("C-x1", "mouse", "m");
    CHECK((log.Take() == Lines{"data C-x1 0 c", "data C-x1 1 d"}));

    // From the moment that a relay is seen nothing is handed to MiniRTC.
    call.Net("200000001", MiniRtcTraversalRelay, "C-x1");
    CHECK(!listener->Send("C-x1", SignalPeer::Lane::Control, "no"));
    call.Net("200000001", MiniRtcTraversalP2P, "C-x1", "1.1.1.1:1", "2.2.2.2:2", "UDP");
    CHECK(!listener->Send("C-x1", SignalPeer::Lane::Data, "no"));
    CHECK((log.Take() == Lines{"route C-x1 2", "route C-x1 2"}) && call.peer.sent.size() == 2);
    listener->Disconnect("C-x1");
    CHECK((call.peer.disconnected ==
           std::vector<std::pair<std::string, std::string>>{{"200000001", "C-x1"}}));
    CHECK((log.Take() == Lines{"ended C-x1 0 0"}));

    listener.reset();
    WaitFor(destroyed, 1);
    CHECK(log.Take().empty());

    // --- One that calls others, on a server of the user's own ---
    auto dialer = connect({"C-x12345678", false, true}, log.Events());
    WaitFor(initialized, 2);
    Call out{*current.load()};
    CHECK(out.peer.params.turn_mode == MiniRtcTurnForceTcp);
    CHECK(std::string(out.peer.params.user_id) == "C-x12345678");
    // A guest has nothing to add to the login, but hears why it is refused.
    const auto& guest = out.peer.params;
    CHECK(guest.on_signal_exchange(MiniRtcSignalExchangeStage::PrepareLogin, "{}", 2, answer,
                                   sizeof(answer), guest.user_data) == 0);
    told.clear();
    for (const auto& [code, line] : {std::pair{"GUESTS_NOT_ALLOWED", "GUESTS_NOT_ALLOWED"},
                                     std::pair{"C-x12345678 is unknown", "no code"}}) {
      const auto refusal = nlohmann::json{{"type", "login"}, {"status", "fail"}, {"error_code", code}}.dump();
      CHECK(guest.on_signal_exchange(MiniRtcSignalExchangeStage::IncomingMessage, refusal.data(),
                                     refusal.size(), answer, sizeof(answer),
                                     guest.user_data) == 0);
      out.Signal(MiniRtcSignalFailed, "");
      CHECK((log.Take() == Lines{"out 1"}));
      CHECK((std::exchange(told, {}) ==
             Lines{std::string("the server refused to sign this device in: ") + line}));
    }
    out.Signal(MiniRtcSignalFailed, "");
    CHECK((log.Take() == Lines{"out 0"}) && told.size() == 1);
    out.Net("C-x12345678", MiniRtcTraversalUnknown, "C-x12345678");
    out.Signal(MiniRtcSignalConnected, "C-x12345678");
    CHECK((log.Take() == Lines{"in C-x12345678"}));
    dialer->Watch({"200000001", "200000002"});
    CHECK(out.peer.messages.size() == 1);
    CHECK(nlohmann::json::parse(out.peer.messages[0]) ==
          nlohmann::json::parse(R"({"type":"recent_connections_presence","user_id":"C-x12345678",
                                    "devices":["200000001","200000002"],"subscribe":true})"));
    out.Message(R"({"type":"presence","devices":[{"id":"200000001","online":true},
                    {"id":"200000002","online":false},{"id":7},"odd"]})");
    out.Message(R"({"type":"presence_update","id":"200000002","online":true})");
    out.Message("not json");
    CHECK((log.Take() == Lines{"presence 200000001 on", "presence 200000002 off",
                               "presence 200000002 on"}));
    CHECK(dialer->Join("200000001@secret") && out.peer.joined == Lines{"200000001@secret"});
    out.Message(R"({"type":"user_join_transmission","status":"failed",
                    "transmission_id":"200000001","error_code":"REMOTE_UNAVAILABLE"})");
    out.Message(R"({"type":"user_join_transmission","status":"failed","retry_after":90,
                    "transmission_id":"200000001","error_code":"AUTHENTICATION_THROTTLED"})");
    CHECK((log.Take() == Lines{"ended 200000001 1 0", "ended 200000001 2 90"}));
    out.Status(MiniRtcConnectionConnecting, "200000001");
    out.Net("C-x12345678", MiniRtcTraversalRelay, "200000001");
    CHECK(dialer->Send("200000001", SignalPeer::Lane::Data, "over the relay"));
    dialer->Disconnect("200000001");
    CHECK((out.peer.disconnected ==
           std::vector<std::pair<std::string, std::string>>{{"200000001", "200000001"}}));
    log.Take();

    // Given up before it was even made.
    connect({"C-x1", false, false}, log.Events()).reset();
    dialer.reset();
  }  // Waits for the worker.
  CHECK(destroyed == 3 && !current && log.Take().empty());
  std::cout << "clip p2p peer tests passed\n";
}

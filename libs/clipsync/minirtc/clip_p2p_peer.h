#ifndef CROSSDESK_CLIPSYNC_MINIRTC_CLIP_P2P_PEER_H_
#define CROSSDESK_CLIPSYNC_MINIRTC_CLIP_P2P_PEER_H_

#include <functional>
#include <memory>
#include <string>

#include "clipsync/clip_p2p.h"
#include "minirtc.h"

namespace crossdesk {

// Runs what may block for seconds: creating a MiniRTC peer, and ending one. Its
// owner waits in the destructor until every peer is gone.
class ClipP2pWorker {
 public:
  ClipP2pWorker();
  ~ClipP2pWorker();
  void Post(std::function<void()> task);

 private:
  struct State;
  std::unique_ptr<State> state_;
};

struct ClipP2pServer {
  // See MiniRtcOnSignalExchange. One of these belongs to one sign-in.
  using Exchange = std::function<int(MiniRtcSignalExchangeStage stage, const char* message,
                                     size_t size, char* response, size_t capacity)>;
  std::string host;
  int port = 0;
  std::string proxy, log_directory;
  MiniRtcTurnMode turn_mode = MiniRtcTurnAutoUdpTcp;  // Only where relays may be used.
  std::function<Exchange()> login;  // For listeners. Guests need no proof.
  // Why signing in did not work, without any name or address. From any thread.
  std::function<void(const std::string&)> log;
};

// How the devices that use this server call it, or empty if the address is
// invalid. All platforms must come to the same name.
std::string ClipP2pServerName(const std::string& host, int port);

// MiniRTC peers with two data streams and nothing else. They know nothing about
// remote control sessions, and no such session knows about them. Not among the
// sources of clipsync itself, which is also built where there is no MiniRTC.
clipsync::SignalPeerFactory MakeClipP2pPeers(ClipP2pServer server,
                                             std::shared_ptr<ClipP2pWorker> worker);

}  // namespace crossdesk

#endif

#ifndef CROSSDESK_GUI_FEATURES_CLIPBOARD_CLIP_P2P_CONTROLLER_H_
#define CROSSDESK_GUI_FEATURES_CLIPBOARD_CLIP_P2P_CONTROLLER_H_

#include <filesystem>
#include <memory>

#include "clipsync/clip_service.h"

namespace crossdesk {

class GuiRuntime;
struct ClipSyncOptions;

// Decides whether clipboards also travel between networks, through which
// signaling server the devices find each other, and how fast. The connections
// are apart from remote control: they do not show up among its sessions, start
// no capture, lock no screen and keep no computer awake.
//
// UI thread only.
class ClipP2pController {
 public:
  // Names and keys for signing in are kept in this folder.
  ClipP2pController(GuiRuntime& owner, std::filesystem::path folder);
  // The service must be gone by then. Waits until this device has signed off,
  // which may take a moment.
  ~ClipP2pController();

  // Often. Follows the settings, the server in use and remote control sessions.
  void Update(clipsync::ClipService& service, const ClipSyncOptions& options,
              bool official_allowed);
  // The next Update() comes with another service.
  void ServiceStopped();

  // Whether the switch does anything with the server that is in use.
  // `official_allowed`: the account may use the official service and its relay,
  // see MayUseOfficialRelay().
  static bool Available(GuiRuntime& owner, const ClipSyncOptions& options, bool official_allowed);

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace crossdesk

#endif

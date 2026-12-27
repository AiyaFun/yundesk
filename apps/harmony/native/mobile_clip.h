#ifndef CROSSDESK_HARMONY_MOBILE_CLIP_H_
#define CROSSDESK_HARMONY_MOBILE_CLIP_H_

#include <string>

namespace crossdesk::harmony {
// Texts between this phone and paired computers on the local network, while the
// app is open. There is no account here, so every device has to be paired, and
// nothing received goes to the system clipboard by itself.
//
// Commands are JSON with an "op":
//   start {seed, folder, name}, stop, background, foreground
//   send {text}, pairing {open}, pair {target, nearby}, confirm {same}, unpair {key}
// `target` is the instance of a nearby device, or an address with or without port.
__attribute__((visibility("default"))) void MobileClipCommand(const std::string& json);
// What the page shows, or nothing if it has not changed since the last call.
__attribute__((visibility("default"))) std::string MobileClipPoll();
}  // namespace crossdesk::harmony

#endif

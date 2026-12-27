#ifndef CROSSDESK_IOS_DEVICE_IDENTITY_H_
#define CROSSDESK_IOS_DEVICE_IDENTITY_H_

#include <memory>

#include "../../../libs/controller/include/mobile_device_trust.h"

// The signing identity of this installation, from its one Keychain item. Shared
// by remote control, device pairing and the clipboard. Throws std::runtime_error
// when it is unavailable; a damaged one is never replaced.
//
// Only the app creates it. Its extensions read the same item through the
// keychain group that they have in common, and do without it otherwise.
std::unique_ptr<crossdesk::mobile_controller::DeviceTrustIdentity> LoadDeviceTrustIdentity(
    bool create = true);

#endif

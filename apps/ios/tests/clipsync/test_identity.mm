// Stands in for the Keychain: every process has an identity of its own.
#import <Foundation/Foundation.h>

#include <stdexcept>
#include <string>

#import "../../ClipSync/DeviceIdentity.h"

using crossdesk::mobile_controller::DeviceTrustIdentity;

std::unique_ptr<DeviceTrustIdentity> LoadDeviceTrustIdentity(bool create) {
  static std::string seed;
  if (seed.empty() && !create) throw std::runtime_error("no identity");
  if (seed.empty()) seed = DeviceTrustIdentity::GeneratePrivateKey();
  return std::make_unique<DeviceTrustIdentity>(seed);
}

#import "DeviceIdentity.h"

#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include <mutex>
#include <stdexcept>
#include <string>

using crossdesk::mobile_controller::DeviceTrustIdentity;

std::unique_ptr<DeviceTrustIdentity> LoadDeviceTrustIdentity(bool create) {
  // Pairing export and all bridges share one installation-wide Keychain item.
  static std::mutex mutex;
  std::lock_guard<std::mutex> lock(mutex);
  NSDictionary *query = @{
    (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService: @"cn.crossdesk.mobile.device-trust",
    (__bridge id)kSecAttrAccount: @"v1",
    (__bridge id)kSecAttrSynchronizable: @NO,
  };
  for (int attempt = 0; attempt < 2; ++attempt) {
    NSMutableDictionary *read = [query mutableCopy];
    read[(__bridge id)kSecReturnData] = @YES;
    read[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitOne;
    CFTypeRef result = nullptr;
    OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)read, &result);
    id object = CFBridgingRelease(result);
    std::string seed;
    struct Clean { std::string& value; ~Clean() { DeviceTrustIdentity::ClearSecret(value); } } clean{seed};
    if (status == errSecSuccess && [object isKindOfClass:NSData.class]) {
      NSData *data = object;
      seed.assign(static_cast<const char *>(data.bytes), data.length);
    } else if (create && status == errSecItemNotFound &&
        ![NSUserDefaults.standardUserDefaults boolForKey:@"CrossDeskDeviceTrustInitialized.v1"]) {
      seed = DeviceTrustIdentity::GeneratePrivateKey();
      NSMutableDictionary *item = [query mutableCopy];
      item[(__bridge id)kSecValueData] = [NSData dataWithBytes:seed.data() length:seed.size()];
      item[(__bridge id)kSecAttrAccessible] = (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
      status = SecItemAdd((__bridge CFDictionaryRef)item, nullptr);
      if (status == errSecDuplicateItem) continue;
      if (status != errSecSuccess) throw std::runtime_error("Device signing identity save failed");
    } else {
      throw std::runtime_error("Device signing identity unavailable");
    }
    auto identity = std::make_unique<DeviceTrustIdentity>(seed);
    if (create) [NSUserDefaults.standardUserDefaults setBool:YES forKey:@"CrossDeskDeviceTrustInitialized.v1"];
    return identity;
  }
  throw std::runtime_error("Device signing identity unavailable");
}

#include "phone_screen_fit.h"

#include <cmath>
#include <iostream>

using crossdesk::PhoneScreenFit;

namespace {
int failures = 0;
void Expect(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAILED: " << message << "\n";
  ++failures;
}
}  // namespace

int main() {
  struct Device { int width, height; bool tablet; };
  for (const auto& device : {Device{393, 790, false}, {440, 894, false}, {360, 800, false},
                             {360, 640, false}, {852, 393, false}, {1024, 1366, true},
                             {1366, 1024, true}, {500, 520, false}, {300, 890, false}}) {
    const auto fit = PhoneScreenFit::Make(device.width, device.height, device.tablet);
    Expect(fit.has_value(), "a common device has a fit");
    if (!fit) continue;
    const auto limit = PhoneScreenFit::MaxPixels(fit->portrait);
    const double wanted = double(device.height) / device.width;
    for (const auto& size : fit->sizes) {
      Expect(std::abs(double(size.height) / size.width / wanted - 1) < 0.005,
             "every size keeps the proportions of the device");
      Expect(size.width % 2 == 0 && size.height % 2 == 0, "sizes are even");
      Expect(size.width * 2 <= limit.width && size.height * 2 <= limit.height,
             "sizes fit the pixel limit");
      Expect(std::min(size.width, size.height) >= PhoneScreenFit::kMinShortSide &&
                 std::max(size.width, size.height) >= PhoneScreenFit::kMinLongSide,
             "sizes stay large enough for a 2x mode");
    }
    Expect(fit->sizes.front().width > fit->Base().width, "the widest size comes first");
  }
  const auto phone = PhoneScreenFit::Make(393, 790, false);
  Expect(phone && phone->Base().width == 540, "portrait phones use the readable base width");
  Expect(phone->Holding(100, 100, 0, 30) == phone->Base(), "small windows keep the base size");
  const auto held = phone->Holding(700, 500, 0, 30);
  Expect(held.width >= 700 && held.width < 712, "a wide window selects the closest step");
  Expect(phone->Holding(5000, 500, 0, 30) == phone->sizes.front(),
         "an oversized window gets the largest size");
  Expect(phone == PhoneScreenFit::Make(393, 790, false) &&
             !(phone == PhoneScreenFit::Make(790, 393, false)),
         "fits compare by orientation and sizes");
  Expect(!PhoneScreenFit::Make(0, 790, false) && !PhoneScreenFit::Make(100, 300, false) &&
             !PhoneScreenFit::Make(5000, 5000, false) && !PhoneScreenFit::Make(200, 900, false),
         "sizes out of range are refused");
  if (!failures) std::cout << "phone screen fit tests passed\n";
  return failures != 0;
}

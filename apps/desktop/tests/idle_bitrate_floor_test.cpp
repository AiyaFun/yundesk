#include <iostream>
#include <memory>

#include "aimd_rate_control.h"
#include "log.h"
#include "spdlog/sinks/null_sink.h"

namespace minirtc {
std::shared_ptr<spdlog::logger> get_logger() {
  static const auto logger = std::make_shared<spdlog::logger>(
      "test", std::make_shared<spdlog::sinks::null_sink_mt>());
  return logger;
}
}  // namespace minirtc

namespace {
using namespace minirtc::webrtc;

int failures = 0;
void Expect(bool ok, const char* name, DataRate rate) {
  if (ok) return;
  std::cerr << "FAIL: " << name << " (" << rate.kbps() << " kbps)\n";
  ++failures;
}

// One short delay spike keeps the detector in overuse for several feedbacks.
DataRate Spike(int start_kbps, int acked_kbps, bool alr, int feedbacks) {
  AimdRateControl control(/*send_side=*/true);
  auto now = Timestamp::Millis(100'000);
  control.SetRtt(TimeDelta::Millis(20));
  control.SetEstimate(DataRate::KilobitsPerSec(start_kbps), now);
  control.SetInApplicationLimitedRegion(alr);
  now += TimeDelta::Seconds(5);
  for (int i = 0; i < feedbacks; ++i, now += TimeDelta::Millis(50))
    control.Update(RateControlInput(minirtc::BandwidthUsage::kBwOverusing,
                                    DataRate::KilobitsPerSec(acked_kbps)), now);
  return control.LatestEstimate();
}
}  // namespace

int main() {
  const auto idle = Spike(19'000, 300, /*alr=*/true, 6);
  Expect(idle >= DataRate::KilobitsPerSec(1500), "idle desktop keeps a usable rate", idle);
  Expect(idle < DataRate::KilobitsPerSec(19'000), "idle desktop still backs off", idle);
  const auto weak = Spike(600, 100, /*alr=*/true, 6);
  Expect(weak <= DataRate::KilobitsPerSec(600), "the floor never raises a weak link", weak);
  // Light content which does not fit the link keeps the detector in overuse.
  const auto overloaded = Spike(1'200, 400, /*alr=*/true, 20);
  Expect(overloaded <= DataRate::KilobitsPerSec(400), "persistent overuse is followed", overloaded);
  // A saturated sender on a link that really shrank must converge quickly.
  const auto congested = Spike(12'000, 1'000, /*alr=*/false, 8);
  Expect(congested <= DataRate::KilobitsPerSec(1'000), "real congestion is followed", congested);
  if (!failures) std::cout << "idle bitrate floor: PASS\n";
  return failures;
}

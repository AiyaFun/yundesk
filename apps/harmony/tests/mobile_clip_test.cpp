// The phone's bridge against a computer, both on this machine.
#include <openssl/evp.h>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <random>
#include <string>
#include <thread>

#include "clipsync/clip_service.h"
#include "mobile_clip.h"
#include "mobile_device_trust.h"

using namespace crossdesk::clipsync;
using namespace crossdesk::harmony;
using crossdesk::mobile_controller::DeviceTrustIdentity;
using Json = nlohmann::json;

#define CHECK(condition)                                                        \
  do {                                                                          \
    if (!(condition)) {                                                         \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition << std::endl; \
      std::_Exit(1);                                                            \
    }                                                                           \
  } while (0)

namespace {
struct Computer : ClipObserver {
  std::mutex mutex;
  std::string text;
  PairingStatus pairing;
  std::unique_ptr<ClipService> service;
  void Apply(const Item& item, const Contents& contents) override {
    if (contents.bytes) {
      std::lock_guard lock(mutex);
      text = *contents.bytes;
    }
    service->Applied(item.id, true);
  }
  std::string Text() {
    std::lock_guard lock(mutex);
    return text;
  }
  void PairingChanged(const PairingStatus& status) override {
    std::lock_guard lock(mutex);
    pairing = status;
  }
  void ItemArrived(const Item&, const std::string&, bool) override {}
  void TransferChanged(const Transfer&) override {}
  void DevicesChanged(const std::vector<DeviceStatus>&) override {}
  void DeviceJoined(const Device&) override {}
  void DeviceKeyChanged(const Device&) override {}
  void FilesSkipped(size_t) override {}
};
Json phone;
void Send(const Json& command) { MobileClipCommand(command.dump()); }
template <typename Done>
void Wait(Done done, int line) {
  for (int i = 0; i < 1500; ++i) {
    if (const auto text = MobileClipPoll(); !text.empty()) phone = Json::parse(text);
    if (done()) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  std::cerr << "timed out in line " << line << ": " << phone << std::endl;
  std::_Exit(1);
}
#define WAIT(condition) Wait([&] { return condition; }, __LINE__)
}  // namespace

int main(int argc, char** argv) {
  CHECK(argc == 2);
  const std::filesystem::path folder = argv[1];
  MobileClipCommand("not json");
  Send({{"op", "send"}, {"text", "too early"}});
  CHECK(MobileClipPoll().empty());

  Computer mac;
  const DeviceTrustIdentity identity(DeviceTrustIdentity::GeneratePrivateKey());
  ClipService::Options options;
  options.signer = {identity.PublicKey(), [&](std::string_view text) { return identity.Sign(text); }};
  options.self.name = "Mac";
  options.self.platform = "macos";
  options.settings.inbox = folder / "mac";
  // Below the ports that systems hand out to outgoing connections.
  options.port = 20000 + std::random_device{}() % 10000;
  const auto address = "127.0.0.1:" + std::to_string(options.port);
  options.discover = false;
  mac.service = std::make_unique<ClipService>(std::move(options), mac);

  const auto seed = DeviceTrustIdentity::GeneratePrivateKey();
  const Json start = {{"op", "start"}, {"seed", seed}, {"folder", (folder / "phone").string()}, {"name", "Phone"}};
  Send(start);
  WAIT(phone.value("running", false));
  mac.service->SetPairingOpen(true);
  Send({{"op", "pairing"}, {"open", true}});
  WAIT(phone["pairing"]["open"] == true);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  Send({{"op", "pair"}, {"target", address}});
  WAIT(phone["pairing"]["digits"].get<std::string>().size() == 6);
  CHECK(phone["pairing"]["peer"] == "Mac");
  {
    std::lock_guard lock(mac.mutex);
    CHECK(phone["pairing"]["digits"] == mac.pairing.digits);
  }
  Send({{"op", "confirm"}, {"same", true}});
  mac.service->ConfirmPairing(true);
  const auto linked = [] { return phone["devices"].size() == 1 && phone["devices"][0]["linked"] == true; };
  WAIT(linked());

  Send({{"op", "send"}, {"text", "从手机发出"}});
  WAIT(phone["sent"] == 1 && mac.Text() == "从手机发出");
  mac.service->CopiedText("from the Mac");
  WAIT(phone["items"].size() == 1 && phone["items"][0]["ready"] == true);
  CHECK(phone["items"][0]["text"] == "from the Mac" && phone["items"][0]["device"] == "Mac");
  // Only texts.
  mac.service->CopiedImage("not really a picture", "image/png", {}, Source::Copy);
  mac.service->CopiedText("second");
  WAIT(phone["items"].size() == 2 && phone["items"][0]["text"] == "second");

  Send({{"op", "background"}});
  WAIT(!linked());
  mac.service->CopiedText("while away");
  Send({{"op", "foreground"}});
  WAIT(linked() && phone["items"][0]["text"] == "while away" && phone["items"][0]["ready"] == true);

  // The pairing survives a restart, and ends when it is undone.
  Send({{"op", "stop"}});
  WAIT(phone["running"] == false && phone["items"].empty());
  Send(start);
  WAIT(linked());
  Send({{"op", "unpair"}, {"key", phone["devices"][0]["key"]}});
  WAIT(phone["devices"].empty());
  Send({{"op", "stop"}});
  mac.service->Stop();
  std::cout << "mobile clipboard tests passed" << std::endl;
}

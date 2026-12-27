#include "mobile_clip.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>

#include "clipsync/clip_service.h"
#include "clipsync/tls_transport.h"
#include "mobile_device_trust.h"
#include "private_file.h"

namespace crossdesk::harmony {
namespace {
using namespace clipsync;
using mobile_controller::DeviceTrustIdentity;
using Json = nlohmann::json;
constexpr size_t kMaxItems = 20;

// The engine calls from its own thread; the page asks for the result.
class Clip : public ClipObserver {
 public:
  void Command(const Json& command) {
    const auto op = command.at("op").get<std::string>();
    if (op == "start") return Start(command);
    if (op == "stop") return Stop();
    if (!service_) return;
    if (op == "background") service_->EnterBackground();
    if (op == "foreground") {
      service_->LeaveBackground();
      service_->Retry();
    }
    if (op == "send") service_->CopiedText(command.at("text").get<std::string>());
    if (op == "pairing") service_->SetPairingOpen(command.at("open").get<bool>());
    if (op == "confirm") service_->ConfirmPairing(command.at("same").get<bool>());
    if (op == "unpair") service_->Unpair(command.at("key").get<std::string>());
    if (op == "pair") {
      const auto target = command.at("target").get<std::string>();
      std::string address;
      unsigned port = 0, other = 0;
      // The ID of a nearby device could be read as a host name.
      if (command.value("nearby", false) || !ParseEndpoint(target, address, port) ||
          !ParseEndpoint(target, address, other, 1))
        return service_->PairWith(target);
      // Without a port, it may be any that the other device has chosen. Also
      // remembered, because it will not be discovered later either.
      for (unsigned i = 0; i < (port == other ? 1 : TlsNetwork::kPorts); ++i) {
        const auto endpoint = FormatEndpoint(address, port + i);
        service_->AddAddress(endpoint);
        service_->PairWith(endpoint);
      }
    }
  }
  std::string Poll() {
    std::lock_guard lock(mutex_);
    if (!std::exchange(changed_, false)) return {};
    return state_.dump(-1, ' ', false, Json::error_handler_t::replace);
  }

  void Apply(const Item& item, const Contents& contents) override {
    Keep(item, contents);
    service_->Applied(item.id, true);
  }
  void Received(const Item& item, const Contents& contents) override { Keep(item, contents); }
  void ItemArrived(const Item& item, const std::string& device, bool fetching) override {
    Edit([&](Json& state) {
      auto& items = state["items"];
      items.insert(items.begin(), Json{{"id", item.id}, {"device", device},
                                       {"text", item.preview.text}, {"ready", false}});
      if (items.size() > kMaxItems) items.erase(items.size() - 1);
    });
    // Copied a while ago. A text is small enough to have it here anyway.
    if (!fetching) service_->Fetch(item.id);
  }
  void DevicesChanged(const std::vector<DeviceStatus>& devices) override {
    auto rows = Json::array();
    for (const auto& device : devices)
      rows.push_back({{"key", device.device.key}, {"name", device.device.name},
                      {"linked", device.state == DeviceStatus::State::Linked}});
    Edit([&](Json& state) { state["devices"] = std::move(rows); });
  }
  void PairingChanged(const PairingStatus& status) override {
    auto nearby = Json::array();
    for (const auto& candidate : status.nearby)
      nearby.push_back({{"instance", candidate.instance}, {"name", candidate.name}});
    Edit([&](Json& state) {
      state["pairing"] = {{"open", status.open}, {"nearby", std::move(nearby)},
                          {"peer", status.peer_name}, {"digits", status.digits},
                          {"confirmed", status.confirmed}};
    });
  }
  void DeliveryChanged(const Delivery& delivery) override {
    if (delivery.completed) Edit([](Json& state) { state["sent"] = state["sent"].get<int>() + 1; });
  }
  void TransferChanged(const Transfer&) override {}
  void DeviceJoined(const Device&) override {}
  void DeviceKeyChanged(const Device&) override {}
  void FilesSkipped(size_t) override {}

 private:
  static Json Empty(bool running) {
    return {{"running", running}, {"devices", Json::array()}, {"items", Json::array()}, {"sent", 0},
            {"pairing", {{"open", false}, {"nearby", Json::array()}, {"peer", ""}, {"digits", ""},
                         {"confirmed", false}}}};
  }
  template <typename Change>
  void Edit(Change change) {
    std::lock_guard lock(mutex_);
    change(state_);
    changed_ = true;
  }
  void Keep(const Item& item, const Contents& contents) {
    if (!contents.bytes) return;
    Edit([&](Json& state) {
      for (auto& row : state["items"])
        if (row["id"] == item.id) {
          row["text"] = *contents.bytes;
          row["ready"] = true;
        }
    });
  }

  void Start(const Json& command) {
    if (service_) return;
    auto seed = command.at("seed").get<std::string>();
    auto identity = std::make_shared<DeviceTrustIdentity>(seed);
    DeviceTrustIdentity::ClearSecret(seed);
    const std::filesystem::path folder = command.at("folder").get<std::string>();
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    private_file::EnsureDirectory(folder);
    const auto devices = folder / "devices.json";
    ClipService::Options options;
    options.signer = {identity->PublicKey(),
                      [identity](std::string_view text) { return identity->Sign(text); }};
    options.self.name = command.at("name").get<std::string>();
    options.self.platform = "harmony";
    for (const auto kind : {Kind::Image, Kind::Files})
      options.settings.send[static_cast<int>(kind)] = options.settings.receive[static_cast<int>(kind)] = false;
    options.settings.memory = 64ull << 20;
    options.settings.inbox = folder / "inbox";
    if (std::filesystem::exists(devices, ec)) options.saved_roster = private_file::Read(devices);
    options.save_roster = [devices](const std::string& text) {
      try {
        private_file::Write(devices, text);
      } catch (const std::exception&) {
        // The pairing lasts until the app is closed.
      }
    };
    Edit([](Json& state) { state = Empty(true); });
    service_ = std::make_unique<ClipService>(std::move(options), *this);
  }
  void Stop() {
    if (service_) service_->Stop();
    service_.reset();
    Edit([](Json& state) { state = Empty(false); });
  }

  std::unique_ptr<ClipService> service_;  // Only the page's thread replaces it.
  std::mutex mutex_;
  Json state_ = Empty(false);
  bool changed_ = false;
};
Clip& Instance() {
  static Clip clip;
  return clip;
}
}  // namespace

void MobileClipCommand(const std::string& json) {
  try {
    Instance().Command(Json::parse(json));
  } catch (const std::exception&) {
    // A malformed command, or an identity that is unavailable: nothing starts.
  }
}
std::string MobileClipPoll() { return Instance().Poll(); }
}  // namespace crossdesk::harmony

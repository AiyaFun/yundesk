#include "features/clipboard/clip_p2p_controller.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "clip_p2p_peer.h"
#include "clipsync/clip_p2p.h"
#include "features/clipboard/clip_sync_controller.h"
#include "official_service.h"
#include "private_file.h"
#include "rd_log.h"
#include "runtime/device_login.h"
#include "runtime/gui_runtime.h"
#include "runtime/trusted_devices.h"

namespace crossdesk {
namespace {
// Bytes per second for all devices together. Remote control needs the line more.
constexpr uint64_t kSpeed = 4'000'000, kSpeedDuringSession = 1'000'000;

// The server that this device signs in to, as GuiRuntime chooses it.
std::pair<std::string, int> Server(const ConfigCenter& config) {
  if (config.IsSelfHosted()) return {config.GetSignalServerHost(), config.GetSignalServerPort()};
  return {config.GetDefaultServerHost(), config.GetDefaultSignalServerPort()};
}
}  // namespace

struct ClipP2pController::State {
  // The listener's names, one for each server. Read here, written by the service.
  struct Names {
    std::mutex mutex;
    std::filesystem::path file;
    std::set<std::string> main;  // Numbers of this computer for remote control.

    std::string Load(const std::string& server) {
      std::lock_guard lock(mutex);
      return Read().value(server, std::string{});
    }
    void Save(const std::string& server, const std::string& name) {
      std::lock_guard lock(mutex);
      auto names = Read();
      if (name.empty()) names.erase(server);
      else names[server] = name;
      try {
        private_file::Write(file, names.dump(2));
      } catch (const std::exception& error) {
        LOG_ERROR("Cannot save the clipboard sync sign-in: {}", error.what());
      }
    }
    bool IsMain(const std::string& id) {
      std::lock_guard lock(mutex);
      return main.count(id) != 0;
    }

   private:
    nlohmann::json Read() const {
      try {
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) {
          auto names = nlohmann::json::parse(private_file::Read(file), nullptr, false);
          if (names.is_object()) return names;
        }
      } catch (const std::exception& error) {
        LOG_ERROR("Cannot read the clipboard sync sign-in: {}", error.what());
      }
      return nlohmann::json::object();
    }
  };

  GuiRuntime& owner;
  const std::filesystem::path folder;
  // A key of its own for signing in. To the server this is another computer, so
  // it cannot get in the way of the number for remote control.
  std::shared_ptr<const TrustedDevices> login_key;
  std::shared_ptr<Names> names = std::make_shared<Names>();
  std::shared_ptr<std::atomic<uint64_t>> speed = std::make_shared<std::atomic<uint64_t>>(kSpeed);
  std::shared_ptr<ClipP2pWorker> worker;
  nlohmann::json used;  // The settings of the running carrier, or null.
  bool official_allowed = false;
  std::chrono::steady_clock::time_point next{};

  State(GuiRuntime& o, std::filesystem::path f) : owner(o), folder(std::move(f)) {
    names->file = folder / "meeting.json";
  }

  std::unique_ptr<clipsync::Carrier> Make(const std::string& host, int port,
                                          const std::string& name, bool relay) {
    if (!login_key) {
      std::error_code ec;
      std::filesystem::create_directories(folder, ec);
      private_file::EnsureDirectory(folder);
      login_key = std::make_shared<const TrustedDevices>(folder / "sign-in", folder / "sign-in-cache");
    }
    if (!worker) worker = std::make_shared<ClipP2pWorker>();
    const auto& config = *owner.config_center_;
    ClipP2pServer server;
    server.host = host;
    server.port = port;
    server.proxy = config.GetSignalingProxy();
    server.log_directory = owner.dll_log_path_;
    server.log = [](const std::string& text) { LOG_WARN("Clipboard sync: {}", text); };
    server.turn_mode = static_cast<MiniRtcTurnMode>(config.GetTurnMode());
    server.login = [key = login_key]() -> ClipP2pServer::Exchange {
      return [key, login = std::make_shared<DeviceLogin>()](
                 MiniRtcSignalExchangeStage stage, const char* message, size_t size,
                 char* response, size_t capacity) {
        if (stage == MiniRtcSignalExchangeStage::IncomingMessage && !login->Pending()) return 0;
        return login->Exchange(stage, nlohmann::json::parse(message, message + size), key.get(),
                               response, capacity);
      };
    };
    clipsync::P2pNetwork::Options options;
    options.server = name;
    options.relay_allowed = relay;
    // The exception for one account does not extend to those it is paired with.
    options.own_only = relay && IsOfficialServiceHost(host);
    options.connect = MakeClipP2pPeers(std::move(server), worker);
    options.identity = std::make_shared<clipsync::AssignedIdentity>(
        names->Load(name),
        [names = names, name](const std::string& address) { names->Save(name, address); },
        [names = names](const std::string& id) { return names->IsMain(id); });
    options.speed = speed;
    return std::make_unique<clipsync::P2pNetwork>(std::move(options));
  }
};

ClipP2pController::ClipP2pController(GuiRuntime& owner, std::filesystem::path folder)
    : state_(std::make_unique<State>(owner, std::move(folder))) {}
ClipP2pController::~ClipP2pController() = default;

bool ClipP2pController::Available(GuiRuntime& owner, const ClipSyncOptions& options,
                                  bool official_allowed) {
  return options.official_sign_in || official_allowed ||
         !IsOfficialServiceHost(Server(*owner.config_center_).first);
}

void ClipP2pController::ServiceStopped() {
  state_->used = nullptr;
  state_->next = {};
}

void ClipP2pController::Update(clipsync::ClipService& service, const ClipSyncOptions& options,
                               bool official_allowed) {
  auto& s = *state_;
  auto& owner = s.owner;
  const auto now = std::chrono::steady_clock::now();
  // Signing out ends the connections at once.
  if (now < s.next && official_allowed == s.official_allowed) return;
  s.official_allowed = official_allowed;
  s.next = now + std::chrono::seconds(1);

  const auto& config = *owner.config_center_;
  const auto [host, port] = Server(config);
  // This device signs in for remote control first. Its number has to be known,
  // so that it is never used here.
  const std::string number = owner.client_id_;
  const bool relay = official_allowed || !IsOfficialServiceHost(host);
  nlohmann::json wanted;
  if (options.other_networks && !host.empty() && port > 0 && !number.empty() &&
      owner.IdConnectionsAllowed() && config.HasValidSignalingProxy() &&
      Available(owner, options, official_allowed))
    wanted = {host, port, config.GetSignalingProxy(), config.GetTurnMode(), relay};
  if (!wanted.is_null()) {
    std::lock_guard lock(s.names->mutex);
    s.names->main.insert(number);
    const std::string self_hosted = owner.self_hosted_id_;
    s.names->main.insert(self_hosted.substr(0, self_hosted.find('@')));
  }
  s.speed->store(owner.HasActiveSession() ? kSpeedDuringSession : kSpeed);
  if (wanted == s.used) return;
  s.used = wanted;
  if (wanted.is_null()) {
    LOG_INFO("Clipboard sync stays on the local network");
    return service.SetCarrier(nullptr);
  }
  const auto name = ClipP2pServerName(host, port);
  try {
    if (name.empty()) throw std::runtime_error("invalid signaling address");
    service.SetCarrier(s.Make(host, port, name, relay));
    LOG_INFO("Clipboard sync also reaches other networks, relays {}",
             relay ? "allowed" : "excluded");
  } catch (const std::exception& error) {
    LOG_ERROR("Clipboard sync cannot reach other networks: {}", error.what());
    service.SetCarrier(nullptr);
  }
}

}  // namespace crossdesk

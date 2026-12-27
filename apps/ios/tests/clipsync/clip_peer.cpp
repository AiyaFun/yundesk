// A computer for the tests: the engine as the desktop uses it, driven by lines
// on standard input and reporting on standard output.
//
//   clip_peer <port> <folder>
//
//   key                 -> key <public key>
//   own <key>           the phone is signed in to the same account
//   signout
//   pair | same | different
//   text <text> | image <file> | files <file>
//   old <text>          a text that was copied eleven minutes ago
//   fetch <item>        asks for contents that are not fetched by themselves
//   quit
//
// Also useful by hand, to try the app in the simulator against this Mac.
#include <openssl/evp.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>

#include "clipsync/clip_service.h"
#include "clipsync/tls_transport.h"

using namespace crossdesk::clipsync;

namespace {
Signer NewSigner() {
  std::shared_ptr<EVP_PKEY> key(EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519"), EVP_PKEY_free);
  std::string raw(32, '\0');
  size_t size = raw.size();
  EVP_PKEY_get_raw_public_key(key.get(), reinterpret_cast<unsigned char*>(raw.data()), &size);
  return {Hex(raw), [key](std::string_view text) {
            std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(),
                                                                            EVP_MD_CTX_free);
            std::string signature(64, '\0');
            size_t length = signature.size();
            EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, key.get());
            EVP_DigestSign(context.get(), reinterpret_cast<unsigned char*>(signature.data()),
                           &length, reinterpret_cast<const unsigned char*>(text.data()),
                           text.size());
            return Hex(signature);
          }};
}
std::string Slurp(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), {}};
}

class Peer : public ClipObserver {
 public:
  std::unique_ptr<ClipService> service;

  void Say(const std::string& line) {
    std::lock_guard lock(mutex_);
    std::cout << line << std::endl;
  }
  void Apply(const Item& item, const Contents& contents) override {
    if (contents.bytes)
      Say((item.kind == Kind::Image ? "image " : "text ") + item.mime + " " +
          (item.kind == Kind::Image ? Sha256Hex(*contents.bytes) : *contents.bytes));
    for (const auto& file : contents.files)
      Say("file " + file.filename().string() + " " + Sha256Hex(Slurp(file.string())));
    service->Applied(item.id, true);
  }
  void ItemArrived(const Item& item, const std::string& device, bool fetching) override {
    Say("arrived " + item.id + " " + device + (fetching ? " fetching" : " waiting"));
  }
  void TransferChanged(const Transfer&) override {}
  void DevicesChanged(const std::vector<DeviceStatus>& devices) override {
    std::string line = "devices";
    for (const auto& device : devices)
      line += " " + device.device.platform + ":" + std::to_string(static_cast<int>(device.state));
    Say(line);
  }
  void PairingChanged(const PairingStatus& status) override {
    Say("pairing " + std::to_string(status.open) + " " + status.digits + " " + status.peer_name);
  }
  void DeviceJoined(const Device&) override {}
  void DeviceKeyChanged(const Device&) override {}
  void FilesSkipped(size_t) override {}
  void DeliveryChanged(const Delivery& delivery) override {
    if (delivery.completed) Say("delivered " + std::to_string(delivery.total));
  }

 private:
  std::mutex mutex_;
};
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return 64;
  Peer peer;
  ClipService::Options options;
  options.signer = NewSigner();
  const auto key = options.signer.public_key;
  options.self.name = "Test Mac";
  options.self.platform = "macos";
  options.settings.inbox = std::filesystem::path(argv[2]) / "inbox";
  options.settings.reserve = 0;
  options.port = static_cast<unsigned>(std::stoul(argv[1]));
  options.discover = false;
  peer.service = std::make_unique<ClipService>(std::move(options), peer);
  auto& service = *peer.service;
  for (std::string line; std::getline(std::cin, line);) {
    const auto space = line.find(' ');
    const auto word = line.substr(0, space);
    const auto rest = space == std::string::npos ? std::string{} : line.substr(space + 1);
    if (word == "key") peer.Say("key " + key);
    if (word == "own") service.SetAccountDevices({{"phone", rest, "Test Phone", "ios"}});
    if (word == "signout") service.SignOut();
    if (word == "pair") service.SetPairingOpen(true);
    if (word == "same" || word == "different") service.ConfirmPairing(word == "same");
    if (word == "text") service.CopiedText(rest);
    if (word == "old")
      service.CopiedText(rest, {}, std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch()).count() - 11 * 60 * 1000);
    if (word == "image") service.CopiedImage(Slurp(rest), "image/png", {}, Source::Copy);
    if (word == "files") service.CopiedFiles({rest}, {}, Source::Copy);
    if (word == "fetch") service.Fetch(rest);
    if (word == "quit") break;
  }
  service.Stop();
}

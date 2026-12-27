// Whole services on this computer, joined over TLS on the loopback interface.
#include "clipsync/clip_service.h"

#include <openssl/evp.h>

#include <asio/post.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "../src/clip_mdns.h"
#include "clipsync/clip_files.h"
#include "clipsync/tls_transport.h"

using namespace crossdesk::clipsync;
namespace fs = std::filesystem;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition << std::endl; \
      std::_Exit(1);                                                           \
    }                                                                          \
  } while (0)

namespace {

// Others may run this test at the same time, and a service whose port is taken
// moves to the next one. Below the range that systems hand out by themselves.
unsigned NewPort() {
  static unsigned next = 20000 + std::random_device{}() % 25000;
  return next += 2 * TlsNetwork::kPorts;
}

bool Wait(const std::function<bool()>& done, int seconds = 15) {
  for (int i = 0; i < seconds * 200; ++i) {
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}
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
std::string Read(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), {}};
}
void Write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

struct Computer : ClipObserver {
  Signer signer = NewSigner();
  std::string name;
  fs::path folder = fs::temp_directory_path() / ("clip-service-" + RandomHex(8));
  std::mutex mutex;
  std::string text;
  std::vector<fs::path> files;
  std::vector<DeviceStatus> devices;
  std::vector<Device> joined;
  PairingStatus pairing;
  Transfer transfer;
  std::vector<Item> items;
  std::vector<Delivery> deliveries;
  std::string saved;
  unsigned port;
  std::unique_ptr<ClipService> service;

  Computer(std::string label, unsigned listen, bool discover = false)
      : name(std::move(label)), port(listen) {
    fs::create_directories(folder);
    Start(discover);
  }
  ~Computer() override {
    Stop();
    std::error_code ec;
    fs::remove_all(folder, ec);
  }
  void Stop() {
    service->Stop();
    service.reset();
  }
  void Start(bool discover = false) {
    ClipService::Options options;
    options.signer = signer;
    options.self.name = name;
    options.self.platform = "test";
    options.settings.inbox = folder / "inbox";
    options.settings.reserve = 0;
    options.saved_roster = saved;
    options.save_roster = [this](const std::string& value) {
      std::lock_guard lock(mutex);
      saved = value;
    };
    options.port = port;
    options.discover = discover;
    service = std::make_unique<ClipService>(std::move(options), *this);
  }
  void Apply(const Item& item, const Contents& contents) override {
    {
      std::lock_guard lock(mutex);
      if (contents.bytes) text = *contents.bytes;
      files = contents.files;
    }
    service->Applied(item.id, true);
  }
  void ItemArrived(const Item& item, const std::string&, bool) override {
    std::lock_guard lock(mutex);
    items.push_back(item);
  }
  void TransferChanged(const Transfer& value) override {
    std::lock_guard lock(mutex);
    transfer = value;
  }
  void DevicesChanged(const std::vector<DeviceStatus>& value) override {
    std::lock_guard lock(mutex);
    devices = value;
  }
  void PairingChanged(const PairingStatus& value) override {
    std::lock_guard lock(mutex);
    pairing = value;
  }
  void DeviceJoined(const Device& device) override {
    std::lock_guard lock(mutex);
    joined.push_back(device);
  }
  void DeviceKeyChanged(const Device&) override {}
  void FilesSkipped(size_t) override {}
  void DeliveryChanged(const Delivery& value) override {
    std::lock_guard lock(mutex);
    deliveries.push_back(value);
  }
  std::atomic<int> began{0}, finished{0};
  void BusyChanged(bool busy) override { ++(busy ? began : finished); }

  template <typename T>
  T Get(T Computer::*member) {
    std::lock_guard lock(mutex);
    return this->*member;
  }
  bool Linked() {
    std::lock_guard lock(mutex);
    return std::any_of(devices.begin(), devices.end(), [](const auto& d) {
      return d.state == DeviceStatus::State::Linked;
    });
  }
};

std::string AddressOf(const Computer& computer) {
  return "127.0.0.1:" + std::to_string(computer.port);
}
std::vector<Roster::AccountEntry> Account(std::initializer_list<Computer*> computers) {
  std::vector<Roster::AccountEntry> entries;
  for (auto* computer : computers)
    entries.push_back({"device-" + computer->name, computer->signer.public_key, computer->name, "test"});
  return entries;
}

void SameAccount() {
  Computer a("a", NewPort()), b("b", NewPort());
  a.service->SetAccountDevices(Account({&a, &b}));
  a.service->AddAddress(AddressOf(b));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(!a.Linked());  // The other one does not know this account yet.
  b.service->SetAccountDevices(Account({&a, &b}));
  a.service->Retry();
  CHECK(Wait([&] { return a.Linked() && b.Linked(); }));
  CHECK(a.Get(&Computer::joined).size() == 1);

  a.service->CopiedText("你好");
  CHECK(Wait([&] { return b.Get(&Computer::text) == "你好"; }));
  const auto start = std::chrono::steady_clock::now();
  b.service->CopiedText("back");
  CHECK(Wait([&] { return a.Get(&Computer::text) == "back"; }));
  std::cout << "text took "
            << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
            << " ms" << std::endl;
  // The sender learns that it has left, also without a separate request.
  CHECK(Wait([&] {
    const auto told = b.Get(&Computer::deliveries);
    return !told.empty() && told.back().completed && told.back().total == 4 &&
           told.back().key == a.signer.public_key;
  }));

  // Files, with the speed of the encrypted connection and the disk.
  std::mt19937_64 random(1);
  std::string data(60'000'000, '\0');
  for (size_t i = 0; i + 8 <= data.size(); i += 8) {
    const auto value = random();
    std::memcpy(data.data() + i, &value, 8);
  }
  Settings settings;
  settings.inbox = b.folder / "inbox";
  settings.reserve = 0;
  settings.fetch_files = UINT64_MAX;
  b.service->Configure(settings);
  Write(a.folder / "source" / "movie.mp4", data);
  const auto begin = std::chrono::steady_clock::now();
  a.service->CopiedFiles({a.folder / "source" / "movie.mp4"}, {}, Source::Copy);
  CHECK(Wait([&] { return b.Get(&Computer::files).size() == 1; }, 60));
  const auto seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
  std::cout << "files at " << static_cast<int>(data.size() / seconds / 1e6) << " MB/s" << std::endl;
  CHECK(Read(b.Get(&Computer::files)[0]) == data);
  CHECK(Wait([&] { return a.Get(&Computer::deliveries).back().completed; }));
  uint64_t before = 0;
  size_t reports = 0;
  for (const auto& delivery : a.Get(&Computer::deliveries)) {
    if (delivery.total != data.size()) continue;
    CHECK(delivery.done >= before && delivery.done <= delivery.total);
    CHECK(delivery.completed == (delivery.done == delivery.total));
    before = delivery.done;
    ++reports;
  }
  CHECK(reports && before == data.size());
  // Nothing is asked for here, but it arrives all the same.
  Write(a.folder / "source" / "empty.txt", "");
  a.service->CopiedFiles({a.folder / "source" / "empty.txt"}, {}, Source::Copy);
  CHECK(Wait([&] {
    const auto last = a.Get(&Computer::deliveries).back();
    return last.completed && !last.total;
  }));
  // Both had to stay awake for it, and may rest again.
  for (auto* computer : {&a, &b})
    CHECK(Wait([&] { return computer->began > 0 && computer->began == computer->finished; }));

  // Signed out: it ends at once and stays that way.
  b.service->SignOut();
  CHECK(Wait([&] { return !a.Linked() && !b.Linked(); }, 2));
  a.service->CopiedText("secret");
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(b.Get(&Computer::text) != "secret");
}

void RestartsAndPauses() {
  Computer a("a", NewPort());
  auto b = std::make_unique<Computer>("b", NewPort());
  const auto entries = Account({&a, b.get()});
  a.service->SetAccountDevices(entries);
  b->service->SetAccountDevices(entries);
  a.service->AddAddress(AddressOf(*b));
  CHECK(Wait([&] { return a.Linked(); }));
  // The account service is out of reach after a restart: the saved list is used,
  // and so is the address that worked.
  a.Stop();
  CHECK(Wait([&] { return !b->Linked(); }));
  a.Start();
  CHECK(Wait([&] { return a.Linked() && b->Linked(); }));
  a.service->CopiedText("one");
  CHECK(Wait([&] { return b->Get(&Computer::text) == "one"; }));

  b->service->SetPaused(true);
  CHECK(Wait([&] { return !a.Linked(); }));
  a.service->CopiedText("while paused");
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(b->Get(&Computer::text) == "one");
  b->service->SetPaused(false);
  a.service->Retry();
  CHECK(Wait([&] { return b->Get(&Computer::text) == "while paused"; }));

  a.service->SetDeviceEnabled(b->signer.public_key, false);
  CHECK(Wait([&] { return !b->Linked(); }));
  a.service->SetDeviceEnabled(b->signer.public_key, true);
  CHECK(Wait([&] { return b->Linked(); }));

  // A phone goes to the background and comes back.
  b->service->EnterBackground();
  CHECK(Wait([&] {
    const auto devices = a.Get(&Computer::devices);
    return devices.size() == 1 && devices[0].state == DeviceStatus::State::Background;
  }));
  a.service->CopiedText("for later");
  b->service->LeaveBackground();
  a.service->Retry();
  CHECK(Wait([&] { return b->Get(&Computer::text) == "for later"; }));
}

void Scanning() {
  const auto root = fs::temp_directory_path() / ("clip-scan-" + RandomHex(8));
  Write(root / "x" / "same.txt", "1");
  Write(root / "y" / "same.txt", "2");
  Write(root / "x" / "dir" / "file", "3");
  Write(root / "x" / ".DS_Store", "4");
  std::error_code ec;
  fs::create_symlink(root / "y", root / "x" / "link", ec);
  const auto scanned = ScanFiles({root / "x" / "same.txt", root / "y" / "same.txt", root / "x"});
  std::vector<std::string> names;
  for (const auto& entry : scanned.copy.entries) names.push_back(entry.path);
  std::sort(names.begin(), names.end());
  CHECK((names == std::vector<std::string>{"same (2).txt", "same.txt", "x", "x/dir", "x/dir/file",
                                           "x/same.txt"}));
  CHECK(scanned.skipped == (ec ? 0u : 1u) && scanned.copy.preview.names.size() == 3);
#ifndef _WIN32
  // An unreadable directory must not be emitted as a 0 B folder entry.
  const auto locked = root / "locked";
  Write(locked / "secret.txt", "top-secret");
  fs::permissions(locked, fs::perms::none, fs::perm_options::replace, ec);
  if (!ec && ::geteuid() != 0) {
    const auto blocked = ScanFiles({locked});
    CHECK(blocked.copy.entries.empty() && blocked.copy.preview.names.empty() &&
          blocked.skipped == 1);
  }
  fs::permissions(locked, fs::perms::owner_all, fs::perm_options::replace, ec);
#endif
  fs::remove_all(root, ec);
}

void Endpoints() {
  std::string address;
  unsigned port = 0;
  CHECK(ParseEndpoint("192.168.1.5", address, port) && port == TlsNetwork::kDefaultPort);
  CHECK(ParseEndpoint("[fe80::1%en0]:99", address, port) && address == "fe80::1%en0" && port == 99);
  CHECK(ParseEndpoint("fe80::1", address, port) && address == "fe80::1");
  for (const auto* bad : {"", "a:0", "a:70000", "a:", "[::1", "[::1]x", "a b", "a:1x"})
    CHECK(!ParseEndpoint(bad, address, port));
  CHECK(FormatEndpoint("::1", 5) == "[::1]:5");
}

void Packets() {
  Advert advert;
  advert.port = 52889;
  advert.instance = "0123456789abcdef";
  advert.nonce = "aa";
  advert.tag = "bb";
  advert.pairing_name = "我的 Mac";
  const auto packet = mdns::Announcement(advert, "yd-1.local", std::string("\xc0\xa8\x01\x05", 4), 120);
  const auto message = mdns::Parse(packet);
  CHECK(message && message->response && message->records.size() == 4);
  CHECK(message->records[0].target == "0123456789abcdef._yundesk-clip._tcp.local");
  CHECK(message->records[1].port == 52889 && message->records[1].target == "yd-1.local");
  CHECK(mdns::TextValue(message->records[2].data, "p") == "我的 Mac");
  CHECK(mdns::TextValue(message->records[2].data, "t") == "bb");
  // Neither the public key nor the name of the device is told to strangers.
  advert.pairing_name.clear();
  CHECK(mdns::Announcement(advert, "h", "1234", 1).find("Mac") == std::string::npos);
  const auto query = mdns::Parse(mdns::Query({{"_yundesk-clip._tcp.local", mdns::kPtr, true}}));
  CHECK(query && !query->response && query->questions[0].unicast);
  // Anything may arrive on that port.
  std::mt19937 random(3);
  for (int i = 0; i < 200'000; ++i) {
    auto broken = packet;
    for (int n = 0; n < 4; ++n) broken[random() % broken.size()] = static_cast<char>(random());
    broken.resize(random() % (broken.size() + 1));
    (void)mdns::Parse(broken);
  }
  const auto key = std::string(64, 'a');
  CHECK(DiscoveryTag(key, "1") != DiscoveryTag(key, "2") && DiscoveryTag(key, "1").size() == 16);
}

// A network in memory. Every port hears every packet, its own as well.
class MemoryPort : public MulticastPort {
 public:
  explicit MemoryPort(asio::io_context& io) : io_(io) {}
  ~MemoryPort() override { Leave(); }
  void Open(Receiver receiver) override {
    receiver_ = std::move(receiver);
    std::lock_guard lock(Mutex());
    Ports().push_back(this);
  }
  void Close() override { Leave(); }
  void Refresh() override {}
  bool Send(const std::function<std::string(const std::string&)>& make) override {
    const auto packet = make(std::string("\xc0\xa8\x01\x05", 4));
    std::lock_guard lock(Mutex());
    for (auto* port : Ports())
      asio::post(port->io_, [port, packet] {
        port->receiver_(packet, 5353, [](const std::string&) {});
      });
    return true;
  }
  bool Shared() const override { return true; }

 private:
  void Leave() {
    std::lock_guard lock(Mutex());
    auto& ports = Ports();
    ports.erase(std::remove(ports.begin(), ports.end(), this), ports.end());
  }
  static std::mutex& Mutex() { static std::mutex mutex; return mutex; }
  static std::vector<MemoryPort*>& Ports() { static std::vector<MemoryPort*> ports; return ports; }
  asio::io_context& io_;
  Receiver receiver_;
};
using Create = std::function<std::unique_ptr<Discovery>(const Advert&, Discovery::Callbacks)>;
const Create kSystem = [](const Advert& advert, Discovery::Callbacks callbacks) {
  return CreateDiscovery(advert, std::move(callbacks));
};
const Create kOwn = [](const Advert& advert, Discovery::Callbacks callbacks) {
  return CreateMulticastDiscovery(advert, std::move(callbacks));
};
const Create kMemory = [](const Advert& advert, Discovery::Callbacks callbacks) {
  return CreateMulticastDiscovery(
      advert, std::move(callbacks),
      +[](asio::io_context& io) -> std::unique_ptr<MulticastPort> {
        return std::make_unique<MemoryPort>(io);
      });
};
std::atomic<bool> blocked_by_system{false};

// Needs a network interface that allows multicast. Returns false without one.
bool FindEachOther(const Create& create, const Create& other) {
  std::mutex mutex;
  std::map<std::string, Nearby> seen[2];
  std::unique_ptr<Discovery> sides[2];
  Advert adverts[2];
  for (int side = 0; side < 2; ++side) {
    adverts[side].port = 50000u + side;
    adverts[side].instance = RandomHex(8);
    adverts[side].nonce = "n" + std::to_string(side);
    adverts[side].tag = "t" + std::to_string(side);
    Discovery::Callbacks callbacks;
    callbacks.found = [&, side](Nearby nearby) {
      std::lock_guard lock(mutex);
      seen[side][nearby.instance] = nearby;
    };
    callbacks.lost = [&, side](const std::string& instance) {
      std::lock_guard lock(mutex);
      seen[side].erase(instance);
    };
    callbacks.blocked = [](bool blocked) { if (blocked) blocked_by_system = true; };
    sides[side] = (side ? other : create)(adverts[side], std::move(callbacks));
  }
  const auto sees = [&](int side, const std::string& nonce) {
    std::lock_guard lock(mutex);
    const auto found = seen[side].find(adverts[1 - side].instance);
    return found != seen[side].end() && found->second.nonce == nonce &&
           !found->second.addresses.empty() && found->second.port == adverts[1 - side].port;
  };
  if (!Wait([&] { return sees(0, "n1") && sees(1, "n0"); }, 6)) return false;
  adverts[1].nonce = "changed";
  sides[1]->Update(adverts[1]);
  CHECK(Wait([&] { return sees(0, "changed"); }, 10));
  sides[1].reset();
  CHECK(Wait([&] {
    std::lock_guard lock(mutex);
    return seen[0].empty() || !seen[0].count(adverts[1].instance);
  }, 10));
  return true;
}

void PairStrangers() {
  Computer a("mac", NewPort(), true), b("pc", NewPort(), true);
  a.service->SetPairingOpen(true);
  b.service->SetPairingOpen(true);
  std::string instance;
  CHECK(Wait([&] {
    for (const auto& candidate : a.Get(&Computer::pairing).nearby)
      if (candidate.name == "pc") instance = candidate.instance;
    return !instance.empty();
  }));
  a.service->PairWith(instance);
  CHECK(Wait([&] {
    const auto digits = a.Get(&Computer::pairing).digits;
    return digits.size() == 6 && digits == b.Get(&Computer::pairing).digits;
  }));
  CHECK(b.Get(&Computer::pairing).peer_name == "mac");
  a.service->ConfirmPairing(true);
  b.service->ConfirmPairing(true);
  CHECK(Wait([&] { return a.Linked() && b.Linked(); }));
  b.service->CopiedText("paired");
  CHECK(Wait([&] { return a.Get(&Computer::text) == "paired"; }));
  a.service->Unpair(b.signer.public_key);
  CHECK(Wait([&] {
    return a.Get(&Computer::devices).empty() && b.Get(&Computer::devices).empty();
  }));
}

// Without discovery, as over a VPN: one side types in the address of the other.
void PairByAddress() {
  Computer a("phone", NewPort()), b("pc", NewPort());
  a.service->SetPairingOpen(true);
  a.service->PairWith(AddressOf(b));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(a.Get(&Computer::pairing).digits.empty());  // The other user has not asked for it.
  b.service->SetPairingOpen(true);
  a.service->PairWith("nobody");
  a.service->PairWith("127.0.0.1:1");
  a.service->PairWith(AddressOf(b));
  CHECK(Wait([&] {
    const auto digits = a.Get(&Computer::pairing).digits;
    return digits.size() == 6 && digits == b.Get(&Computer::pairing).digits;
  }));
  CHECK(!a.Linked());
  a.service->AddAddress(AddressOf(b));
  a.service->ConfirmPairing(true);
  b.service->ConfirmPairing(true);
  CHECK(Wait([&] { return a.Linked() && b.Linked(); }));
}

}  // namespace

// "strict": a computer without multicast is a failure. "discovery": only that part.
int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode != "discovery") {
    Endpoints();
    Packets();
    Scanning();
    SameAccount();
    RestartsAndPauses();
    PairByAddress();
  }
  bool system = false, own = false, both = false;
  CHECK(FindEachOther(kMemory, kMemory));
  CHECK(!blocked_by_system);
  if (mode == "discovery") {
    // One after another, so that the trace of a test build can be read.
    system = FindEachOther(kSystem, kSystem);
    std::cout << "two of the system's kind: " << system << std::endl;
  }
  std::thread first([&] { if (mode != "discovery") system = FindEachOther(kSystem, kSystem); });
  std::thread second([&] { own = FindEachOther(kOwn, kOwn); });
  std::thread third([&] { both = FindEachOther(kSystem, kOwn); });
  first.join(), second.join(), third.join();
  std::cout << "discovery: system " << system << ", own " << own << ", both together " << both
            << std::endl;
  if (blocked_by_system)
    std::cout << "The system does not let this program use the local network. Run it in the "
                 "Terminal application itself." << std::endl;
  if (system) PairStrangers();
  CHECK(mode.empty() || (system && own && both));
  std::cout << "clip service tests passed" << std::endl;
}

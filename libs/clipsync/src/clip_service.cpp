#include "clipsync/clip_service.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#include "clipsync/clip_files.h"
#include "clipsync/tls_transport.h"

namespace crossdesk::clipsync {
namespace {
constexpr int64_t kPairingMs = 2 * 60 * 1000;
constexpr int64_t kNonceMs = 15 * 60 * 1000;
constexpr int64_t kLongestPauseMs = 5 * 60 * 1000;
constexpr int kAttempts = 10;
constexpr char kPairTag[] = "pair:";

bool IsPhone(const std::string& platform) {
  return platform == "android" || platform == "ios" || platform == "harmony";
}
std::string FirstLines(const std::string& text) {
  size_t end = 0, lines = 0, characters = 0;
  while (end < text.size() && characters < 200) {
    if (text[end] == '\n' && ++lines == 4) break;
    ++end;
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) ++end;
    ++characters;
  }
  return text.substr(0, end);
}
}  // namespace

std::string DiscoveryTag(const std::string& public_key, const std::string& nonce) {
  const auto secret = Unhex(Sha256Hex("yundesk.clip.disc.v1" + public_key));
  return Hex(HmacSha256(secret, nonce).substr(0, 8));
}

struct ClipService::Impl : Host {
  struct Dialling {
    bool pending = false;
    size_t next = 0;  // In Endpoints().
    int failures = 0;
    int64_t at = 0;
  };
  struct Found {
    Nearby nearby;
    std::string key;  // The device behind the tag, if it is a known one.
  };

  Options options;
  ClipObserver& observer;
  Roster roster;
  std::unique_ptr<Hub> hub;
  std::unique_ptr<TlsNetwork> network;
  std::unique_ptr<Discovery> discovery;
  Certificate certificate;
  Advert advert;
  int64_t advert_at = 0;

  std::map<int, int> to_hub;           // Connection to link.
  std::map<int, std::string> dialled;  // Connection to the device it was made for.
  std::map<std::string, Dialling> dialling;
  std::map<std::string, Found> found;
  struct Linked {
    std::string endpoint;  // If this side dialled.
    std::vector<std::string> ids;
    bool across = false;  // Through the carrier.
  };
  std::map<std::string, Linked> linked;
  std::set<std::string> background;
  std::vector<std::string> manual;  // Endpoints that the user typed in.
  bool paused = false, hidden = false;
  std::unique_ptr<Carrier> carrier;
  bool carrying = false;         // It has been started.
  std::map<int, int> from_carrier;  // Its connections to links.
  Carrier::SignIn shown_sign_in = Carrier::SignIn::Off;
  int64_t network_at = 0;        // Since when the local network is searched.
  int64_t roster_checked = 0;
  std::string shown_devices, shown_pairing;

  bool pairing_open = false, pairing_confirmed = false;
  int64_t pairing_until = 0;
  int pairing_link = 0;
  std::string pairing_peer, pairing_digits;

  // Lists files without holding up everything else.
  std::thread scanner;
  std::shared_ptr<std::atomic<bool>> scan_cancel;
  uint64_t copies = 0;

  std::mutex mutex;
  std::condition_variable wake;
  std::deque<std::function<void()>> tasks;
  bool stopping = false, writable = false;
  bool shown_busy = false;
  std::thread thread;

  Impl(Options o, ClipObserver& target)
      : options(std::move(o)),
        observer(target),
        roster(options.signer.public_key, options.save_roster),
        certificate(Certificate::Create()) {
    roster.Load(options.saved_roster);
    hub = std::make_unique<Hub>(*this, options.signer, options.self, [this](const std::string& key) {
      return !paused && !hidden && roster.Allowed(key, Now()).has_value();
    });
    hub->Configure(options.settings);
    hub->SetBaseline(options.baseline);
    advert.instance = RandomHex(8);
    thread = std::thread([this] { Run(); });
  }
  ~Impl() override { Stop(); }
  void Stop() {
    {
      std::lock_guard lock(mutex);
      stopping = true;
    }
    wake.notify_all();
    if (thread.joinable()) thread.join();
    if (scan_cancel) *scan_cancel = true;
    if (scanner.joinable()) scanner.join();
  }

  void Post(std::function<void()> task) {
    {
      std::lock_guard lock(mutex);
      if (stopping) return;
      tasks.push_back(std::move(task));
    }
    wake.notify_one();
  }

  void Run() {
    const auto idle = std::chrono::milliseconds(IsPhone(options.self.platform) ? 5000 : 1000);
    Connect();
    for (;;) {
      std::deque<std::function<void()>> batch;
      {
        std::unique_lock lock(mutex);
        const auto pause = hub->Busy() || (carrying && carrier->Busy())
                               ? std::chrono::milliseconds(20) : idle;
        wake.wait_for(lock, pause, [&] { return stopping || !tasks.empty() || writable; });
        writable = false;
        if (stopping) break;
        batch.swap(tasks);
      }
      for (auto& task : batch) {
        task();
        // A long queue must not keep running transfers from going on.
        if (hub->Busy()) hub->Tick();
      }
      hub->Tick();
      Upkeep();
      Show();
      if (const bool busy = hub->Busy(); busy != shown_busy)
        observer.BusyChanged(shown_busy = busy);
    }
    hub->DisconnectAll("exit");
    discovery.reset();
    network.reset();
    carrier.reset();
    std::lock_guard lock(mutex);
    tasks.clear();
  }

  // --- Host ---

  int64_t Now() override {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  }
  void Apply(const Item& item, const Contents& contents) override { observer.Apply(item, contents); }
  void ItemArrived(const Item& item, bool fetching) override {
    std::string name;
    for (const auto& device : roster.List())
      if (Fingerprint(device.key) == item.origin) name = device.name;
    observer.ItemArrived(item, name, fetching);
  }
  void TransferChanged(const Transfer& transfer) override { observer.TransferChanged(transfer); }
  void DeliveryChanged(const Delivery& delivery) override { observer.DeliveryChanged(delivery); }
  void Received(const Item& item, const Contents& contents) override {
    observer.Received(item, contents);
  }
  void Listed(const Item& item, const std::vector<FileEntry>& entries) override {
    observer.FilesListed(item, entries);
  }
  void LinksChanged() override {}
  void LinkReady(const LinkInfo& link, const std::string& endpoint) override {
    dialling.erase(link.key);
    background.erase(link.key);
    linked[link.key] = {endpoint, link.peer.ids, link.across_networks};
    if (!endpoint.empty()) roster.RememberAddress(link.key, endpoint);
    roster.RememberMeeting(link.key, link.peer.meeting);
    if (link.across_networks && carrying) carrier->Linked(link.key);
  }
  void MeetingChanged(const std::string& key, const std::string& meeting) override {
    roster.RememberMeeting(key, meeting);
  }
  void LinkEnded(const std::string& key, const std::string& why) override {
    linked.erase(key);
    if (why == "background") background.insert(key);
    // A computer that said goodbye comes back by itself.
    dialling[key].at = Now() + (why.empty() ? 1000 : 60'000);
    if (why == "unpair")
      Post([this, key] {
        if (const auto device = roster.Find(key); device && device->relation == Relation::Paired)
          roster.Remove(key);
      });
  }
  void PairingChanged(int link, const PeerInfo& peer, const std::string& digits) override {
    if (digits.empty() && link != pairing_link) return;
    pairing_link = digits.empty() ? 0 : link;
    pairing_peer = digits.empty() ? "" : peer.name;
    pairing_digits = digits;
    pairing_confirmed = false;
  }
  void Paired(const std::string& key, const PeerInfo& peer) override {
    Post([this, key, peer] {
      Device device;
      device.key = key;
      device.name = peer.name;
      device.platform = peer.platform;
      roster.AddPaired(device);
      ClosePairing();
      Recognize();
      DialSoon(key);
    });
  }

  // --- Network ---

  void Connect() {
    if (paused || hidden || network) return;
    network_at = Now();
    StartCarrier();
    TlsNetwork::Callbacks callbacks;
    callbacks.opened = [this](std::shared_ptr<Transport> transport, int id) {
      Post([this, transport = std::move(transport), id] {
        const auto tag = TlsNetwork::Tag(*transport);
        const bool pair = tag.compare(0, sizeof(kPairTag) - 1, kPairTag) == 0;
        const int link = hub->Attach(
            transport, pair ? Handshake::Purpose::Pair : Handshake::Purpose::Link,
            transport->Initiator() && !pair ? tag : std::string{});
        to_hub[id] = link;
        if (transport->Initiator() && !pair) dialled[id] = tag;
        if (network) network->Start(id);
      });
    };
    callbacks.frame = [this](int id, std::string frame) {
      Post([this, id, frame = std::move(frame)] {
        const auto link = to_hub.find(id);
        if (link != to_hub.end()) hub->Receive(link->second, frame);
        if (network) network->Consumed(id, frame.size());
      });
    };
    callbacks.closed = [this](int id) {
      Post([this, id] {
        const auto link = to_hub.find(id);
        if (link == to_hub.end()) return;
        const int closed = link->second;
        to_hub.erase(link);
        hub->Closed(closed);
        const auto made = dialled.find(id);
        if (made == dialled.end()) return;
        // The other side did not want this connection. Do not insist.
        if (const auto dial = dialling.find(made->second);
            dial != dialling.end() && std::exchange(dial->second.pending, false))
          Failed(dial->second);
        dialled.erase(made);
      });
    };
    callbacks.dial_failed = [this](const std::string&, const std::string& tag) {
      Post([this, tag] { DialFailed(tag); });
    };
    callbacks.writable = [this] {
      {
        std::lock_guard lock(mutex);
        writable = true;
      }
      wake.notify_one();
    };
    network = std::make_unique<TlsNetwork>(certificate, std::move(callbacks));
    advert.port = options.listen
                      ? network->Listen(options.port ? options.port : TlsNetwork::kDefaultPort)
                      : 0;
    Advertise();
  }
  void Disconnect(const std::string& why) {
    hub->DisconnectAll(why);
    StopCarrier();
    discovery.reset();
    network.reset();
    {
      // Everything still queued belongs to the connections that are gone.
      std::lock_guard lock(mutex);
      writable = false;
    }
    to_hub.clear();
    dialled.clear();
    dialling.clear();
    found.clear();
    linked.clear();
  }

  // --- Other networks ---

  void StartCarrier() {
    if (!carrier || carrying || paused || hidden) return;
    Carrier::Callbacks callbacks;
    callbacks.post = [this](std::function<void()> task) { Post(std::move(task)); };
    callbacks.opened = [this](std::shared_ptr<Transport> transport, int id, const std::string& key) {
      from_carrier[id] = hub->Attach(std::move(transport), Handshake::Purpose::Link, key);
    };
    callbacks.frame = [this](int id, std::string_view frame) {
      const auto link = from_carrier.find(id);
      if (link != from_carrier.end()) hub->Receive(link->second, frame);
    };
    callbacks.closed = [this](int id) {
      const auto link = from_carrier.find(id);
      if (link == from_carrier.end()) return;
      const int closed = link->second;
      from_carrier.erase(link);
      hub->Closed(closed);
    };
    carrying = true;
    carrier->Start(std::move(callbacks));
  }
  void StopCarrier() {
    if (!std::exchange(carrying, false)) return;
    carrier->Stop();
    // The hub has not heard of it yet if the carrier alone is stopped.
    for (const auto& [id, link] : std::exchange(from_carrier, {})) hub->Closed(link);
  }
  // Which of two devices connects to the other. Both come to the same result.
  // A phone cannot wait for calls, because it sleeps.
  bool Calls(const Device& device) const {
    const bool phone = IsPhone(options.self.platform), other = IsPhone(device.platform);
    return phone != other ? other : Fingerprint(device.key) < Fingerprint(options.signer.public_key);
  }
  void Carry(int64_t now) {
    std::vector<Carrier::Device> devices;
    if (carrying)
      for (const auto& device : roster.List()) {
        if ((device.meeting.empty() && device.relation != Relation::Own) ||
            !roster.Allowed(device.key, now))
          continue;
        const auto link = linked.find(device.key);
        const auto dial = dialling.find(device.key);
        bool nearby = link != linked.end() && !link->second.across;
        if (link == linked.end()) {
          // A device that is seen here but cannot be reached is as good as away.
          const bool seen = std::any_of(found.begin(), found.end(), [&](const auto& entry) {
            return entry.second.key == device.key;
          });
          nearby = now - network_at < carrier->GraceMs() ||
                   (seen && (dial == dialling.end() || dial->second.failures < 3));
        }
        devices.push_back({device.key, device.meeting, Calls(device), nearby,
                           device.relation == Relation::Own});
      }
    if (carrying) {
      carrier->SetDevices(std::move(devices));
      carrier->Tick();
    }
    const auto sign_in = carrying ? carrier->SignInState() : Carrier::SignIn::Off;
    if (sign_in != shown_sign_in) observer.SignInChanged(shown_sign_in = sign_in);
    auto meeting = carrier ? carrier->Meeting() : std::string{};
    if (meeting == options.self.meeting) return;
    options.self.meeting = std::move(meeting);
    hub->SetSelf(options.self);
    observer.SelfMeetingChanged(options.self.meeting);
  }

  void Advertise() {
    if (!options.discover || !network) return;
    advert.nonce = RandomHex(8);
    advert.tag = DiscoveryTag(options.signer.public_key, advert.nonce);
    advert.pairing_name = pairing_open ? options.self.name : std::string{};
    advert_at = Now();
    if (discovery) return discovery->Update(advert);
    Discovery::Callbacks callbacks;
    callbacks.found = [this](Nearby nearby) {
      Post([this, nearby = std::move(nearby)] {
        if (nearby.instance == advert.instance || !discovery || found.size() > 512) return;
        auto& entry = found[nearby.instance];
        entry.nearby = nearby;
        Recognize();
        if (entry.key.empty() || LinkedHere(entry.key)) return;
        background.erase(entry.key);
        DialSoon(entry.key);
      });
    };
    callbacks.lost = [this](std::string instance) {
      Post([this, instance = std::move(instance)] { found.erase(instance); });
    };
    callbacks.blocked = [this](bool blocked) {
      Post([this, blocked] {
        observer.NetworkBlocked(blocked);
        // Dialling was refused as well until now.
        if (!blocked) dialling.clear();
      });
    };
    discovery = CreateDiscovery(advert, std::move(callbacks));
  }

  bool LinkedHere(const std::string& key) const {
    const auto link = linked.find(key);
    return link != linked.end() && !link->second.across;
  }
  void Recognize() {
    const auto devices = roster.List();
    for (auto& [instance, entry] : found) {
      entry.key.clear();
      for (const auto& device : devices)
        if (DiscoveryTag(device.key, entry.nearby.nonce) == entry.nearby.tag) entry.key = device.key;
    }
  }

  void DialSoon(const std::string& key) {
    // Both sides notice each other at the same time. One of them goes first.
    const bool first = Fingerprint(options.signer.public_key) < Fingerprint(key);
    auto& dial = dialling[key];
    dial.failures = 0;
    dial.next = 0;
    dial.at = Now() + (first ? 0 : 1500);
  }
  std::vector<std::string> Endpoints(const Device& device) const {
    std::vector<std::string> result;
    const auto add = [&](const std::string& endpoint) {
      if (std::find(result.begin(), result.end(), endpoint) == result.end())
        result.push_back(endpoint);
    };
    for (const auto& [instance, entry] : found)
      if (entry.key == device.key && entry.nearby.port)
        for (const auto& address : entry.nearby.addresses)
          add(FormatEndpoint(address, entry.nearby.port));
    // A phone that is not on the air is asleep. It calls when it wakes up.
    if (IsPhone(device.platform)) return result;
    for (const auto& endpoint : device.addresses) add(endpoint);
    for (const auto& endpoint : manual) add(endpoint);
    return result;
  }
  void DialDevices(int64_t now) {
    if (!network) return;
    for (const auto& device : roster.List()) {
      if (LinkedHere(device.key) || !roster.Allowed(device.key, now)) continue;
      auto& dial = dialling[device.key];
      if (dial.pending || now < dial.at || dial.failures >= kAttempts) continue;
      const auto endpoints = Endpoints(device);
      if (endpoints.empty()) {
        dial.at = now + 5000;
        continue;
      }
      std::string address;
      unsigned port = 0;
      if (!ParseEndpoint(endpoints[dial.next % endpoints.size()], address, port)) {
        ++dial.next;
        continue;
      }
      dial.pending = true;
      dial.at = now + 30'000;  // In case the handshake never ends.
      network->Dial(address, port, device.key);
    }
  }
  void Failed(Dialling& dial) {
    const auto now = Now();
    ++dial.next;
    ++dial.failures;
    dial.at = now + std::min<int64_t>(kLongestPauseMs, 1000ll << std::min(dial.failures - 1, 9));
  }
  void DialFailed(const std::string& tag) {
    if (tag.compare(0, sizeof(kPairTag) - 1, kPairTag) == 0) {
      const auto colon = tag.find(':', sizeof(kPairTag) - 1);
      if (colon != std::string::npos)
        PairWith(tag.substr(sizeof(kPairTag) - 1, colon - (sizeof(kPairTag) - 1)),
                 static_cast<size_t>(std::stoul(tag.substr(colon + 1))) + 1);
      return;
    }
    const auto dial = dialling.find(tag);
    if (dial == dialling.end()) return;
    dial->second.pending = false;
    Failed(dial->second);
    // The other addresses of a device come at once, the next round later.
    if (const auto device = roster.Find(tag);
        device && dial->second.next % std::max<size_t>(1, Endpoints(*device).size()))
      dial->second.at = Now();
  }

  // --- Pairing ---

  void PairWith(const std::string& instance, size_t index) {
    const auto entry = found.find(instance);
    std::string address;
    unsigned port = 0;
    if (network && pairing_open && entry == found.end() && ParseEndpoint(instance, address, port))
      return network->Dial(address, port, kPairTag);
    if (!network || !pairing_open || entry == found.end() ||
        index >= entry->second.nearby.addresses.size())
      return;
    network->Dial(entry->second.nearby.addresses[index], entry->second.nearby.port,
                  kPairTag + instance + ":" + std::to_string(index));
  }
  void ClosePairing() {
    if (!pairing_open) return;
    pairing_open = false;
    hub->SetPairingOpen(false);
    Advertise();
  }

  // --- Upkeep ---

  void Upkeep() {
    const auto now = Now();
    if (pairing_open && now > pairing_until && !pairing_link) ClosePairing();
    if (now - roster_checked > 60'000 || now < roster_checked) {
      roster_checked = now;
      hub->RosterChanged();  // The list from the account may have expired.
    }
    if (network && now - advert_at > kNonceMs) Advertise();
    for (auto& [key, dial] : dialling)
      if (dial.pending && now >= dial.at) dial.pending = false, Failed(dial);
    DialDevices(now);
    Carry(now);
  }
  void RosterUpdated() {
    hub->RosterChanged();
    Recognize();
    for (const auto& [instance, entry] : found)
      if (!entry.key.empty() && !LinkedHere(entry.key) && !dialling.count(entry.key))
        DialSoon(entry.key);
  }

  void Show() {
    const auto now = Now();
    std::vector<DeviceStatus> devices;
    std::string signature;
    for (const auto& device : roster.List()) {
      DeviceStatus status;
      status.device = device;
      const auto link = linked.find(device.key);
      if (device.suspended) status.state = DeviceStatus::State::KeyChanged;
      else if (!device.enabled) status.state = DeviceStatus::State::Off;
      else if (link != linked.end()) status.state = DeviceStatus::State::Linked;
      else if (device.relation == Relation::Own && roster.OwnListStale(now))
        status.state = DeviceStatus::State::AccountUnreachable;
      else if (background.count(device.key)) status.state = DeviceStatus::State::Background;
      else if (const auto dial = dialling.find(device.key);
               dial != dialling.end() && dial->second.pending)
        status.state = DeviceStatus::State::Connecting;
      else if (const auto state = carrying ? carrier->StateOf(device.key) : Carrier::State::Idle;
               state != Carrier::State::Idle)
        status.state = state == Carrier::State::Calling ? DeviceStatus::State::Connecting
                                                        : DeviceStatus::State::NoDirectPath;
      if (link != linked.end()) {
        status.endpoint = link->second.endpoint;
        status.ids = link->second.ids;
        status.across_networks = link->second.across;
      }
      signature += device.key + device.name + char('0' + static_cast<int>(status.state)) +
                   char('0' + static_cast<int>(device.relation)) +
                   char('0' + status.across_networks) + status.endpoint;
      for (const auto& id : status.ids) signature += '|' + id;
      signature += '\n';
      devices.push_back(std::move(status));
    }
    if (signature != shown_devices) {
      shown_devices = std::move(signature);
      observer.DevicesChanged(devices);
    }

    PairingStatus pairing;
    pairing.open = pairing_open || pairing_link;
    if (pairing_open)
      for (const auto& [instance, entry] : found)
        if (!entry.nearby.pairing_name.empty() && entry.key.empty())
          pairing.nearby.push_back({instance, CleanUtf8(entry.nearby.pairing_name)});
    pairing.peer_name = pairing_peer;
    pairing.digits = pairing_digits;
    pairing.confirmed = pairing_confirmed;
    std::string text = std::to_string(pairing.open) + pairing.digits + pairing.peer_name +
                       std::to_string(pairing.confirmed);
    for (const auto& candidate : pairing.nearby) text += candidate.instance + candidate.name;
    if (text != shown_pairing) {
      shown_pairing = std::move(text);
      observer.PairingChanged(pairing);
    }
  }
};

ClipService::ClipService(Options options, ClipObserver& observer)
    : impl_(std::make_unique<Impl>(std::move(options), observer)) {}
ClipService::~ClipService() { Stop(); }
void ClipService::Stop() { impl_->Stop(); }

void ClipService::Configure(const Settings& settings) {
  impl_->Post([i = impl_.get(), settings] { i->hub->Configure(settings); });
}
void ClipService::SetSelf(const PeerInfo& self) {
  impl_->Post([i = impl_.get(), self] {
    auto meeting = std::move(i->options.self.meeting);  // Comes from the carrier.
    i->options.self = self;
    i->options.self.meeting = std::move(meeting);
    i->hub->SetSelf(i->options.self);
  });
}
void ClipService::SetPaused(bool paused) {
  impl_->Post([i = impl_.get(), paused] {
    if (std::exchange(i->paused, paused) == paused) return;
    if (paused) i->Disconnect("paused");
    else i->Connect();
  });
}
void ClipService::EnterBackground() {
  impl_->Post([i = impl_.get()] {
    if (!std::exchange(i->hidden, true) && !i->paused) i->Disconnect("background");
  });
}
void ClipService::LeaveBackground() {
  impl_->Post([i = impl_.get()] {
    if (std::exchange(i->hidden, false)) i->Connect();
  });
}

void ClipService::SetAccountDevices(std::vector<Roster::AccountEntry> entries) {
  impl_->Post([i = impl_.get(), entries = std::move(entries)] {
    const auto changes = i->roster.UpdateOwn(entries, i->Now());
    if (changes.list_changed) i->RosterUpdated();
    for (const auto& device : changes.added) i->observer.DeviceJoined(device);
    for (const auto& device : changes.key_changed) i->observer.DeviceKeyChanged(device);
  });
}
void ClipService::SignOut() {
  impl_->Post([i = impl_.get()] {
    i->roster.SignOut();
    i->RosterUpdated();
  });
}

void ClipService::CopiedText(std::string text, Preview preview, int64_t copied_at) {
  impl_->Post([i = impl_.get(), text = std::move(text), preview = std::move(preview),
               copied_at]() mutable {
    ++i->copies;
    LocalCopy copy;
    auto clean = CleanUtf8(text);
    copy.mime = "text/plain";
    copy.preview = std::move(preview);
    if (copy.preview.text.empty()) copy.preview.text = FirstLines(clean);
    copy.bytes = std::make_shared<const std::string>(std::move(clean));
    copy.copied_at = copied_at;
    i->hub->Copied(std::move(copy));
  });
}
void ClipService::CopiedImage(std::string bytes, std::string mime, Preview preview, Source source,
                              int64_t copied_at) {
  impl_->Post([i = impl_.get(), bytes = std::move(bytes), mime = std::move(mime),
               preview = std::move(preview), source, copied_at]() mutable {
    ++i->copies;
    LocalCopy copy;
    copy.kind = Kind::Image;
    copy.mime = std::move(mime);
    copy.preview = std::move(preview);
    copy.source = source;
    copy.bytes = std::make_shared<const std::string>(std::move(bytes));
    copy.copied_at = copied_at;
    i->hub->Copied(std::move(copy));
  });
}
void ClipService::CopiedFiles(std::vector<std::filesystem::path> paths, Preview preview,
                              Source source, std::string replaces,
                              std::function<void(std::string)> done) {
  impl_->Post([i = impl_.get(), paths = std::move(paths), preview = std::move(preview), source,
               replaces = std::move(replaces), done = std::move(done)]() mutable {
    // Whatever arrives while the files are listed is compared with this moment.
    const auto stamp = i->hub->CopiedPrivately();
    const auto copy_number = ++i->copies;
    if (i->scan_cancel) *i->scan_cancel = true;
    if (i->scanner.joinable()) i->scanner.join();
    auto cancel = i->scan_cancel = std::make_shared<std::atomic<bool>>(false);
    i->scanner = std::thread([i, cancel, copy_number, stamp, source, paths = std::move(paths),
                              preview = std::move(preview), replaces = std::move(replaces),
                              done = std::move(done)]() mutable {
      auto scanned = std::make_shared<ScannedFiles>(ScanFiles(paths, cancel.get()));
      if (scanned->cancelled) return;
      preview.names = scanned->copy.preview.names;
      scanned->copy.preview = std::move(preview);
      scanned->copy.source = source;
      scanned->copy.replaces = std::move(replaces);
      scanned->copy.copied_at = stamp;
      i->Post([i, scanned, copy_number, done = std::move(done)] {
        if (copy_number != i->copies) return;
        const auto item = i->hub->Copied(std::move(scanned->copy));
        if (scanned->skipped) i->observer.FilesSkipped(scanned->skipped);
        if (done) done(item);
      });
    });
  });
}
void ClipService::CopiedSources(std::vector<NamedSource> files, Preview preview,
                                int64_t copied_at) {
  impl_->Post([i = impl_.get(), files = std::move(files), preview = std::move(preview),
               copied_at]() mutable {
    ++i->copies;
    auto copy = ListSources(std::move(files));
    preview.names = std::move(copy.preview.names);
    copy.preview = std::move(preview);
    copy.copied_at = copied_at;
    i->hub->Copied(std::move(copy));
  });
}
void ClipService::CopiedPrivately() {
  impl_->Post([i = impl_.get()] {
    ++i->copies;
    i->hub->CopiedPrivately();
  });
}
void ClipService::Applied(const std::string& item, bool ok) {
  impl_->Post([i = impl_.get(), item, ok] { i->hub->Applied(item, ok); });
}

void ClipService::Fetch(const std::string& item) {
  impl_->Post([i = impl_.get(), item] {
    if (i->hub->Fetch(item)) return;
    Transfer transfer;
    transfer.item = item;
    transfer.state = Transfer::State::Failed;
    transfer.error = Transfer::Error::Unavailable;
    i->observer.TransferChanged(transfer);
  });
}
void ClipService::List(const std::string& item) {
  impl_->Post([i = impl_.get(), item] { i->hub->List(item); });
}
void ClipService::Pause(const std::string& item, bool paused) {
  impl_->Post([i = impl_.get(), item, paused] { i->hub->Pause(item, paused); });
}
void ClipService::Cancel(const std::string& item) {
  impl_->Post([i = impl_.get(), item] { i->hub->Cancel(item); });
}

void ClipService::SetDeviceEnabled(const std::string& key, bool enabled) {
  impl_->Post([i = impl_.get(), key, enabled] {
    i->roster.SetEnabled(key, enabled);
    if (!enabled) i->hub->Disconnect(key, "off");
    i->dialling.erase(key);
  });
}
void ClipService::ConfirmDevice(const std::string& key) {
  impl_->Post([i = impl_.get(), key] {
    i->roster.Confirm(key);
    i->DialSoon(key);
  });
}
void ClipService::Unpair(const std::string& key) {
  impl_->Post([i = impl_.get(), key] {
    const auto device = i->roster.Find(key);
    if (!device || device->relation != Relation::Paired) return;
    i->hub->Disconnect(key, "unpair");
    i->roster.Remove(key);
    i->RosterUpdated();
  });
}
void ClipService::SetPairingOpen(bool open) {
  impl_->Post([i = impl_.get(), open] {
    if (!open) return i->ClosePairing();
    i->pairing_until = i->Now() + kPairingMs;
    if (std::exchange(i->pairing_open, true)) return;
    i->hub->SetPairingOpen(true);
    i->Advertise();
  });
}
void ClipService::PairWith(const std::string& instance) {
  impl_->Post([i = impl_.get(), instance] { i->PairWith(instance, 0); });
}
void ClipService::ConfirmPairing(bool same) {
  impl_->Post([i = impl_.get(), same] {
    if (!i->pairing_link) return;
    i->pairing_confirmed = same;
    i->hub->ConfirmPairing(i->pairing_link, same);
  });
}
void ClipService::AddAddress(const std::string& endpoint) {
  impl_->Post([i = impl_.get(), endpoint] {
    std::string address;
    unsigned port = 0;
    if (!ParseEndpoint(endpoint, address, port)) return;
    const auto normal = FormatEndpoint(address, port);
    auto& list = i->manual;
    if (std::find(list.begin(), list.end(), normal) == list.end() && list.size() < 64)
      list.push_back(normal);
    i->dialling.clear();
  });
}
void ClipService::SetCarrier(std::unique_ptr<Carrier> carrier) {
  impl_->Post([i = impl_.get(), next = std::make_shared<std::unique_ptr<Carrier>>(std::move(carrier))] {
    i->StopCarrier();
    i->carrier = std::move(*next);
    i->StartCarrier();
  });
}
void ClipService::NetworkChanged() {
  impl_->Post([i = impl_.get()] {
    i->found.clear();
    i->dialling.clear();
    i->network_at = i->Now();
    if (i->carrying) i->carrier->NetworkChanged();
    if (i->discovery) i->discovery->Refresh();
  });
}
void ClipService::Retry() {
  impl_->Post([i = impl_.get()] {
    for (auto& [key, dial] : i->dialling)
      if (!dial.pending) dial = {};
    // Still, the local network goes first.
    i->network_at = i->Now();
    if (i->carrier) i->carrier->Retry();
    if (i->discovery) i->discovery->Refresh();
  });
}

}  // namespace crossdesk::clipsync

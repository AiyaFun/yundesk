#include "clipsync/clip_hub.h"

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

#include "file_transfer_core.h"

namespace crossdesk::clipsync {
namespace {

using Json = nlohmann::json;
namespace fs = std::filesystem;

// First byte of a frame.
constexpr char kJson = 1, kData = 2, kHash = 3;
constexpr size_t kDataHeader = 17;  // Type, transfer, file, offset.
constexpr size_t kHashFrame = kDataHeader + 32;
constexpr uint64_t kBlock = 4ull << 20;  // Checked, and resumed from, one by one.
constexpr size_t kMaxJson = 4u << 20;
constexpr size_t kInlineText = 32 * 1024;
constexpr size_t kMaxMeetingText = 512;
constexpr size_t kPageBytes = 48 * 1024;
constexpr size_t kMaxEntries = 4'000'000;
constexpr size_t kKeptOffers = 16, kKeptWaiting = 32, kSeen = 1024;
constexpr uint64_t kKeptBytes = 64ull << 20;
constexpr int64_t kHandshakeMs = 15000;
constexpr int64_t kInboxMs = 10 * 60 * 1000, kStaleInboxMs = 24LL * 3600 * 1000;
constexpr int kMaxDamaged = 3;

void Put32(std::string& out, uint32_t value) {
  for (int i = 0; i < 4; ++i) out += static_cast<char>(value >> (8 * i));
}
void Put64(std::string& out, uint64_t value) {
  for (int i = 0; i < 8; ++i) out += static_cast<char>(value >> (8 * i));
}
uint64_t Get(std::string_view in, size_t at, int bytes) {
  uint64_t value = 0;
  for (int i = 0; i < bytes; ++i)
    value |= uint64_t(static_cast<unsigned char>(in[at + i])) << (8 * i);
  return value;
}
std::string FrameHeader(char type, uint32_t transfer, uint32_t file, uint64_t offset) {
  std::string frame(1, type);
  Put32(frame, transfer);
  Put32(frame, file);
  Put64(frame, offset);
  return frame;
}

const char* KindName(Kind kind) {
  return kind == Kind::Text ? "text" : kind == Kind::Image ? "image" : "files";
}
const char* SourceName(Source source) {
  return source == Source::Screenshot  ? "screenshot"
         : source == Source::Recording ? "recording"
                                       : "copy";
}

Json Encode(const Item& item) {
  Json preview = Json::object();
  if (!item.preview.text.empty()) preview["text"] = CleanUtf8(item.preview.text);
  if (!item.preview.thumbnail.empty()) preview["image"] = Base64(item.preview.thumbnail);
  if (item.preview.width) preview["w"] = item.preview.width;
  if (item.preview.height) preview["h"] = item.preview.height;
  if (item.preview.duration_ms) preview["ms"] = item.preview.duration_ms;
  if (!item.preview.names.empty()) {
    preview["names"] = Json::array();
    for (const auto& name : item.preview.names) preview["names"].push_back(CleanUtf8(name));
  }
  return {{"t", "item"},          {"id", item.id},
          {"stamp", item.stamp},  {"kind", KindName(item.kind)},
          {"mime", item.mime},    {"size", item.size},
          {"count", item.count},  {"hash", item.hash},
          {"source", SourceName(item.source)},
          {"replaces", item.replaces},
          {"preview", std::move(preview)}};
}

std::string Clip(std::string text, size_t limit) {
  if (text.size() > limit) {
    text.resize(limit);
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xc0) == 0x80)
      text.pop_back();
    if (!text.empty() && static_cast<unsigned char>(text.back()) >= 0xc0) text.pop_back();
  }
  return text;
}

// Throws when a field has the wrong type.
std::optional<Item> Decode(const Json& message) {
  Item item;
  item.id = message.at("id").get<std::string>();
  item.stamp = message.at("stamp").get<int64_t>();
  const auto kind = message.at("kind").get<std::string>();
  if (kind == "text") item.kind = Kind::Text;
  else if (kind == "image") item.kind = Kind::Image;
  else if (kind == "files") item.kind = Kind::Files;
  else return std::nullopt;
  item.mime = Clip(message.value("mime", ""), 128);
  item.size = message.at("size").get<uint64_t>();
  item.count = message.value("count", 0u);
  item.hash = message.value("hash", "");
  const auto source = message.value("source", "copy");
  item.source = source == "screenshot"  ? Source::Screenshot
                : source == "recording" ? Source::Recording
                                        : Source::Copy;
  item.replaces = message.value("replaces", "");
  if (!IsHex(item.id, 16) || (!item.replaces.empty() && !IsHex(item.replaces, 16)) ||
      item.size > uint64_t(INT64_MAX) ||
      (item.kind == Kind::Files ? !item.count || item.count > kMaxEntries
                                : !item.size || !IsHex(item.hash, 32)))
    return std::nullopt;
  const auto preview = message.value("preview", Json::object());
  item.preview.text = Clip(CleanUtf8(preview.value("text", "")), 4096);
  if (const auto image = preview.value("image", ""); image.size() <= 128 * 1024)
    item.preview.thumbnail = Unbase64(image);
  item.preview.width = preview.value("w", 0u);
  item.preview.height = preview.value("h", 0u);
  item.preview.duration_ms = preview.value("ms", uint64_t{0});
  for (const auto& name : preview.value("names", Json::array()))
    if (item.preview.names.size() < 8)
      item.preview.names.push_back(Clip(CleanUtf8(name.get<std::string>()), 512));
  return item;
}

fs::path PathOf(const std::string& utf8) {
#if defined(__cpp_char8_t)
  return fs::path(std::u8string(utf8.begin(), utf8.end()));
#else
  return fs::u8path(utf8);
#endif
}
std::string Utf8Of(const fs::path& path) {
  const auto text = path.u8string();
  return std::string(text.begin(), text.end());
}
int64_t ModifiedMs(const fs::path& path, std::error_code& ec) {
  const auto time = fs::last_write_time(path, ec);
  return ec ? 0
            : std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch())
                  .count();
}

// A relative path that stays inside the folder it is appended to and that
// every system accepts. Empty when nothing usable is left.
std::string SafePath(const std::string& path) {
  if (path.size() > 8192) return {};
  std::string result;
  for (size_t at = 0; at <= path.size();) {
    const auto slash = std::min(path.find('/', at), path.size());
    const auto part = path.substr(at, slash - at);
    at = slash + 1;
    if (part.empty() || part == ".") continue;
    if (part == "..") return {};
    if (!result.empty()) result += '/';
    result += file_transfer::Session::SafeName(part);
  }
  return result;
}

// Whether the file behind an entry is still what was listed.
bool Unchanged(const LocalCopy& copy, size_t index) {
  const auto& entry = copy.entries[index];
  if (!copy.sources.empty())
    return copy.sources[index]->Size() == entry.size &&
           copy.sources[index]->Modified() == entry.modified;
  std::error_code ec;
  return fs::file_size(copy.origins[index], ec) == entry.size && !ec &&
         ModifiedMs(copy.origins[index], ec) == entry.modified && !ec;
}

std::string TextName(const Item& item) {
  const auto extension = item.kind == Kind::Text        ? ".txt"
                         : item.mime == "image/jpeg"    ? ".jpg"
                         : item.mime == "image/tiff"    ? ".tiff"
                         : item.mime == "image/webp"    ? ".webp"
                         : item.mime == "image/gif"     ? ".gif"
                         : item.mime == "image/heic"    ? ".heic"
                                                        : ".png";
  return "clipboard-" + item.id.substr(0, 8) + extension;
}

}  // namespace

// ---------------------------------------------------------------------------

struct Hub::Sending {
  uint32_t transfer = 0;
  Item item;
  std::shared_ptr<const LocalCopy> copy;
  size_t file = 0;
  uint64_t offset = 0, total = 0;
  uint64_t before = 0;  // Bytes of the files before `file`.
  std::ifstream input;
  Sha256 block;
  bool open = false;
};

struct Hub::Link {
  int id = 0;
  std::shared_ptr<Transport> transport;
  Handshake handshake;
  int64_t since = 0, heard = 0, spoke = 0;
  bool ready = false, closed = false;
  bool contents = false;  // The path was fit for contents when last looked at.
  std::string fingerprint;
  std::deque<std::unique_ptr<Sending>> sending;
  struct Outgoing {
    Delivery delivery;
    uint64_t queued = 0;  // Handed to the transport.
    bool all = false;
    int64_t reported_at = 0;
  };
  std::vector<Outgoing> outgoing;
  int64_t pace = 0;  // How often the other side wants to hear something,
  int64_t told = 0;  // and what it was told about this side.
};

struct Hub::Download {
  Item item;
  std::string key;  // Device it comes from.
  bool automatic = false;
  Transfer report;
  int64_t reported_at = 0;
  uint64_t reported_done = 0;

  std::vector<FileEntry> entries;
  bool listed = false;
  int link = 0;  // Zero while no link carries it.
  uint32_t transfer = 0;

  bool in_memory = false;
  std::string memory;
  fs::path folder, part;
  std::ofstream output;
  size_t file = 0;
  uint64_t finished = 0;   // Bytes of the files before `file`.
  uint64_t verified = 0;   // Checked bytes of the current file.
  uint64_t received = 0;   // Bytes of it, checked or not.
  Sha256 block;
  Sha256 whole;            // Text and pictures only.
  int damaged = 0;

  uint64_t FileSize() const { return listed && file < entries.size() ? entries[file].size : 0; }
};

Hub::Hub(Host& host, Signer signer, PeerInfo self,
         std::function<bool(const std::string&)> allowed)
    : host_(host),
      signer_(std::move(signer)),
      fingerprint_(Fingerprint(signer_.public_key)),
      self_(std::move(self)),
      allowed_(std::move(allowed)) {}
Hub::~Hub() {
  for (auto& [id, link] : links_)
    if (!link->closed) link->transport->Close();
}

void Hub::Configure(const Settings& settings) {
  const bool first = settings_.inbox.empty() && !settings.inbox.empty();
  const bool pace = settings_.ping_ms != settings.ping_ms;
  settings_ = settings;
  self_.ping_ms = settings.ping_ms;
  // A phone whose screen went dark. Without this the other side would go on
  // waking it at the old pace.
  if (pace)
    for (auto& [id, link] : links_)
      if (link->ready) TellPace(*link);
  if (!first) return;
  // Leftovers of an earlier run. Recent ones may still be on the clipboard.
  std::error_code ec;
  const auto now = fs::file_time_type::clock::now();
  for (fs::directory_iterator it(settings_.inbox, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code entry;
    const auto written = fs::last_write_time(it->path(), entry);
    if (!IsHex(Utf8Of(it->path().filename()), 16) || entry) continue;
    if (now - written > std::chrono::milliseconds(kStaleInboxMs)) fs::remove_all(it->path(), entry);
    else expiring_[Utf8Of(it->path().filename())] = host_.Now() + kStaleInboxMs;
  }
}

// --- Links -----------------------------------------------------------------

int Hub::Attach(std::shared_ptr<Transport> transport, Handshake::Purpose purpose,
                std::string expected_key) {
  Handshake::Config config;
  config.signer = signer_;
  config.self = self_;
  config.allowed = allowed_;
  config.now = [this] { return host_.Now(); };
  config.pairing_open = pairing_open_;
  const auto now = host_.Now();
  const int id = next_link_++;
  const bool initiator = transport->Initiator();
  const auto binding = transport->Binding();
  auto link = std::unique_ptr<Link>(
      new Link{id, std::move(transport),
               Handshake(std::move(config), initiator, binding, purpose, std::move(expected_key)),
               now, now, now, false, false, false, {}, {}});
  auto& added = *links_.emplace(id, std::move(link)).first->second;
  added.told = self_.ping_ms;
  for (const auto& message : added.handshake.Begin()) SendJson(added, message);
  return id;
}

void Hub::SendJson(Link& link, const Json& message) {
  if (link.closed) return;
  link.spoke = host_.Now();
  link.transport->Send(std::string(1, kJson) +
                       message.dump(-1, ' ', false, Json::error_handler_t::replace));
}

void Hub::TellPace(Link& link) {
  link.told = settings_.ping_ms;
  SendJson(link, {{"t", "pace"}, {"ms", link.told}});
}

void Hub::SetSelf(PeerInfo self) {
  self.ping_ms = self_.ping_ms;  // Configure() sets it.
  const bool moved = self.meeting != self_.meeting;
  self_ = std::move(self);
  if (!moved) return;
  for (auto& [id, link] : links_)
    if (link->ready) SendJson(*link, {{"t", "meet"}, {"at", self_.meeting}});
}

void Hub::Closed(int id) { End(id, {}); }

void Hub::End(int id, const std::string& why) {
  const auto found = links_.find(id);
  if (found == links_.end()) return;
  auto link = std::move(found->second);
  links_.erase(found);
  link->closed = true;
  const bool ready = link->ready;
  const auto key = link->handshake.peer_key();
  if (link->handshake.purpose() == Handshake::Purpose::Pair)
    host_.PairingChanged(id, link->handshake.peer(), {});
  retired_.push_back(std::move(link));
  std::vector<std::string> cut;
  for (auto& [item, download] : downloads_)
    if (download->link == id) {
      download->link = 0;
      cut.push_back(item);
    }
  ContinueAll(cut);
  for (auto it = listings_.begin(); it != listings_.end();)
    it = it->second.link == id ? listings_.erase(it) : std::next(it);
  if (!ready) return;
  if (!LinkTo(key)) host_.LinkEnded(key, why);
  host_.LinksChanged();
}

void Hub::Drop(int id, const std::string& why) {
  const auto found = links_.find(id);
  if (found == links_.end()) return;
  const auto transport = found->second->transport;
  End(id, why);
  transport->Close();
}

void Hub::Disconnect(const std::string& key, const std::string& reason) {
  std::vector<int> ids;
  for (auto& [id, link] : links_)
    if (link->handshake.peer_key() == key) {
      if (link->ready) SendJson(*link, {{"t", "bye"}, {"why", reason}});
      ids.push_back(id);
    }
  for (const int id : ids) Drop(id);
}
void Hub::DisconnectAll(const std::string& reason) {
  std::vector<int> ids;
  for (auto& [id, link] : links_) {
    if (link->ready) SendJson(*link, {{"t", "bye"}, {"why", reason}});
    ids.push_back(id);
  }
  for (const int id : ids) Drop(id);
}

void Hub::RosterChanged() {
  std::vector<int> drop;
  for (auto& [id, link] : links_)
    if (link->ready && !allowed_(link->handshake.peer_key())) drop.push_back(id);
  for (const int id : drop) Drop(id);
}

void Hub::ConfirmPairing(int id, bool same) {
  const auto found = links_.find(id);
  if (found == links_.end()) return;
  auto& link = *found->second;
  if (!same) {
    SendJson(link, {{"t", "refuse"}});
    Drop(id);
    return;
  }
  Handshake::Messages replies;
  const auto state = link.handshake.Confirm(replies);
  for (const auto& reply : replies) SendJson(link, reply);
  // The other side closes the connection once it has read this.
  if (state == Handshake::State::Paired)
    host_.Paired(link.handshake.peer_key(), link.handshake.peer());
}

void Hub::Receive(int id, std::string_view frame) {
  const auto found = links_.find(id);
  if (found == links_.end() || frame.empty()) return;
  auto& link = *found->second;
  link.heard = host_.Now();
  if (frame[0] == kData || frame[0] == kHash) {
    if (!link.ready) return Drop(id);
    return frame[0] == kData ? TakeData(link, frame) : TakeHash(link, frame);
  }
  if (frame[0] != kJson || frame.size() > (link.ready ? kMaxJson : 8192)) return Drop(id);
  const auto message = Json::parse(frame.begin() + 1, frame.end(), nullptr, false);
  if (!message.is_object()) return Drop(id);

  if (!link.ready) {
    Handshake::Messages replies;
    const auto before = link.handshake.state();
    const auto state = link.handshake.Handle(message, replies);
    for (const auto& reply : replies) SendJson(link, reply);
    if (state == Handshake::State::Failed) return Drop(id);
    if (state == Handshake::State::Comparing && before != state)
      return host_.PairingChanged(id, link.handshake.peer(), link.handshake.digits());
    if (state == Handshake::State::Paired) {
      if (before != state) host_.Paired(link.handshake.peer_key(), link.handshake.peer());
      return Drop(id);
    }
    if (state == Handshake::State::Ready) Ready(link);
    return;
  }

  try {
    const auto type = message.value("t", "");
    if (type == "item") Offered(link, message);
    else if (type == "list") ServeManifest(link, message);
    else if (type == "page") TakeManifest(link, message);
    else if (type == "get") Serve(link, message);
    else if (type == "stop") {
      const auto transfer = message.at("x").get<uint32_t>();
      link.sending.erase(std::remove_if(link.sending.begin(), link.sending.end(),
                                        [&](const auto& s) { return s->transfer == transfer; }),
                         link.sending.end());
    } else if (type == "gone") {
      const auto item = message.at("id").get<std::string>();
      // A list that will not come must not keep anybody from asking again.
      if (const auto listing = listings_.find(item);
          listing != listings_.end() && listing->second.link == link.id)
        listings_.erase(listing);
      const auto download = downloads_.find(item);
      if (download != downloads_.end() && download->second->key == link.handshake.peer_key())
        Fail(*download->second, message.value("why", "") == "changed"
                                    ? Transfer::Error::Changed
                                    : Transfer::Error::Unavailable);
    } else if (type == "pace") {
      link.pace = std::clamp<int64_t>(message.at("ms").get<int64_t>(), 5000, 600000);
    } else if (type == "ping") {
      SendJson(link, {{"t", "pong"}});
    } else if (type == "meet") {
      const auto meeting = message.at("at").get<std::string>();
      if (meeting.size() <= kMaxMeetingText)
        host_.MeetingChanged(link.handshake.peer_key(), meeting);
    } else if (type == "bye") {
      Drop(id, message.value("why", ""));
    }
  } catch (const Json::exception&) {
    Drop(id);
  }
}

Hub::Link* Hub::LinkTo(const std::string& key) {
  for (auto& [id, link] : links_)
    if (link->ready && link->handshake.peer_key() == key) return link.get();
  return nullptr;
}

void Hub::Ready(Link& link) {
  link.fingerprint = Fingerprint(link.handshake.peer_key());
  // The local network is preferred. Apart from that, both sides may have dialled
  // at once. They agree on the connection that the device with the lower
  // fingerprint made; of two from one side, on the newer.
  if (auto* other = LinkTo(link.handshake.peer_key())) {
    const bool across = link.transport->AcrossNetworks();
    const bool newer = across != other->transport->AcrossNetworks()
                           ? !across
                           : other->transport->Initiator() == link.transport->Initiator() ||
                                 link.transport->Initiator() == (fingerprint_ < link.fingerprint);
    link.ready = true;
    Drop(newer ? other->id : link.id);
    if (!newer) return;
  }
  link.ready = true;
  link.pace = link.handshake.peer().ping_ms;
  if (link.told != settings_.ping_ms) TellPace(link);
  LinkInfo info{link.handshake.peer_key(), link.fingerprint, link.handshake.peer(),
                link.transport->MayCarryContents(), link.transport->AcrossNetworks()};
  host_.LinkReady(info, link.transport->Endpoint());
  host_.LinksChanged();
  if (link.transport->MayCarryContents()) Opened(link);
}

// Contents may pass from now on.
void Hub::Opened(Link& link) {
  link.contents = true;
  // The other device may have missed what was copied last. It decides by the
  // age whether to take it at once or only to show it. That it was told before
  // does not mean that it still knows: phones end apps, and an extension of the
  // same phone may have been here in between. If it does know, it ignores this.
  if (!offers_.empty() && offers_.front().item.id == current_id_)
    Announce(link, offers_.front(), true);
  std::vector<std::string> waiting;
  for (auto& [item, download] : downloads_)
    if (!download->link && download->key == link.handshake.peer_key()) waiting.push_back(item);
  ContinueAll(waiting);
}

void Hub::ContinueAll(const std::vector<std::string>& items) {
  for (const auto& item : items)
    if (const auto found = downloads_.find(item); found != downloads_.end())
      Continue(*found->second);
}

std::vector<LinkInfo> Hub::Links() const {
  std::vector<LinkInfo> result;
  for (const auto& [id, link] : links_)
    if (link->ready)
      result.push_back({link->handshake.peer_key(), link->fingerprint, link->handshake.peer(),
                        link->transport->MayCarryContents(), link->transport->AcrossNetworks()});
  return result;
}
bool Hub::Linked(const std::string& key) const {
  return std::any_of(links_.begin(), links_.end(), [&](const auto& entry) {
    return entry.second->ready && entry.second->handshake.peer_key() == key;
  });
}

// --- Copies made here ------------------------------------------------------

void Hub::SetBaseline(int64_t stamp) {
  if (current_.stamp >= stamp) return;
  current_ = {stamp, fingerprint_};
  current_id_.clear();
}

std::string Hub::Copied(LocalCopy copy) {
  const auto now = host_.Now();
  Item item;
  item.stamp = copy.copied_at ? std::min(copy.copied_at, now + 1000)
                              : std::max(now, current_.stamp + 1);
  const Order order{item.stamp, fingerprint_};
  const bool completes = current_id_.empty() && current_.origin == fingerprint_ &&
                         current_.stamp == item.stamp;
  const bool newest = completes || current_ < order;
  if (newest) {
    current_ = order;
    current_id_.clear();
    Supersede();
  }
  const bool files = copy.kind == Kind::Files;
  if (!settings_.send[static_cast<int>(copy.kind)] || !newest ||
      (files ? copy.entries.empty() ||
                   copy.entries.size() !=
                       (copy.sources.empty() ? copy.origins.size() : copy.sources.size()) ||
                   copy.entries.size() > kMaxEntries
             : !copy.bytes || copy.bytes->empty()))
    return {};
  item.id = RandomHex(16);
  item.origin = fingerprint_;
  item.kind = copy.kind;
  item.mime = copy.mime;
  item.source = copy.source;
  item.replaces = copy.replaces;
  item.preview = copy.preview;
  if (files) {
    item.count = static_cast<uint32_t>(copy.entries.size());
    for (const auto& entry : copy.entries) item.size += entry.size;
  } else {
    item.size = copy.bytes->size();
    item.hash = Sha256Hex(*copy.bytes);
  }
  current_id_ = item.id;
  offers_.push_front({item, std::make_shared<const LocalCopy>(std::move(copy)), {}});

  // Earlier copies stay readable for a while, because a download of one may be
  // running. File lists cost little; texts and pictures only within a budget.
  uint64_t kept = 0;
  for (auto it = offers_.begin(); it != offers_.end();) {
    const auto bytes = it->copy->bytes ? it->copy->bytes->size() : 0;
    const auto index = static_cast<size_t>(it - offers_.begin());
    if (index && (index >= kKeptOffers || kept + bytes > kKeptBytes)) {
      it = offers_.erase(it);
      continue;
    }
    kept += bytes;
    ++it;
  }
  for (auto& [id, link] : links_)
    if (link->ready) Announce(*link, offers_.front(), false);
  return item.id;
}

int64_t Hub::CopiedPrivately() {
  current_ = {std::max(host_.Now(), current_.stamp + 1), fingerprint_};
  current_id_.clear();
  Supersede();
  return current_.stamp;
}

void Hub::Announce(Link& link, Offer& offer, bool catch_up) {
  if (!link.transport->MayCarryContents()) return;
  auto message = Encode(offer.item);
  if (catch_up) message["age"] = std::max<int64_t>(0, host_.Now() - offer.item.stamp);
  if (offer.item.kind == Kind::Text && offer.item.size <= kInlineText)
    message["text"] = *offer.copy->bytes;
  offer.peers.insert(link.handshake.peer_key());
  SendJson(link, message);
  if (message.contains("text")) Deliver(link, offer.item, offer.item.size, true);
}

void Hub::Deliver(Link& link, const Item& item, uint64_t done, bool all) {
  auto& list = link.outgoing;
  auto it = std::find_if(list.begin(), list.end(),
                         [&](const auto& o) { return o.delivery.item == item.id; });
  if (it == list.end()) {
    Link::Outgoing outgoing;
    outgoing.delivery.item = item.id;
    outgoing.delivery.key = link.handshake.peer_key();
    outgoing.delivery.total = item.size;
    it = list.insert(list.end(), std::move(outgoing));
  }
  it->queued = done;
  it->all = all;
}
void Hub::ReportDeliveries(Link& link) {
  if (link.outgoing.empty()) return;
  const auto now = host_.Now();
  const uint64_t queued = link.transport->Queued();
  for (auto it = link.outgoing.begin(); it != link.outgoing.end();) {
    auto& delivery = it->delivery;
    // Paused, cancelled or changed. It comes back with the next request.
    if (!it->all && std::none_of(link.sending.begin(), link.sending.end(), [&](const auto& s) {
          return s->item.id == delivery.item;
        })) {
      delivery.active = false;
      host_.DeliveryChanged(delivery);
      it = link.outgoing.erase(it);
      continue;
    }
    delivery.completed = it->all && !queued;
    delivery.active = !delivery.completed;
    delivery.done = delivery.completed ? delivery.total
                                       : it->queued - std::min<uint64_t>(it->queued, queued);
    if (delivery.completed || now - it->reported_at >= 200 || now < it->reported_at) {
      it->reported_at = now;
      host_.DeliveryChanged(delivery);
    }
    it = delivery.completed ? link.outgoing.erase(it) : std::next(it);
  }
}

void Hub::ServeManifest(Link& link, const Json& message) {
  const auto id = message.at("id").get<std::string>();
  const auto from = message.at("from").get<size_t>();
  const auto offer = std::find_if(offers_.begin(), offers_.end(), [&](const auto& o) {
    return o.item.id == id && o.peers.count(link.handshake.peer_key());
  });
  if (offer == offers_.end() || !link.transport->MayCarryContents())
    return SendJson(link, {{"t", "gone"}, {"id", id}});
  auto rows = Json::array();
  size_t bytes = 0, at = from;
  const auto& entries = offer->copy->entries;
  for (; at < entries.size() && bytes < kPageBytes; ++at) {
    rows.push_back({entries[at].path, entries[at].size, entries[at].directory ? 1 : 0});
    bytes += entries[at].path.size() + 24;
  }
  SendJson(link, {{"t", "page"}, {"id", id}, {"from", from}, {"rows", std::move(rows)}});
  // Folders and empty files are never asked for.
  if (at == entries.size() && !offer->item.size) Deliver(link, offer->item, 0, true);
}

void Hub::Serve(Link& link, const Json& message) {
  const auto id = message.at("id").get<std::string>();
  auto sending = std::make_unique<Sending>();
  sending->transfer = message.at("x").get<uint32_t>();
  sending->file = message.at("file").get<size_t>();
  sending->offset = message.at("offset").get<uint64_t>();
  const auto offer = std::find_if(offers_.begin(), offers_.end(), [&](const auto& o) {
    return o.item.id == id && o.peers.count(link.handshake.peer_key());
  });
  if (offer == offers_.end() || sending->offset % kBlock || link.sending.size() >= 16)
    return SendJson(link, {{"t", "gone"}, {"id", id}});
  sending->item = offer->item;
  sending->copy = offer->copy;
  link.sending.push_back(std::move(sending));
}

// Sends one piece. False when this transfer is over.
bool Hub::PumpOne(Link& link, Sending& s) {
  const bool files = s.item.kind == Kind::Files;
  const auto gone = [&](const char* why) {
    SendJson(link, {{"t", "gone"}, {"id", s.item.id}, {"why", why}});
    return false;
  };
  if (!s.open) {
    // Folders and empty files are complete once the receiver has the list.
    if (files)
      while (s.file < s.copy->entries.size() &&
             (s.copy->entries[s.file].directory || !s.copy->entries[s.file].size))
        ++s.file;
    if (s.file >= (files ? s.copy->entries.size() : 1)) {
      Deliver(link, s.item, s.item.size, true);
      return false;
    }
    if (files) {
      s.before = 0;
      for (size_t i = 0; i < s.file; ++i) s.before += s.copy->entries[i].size;
    }
    if (files) {
      if (!Unchanged(*s.copy, s.file)) return gone("changed");
      if (s.copy->sources.empty()) {
        s.input = std::ifstream(s.copy->origins[s.file], std::ios::binary);
        s.input.seekg(static_cast<std::streamoff>(s.offset));
        if (!s.input) return gone("changed");
      }
      s.total = s.copy->entries[s.file].size;
    } else {
      s.total = s.copy->bytes->size();
    }
    if (s.offset >= s.total) return gone("changed");
    s.open = true;
  }

  const auto block_end = std::min(s.total, (s.offset / kBlock + 1) * kBlock);
  const auto size = static_cast<size_t>(
      std::min<uint64_t>(link.transport->MaxPayload(), block_end - s.offset));
  auto frame = FrameHeader(kData, s.transfer, static_cast<uint32_t>(s.file), s.offset);
  if (files) {
    frame.resize(kDataHeader + size);
    auto* data = frame.data() + kDataHeader;
    size_t got = 0;
    if (s.copy->sources.empty()) {
      s.input.read(data, static_cast<std::streamsize>(size));
      got = static_cast<size_t>(s.input.gcount());
    } else {
      got = s.copy->sources[s.file]->Read(s.offset, data, size);
    }
    if (got != size) return gone("changed");
    file_budget_ -= static_cast<double>(size);
  } else {
    frame.append(*s.copy->bytes, static_cast<size_t>(s.offset), size);
  }
  s.block.Update(std::string_view(frame).substr(kDataHeader));
  const auto block = s.offset / kBlock * kBlock;
  s.offset += size;
  Deliver(link, s.item, s.before + s.offset, s.before + s.offset >= s.item.size);
  link.spoke = host_.Now();
  link.transport->Send(std::move(frame));
  if (s.offset != block_end) return true;
  link.transport->Send(
      FrameHeader(kHash, s.transfer, static_cast<uint32_t>(s.file), block) + s.block.Finish());
  if (s.offset != s.total) return true;
  // The file may have been written to while it was being read.
  if (files && !Unchanged(*s.copy, s.file)) return gone("changed");
  s.input = {};
  s.open = false;
  s.offset = 0;
  ++s.file;
  return files && s.file < s.copy->entries.size();
}

void Hub::Pump(Link& link) {
  constexpr size_t kRound = 8u << 20;  // Give other links their turn.
  size_t sent = 0;
  while (!link.closed && !link.sending.empty() && sent < kRound &&
         link.transport->Queued() < link.transport->HighWater()) {
    if (!link.transport->MayCarryContents()) return;
    auto sending = std::move(link.sending.front());
    link.sending.pop_front();
    if (settings_.files_per_second && sending->item.kind == Kind::Files && file_budget_ <= 0) {
      link.sending.push_back(std::move(sending));
      // Texts and pictures do not wait for the files' share.
      if (std::all_of(link.sending.begin(), link.sending.end(),
                      [](const auto& s) { return s->item.kind == Kind::Files; }))
        return;
      continue;
    }
    if (PumpOne(link, *sending)) link.sending.push_back(std::move(sending));
    sent += link.transport->MaxPayload();
  }
}

// --- Copies made elsewhere -------------------------------------------------

void Hub::Remember(const std::string& id) {
  if (!seen_.insert(id).second) return;
  seen_order_.push_back(id);
  if (seen_order_.size() > kSeen) {
    seen_.erase(seen_order_.front());
    seen_order_.pop_front();
  }
}

// Something newer is on its way or was copied here: stop what was fetched only
// because it was the newest. What the user asked for goes on.
void Hub::Supersede() {
  std::vector<std::string> stop;
  for (const auto& [id, download] : downloads_)
    if (download->automatic && id != pending_id_) stop.push_back(id);
  if (pending_ < current_ && !pending_id_.empty()) {
    const auto found = downloads_.find(pending_id_);
    if (found != downloads_.end() && found->second->automatic) stop.push_back(pending_id_);
    pending_id_.clear();
  }
  for (const auto& id : stop) Cancel(id);
  const auto now = host_.Now();
  for (const auto& [id, contents] : received_)
    if (id != current_id_ && !expiring_.count(id)) expiring_[id] = now + kInboxMs;
}

void Hub::Offered(Link& link, const Json& message) {
  auto decoded = Decode(message);
  if (!decoded) return;
  auto& item = *decoded;
  const auto key = link.handshake.peer_key();
  if (seen_.count(item.id)) return;
  if (!settings_.receive[static_cast<int>(item.kind)] || !allowed_(key) ||
      !link.transport->MayCarryContents())
    return;
  Remember(item.id);
  item.origin = link.fingerprint;
  const auto now = host_.Now();
  // The clocks are compared to within the time that a message takes.
  item.stamp = std::min(item.stamp + link.handshake.clock_correction(), now + 1000);
  const Order order{item.stamp, item.origin};
  const bool late = message.contains("age") && message.at("age").get<int64_t>() > settings_.catch_up_ms;
  const bool newest = !late && current_ < order && (pending_id_.empty() || pending_ < order);

  waiting_[item.id] = {item, key};
  waiting_order_.push_back(item.id);
  if (waiting_order_.size() > kKeptWaiting) {
    waiting_.erase(waiting_order_.front());
    waiting_order_.pop_front();
  }
  if (!newest) {
    // Older than what is on the clipboard. Offer it only after a long absence.
    if (late && current_ < order) host_.ItemArrived(item, false);
    return;
  }

  std::string text;
  if (item.kind == Kind::Text && message.contains("text")) {
    text = message.at("text").get<std::string>();
    if (text.size() != item.size || Sha256Hex(text) != item.hash) return;
  }
  pending_ = order;
  pending_id_ = item.id;
  if (!text.empty()) {
    Supersede();
    host_.ItemArrived(item, true);
    Contents contents;
    contents.bytes = std::make_shared<const std::string>(std::move(text));
    received_[item.id] = contents;
    host_.Apply(item, contents);
    return;
  }
  const bool fetch = item.kind == Kind::Text ||
                     item.size <= (item.kind == Kind::Image ? settings_.fetch_images
                                                            : settings_.fetch_files);
  Supersede();
  host_.ItemArrived(item, fetch);
  if (fetch) return Start(item, key, true);
  // Pasting fetches it, so it takes the place of what was copied before.
  current_ = order;
  current_id_ = item.id;
  pending_id_.clear();
}

void Hub::Applied(const std::string& id, bool ok) {
  if (id != pending_id_) return;
  if (ok) {
    current_ = pending_;
    current_id_ = id;
  }
  pending_id_.clear();
  Supersede();
}

bool Hub::Fetch(const std::string& id) {
  if (const auto running = downloads_.find(id); running != downloads_.end()) {
    running->second->automatic = false;
    return true;
  }
  const auto waiting = waiting_.find(id);
  if (waiting == waiting_.end() || received_.count(id)) return received_.count(id) != 0;
  Start(waiting->second.first, waiting->second.second, false);
  return downloads_.count(id) != 0;
}

void Hub::Start(Item item, const std::string& key, bool automatic) {
  auto owned = std::make_unique<Download>();
  auto& download = *owned;
  const auto id = item.id;
  download.item = std::move(item);
  download.key = key;
  download.automatic = automatic;
  download.report.item = id;
  download.report.total = download.item.size;
  download.in_memory =
      download.item.kind != Kind::Files && download.item.size <= settings_.memory;
  downloads_[id] = std::move(owned);
  if (download.item.kind != Kind::Files) {
    download.entries = {{TextName(download.item), download.item.size, 0, false}};
    download.listed = true;
  }
  if (!download.in_memory) {
    std::error_code ec;
    download.folder = settings_.inbox / id;
    fs::create_directories(download.folder / "files", ec);
    if (settings_.inbox.empty() || ec) return Fail(download, Transfer::Error::Storage);
    const auto space = fs::space(download.folder, ec);
    const uint64_t reserve = automatic ? settings_.reserve : 64ull << 20;
    if (!ec && (space.available < reserve || space.available - reserve < download.item.size)) {
      if (!automatic) return Fail(download, Transfer::Error::NoSpace);
      // Leave the decision to the user; a paste or a tap still fetches it.
      current_ = pending_;
      current_id_ = id;
      pending_id_.clear();
      return Fail(download, Transfer::Error::NoSpace);
    }
  }
  Continue(download);
}

// Asks for the next piece over whatever link leads to the device.
void Hub::Continue(Download& download) {
  if (download.report.state == Transfer::State::Paused) return;
  auto* link = LinkTo(download.key);
  if (!link) {
    download.report.state = Transfer::State::Waiting;
    return Report(download);
  }
  download.link = link->id;
  download.report.state = Transfer::State::Receiving;
  if (!download.listed) {
    SendJson(*link, {{"t", "list"}, {"id", download.item.id}, {"from", download.entries.size()}});
    return Report(download);
  }
  // Everything after the last checked block comes again.
  if (download.file < download.entries.size()) {
    download.received = download.verified;
    download.block.Finish();
    if (download.in_memory) download.memory.resize(static_cast<size_t>(download.verified));
    if (!OpenNext(download)) return;
  }
  download.transfer = next_transfer_++;
  SendJson(*link, {{"t", "get"},
                   {"x", download.transfer},
                   {"id", download.item.id},
                   {"file", download.file},
                   {"offset", download.verified}});
  Report(download);
}

namespace {
// Appends one page. False for something that no honest device sends.
bool ReadRows(const Json& rows, std::vector<FileEntry>& entries) {
  if (!rows.is_array() || rows.empty()) return false;
  for (const auto& row : rows) {
    FileEntry entry;
    entry.path = SafePath(CleanUtf8(row.at(0).get<std::string>()));
    entry.size = row.at(1).get<uint64_t>();
    entry.directory = row.at(2).get<int>() != 0;
    if (entry.path.empty() || (entry.directory && entry.size)) return false;
    entries.push_back(std::move(entry));
  }
  return true;
}
}  // namespace

bool Hub::List(const std::string& id) {
  const auto waiting = waiting_.find(id);
  if (waiting == waiting_.end() || waiting->second.first.kind != Kind::Files) return false;
  auto* link = LinkTo(waiting->second.second);
  if (!link || listings_.count(id)) return link != nullptr;
  listings_[id].link = link->id;
  SendJson(*link, {{"t", "list"}, {"id", id}, {"from", 0}});
  return true;
}

void Hub::TakeManifest(Link& link, const Json& message) {
  const auto item_id = message.at("id").get<std::string>();
  if (const auto listing = listings_.find(item_id);
      listing != listings_.end() && listing->second.link == link.id &&
      message.at("from").get<size_t>() == listing->second.entries.size()) {
    auto& entries = listing->second.entries;
    const auto waiting = waiting_.find(item_id);
    if (waiting == waiting_.end() || !ReadRows(message.at("rows"), entries) ||
        entries.size() > waiting->second.first.count) {
      listings_.erase(listing);
    } else if (entries.size() < waiting->second.first.count) {
      SendJson(link, {{"t", "list"}, {"id", item_id}, {"from", entries.size()}});
    } else {
      const auto done = std::move(entries);
      const auto item = waiting->second.first;
      listings_.erase(listing);
      host_.Listed(item, done);
    }
    return;
  }
  const auto found = downloads_.find(item_id);
  if (found == downloads_.end()) return;
  auto& download = *found->second;
  if (download.link != link.id || download.listed ||
      message.at("from").get<size_t>() != download.entries.size())
    return;
  if (!ReadRows(message.at("rows"), download.entries))
    return Fail(download, Transfer::Error::Damaged);
  if (download.entries.size() < download.item.count) return Continue(download);
  uint64_t total = 0;
  for (const auto& entry : download.entries) {
    if (entry.size > download.item.size - total) return Fail(download, Transfer::Error::Damaged);
    total += entry.size;
  }
  if (download.entries.size() != download.item.count || total != download.item.size)
    return Fail(download, Transfer::Error::Damaged);
  download.listed = true;
  // Names that another system told apart may be the same here.
  std::set<std::string> taken;
  for (auto& entry : download.entries) {
    if (entry.directory) continue;
    const auto lower = [](std::string text) {
      for (auto& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
      return text;
    };
    const auto path = entry.path;
    for (int n = 2; !taken.insert(lower(entry.path)).second; ++n) {
      const auto dot = path.rfind('.');
      const auto stem = dot == std::string::npos || dot < path.rfind('/') + 1 ? path.size() : dot;
      entry.path = path.substr(0, stem) + " (" + std::to_string(n) + ")" + path.substr(stem);
    }
  }
  // Make folders and empty files, and go to the first file with contents.
  if (!OpenNext(download)) return;
  if (download.file == download.entries.size()) return Finish(download);
  Continue(download);
}

// Opens the file that the next bytes belong to. False when the download ended.
bool Hub::OpenNext(Download& download) {
  if (download.in_memory) return true;
  const auto root = download.folder / "files";
  for (; download.file < download.entries.size(); ++download.file) {
    const auto& entry = download.entries[download.file];
    const auto target = root / PathOf(entry.path);
    std::error_code ec;
    if (entry.directory) {
      fs::create_directories(target, ec);
    } else {
      fs::create_directories(target.parent_path(), ec);
      if (!ec && !entry.size) std::ofstream(target, std::ios::binary).flush();
    }
    if (ec) return Fail(download, Transfer::Error::Storage), false;
    if (entry.size) break;
  }
  if (download.file == download.entries.size()) return true;
  download.part = download.folder / "part";
  std::error_code ec;
  if (download.output.is_open()) download.output.close();
  if (download.verified) {
    fs::resize_file(download.part, download.verified, ec);
    download.output.open(download.part, std::ios::binary | std::ios::app);
  } else {
    download.output.open(download.part, std::ios::binary | std::ios::trunc);
  }
  if (ec || !download.output) return Fail(download, Transfer::Error::Storage), false;
  return true;
}

void Hub::TakeData(Link& link, std::string_view frame) {
  if (frame.size() <= kDataHeader) return Drop(link.id);
  const auto transfer = static_cast<uint32_t>(Get(frame, 1, 4));
  const auto found = std::find_if(downloads_.begin(), downloads_.end(), [&](const auto& entry) {
    return entry.second->link == link.id && entry.second->transfer == transfer;
  });
  if (found == downloads_.end()) return;  // Stopped here, still on its way.
  auto& download = *found->second;
  const auto bytes = frame.substr(kDataHeader);
  if (Get(frame, 5, 4) != download.file || Get(frame, 9, 8) != download.received ||
      bytes.size() > download.FileSize() - download.received)
    return Fail(download, Transfer::Error::Damaged);
  if (download.in_memory) {
    download.memory.append(bytes);
  } else {
    download.output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!download.output) return Fail(download, Transfer::Error::Storage);
  }
  download.block.Update(bytes);
  download.received += bytes.size();
  Report(download, false);
}

void Hub::TakeHash(Link& link, std::string_view frame) {
  if (frame.size() != kHashFrame) return Drop(link.id);
  const auto transfer = static_cast<uint32_t>(Get(frame, 1, 4));
  const auto found = std::find_if(downloads_.begin(), downloads_.end(), [&](const auto& entry) {
    return entry.second->link == link.id && entry.second->transfer == transfer;
  });
  if (found == downloads_.end()) return;
  auto& download = *found->second;
  const auto end = std::min(download.FileSize(), download.verified + kBlock);
  if (Get(frame, 5, 4) != download.file || Get(frame, 9, 8) != download.verified ||
      download.received != end)
    return Fail(download, Transfer::Error::Damaged);
  if (download.block.Finish() != frame.substr(kDataHeader)) {
    if (++download.damaged >= kMaxDamaged) return Fail(download, Transfer::Error::Damaged);
    SendJson(link, {{"t", "stop"}, {"x", download.transfer}});
    return Continue(download);
  }
  download.verified = download.received;
  if (download.verified < download.FileSize()) return;
  if (!FinishFile(download)) return;
  if (download.file == download.entries.size()) return Finish(download);
}

bool Hub::FinishFile(Download& download) {
  download.finished += download.FileSize();
  if (!download.in_memory) {
    download.output.close();
    std::error_code ec;
    if (!download.output.fail()) {
      const auto target =
          download.folder / "files" / PathOf(download.entries[download.file].path);
      fs::rename(download.part, target, ec);
    }
    if (download.output.fail() || ec) return Fail(download, Transfer::Error::Storage), false;
  }
  ++download.file;
  download.verified = download.received = 0;
  download.damaged = 0;
  return OpenNext(download);
}

void Hub::Finish(Download& download) {
  Contents contents;
  const auto item = download.item;
  if (download.in_memory) {
    if (Sha256Hex(download.memory) != item.hash) return Fail(download, Transfer::Error::Damaged);
    contents.bytes = std::make_shared<const std::string>(std::move(download.memory));
  } else {
    std::set<std::string> tops;
    for (const auto& entry : download.entries) {
      const auto top = entry.path.substr(0, entry.path.find('/'));
      if (tops.insert(top).second)
        contents.files.push_back(download.folder / "files" / PathOf(top));
    }
  }
  const bool apply = item.id == pending_id_ || item.id == current_id_;
  if (item.id == current_id_) {
    // Pasted or opened while it was still the newest copy.
    pending_ = current_;
    pending_id_ = item.id;
  }
  download.report.state = Transfer::State::Completed;
  download.report.files = contents.files;
  download.report.done = download.report.total;
  received_[item.id] = contents;
  if (!apply && !contents.files.empty()) expiring_[item.id] = host_.Now() + kStaleInboxMs;
  host_.TransferChanged(download.report);
  downloads_.erase(item.id);
  if (apply) host_.Apply(item, contents);
  else host_.Received(item, contents);
}

void Hub::Fail(Download& download, Transfer::Error error) {
  const auto id = download.item.id;
  if (auto* link = LinkTo(download.key); link && download.transfer)
    SendJson(*link, {{"t", "stop"}, {"x", download.transfer}});
  download.report.state =
      error == Transfer::Error::None ? Transfer::State::Cancelled : Transfer::State::Failed;
  download.report.error = error;
  if (id == pending_id_) pending_id_.clear();
  if (download.output.is_open()) download.output.close();
  std::error_code ec;
  if (!download.folder.empty()) fs::remove_all(download.folder, ec);
  const auto report = download.report;
  downloads_.erase(id);  // `download` is gone.
  host_.TransferChanged(report);
}

void Hub::Report(Download& download, bool force) {
  auto& report = download.report;
  report.done = download.finished + download.received;
  const auto now = host_.Now();
  if (!force && now - download.reported_at < 100) return;
  download.reported_at = now;
  host_.TransferChanged(report);
}

void Hub::Pause(const std::string& id, bool paused) {
  const auto found = downloads_.find(id);
  if (found == downloads_.end()) return;
  auto& download = *found->second;
  if (paused == (download.report.state == Transfer::State::Paused)) return;
  if (paused) {
    if (auto* link = LinkTo(download.key); link && download.transfer)
      SendJson(*link, {{"t", "stop"}, {"x", download.transfer}});
    download.link = 0;
    download.transfer = 0;
    download.report.state = Transfer::State::Paused;
    return Report(download);
  }
  download.report.state = Transfer::State::Waiting;
  Continue(download);
}

void Hub::Cancel(const std::string& id) {
  const auto found = downloads_.find(id);
  if (found != downloads_.end()) Fail(*found->second, Transfer::Error::None);
}

std::optional<Contents> Hub::Find(const std::string& id) const {
  const auto found = received_.find(id);
  return found == received_.end() ? std::nullopt : std::optional<Contents>(found->second);
}

// --- Time ------------------------------------------------------------------

void Hub::CleanInbox(int64_t now) {
  for (auto it = expiring_.begin(); it != expiring_.end();) {
    if (now < it->second || it->first == current_id_ || downloads_.count(it->first)) {
      ++it;
      continue;
    }
    std::error_code ec;
    if (!settings_.inbox.empty()) fs::remove_all(settings_.inbox / it->first, ec);
    received_.erase(it->first);
    it = expiring_.erase(it);
  }
}

bool Hub::Busy() const {
  // A download that is paused or waits for its device has nothing to do.
  if (std::any_of(downloads_.begin(), downloads_.end(),
                  [](const auto& entry) { return entry.second->link != 0; }))
    return true;
  return std::any_of(links_.begin(), links_.end(), [](const auto& entry) {
    return !entry.second->sending.empty() || !entry.second->outgoing.empty();
  });
}

void Hub::Tick() {
  retired_.clear();
  const auto now = host_.Now();
  if (settings_.files_per_second) {
    const double rate = static_cast<double>(settings_.files_per_second);
    file_budget_ = std::min(rate / 4, file_budget_ + rate * std::max<int64_t>(
                                                          0, now - budget_at_) / 1000.0);
  }
  budget_at_ = now;
  std::vector<int> ids;
  for (const auto& [id, link] : links_) ids.push_back(id);
  for (const int id : ids) {
    const auto found = links_.find(id);
    if (found == links_.end()) continue;
    auto& link = *found->second;
    if (!link.ready) {
      // People need longer to compare digits.
      const bool pairing = link.handshake.state() == Handshake::State::Comparing;
      if (now - link.since > (pairing ? 120000 : kHandshakeMs) || now < link.since) Drop(id);
      continue;
    }
    if (now < link.heard) link.heard = link.spoke = now;  // The clock was set back.
    const auto pace = std::max(settings_.ping_ms, link.pace);
    if (now - link.heard > 3 * pace) {
      Drop(id);
      continue;
    }
    if (now - link.spoke >= pace) SendJson(link, {{"t", "ping"}});
    if (link.contents != link.transport->MayCarryContents()) {
      link.contents = !link.contents;
      if (link.contents) Opened(link);
      host_.LinksChanged();
    }
    Pump(link);
    ReportDeliveries(link);
  }
  CleanInbox(now);
}

}  // namespace crossdesk::clipsync

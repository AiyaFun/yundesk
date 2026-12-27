// Several hubs joined in memory, with a clock that the test moves.
#include "clipsync/clip_hub.h"

#include <openssl/evp.h>

#include "clipsync/clip_files.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <list>
#include <random>

using namespace crossdesk::clipsync;
namespace fs = std::filesystem;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #condition << std::endl; \
      std::exit(1);                                                            \
    }                                                                          \
  } while (0)

namespace {

int64_t clock_ms = 1'800'000'000'000;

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

struct Pipe {
  std::deque<std::string> frames;
  size_t bytes = 0;
  bool closed = false;
};
struct End : Transport {
  std::shared_ptr<Pipe> in, out;
  bool initiator = false, contents = true;
  std::string binding;
  size_t sent = 0;
  std::function<void(std::string&)> spoil;
  void Send(std::string frame) override {
    if (out->closed) return;
    if (spoil) spoil(frame);
    sent += frame.size();
    out->bytes += frame.size();
    out->frames.push_back(std::move(frame));
  }
  size_t Queued() const override { return out->bytes; }
  void Close() override { out->closed = true; }
  bool Initiator() const override { return initiator; }
  const std::string& Binding() const override { return binding; }
  bool MayCarryContents() const override { return contents; }
};

struct Machine : Host {
  Signer signer = NewSigner();
  std::string name;
  int64_t skew = 0;
  std::set<std::string> friends;
  bool refuse_writes = false;
  std::unique_ptr<Hub> hub;
  fs::path inbox;

  // The system clipboard.
  std::string board;
  std::vector<fs::path> board_files;
  int writes = 0;
  std::vector<Item> arrived;
  std::vector<bool> fetching;
  std::vector<Transfer> transfers;
  std::string digits;
  int pairing_link = 0;
  std::vector<std::string> paired, ended;

  explicit Machine(std::string label) : name(std::move(label)) {
    inbox = fs::temp_directory_path() / ("clipsync-test-" + RandomHex(8));
    fs::create_directories(inbox);
    Restart();
  }
  ~Machine() override {
    hub.reset();
    std::error_code ec;
    fs::remove_all(inbox, ec);
  }
  void Restart() {
    PeerInfo self;
    self.name = name;
    self.platform = "test";
    self.ids = {"id-" + name};
    hub = std::make_unique<Hub>(*this, signer, self,
                                [this](const std::string& key) { return friends.count(key) != 0; });
    settings.inbox = inbox;
    settings.reserve = 0;
    hub->Configure(settings);
  }
  Settings settings;

  int64_t Now() override { return clock_ms + skew; }
  void Apply(const Item& item, const Contents& contents) override {
    if (!refuse_writes) {
      if (contents.bytes) board = *contents.bytes, board_files.clear();
      else board.clear(), board_files = contents.files;
      ++writes;
    }
    applied.push_back({item.id, !refuse_writes});
  }
  std::vector<std::pair<std::string, bool>> applied;
  std::vector<std::string> received;  // Fetched, but not for the clipboard.
  void Received(const Item&, const Contents& contents) override {
    received.push_back(contents.bytes ? *contents.bytes : std::string{});
  }
  void ItemArrived(const Item& item, bool fetch) override {
    arrived.push_back(item);
    fetching.push_back(fetch);
  }
  void TransferChanged(const Transfer& transfer) override { transfers.push_back(transfer); }
  void Listed(const Item&, const std::vector<FileEntry>& entries) override { listed = entries; }
  std::vector<FileEntry> listed;
  void LinksChanged() override {}
  void LinkReady(const LinkInfo&, const std::string&) override {}
  void PairingChanged(int link, const PeerInfo&, const std::string& text) override {
    pairing_link = link;
    digits = text;
  }
  void Paired(const std::string& key, const PeerInfo&) override { paired.push_back(key); }
  void LinkEnded(const std::string&, const std::string& why) override { ended.push_back(why); }

  std::string Copy(const std::string& text, int64_t copied_at = 0) {
    board = text;
    board_files.clear();
    LocalCopy copy;
    copy.bytes = std::make_shared<const std::string>(text);
    copy.copied_at = copied_at;
    return hub->Copied(std::move(copy));
  }
};

struct Wire {
  Machine *a, *b;
  std::shared_ptr<End> ends[2];
  int links[2];
};
struct Net {
  std::list<Wire> wires;

  Wire& Join(Machine& a, Machine& b, bool same_binding = true,
             Handshake::Purpose purpose = Handshake::Purpose::Link, std::string expected = {}) {
    auto ab = std::make_shared<Pipe>(), ba = std::make_shared<Pipe>();
    Wire wire{&a, &b, {std::make_shared<End>(), std::make_shared<End>()}, {0, 0}};
    wire.ends[0]->in = ba, wire.ends[0]->out = ab, wire.ends[0]->initiator = true;
    wire.ends[1]->in = ab, wire.ends[1]->out = ba;
    wire.ends[0]->binding = "tls-key";
    wire.ends[1]->binding = same_binding ? "tls-key" : "other-key";
    wire.links[1] = b.hub->Attach(wire.ends[1]);
    wire.links[0] = a.hub->Attach(wire.ends[0], purpose, std::move(expected));
    wires.push_back(wire);
    return wires.back();
  }
  static void Cut(Wire& wire) {
    for (int side = 0; side < 2; ++side) {
      wire.ends[side]->out->closed = true;
      wire.ends[side]->out->frames.clear();
    }
  }
  bool Step() {
    bool moved = false;
    for (auto& wire : wires)
      for (int side = 0; side < 2; ++side) {
        auto& machine = side ? *wire.b : *wire.a;
        auto& in = *wire.ends[side]->in;
        if (!wire.links[side]) continue;
        if (!in.frames.empty()) {
          auto frame = std::move(in.frames.front());
          in.frames.pop_front();
          in.bytes -= frame.size();
          machine.hub->Receive(wire.links[side], frame);
          moved = true;
        } else if (in.closed) {
          machine.hub->Closed(std::exchange(wire.links[side], 0));
          moved = true;
        }
      }
    std::set<Machine*> machines;
    for (auto& wire : wires) machines.insert(wire.a), machines.insert(wire.b);
    for (auto* machine : machines) {
      auto applied = std::move(machine->applied);
      machine->applied.clear();
      for (const auto& [id, ok] : applied) machine->hub->Applied(id, ok), moved = true;
      machine->hub->Tick();
    }
    return moved;
  }
  void Settle(int limit = 1'000'000) {
    for (int idle = 0; idle < 3 && limit--;) idle = Step() ? 0 : idle + 1;
  }
};

void Befriend(Machine& a, Machine& b) {
  a.friends.insert(b.signer.public_key);
  b.friends.insert(a.signer.public_key);
}
void Later(int64_t ms) { clock_ms += ms; }

void Write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}
std::string Read(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), {}};
}
std::string Noise(size_t size, unsigned seed) {
  std::mt19937 random(seed);
  std::string text(size, '\0');
  for (auto& c : text) c = static_cast<char>(random());
  return text;
}
LocalCopy FilesOf(const fs::path& root) {
  LocalCopy copy;
  copy.kind = Kind::Files;
  const auto add = [&](const fs::path& path) {
    FileEntry entry;
    entry.path = fs::relative(path, root.parent_path()).generic_string();
    entry.directory = fs::is_directory(path);
    entry.size = entry.directory ? 0 : fs::file_size(path);
    entry.modified = std::chrono::duration_cast<std::chrono::milliseconds>(
                         fs::last_write_time(path).time_since_epoch())
                         .count();
    copy.entries.push_back(entry);
    copy.origins.push_back(path);
  };
  add(root);
  if (fs::is_directory(root))
    for (const auto& entry : fs::recursive_directory_iterator(root)) add(entry.path());
  return copy;
}

void ThreeDevicesAgree() {
  Machine a("a"), b("b"), c("c");
  Befriend(a, b), Befriend(b, c), Befriend(a, c);
  Net net;
  net.Join(a, b), net.Join(b, c), net.Join(c, a);
  net.Settle();
  CHECK(a.hub->Links().size() == 2 && b.hub->Links().size() == 2);
  CHECK(a.hub->Links()[0].peer.ids.size() == 1);

  a.Copy("hello");
  net.Settle();
  CHECK(b.board == "hello" && c.board == "hello");
  // One write each: nothing is passed on and nothing comes back.
  CHECK(a.writes == 0 && b.writes == 1 && c.writes == 1);

  // Two copies at the same moment end the same everywhere.
  for (int round = 0; round < 8; ++round) {
    Later(1000);
    a.Copy("from a " + std::to_string(round));
    b.Copy("from b " + std::to_string(round));
    net.Settle();
    CHECK(a.board == b.board && b.board == c.board);
  }
  // The same text copied again counts as a new copy.
  Later(1000);
  c.Copy("again");
  net.Settle();
  Later(1000);
  a.Copy("again");
  net.Settle();
  CHECK(b.board == "again" && c.board == "again");
}

void WrongClocks() {
  Machine a("a"), b("b");
  Befriend(a, b);
  b.skew = 3'600'000;  // One hour ahead.
  Net net;
  net.Join(a, b);
  net.Settle();
  b.Copy("ahead");
  net.Settle();
  CHECK(a.board == "ahead");
  Later(2000);
  a.Copy("behind");
  net.Settle();
  CHECK(b.board == "behind");
  Later(2000);
  b.Copy("ahead again");
  net.Settle();
  CHECK(a.board == "ahead again");
}

void Strangers() {
  Machine a("a"), b("b");
  Net net;
  // Nobody knows anybody.
  net.Join(a, b);
  net.Settle();
  CHECK(a.hub->Links().empty() && b.hub->Links().empty());
  // Only one side knows the other.
  a.friends.insert(b.signer.public_key);
  net.Join(a, b), net.Join(b, a);
  net.Settle();
  CHECK(a.hub->Links().empty() && b.hub->Links().empty());
  Befriend(a, b);
  // Somebody in the middle ends both encrypted connections.
  net.Join(a, b, false);
  net.Settle();
  CHECK(a.hub->Links().empty() && b.hub->Links().empty());
  // The device that answers is not the one that was called.
  net.Join(a, b, true, Handshake::Purpose::Link, std::string(64, 'a'));
  net.Settle();
  CHECK(a.hub->Links().empty());
  net.Join(a, b, true, Handshake::Purpose::Link, b.signer.public_key);
  net.Settle();
  CHECK(a.hub->Links().size() == 1 && b.hub->Links().size() == 1);
  // Taken out of the list: the link ends at once.
  b.friends.clear();
  b.hub->RosterChanged();
  a.Copy("secret");
  net.Settle();
  CHECK(b.board.empty() && a.hub->Links().empty() && b.hub->Links().empty());
}

void BothDial() {
  Machine a("a"), b("b");
  Befriend(a, b);
  Net net;
  net.Join(a, b), net.Join(b, a);
  net.Settle();
  CHECK(a.hub->Links().size() == 1 && b.hub->Links().size() == 1);
  a.Copy("once");
  net.Settle();
  CHECK(b.board == "once" && b.writes == 1);
  net.Join(a, b);  // A dropped connection that only one side noticed.
  net.Settle();
  CHECK(a.hub->Links().size() == 1 && b.hub->Links().size() == 1);
  b.Copy("back");
  net.Settle();
  CHECK(a.board == "back");
}

void Pairing() {
  Machine a("a"), b("b");
  Net net;
  net.Join(a, b, true, Handshake::Purpose::Pair);
  net.Settle();
  CHECK(a.digits.empty() && b.digits.empty());  // The other user did not ask for it.
  b.hub->SetPairingOpen(true);
  net.Join(a, b, true, Handshake::Purpose::Pair);
  net.Settle();
  CHECK(a.digits.size() == 6 && a.digits == b.digits);
  a.hub->ConfirmPairing(a.pairing_link, true);
  net.Settle();
  CHECK(a.paired.empty() && b.paired.empty());  // One yes is not enough.
  b.hub->ConfirmPairing(b.pairing_link, true);
  net.Settle();
  CHECK(a.paired == std::vector<std::string>{b.signer.public_key});
  CHECK(b.paired == std::vector<std::string>{a.signer.public_key});

  net.Join(a, b, true, Handshake::Purpose::Pair);
  net.Settle();
  a.hub->ConfirmPairing(a.pairing_link, true);
  b.hub->ConfirmPairing(b.pairing_link, false);
  net.Settle();
  CHECK(a.paired.size() == 1 && b.paired.size() == 1 && a.digits.empty());

  // A man in the middle sees different keys, so the digits differ.
  net.Join(a, b, false, Handshake::Purpose::Pair);
  net.Settle();
  CHECK(a.digits.empty() || a.digits != b.digits);
}

void LongTextAndPictures() {
  Machine a("a"), b("b");
  Befriend(a, b);
  Net net;
  auto& wire = net.Join(a, b);
  net.Settle();
  std::string text;
  while (text.size() < 30'000'000) text += "一段很长的文字 " + std::to_string(text.size());
  a.Copy(text);
  net.Settle();
  CHECK(b.board == text);

  Later(1000);
  LocalCopy picture;
  picture.kind = Kind::Image;
  picture.mime = "image/jpeg";
  picture.bytes = std::make_shared<const std::string>(Noise(20'000'000, 1));
  picture.preview.thumbnail = Noise(20'000, 2);
  a.hub->Copied(picture);
  net.Settle();
  CHECK(b.board == *picture.bytes);
  CHECK(b.arrived.back().mime == "image/jpeg" &&
        b.arrived.back().preview.thumbnail == picture.preview.thumbnail);

  // Too large for the memory of this device: it comes as a file.
  b.settings.memory = 1000;
  b.hub->Configure(b.settings);
  Later(1000);
  a.Copy(text);
  net.Settle();
  CHECK(b.board_files.size() == 1 && Read(b.board_files[0]) == text);
  CHECK(b.board_files[0].extension() == ".txt");

  // A new copy ends the transfer of the old one.
  b.settings.memory = 1 << 30;
  b.hub->Configure(b.settings);
  Later(1000);
  a.Copy(text + "!");
  for (int i = 0; i < 8; ++i) net.Step();
  CHECK(b.hub->Busy());
  a.Copy("short");
  net.Settle();
  CHECK(b.board == "short" && !b.hub->Busy() && !a.hub->Busy());
  CHECK(wire.ends[0]->sent < 3 * text.size() + 40'000'000);
}

void DamagedData() {
  Machine a("a"), b("b");
  Befriend(a, b);
  Net net;
  auto& wire = net.Join(a, b);
  net.Settle();
  const auto text = std::string(9'000'000, 'x');
  int spoiled = 0;
  wire.ends[0]->spoil = [&](std::string& frame) {
    if (frame[0] == 2 && frame.size() > 1000 && spoiled < 2) {
      frame[900] ^= 1;
      ++spoiled;
    }
  };
  a.Copy(text);
  net.Settle();
  CHECK(spoiled == 2 && b.board == text);
  spoiled = -1000;
  Later(1000);
  a.Copy(text + "y");
  net.Settle();
  CHECK(b.transfers.back().error == Transfer::Error::Damaged && b.board == text);
  wire.ends[0]->spoil = {};
  Later(1000);
  a.Copy("fine");
  net.Settle();
  CHECK(b.board == "fine");
}

void FilesAndFolders() {
  Machine a("a"), b("b");
  Befriend(a, b);
  Net net;
  net.Join(a, b);
  net.Settle();
  const auto root = a.inbox / "source" / "照片 2026";
  Write(root / "one.jpg", Noise(5'000'000, 3));
  Write(root / "deep" / "er" / "two.txt", "two");
  Write(root / "empty.txt", "");
  fs::create_directories(root / "nothing here");
  for (int i = 0; i < 1500; ++i) Write(root / "many" / (std::to_string(i) + ".txt"), std::to_string(i));
  a.hub->Copied(FilesOf(root));
  net.Settle();
  CHECK(b.board_files.size() == 1);
  const auto got = b.board_files[0];
  CHECK(got.filename() == root.filename());
  CHECK(Read(got / "one.jpg") == Read(root / "one.jpg") && Read(got / "deep/er/two.txt") == "two");
  CHECK(fs::is_empty(got / "empty.txt") && fs::is_directory(got / "nothing here"));
  for (int i = 0; i < 1500; ++i)
    CHECK(Read(got / "many" / (std::to_string(i) + ".txt")) == std::to_string(i));
  CHECK(b.transfers.back().state == Transfer::State::Completed);
  CHECK(b.transfers.back().done == b.transfers.back().total);

  // Received files go away some time after something else was copied.
  Later(1000);
  a.Copy("next");
  net.Settle();
  CHECK(fs::exists(got));
  Later(11 * 60 * 1000);
  net.Settle();
  CHECK(!fs::exists(got));
}

void LargeFilesWait() {
  Machine a("a"), b("b");
  Befriend(a, b);
  b.settings.fetch_files = 1'000'000;
  b.hub->Configure(b.settings);
  Net net;
  auto* wire = &net.Join(a, b);
  net.Settle();
  const auto file = a.inbox / "source" / "video.mp4";
  Write(file, Noise(25'000'000, 4));
  const auto item = a.hub->Copied(FilesOf(file));
  net.Settle();
  CHECK(b.arrived.size() == 1 && !b.fetching[0] && b.writes == 0);
  CHECK(b.arrived[0].size == 25'000'000 && !b.hub->Busy());
  CHECK(wire->ends[0]->sent < 100'000);  // Only the announcement.
  // Refused at first, because the other end does not trust the path for a moment.
  // That must not stand in the way of asking again.
  wire->ends[0]->contents = false;
  CHECK(b.hub->List(item));
  net.Settle();
  CHECK(b.listed.empty());
  wire->ends[0]->contents = true;
  CHECK(b.hub->List(item) && !b.hub->List(std::string(32, '0')));
  net.Settle();
  CHECK(b.listed.size() == 1 && b.listed[0].path == "video.mp4" && b.listed[0].size == 25'000'000);
  CHECK(!b.hub->Busy() && b.transfers.empty() && wire->ends[0]->sent < 100'000);

  // Interrupted twice, once by a lost connection and once by the user.
  CHECK(b.hub->Fetch(item));
  while (b.transfers.back().done < 10'000'000) Later(100), net.Step();
  Net::Cut(*wire);
  net.Settle();
  CHECK(b.transfers.back().state == Transfer::State::Waiting && !b.hub->Busy());
  // The source copied something else meanwhile. The download goes on.
  Later(5000);
  a.Copy("newer");
  wire = &net.Join(b, a);
  while (b.transfers.back().done < 16'000'000) Later(100), net.Step();
  b.hub->Pause(item, true);
  net.Settle();
  CHECK(b.transfers.back().state == Transfer::State::Paused && !a.hub->Busy());
  b.hub->Pause(item, false);
  net.Settle();
  CHECK(b.transfers.back().state == Transfer::State::Completed);
  CHECK(Read(b.hub->Find(item)->files.at(0)) == Read(file));
  CHECK(b.transfers.back().files == b.hub->Find(item)->files);
  // It is no longer the newest copy, so the clipboard keeps what it has.
  CHECK(b.board == "newer" && b.writes == 1);
  // Nothing before the last checked block was sent twice.
  CHECK(wire->ends[1]->sent < 25'000'000);

  // The file changed after it was copied.
  Later(1000);
  const auto changed = a.hub->Copied(FilesOf(file));
  net.Settle();
  Write(file, "different");
  CHECK(b.hub->Fetch(changed));
  net.Settle();
  CHECK(b.transfers.back().error == Transfer::Error::Changed);
  // The device went away for good.
  CHECK(!b.hub->Fetch(std::string(32, '0')));
}

void CatchUp() {
  Machine a("a"), phone("phone");
  Befriend(a, phone);
  Net net;
  a.Copy("while you were away");
  Later(60'000);
  net.Join(phone, a);
  net.Settle();
  CHECK(phone.board == "while you were away");
  CHECK(phone.writes == 1);

  // The same item is not applied again after a reconnect.
  phone.hub->DisconnectAll("background");
  net.Settle();
  CHECK(a.ended == std::vector<std::string>{"background"});
  net.Join(phone, a);
  net.Settle();
  CHECK(phone.writes == 1);

  // The phone copied something in the meantime: the newer copy wins.
  phone.hub->DisconnectAll("background");
  net.Settle();
  Later(1000);
  a.Copy("older");
  Later(1000);
  phone.Copy("newer on the phone");
  net.Join(phone, a);
  net.Settle();
  CHECK(phone.board == "newer on the phone" && a.board == "newer on the phone");

  // The phone reports an old copy late. The computer keeps its newer one.
  phone.hub->DisconnectAll("background");
  net.Settle();
  const auto old_copy = clock_ms;
  Later(5000);
  a.Copy("newer on the computer");
  net.Join(phone, a);
  net.Settle();
  CHECK(phone.Copy("old", old_copy).empty());
  net.Settle();
  CHECK(a.board == "newer on the computer");

  // Too old to replace anything by itself.
  Machine late("late");
  Befriend(a, late);
  Later(11 * 60 * 1000);
  net.Join(late, a);
  net.Settle();
  CHECK(late.writes == 0);
  // It is there for whoever asks for it, and leaves the clipboard alone.
  CHECK(late.arrived.size() == 1 && !late.fetching[0] && late.received.empty());
  CHECK(late.hub->Fetch(late.arrived[0].id));
  net.Settle();
  CHECK(late.received.size() == 1 && !late.received[0].empty() && late.writes == 0);

  // What was on the clipboard before the start is newer than the other copy.
  Machine fresh("fresh");
  Befriend(a, fresh);
  Later(1000);
  a.Copy("before the start");
  Later(1000);
  fresh.hub->SetBaseline(clock_ms);
  net.Join(fresh, a);
  net.Settle();
  CHECK(fresh.writes == 0);
}

void PrivateCopies() {
  Machine a("a"), b("b"), c("c");
  Befriend(a, b), Befriend(a, c);
  Net net;
  net.Join(a, b);
  net.Settle();
  a.Copy("public");
  net.Settle();
  Later(1000);
  b.hub->CopiedPrivately();
  b.board = "password";
  a.hub->CopiedPrivately();
  net.Join(c, a);  // Learns nothing about it, nor about what came before.
  net.Settle();
  CHECK(b.board == "password" && c.arrived.empty());

  a.settings.send[static_cast<int>(Kind::Text)] = false;
  a.hub->Configure(a.settings);
  CHECK(a.Copy("not text").empty());
  net.Settle();
  CHECK(b.board == "password");
}

void RelayCarriesNothing() {
  Machine a("a"), b("b");
  Befriend(a, b);
  Net net;
  auto& wire = net.Join(a, b);
  wire.ends[0]->contents = wire.ends[1]->contents = false;
  net.Settle();
  CHECK(a.hub->Links().size() == 1 && !a.hub->Links()[0].contents_allowed);
  const auto before = wire.ends[0]->sent;
  a.Copy("not over a relay");
  net.Settle();
  CHECK(wire.ends[0]->sent == before && b.arrived.empty());
  // A direct path was found.
  wire.ends[0]->contents = wire.ends[1]->contents = true;
  net.Settle();
  CHECK(b.board == "not over a relay");

  // And lost again in the middle of a transfer.
  Later(1000);
  const auto text = std::string(40'000'000, 'z');
  a.Copy(text);
  while (b.transfers.empty() || b.transfers.back().done < 6'000'000) Later(100), net.Step();
  wire.ends[0]->contents = wire.ends[1]->contents = false;
  net.Settle();
  const auto stopped = wire.ends[0]->sent;
  net.Settle();
  CHECK(wire.ends[0]->sent == stopped && stopped < text.size());
  wire.ends[0]->contents = wire.ends[1]->contents = true;
  net.Settle();
  CHECK(b.board == text);
}

void HostileNames() {
  Machine a("a"), b("b");
  Befriend(a, b);
  Net net;
  net.Join(a, b);
  net.Settle();
  const auto file = a.inbox / "source" / "x";
  Write(file, "x");
  const auto good = FilesOf(file);
  const auto send = [&](std::vector<std::string> names) {
    Later(1000);
    LocalCopy copy = good;
    copy.entries.assign(names.size(), good.entries[0]);
    copy.origins.assign(names.size(), file);
    for (size_t i = 0; i < names.size(); ++i) copy.entries[i].path = names[i];
    a.hub->Copied(copy);
    net.Settle();
  };
  send({"../../escape"});
  CHECK(b.transfers.back().error == Transfer::Error::Damaged);
  send({"/etc/passwd"});
  CHECK(b.transfers.back().state == Transfer::State::Completed);
  CHECK(b.board_files.at(0).string().rfind(b.inbox.string(), 0) == 0);
  send({"Same.txt", "same.txt", "a:b", "a?b", "CON.txt"});
  CHECK(b.transfers.back().state == Transfer::State::Completed);
  CHECK(b.board_files.size() == 5);
  for (const auto& path : b.board_files) CHECK(Read(path) == "x");
}

void KeepAlive() {
  Machine a("a"), b("b");
  Befriend(a, b);
  Net net;
  auto& wire = net.Join(a, b);
  net.Settle();
  for (int i = 0; i < 20; ++i) Later(10'000), net.Settle();
  CHECK(a.hub->Links().size() == 1);
  // The other device vanished without a word.
  wire.ends[1]->in = std::make_shared<Pipe>();
  wire.ends[0]->in = std::make_shared<Pipe>();
  for (int i = 0; i < 6; ++i) Later(10'000), net.Settle();
  CHECK(a.hub->Links().empty() && b.hub->Links().empty());
}

// The screen of a phone goes dark: both sides speak less often from then on.
void SlowerPace() {
  Machine phone("phone"), pc("pc");
  Befriend(phone, pc);
  Net net;
  auto& wire = net.Join(phone, pc);
  net.Settle();
  phone.settings.ping_ms = 60'000;
  phone.hub->Configure(phone.settings);
  net.Settle();
  const auto sent = wire.ends[1]->sent;
  for (int i = 0; i < 60; ++i) Later(10'000), net.Settle();
  CHECK(phone.hub->Links().size() == 1 && pc.hub->Links().size() == 1);
  // Ten minutes with a question and an answer each, not forty.
  CHECK(wire.ends[1]->sent - sent < 12 * 2 * 16);
  phone.settings.ping_ms = 15'000;
  phone.hub->Configure(phone.settings);
  net.Settle();
  wire.ends[1]->in = std::make_shared<Pipe>();
  wire.ends[0]->in = std::make_shared<Pipe>();
  for (int i = 0; i < 6; ++i) Later(10'000), net.Settle();
  CHECK(phone.hub->Links().empty() && pc.hub->Links().empty());
}

// Documents of another app, read through whoever holds them.
struct Document : FileSource {
  std::string text;
  int64_t modified = 1;
  bool broken = false;
  explicit Document(std::string contents) : text(std::move(contents)) {}
  uint64_t Size() override { return text.size(); }
  int64_t Modified() override { return modified; }
  size_t Read(uint64_t offset, char* data, size_t size) override {
    if (broken || offset >= text.size()) return 0;
    return text.copy(data, size, static_cast<size_t>(offset));
  }
};
void Documents() {
  Machine a("a"), b("b");
  Befriend(a, b);
  Net net;
  auto* wire = &net.Join(a, b);
  net.Settle();
  const auto video = std::make_shared<Document>(Noise(9'000'000, 8));
  const auto same_name = std::make_shared<Document>("second");
  const auto empty = std::make_shared<Document>("");
  a.hub->Copied(ListSources({{"video.mp4", video}, {"../../video.mp4", same_name},
                             {"", empty}, {"gone", nullptr}}));
  while (b.transfers.empty() || b.transfers.back().done < 5'000'000) Later(100), net.Step();
  Net::Cut(*wire);
  net.Settle();
  wire = &net.Join(a, b);
  net.Settle();
  CHECK(b.board_files.size() == 3 && b.arrived[0].preview.names.size() == 3);
  CHECK(b.board_files[1].filename() == "video (2).mp4");
  CHECK(Read(b.board_files[0]) == video->text && Read(b.board_files[1]) == "second");
  CHECK(fs::file_size(b.board_files[2]) == 0);
  // Written to, or taken away, after it was shared.
  Later(1000);
  video->text = Noise(9'000'000, 9);
  a.hub->Copied(ListSources({{"video.mp4", video}}));
  net.Step();
  video->modified = 2;
  net.Settle();
  CHECK(b.transfers.back().error == Transfer::Error::Changed);
  Later(1000);
  a.hub->Copied(ListSources({{"video.mp4", video}}));
  video->broken = true;
  net.Settle();
  CHECK(b.transfers.back().error == Transfer::Error::Changed);
}

void SpeedLimit() {
  Machine a("a"), b("b");
  Befriend(a, b);
  a.settings.files_per_second = 4'000'000;
  a.hub->Configure(a.settings);
  Net net;
  net.Join(a, b);
  net.Settle();
  const auto file = a.inbox / "source" / "big.bin";
  Write(file, Noise(12'000'000, 5));
  const auto start = clock_ms;
  a.hub->Copied(FilesOf(file));
  while (b.board_files.empty() && clock_ms - start < 20'000) net.Step(), Later(1);
  CHECK(!b.board_files.empty());
  CHECK(clock_ms - start > 2000 && clock_ms - start < 5000);
  // A text does not wait behind the files.
  Later(1000);
  Write(file, Noise(12'000'000, 6));
  a.hub->Copied(FilesOf(file));
  for (int i = 0; i < 200; ++i) net.Step(), Later(1);
  a.Copy("quick");
  for (int i = 0; i < 20; ++i) net.Step(), Later(1);
  CHECK(b.board == "quick");
}

void Texts() {
  CHECK(CleanUtf8("ab\xff\xe4\xb8\xad") == "ab\xef\xbf\xbd中");
  CHECK(CleanUtf8(std::string("a\0b", 3)) == "ab" && CleanUtf8("\xe4\xb8") == "\xef\xbf\xbd\xef\xbf\xbd");
  for (size_t size = 0; size < 7; ++size) {
    const auto bytes = Noise(size, 7);
    CHECK(Unbase64(Base64(bytes)) == bytes);
  }
  CHECK(Unbase64("a").empty() && Unhex("0g").empty());
}

}  // namespace

int main() {
  Texts();
  ThreeDevicesAgree();
  WrongClocks();
  Strangers();
  BothDial();
  Pairing();
  LongTextAndPictures();
  DamagedData();
  FilesAndFolders();
  LargeFilesWait();
  CatchUp();
  PrivateCopies();
  RelayCarriesNothing();
  HostileNames();
  KeepAlive();
  SlowerPace();
  Documents();
  SpeedLimit();
  std::cout << "clip hub tests passed" << std::endl;
}

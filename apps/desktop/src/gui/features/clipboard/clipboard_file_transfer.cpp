#include "clipboard_file_transfer.h"

#include <nlohmann/json.hpp>
#include <mutex>
#include <random>

#include "filesystem_utf8.h"

namespace crossdesk {
namespace {
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
// Version 2 offers are deliberately distinct from the eager-transfer protocol.
constexpr uint8_t kOffer = 8, kReady = 2, kChunk = 3, kAck = 4, kCancel = 5, kReject = 6;
constexpr uint8_t kApplied = 7, kFailed = 9;
constexpr size_t kHeader = 5, kMaxFiles = 256, kMaxOffer = 131072;

std::string Utf8(const std::filesystem::path& path) {
  const auto value = path.u8string();
  return {value.begin(), value.end()};
}

std::filesystem::path MakeCache() {
  std::error_code ec;
  const auto temp = std::filesystem::temp_directory_path(ec);
  if (ec) return {};
  static std::once_flag sweep_once;
  std::call_once(sweep_once, [temp] {
    std::error_code iter_ec;
    const auto cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::hours(6);
    for (const auto& entry : std::filesystem::directory_iterator(temp, iter_ec)) {
      std::error_code st_ec;
      if (!entry.is_directory(st_ec)) continue;
      const auto fname = entry.path().filename().string();
      if (fname.rfind("crossdesk-clipboard-", 0) != 0) continue;
      const auto mtime = entry.last_write_time(st_ec);
      if (!st_ec && mtime < cutoff) {
        std::filesystem::remove_all(entry.path(), st_ec);
      }
    }
  });
  std::random_device random;
  for (int attempt = 0; attempt < 20; ++attempt) {
    auto path = temp / ("crossdesk-clipboard-" + std::to_string(random()) +
                       "-" + std::to_string(random()));
    if (!std::filesystem::create_directory(path, ec)) continue;
    std::filesystem::permissions(path, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, ec);
    if (!ec) return path;
    std::filesystem::remove(path, ec);
  }
  return {};
}
}  // namespace

ClipboardFileTransfer::ClipboardFileTransfer(Send send, Begin begin, Offer offer,
                                             Progress progress, OnReceiveProgress receive_progress)
    : send_(std::move(send)), begin_(std::move(begin)), offer_(std::move(offer)),
      progress_(std::move(progress)), receive_progress_(std::move(receive_progress)) {
  worker_ = std::thread([this] { Run(); });
}

ClipboardFileTransfer::~ClipboardFileTransfer() { Stop(); }

bool ClipboardFileTransfer::IsRevocation(const std::string& packet) {
  return packet.size() == kHeader && (packet[0] == kCancel || packet[0] == kReject);
}

void ClipboardFileTransfer::Revoke() {
  std::lock_guard lock(mutex_);
  if (stopping_) return;
  ++generation_;
  current_receive_token_ = 0;
  copy_.reset();
  packets_.clear();
  queued_bytes_ = 0;
  paste_ = 0;
  wake_.notify_all();
}

void ClipboardFileTransfer::Stop() {
  std::lock_guard stop_lock(stop_mutex_);
  { std::lock_guard lock(mutex_); stopping_ = true; }
  wake_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void ClipboardFileTransfer::Copy(std::vector<std::string> paths) {
  std::lock_guard lock(mutex_);
  if (stopping_) return;
  copy_ = std::move(paths);
  wake_.notify_all();
}

void ClipboardFileTransfer::Receive(const char* data, size_t size) {
  if (!data || size < kHeader || size > kFileChunkSize + 1024) return;
  std::lock_guard lock(mutex_);
  if (stopping_ || queued_bytes_ + size > 32 * 1024 * 1024 || packets_.size() >= 2048) return;
  packets_.emplace_back(data, size);
  queued_bytes_ += size;
  wake_.notify_all();
}

void ClipboardFileTransfer::Paste(uint32_t token) {
  std::lock_guard lock(mutex_);
  if (stopping_ || !Current(token)) return;
  paste_ = token;
  wake_.notify_all();
}

void ClipboardFileTransfer::CancelReceive(uint32_t token) {
  // Invalidate immediately so a cancelled offer cannot start a queued paste.
  auto expected = token;
  current_receive_token_.compare_exchange_strong(expected, 0);
  std::lock_guard lock(mutex_);
  if (stopping_ || cancellations_.size() >= 128) return;
  cancellations_.push_back(token);
  wake_.notify_all();
}

bool ClipboardFileTransfer::SendPacket(uint8_t type, uint32_t token, const char* data, size_t size) {
  if (worker_generation_.load() != generation_.load() && type != kCancel && type != kReject)
    return false;
  std::string packet(kHeader, '\0');
  packet[0] = static_cast<char>(type);
  for (int i = 0; i < 4; ++i) packet[i + 1] = static_cast<char>(token >> (i * 8));
  if (size) packet.append(data, size);
  return send_(packet);
}

void ClipboardFileTransfer::ResetOutgoing(file_transfer::Status status) {
  outgoing_.reset();
  for (const auto& item : items_)
    if (progress_ && item.status != file_transfer::Status::Completed)
      progress_(item.id, item.name, item.size, 0, status);
  items_.clear(); next_ = 0; ready_ = false; applied_ = false; send_token_ = 0;
}

void ClipboardFileTransfer::ResetIncoming() {
  incoming_.reset(); files_.reset(); expected_.clear(); received_.clear(); order_.clear();
  received_bytes_.clear();
  receive_token_ = 0;
}

void ClipboardFileTransfer::FinishReceive(file_transfer::ReceiveStatus status) {
  if (status != file_transfer::ReceiveStatus::Completed && offered_) offered_->Cancel();
  if (!receiving_) return;
  receiving_->status = status;
  if (status != file_transfer::ReceiveStatus::Completed) {
    auto expected = receiving_->token;
    current_receive_token_.compare_exchange_strong(expected, 0);
  }
  if (receive_progress_) receive_progress_(*receiving_);
  receiving_.reset();
}

void ClipboardFileTransfer::StartCopy(const std::vector<std::string>& paths) {
  if (paths.empty()) {
    // Once the receiver has accepted our offer (ready_ == true) and chunks are
    // actively flying (e.g. a 3.20 MB screenshot at 1.88 MB), NEVER abort the
    // active transfer just because local pasteboard changed to text/empty!
    if (send_token_ != 0 && ready_) {
      return;
    }
    last_offered_paths_.clear();
    last_offered_sizes_.clear();
    if (offered_send_token_) SendPacket(kCancel, offered_send_token_);
    offered_send_token_ = 0;
    ResetOutgoing();
    return;
  }
  if (paths.size() > kMaxFiles) return;
  struct ExpandedFile {
    std::string full_path;
    std::string rel_name;
    uint64_t size;
  };
  std::vector<ExpandedFile> expanded;
  expanded.reserve(paths.size());
  for (const auto& value : paths) {
    const auto path = PathFromUtf8(value);
    std::error_code ec;
    if (!path.is_absolute() || std::filesystem::is_symlink(path, ec)) continue;
    if (std::filesystem::is_regular_file(path, ec)) {
      const auto sz = std::filesystem::file_size(path, ec);
      const auto fname = Utf8(path.filename());
      if (ec || sz > INT64_MAX || fname.empty() || fname.size() > 240) continue;
      expanded.push_back({value, fname, sz});
      if (expanded.size() >= kMaxFiles) break;
    } else if (std::filesystem::is_directory(path, ec)) {
      const auto root_name = file_transfer::Session::SafeName(Utf8(path.filename()));
      if (root_name.empty()) continue;
      for (std::filesystem::recursive_directory_iterator it(
               path, std::filesystem::directory_options::skip_permission_denied, ec),
           end;
           !ec && it != end && expanded.size() < kMaxFiles; it.increment(ec)) {
        std::error_code entry_ec;
        if (it->is_symlink(entry_ec)) {
          it.disable_recursion_pending();
          continue;
        }
        if (!it->is_regular_file(entry_ec)) continue;
        const auto fname = Utf8(it->path().filename());
        if (fname == ".DS_Store" || fname == "Thumbs.db") continue;
        const auto sz = it->file_size(entry_ec);
        if (entry_ec || sz > INT64_MAX) continue;
        const auto rel = std::filesystem::relative(it->path(), path, entry_ec);
        if (entry_ec || rel.empty()) continue;
        std::string rel_utf8 = root_name + "/" + Utf8(rel);
        std::replace(rel_utf8.begin(), rel_utf8.end(), '\\', '/');
        rel_utf8 = file_transfer::Session::SafeRelativePath(rel_utf8);
        if (rel_utf8.size() > 480) continue;
        expanded.push_back({Utf8(it->path()), std::move(rel_utf8), sz});
      }
    }
  }
  if (expanded.empty()) return;
  std::vector<uint64_t> current_sizes;
  current_sizes.reserve(expanded.size());
  for (const auto& ef : expanded) current_sizes.push_back(ef.size);
  const auto now = Clock::now();
  if (paths == last_offered_paths_ && current_sizes == last_offered_sizes_ &&
      (send_token_ != 0 || (now - last_offered_at_) < std::chrono::seconds(5))) {
    // Same file set is either still transferring or was just copied within 5s:
    // never abort an active transfer with kCancel on double-copy / pasteboard touch.
    return;
  }
  if (offered_send_token_) SendPacket(kCancel, offered_send_token_);
  offered_send_token_ = 0;
  ResetOutgoing();
  Json list = Json::array();
  std::vector<Item> items;
  items.reserve(expanded.size());
  for (const auto& ef : expanded) {
    const auto id = file_transfer::Session::NextFileId();
    list.push_back({{"id", id}, {"name", ef.rel_name}, {"size", ef.size}});
    items.push_back({id, ef.full_path, ef.rel_name, ef.size});
  }
  const auto offer = list.dump();
  if (offer.size() > kMaxOffer) return;
  last_offered_paths_ = paths;
  last_offered_sizes_ = std::move(current_sizes);
  last_offered_at_ = now;
  send_token_ = file_transfer::Session::NextFileId();
  offered_send_token_ = send_token_;
  items_ = std::move(items);
  for (const auto& item : items_)
    if (progress_) progress_(item.id, item.name, item.size, 0, file_transfer::Status::Idle);
  send_activity_ = now;
  if (!SendPacket(kOffer, send_token_, offer.data(), offer.size()))
    ResetOutgoing(file_transfer::Status::Failed);
}

void ClipboardFileTransfer::StartNext() {
  if (next_ == items_.size()) {
    outgoing_.reset(); send_activity_ = Clock::now();
    if (applied_) FinishApplied();
    return;
  }
  const auto& item = items_[next_++];
  outgoing_ = std::make_unique<file_transfer::Session>(
      [this](const char*, const char* data, size_t size) {
        return SendPacket(kChunk, send_token_, data, size) ? 0 : -1;
      }, file_transfer::Session::Progress{});
  if (!outgoing_->Start(PathFromUtf8(item.path), item.name, Clock::now(), item.id) ||
      outgoing_->Snapshot().total != item.size) {
    SendPacket(kFailed, send_token_); ResetOutgoing(file_transfer::Status::Failed);
  }
}

void ClipboardFileTransfer::ReportOutgoing() {
  if (!outgoing_ || !next_) return;
  auto& item = items_[next_ - 1];
  const auto state = outgoing_->Snapshot();
  // Native paste consumers wait for the complete batch.
  item.status = state.status == file_transfer::Status::Completed
      ? file_transfer::Status::Sending : state.status;
  if (progress_) progress_(item.id, item.name, state.total, state.acknowledged, item.status);
}

void ClipboardFileTransfer::FinishApplied() {
  if (items_.empty()) return;
  for (auto& item : items_) {
    item.status = file_transfer::Status::Completed;
    if (progress_) progress_(item.id, item.name, item.size, item.size, item.status);
  }
  ResetOutgoing();
}

void ClipboardFileTransfer::StartReceive(uint32_t token) {
  if (!Current(token) || token != receive_token_ || incoming_ || !offered_ || !offered_->valid()) return;
  uint64_t total = 0;
  for (const auto& entry : offered_->entries()) total += entry.size;
  receiving_ = ReceiveProgress{token, expected_.size(), 0, total};
  if (receive_progress_) receive_progress_(*receiving_);
  files_ = std::make_shared<Files>();
  files_->directory = MakeCache();
  if (files_->directory.empty()) {
    FinishReceive(file_transfer::ReceiveStatus::Failed);
    SendPacket(kReject, token); ResetIncoming(); return;
  }
  incoming_ = std::make_unique<file_transfer::Session>(
      [this](const char*, const char* bytes, size_t length) {
        return SendPacket(kAck, receive_token_, bytes, length) ? 0 : -1;
      }, [this](const auto& name, double fraction, bool sending, const std::string& path) {
        if (!sending && fraction == 1 && !path.empty()) received_[completed_id_] = path;
      }, file_transfer::Options{false, true, 1, true},
      [this](const file_transfer::ReceiveState& state) {
        completed_id_ = state.id;
        if (!receiving_) return;
        received_bytes_[state.id] = state.received;
        receiving_->received = 0;
        for (const auto& [_, bytes] : received_bytes_) receiving_->received += bytes;
        receiving_->name = state.name;
        receiving_->completed_files = received_.size() +
            (state.status == file_transfer::ReceiveStatus::Completed ? 1 : 0);
        if (state.status == file_transfer::ReceiveStatus::Failed ||
            state.status == file_transfer::ReceiveStatus::Cancelled) FinishReceive(state.status);
        else if (receive_progress_) receive_progress_(*receiving_);
      });
  incoming_->SetDirectory(files_->directory);
  receive_activity_ = Clock::now();
  if (!SendPacket(kReady, token)) {
    FinishReceive(file_transfer::ReceiveStatus::Failed); ResetIncoming();
  }
}

void ClipboardFileTransfer::Handle(const std::string& packet) {
  const auto type = static_cast<uint8_t>(packet[0]);
  uint32_t token = 0;
  for (int i = 0; i < 4; ++i) token |= uint32_t(uint8_t(packet[i + 1])) << (i * 8);
  if (!token) return;
  const auto* data = packet.data() + kHeader;
  const auto size = packet.size() - kHeader;
  if (type == kOffer) {
    if (latest_receive_token_ && static_cast<int32_t>(token - latest_receive_token_) <= 0) return;
    latest_receive_token_ = token;
    FinishReceive(file_transfer::ReceiveStatus::Cancelled);
    current_receive_token_ = token;
    ResetIncoming();
    const auto reject = [&] { current_receive_token_ = 0; SendPacket(kReject, token); };
    const auto revision = begin_();
    const auto list = size <= kMaxOffer ? Json::parse(data, data + size, nullptr, false) : Json{};
    if (!revision || !list.is_array() || list.empty() || list.size() > kMaxFiles) {
      reject(); return;
    }
    std::map<uint32_t, uint64_t> expected;
    std::vector<uint32_t> order;
    std::vector<ClipboardFilePromise::Entry> entries;
    uint64_t total = 0;
    for (const auto& entry : list) {
      if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_number_unsigned() ||
          !entry.contains("size") || !entry["size"].is_number_unsigned() ||
          !entry.contains("name") || !entry["name"].is_string()) { reject(); return; }
      const auto id = entry["id"].get<uint64_t>(), bytes = entry["size"].get<uint64_t>();
      if (!id || id > UINT32_MAX || bytes > INT64_MAX || bytes > UINT64_MAX - total ||
          !expected.emplace(static_cast<uint32_t>(id), bytes).second) {
        reject(); return;
      }
      const auto raw_name = entry["name"].get<std::string>();
      if (raw_name.empty() || raw_name.size() > 480 || raw_name == "." || raw_name == ".." ||
          raw_name.find("..") != std::string::npos || raw_name.find(':') != std::string::npos ||
          raw_name[0] == '/' || raw_name[0] == '\\' || raw_name.find('\0') != std::string::npos) {
        reject(); return;
      }
      const auto name = (raw_name.find('/') != std::string::npos)
                            ? file_transfer::Session::SafeRelativePath(raw_name)
                            : file_transfer::Session::SafeName(raw_name);
      entries.push_back({static_cast<uint32_t>(id), name, bytes});
      order.push_back(static_cast<uint32_t>(id));
      total += bytes;
    }
    receive_token_ = token;
    expected_ = std::move(expected); order_ = std::move(order);
    offered_token_ = token;
    offered_ = std::make_shared<ClipboardFilePromise>(std::move(entries));
    offer_(offered_, *revision, token);
  } else if (type == kReady && !size && token == send_token_ && !ready_) {
    ready_ = true; send_activity_ = Clock::now(); StartNext();
  } else if (type == kChunk && incoming_ && token == receive_token_) {
    FileChunkView chunk;
    if (!DecodeFileChunk(data, size, &chunk)) return;
    const auto found = expected_.find(chunk.header.file_id);
    if (found == expected_.end() || found->second != chunk.header.total_size ||
        received_.count(chunk.header.file_id)) return;
    const auto& entries = offered_->entries();
    const auto entry = std::find_if(entries.begin(), entries.end(),
        [&](const auto& value) { return value.id == chunk.header.file_id; });
    if (chunk.header.flags & 0x01) {
      if (entry == entries.end() || chunk.file_name != entry->name) {
        FinishReceive(file_transfer::ReceiveStatus::Failed);
        SendPacket(kReject, token); ResetIncoming(); return;
      }
    }
    receive_activity_ = Clock::now();
    if (!incoming_->Receive(data, size)) {
      FinishReceive(file_transfer::ReceiveStatus::Failed);
      SendPacket(kReject, token); ResetIncoming(); return;
    }
    if (received_.size() == expected_.size()) {
      if (!Current(token) || !offered_->valid()) {
        FinishReceive(file_transfer::ReceiveStatus::Cancelled);
        SendPacket(kReject, token); ResetIncoming(); return;
      }
      // Consolidate multi-file folder items under a single shared staging root
      // so pasting a copied directory in Finder/Explorer pastes the folder tree!
      std::filesystem::path tree_root = files_->directory / "paste_root";
      std::error_code tree_ec;
      std::filesystem::create_directories(tree_root, tree_ec);
      std::vector<std::string> top_paths;
      std::map<std::string, bool> seen_top;
      for (auto id : order_) {
        const auto& staged_str = received_.at(id);
        const auto entry_it = std::find_if(
            entries.begin(), entries.end(),
            [&](const auto& v) { return v.id == id; });
        if (!tree_ec && entry_it != entries.end() &&
            entry_it->name.find('/') != std::string::npos) {
          const auto rel_p = PathFromUtf8(entry_it->name);
          const auto dest_p = tree_root / rel_p;
          if (dest_p.has_parent_path()) {
            std::filesystem::create_directories(dest_p.parent_path(), tree_ec);
          }
          std::error_code mv_ec;
          std::filesystem::rename(PathFromUtf8(staged_str), dest_p, mv_ec);
          if (mv_ec) {
            std::filesystem::copy_file(
                PathFromUtf8(staged_str), dest_p,
                std::filesystem::copy_options::overwrite_existing, mv_ec);
          }
          const auto top_seg = *rel_p.begin();
          const std::string top_full = Utf8(tree_root / top_seg);
          if (!seen_top[top_full]) {
            seen_top[top_full] = true;
            top_paths.push_back(top_full);
          }
        } else {
          top_paths.push_back(staged_str);
        }
      }
      files_->paths = std::move(top_paths);
      offered_->Resolve(files_);
      SendPacket(kApplied, receive_token_);
      FinishReceive(file_transfer::ReceiveStatus::Completed);
      ResetIncoming();
    }
  } else if (type == kAck && outgoing_ && token == send_token_) {
    outgoing_->Ack(data, size); send_activity_ = Clock::now();
  } else if ((type == kCancel || type == kFailed) && !size) {
    if (!latest_receive_token_ || static_cast<int32_t>(token - latest_receive_token_) > 0)
      latest_receive_token_ = token;
    if (token == receive_token_) ResetIncoming();
    if (receiving_ && receiving_->token == token)
      FinishReceive(type == kFailed ? file_transfer::ReceiveStatus::Failed
                                    : file_transfer::ReceiveStatus::Cancelled);
    if (current_receive_token_ == token) {
      current_receive_token_ = 0;
      if (offered_) offered_->Cancel();
    }
  } else if (type == kReject && !size && token == send_token_) {
    ResetOutgoing(file_transfer::Status::Failed);
  } else if (type == kApplied && !size && token == send_token_) {
    applied_ = true;
    if (!outgoing_ && ready_ && next_ == items_.size()) FinishApplied();
  }
}

void ClipboardFileTransfer::Run() {
  try {
    for (;;) {
      std::deque<std::string> packets;
      std::optional<std::vector<std::string>> copy;
      uint32_t paste = 0;
      std::deque<uint32_t> cancellations;
      uint64_t generation;
      {
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, std::chrono::milliseconds(5), [this] {
          return stopping_ || generation_.load() != worker_generation_.load() ||
                 copy_.has_value() || !packets_.empty() || !cancellations_.empty() || paste_;
        });
        if (stopping_) break;
        generation = generation_.load();
        packets.swap(packets_); queued_bytes_ = 0; copy.swap(copy_);
        cancellations.swap(cancellations_);
        paste = std::exchange(paste_, 0);
      }
      if (generation != worker_generation_.load()) {
        StartCopy({});
        if (offered_token_) SendPacket(kReject, offered_token_);
        FinishReceive(file_transfer::ReceiveStatus::Cancelled);
        ResetIncoming();
        offered_.reset();
        offered_token_ = 0;
        current_receive_token_ = 0;
        worker_generation_.store(generation);
      }
      if (copy) StartCopy(*copy);
      for (auto token : cancellations) {
        SendPacket(kReject, token);
        if (token == offered_token_) {
          FinishReceive(file_transfer::ReceiveStatus::Cancelled);
          ResetIncoming();
        }
      }
      for (const auto& packet : packets) Handle(packet);
      if (paste) StartReceive(paste);
      if (incoming_) incoming_->Pump();
      if (outgoing_) {
        if (paused_.load(std::memory_order_acquire)) {
          outgoing_->KeepAlive();
          continue;
        }
        // High-throughput burst pump (16 x 64 KiB = 1 MiB per cycle, bounded by
        // the 8 MiB ACK sliding window so weak links self-clock via ACKs).
        for (int i = 0; i < 16 && outgoing_->Pump(); ++i) {}
        const auto state = outgoing_->Snapshot();
        ReportOutgoing();
        if (state.status == file_transfer::Status::Completed) StartNext();
        else if (state.status != file_transfer::Status::Sending) {
          SendPacket(kFailed, send_token_); ResetOutgoing(file_transfer::Status::Failed);
        }
      }
      // No transfer duration limit: clipboard file/screenshot transfers stay
      // active until completed, explicitly cancelled, or peer disconnects.
    }
  } catch (const std::exception&) {
    // Filesystem/JSON failures must never terminate the desktop process.
  }
  FinishReceive(file_transfer::ReceiveStatus::Cancelled);
  ResetOutgoing(); ResetIncoming();
  current_receive_token_ = 0;
  { std::lock_guard lock(mutex_); stopping_ = true; }
}

}  // namespace crossdesk

/*
 * @Author: DI JUNKUN
 * @Date: 2026-12-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CLIPBOARD_TEXT_CHANNELS_H_
#define _CLIPBOARD_TEXT_CHANNELS_H_

#include <memory>
#include <mutex>
#include <unordered_map>

#include "stream_names.h"
#include "web_clipboard_protocol.h"

namespace crossdesk {

// Both formats share the ordered native clipboard stream. A text frame has
// an embedded NUL in its kind field, which cannot occur in legacy UTF-8 text.
class ClipboardTextChannels {
 public:
  static constexpr size_t kMaxTextBytes = 512 * 1024 * 1024;

  void SetSupport(const std::string& remote, bool supported) {
    std::lock_guard lock(mutex_);
    PeerFor(remote)->supports_chunks = supported;
  }

  void Forget(const std::string& remote) {
    std::lock_guard lock(mutex_);
    peers_.erase(remote);
  }

  enum class SendResult { Sent, PeerLimit, TooLarge, Failed };

  template <typename SendPacket>
  SendResult Send(const std::string& remote, std::string_view text, SendPacket send) {
    if (text.size() > kMaxTextBytes) return SendResult::TooLarge;

    bool supports_chunks = false;
    std::weak_ptr<Peer> connection;
    {
      std::lock_guard lock(mutex_);
      auto& peer = PeerFor(remote);
      supports_chunks = peer->supports_chunks;
      connection = peer;
    }

    // Use 16 KiB chunked frames whenever supported for payloads > 16 KiB so
    // long code blocks and screenshots never hit KCP single-message fragmentation
    // limits or 128 KiB unchunked caps.
    if (!supports_chunks) {
      if (text.size() > kMaxClipboardBytes) return SendResult::PeerLimit;
      return send(text) ? SendResult::Sent : SendResult::Failed;
    }
    if (text.size() <= web_clipboard::kChunkBytes) {
      return send(text) ? SendResult::Sent : SendResult::Failed;
    }

    // Sanitize stray NUL/invalid UTF-8 bytes so ValidText never silently drops
    // large code snippets copied from terminals or mixed-encoding editors.
    std::string sanitized;
    std::string_view payload = text;
    if (!web_clipboard::ValidText(text, kMaxTextBytes)) {
      sanitized.reserve(text.size());
      const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
      for (size_t i = 0; i < text.size();) {
        const uint32_t first = bytes[i];
        if (first == 0) {
          ++i;
          continue;
        }
        if (first < 0x80) {
          sanitized.push_back(static_cast<char>(first));
          ++i;
          continue;
        }
        const int extra = first >= 0xc2 && first <= 0xdf ? 1
                        : first >= 0xe0 && first <= 0xef ? 2
                        : first >= 0xf0 && first <= 0xf4 ? 3 : -1;
        bool ok = extra > 0 && (text.size() - i) > static_cast<size_t>(extra);
        uint32_t code = ok ? (first & (0x7fu >> (extra + 1))) : 0;
        for (int j = 1; ok && j <= extra; ++j) {
          const auto next = bytes[i + j];
          if ((next & 0xc0) != 0x80) ok = false;
          else code = (code << 6) | (next & 0x3fu);
        }
        if (ok &&
            code >= (extra == 1 ? 0x80u : extra == 2 ? 0x800u : 0x10000u) &&
            code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff)) {
          sanitized.append(text.data() + i, static_cast<size_t>(extra + 1));
          i += static_cast<size_t>(extra + 1);
        } else {
          sanitized.push_back('?');
          ++i;
        }
      }
      if (sanitized.empty()) return SendResult::Failed;
      payload = sanitized;
    }

    const bool sent = web_clipboard::SendText(
        payload, 0, web_clipboard::kHeaderBytes + web_clipboard::kChunkBytes,
        [&](const std::string& frame) { return !connection.expired() && send(frame); },
        kMaxTextBytes);
    return sent ? SendResult::Sent : SendResult::Failed;
  }

  struct Value {
    std::string text;
    std::weak_ptr<void> connection;
    bool incomplete = false;  // Accepted a chunk; more of the value follows.
  };

  // Called only after admission. HostInfo and clipboard use different
  // streams, so the first chunk can arrive before the sender's HostInfo.
  Value Receive(const std::string& remote, std::string_view data,
                uint64_t generation, uint64_t input_generation) {
    std::lock_guard lock(mutex_);
    if (data.empty() || data.size() > kMaxClipboardBytes) {
      const auto it = peers_.find(remote);
      if (it != peers_.end()) it->second->assembler.Cancel();
      return {};
    }
    const auto& peer = PeerFor(remote);
    if (peer->generation != generation || peer->input_generation != input_generation) {
      peer->assembler.Cancel();
      peer->generation = generation;
      peer->input_generation = input_generation;
    }
    if (data.size() >= web_clipboard::kHeaderBytes &&
        web_clipboard::Read32(data.data()) == web_clipboard::kText) {
      auto text = peer->assembler.ReceiveText(data, kMaxTextBytes);
      return {std::move(text), peer, peer->assembler.Assembling()};
    }
    peer->assembler.Cancel();
    if (data.find('\0') != std::string_view::npos) return {};
    return {std::string(data), peer};
  }

 private:
  struct Peer {
    bool supports_chunks = false;
    uint64_t generation = 0, input_generation = 0;
    web_clipboard::Assembler assembler;
  };
  const std::shared_ptr<Peer>& PeerFor(const std::string& remote) {
    auto& peer = peers_[remote];
    if (!peer) peer = std::make_shared<Peer>();
    return peer;
  }
  std::mutex mutex_;
  std::unordered_map<std::string, std::shared_ptr<Peer>> peers_;
};

}  // namespace crossdesk

#endif

/*
 * @Author: DI JUNKUN
 * @Date: 2025-12-28
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CLIPBOARD_H_
#define _CLIPBOARD_H_

#include "clipboard_file_promise.h"

#include <functional>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace crossdesk {

class Clipboard {
 public:
  using OnClipboardChanged = std::function<int(const char* data, size_t size)>;

  Clipboard() = default;
  ~Clipboard() = default;

  static std::string GetText();

  static bool SetText(const std::string& text);

  static bool HasText();
  static bool HasImage();
#ifdef __APPLE__
  // The copy is an image or files rather than text. Ignores the placeholder
  // text that chat apps and the preview image that office apps put beside it.
  static bool PrefersMedia();
#endif
  static bool IsRemoteWrite();
  // Earlier contents put back after typing remote text, not a new copy.
  static bool IsRestored();

  // The application that copied this asks others not to keep it, as password
  // managers do.
  static bool IsSensitive();
#ifdef __APPLE__
  struct ImageData {
    std::string bytes, mime;
  };
  // The picture as its application put it there. Nothing is converted: a TIFF
  // stays one. Same choice between picture and text as GetImagePngBase64().
  static std::optional<ImageData> GetImage();
  // Whether the user lets this application read what others copied, for the log.
  static const char* ReadAccess();
#endif

  static std::string GetImagePngBase64(size_t max_raw_bytes = 256 * 1024 * 1024);
  static bool SetImagePngBase64(const std::string& base64);
  static bool SetImageFile(const std::string& path);

  // Main/UI thread only. File paths are UTF-8; a nonempty list takes precedence
  // over a file manager's accompanying text representation. No move/delete.
  // Nothing if they cannot be read at the moment, or are more than `limit`.
  static std::optional<std::vector<std::string>> GetFiles(size_t limit = 128);
  static bool SetFiles(const std::vector<std::string>& paths);
  static uint64_t ChangeCount();
  // Publish metadata only. File contents are requested by an actual OS paste.
  // Keep enumerators distinct from X11 macros, including None and Success.
  enum class FileOfferError { NoError, UnavailableRuntime, MountFailed, PublishFailed };
  static bool SetFileOffer(std::shared_ptr<ClipboardFilePromise> offer,
                           FileOfferError* error = nullptr);
  static bool OwnsFileOffer(const std::shared_ptr<ClipboardFilePromise>& offer);
  static void ClearFileOffer();

  static void StartMonitoring(int check_interval_ms = 100,
                              OnClipboardChanged on_changed = nullptr);

  static void StopMonitoring();

  static bool IsMonitoring();
};

}  // namespace crossdesk

#endif

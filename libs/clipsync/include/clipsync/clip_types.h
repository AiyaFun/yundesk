#ifndef CROSSDESK_CLIPSYNC_CLIP_TYPES_H_
#define CROSSDESK_CLIPSYNC_CLIP_TYPES_H_

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace crossdesk::clipsync {

enum class Kind { Text, Image, Files };
enum class Source { Copy, Screenshot, Recording };

// Made by the sender, shown by the receiver before the contents have arrived.
struct Preview {
  std::string text;       // First lines of a text.
  std::string thumbnail;  // JPEG bytes: the picture, or a video's first frame.
  uint32_t width = 0, height = 0;
  uint64_t duration_ms = 0;
  std::vector<std::string> names;  // First file names.
};

// `path` is relative, uses '/' and starts with the copied file or folder.
struct FileEntry {
  std::string path;
  uint64_t size = 0;
  int64_t modified = 0;
  bool directory = false;
};

struct Item {
  std::string id;      // 32 hex digits.
  std::string origin;  // Fingerprint of the device it was copied on.
  int64_t stamp = 0;   // When it was copied, in milliseconds of the local clock.
  Kind kind = Kind::Text;
  std::string mime;
  uint64_t size = 0;
  uint32_t count = 0;  // Entries of a Files item, folders included.
  std::string hash;    // SHA-256 of a text or a picture; empty for files.
  Source source = Source::Copy;
  std::string replaces;  // Earlier item this one takes the place of.
  Preview preview;
};

using Bytes = std::shared_ptr<const std::string>;

// A copied file that no path leads to, such as a document that another Android
// app shares. Used from one thread at a time.
class FileSource {
 public:
  virtual ~FileSource() = default;
  virtual uint64_t Size() = 0;
  virtual int64_t Modified() = 0;  // Any number that changes with the contents.
  // Returns fewer bytes only when the file ended early or cannot be read.
  virtual size_t Read(uint64_t offset, char* data, size_t size) = 0;
};

// One copy made on this device.
struct LocalCopy {
  Kind kind = Kind::Text;
  Bytes bytes;  // Text or an encoded picture.
  std::string mime;
  std::vector<FileEntry> entries;             // Files only,
  std::vector<std::filesystem::path> origins;  // with the file behind each entry
  std::vector<std::shared_ptr<FileSource>> sources;  // or, instead, its source.
  Source source = Source::Copy;
  std::string replaces;
  Preview preview;
  int64_t copied_at = 0;  // Zero: now.
};

}  // namespace crossdesk::clipsync

#endif

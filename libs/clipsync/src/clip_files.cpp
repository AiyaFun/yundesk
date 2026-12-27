#include "clipsync/clip_files.h"

#include <chrono>
#include <set>
#include <system_error>

#include "clipsync/clip_crypto.h"
#include "file_transfer_core.h"

namespace crossdesk::clipsync {
namespace fs = std::filesystem;
namespace {
std::string Utf8Of(const fs::path& path) {
  const auto text = path.generic_u8string();
  return CleanUtf8(std::string(text.begin(), text.end()));
}
}  // namespace

ScannedFiles ScanFiles(const std::vector<fs::path>& paths, const std::atomic<bool>* cancel) {
  ScannedFiles result;
  auto& copy = result.copy;
  copy.kind = Kind::Files;
  const auto add = [&](const fs::path& path, const std::string& name) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    FileEntry entry;
    entry.path = name;
    if (!ec && fs::is_directory(status)) {
      entry.directory = true;
    } else if (!ec && fs::is_regular_file(status)) {
      entry.size = fs::file_size(path, ec);
      if (!ec) {
        const auto time = fs::last_write_time(path, ec);
        entry.modified = std::chrono::duration_cast<std::chrono::milliseconds>(
                             time.time_since_epoch())
                             .count();
      }
    } else {
      ec = std::make_error_code(std::errc::not_supported);
    }
    if (ec) {
      ++result.skipped;
      return false;
    }
    copy.entries.push_back(std::move(entry));
    copy.origins.push_back(path);
    return copy.entries.back().directory;
  };

  std::set<std::string> names;
  for (const auto& selected : paths) {
    // "folder/" has no name of its own.
    auto path = selected.has_filename() ? selected : selected.parent_path();
    auto name = Utf8Of(path.filename());
    if (name.empty() || name == "." || name == "..") {
      ++result.skipped;
      continue;
    }
    // Files from different folders may share a name.
    for (int n = 2; !names.insert(name).second; ++n)
      name = Utf8Of(path.stem()) + " (" + std::to_string(n) + ")" + Utf8Of(path.extension());
    const auto before = copy.entries.size();
    const auto preview_before = copy.preview.names.size();
    const bool directory = add(path, name);
    if (copy.entries.size() > before && copy.preview.names.size() < 8)
      copy.preview.names.push_back(name);
    if (!directory) continue;
    std::error_code ec;
    // Probe the top-level folder without skip_permission_denied, because
    // libc++ swallows EACCES/EPERM on the root path when that option is set.
    (void)fs::directory_iterator(path, ec);
    if (ec) {
      // Cannot read this folder at all (e.g. macOS TCC EPERM): do not send a 0 B shell.
      copy.entries.resize(before);
      copy.origins.resize(before);
      copy.preview.names.resize(preview_before);
      ++result.skipped;
      continue;
    }
    fs::recursive_directory_iterator it(path, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
      copy.entries.resize(before);
      copy.origins.resize(before);
      copy.preview.names.resize(preview_before);
      ++result.skipped;
      continue;
    }
    for (const fs::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
      if (cancel && *cancel) {
        result.cancelled = true;
        return result;
      }
      const auto file = it->path().filename();
      if (file == ".DS_Store" || file == "Thumbs.db" || file == "desktop.ini") continue;
      std::error_code relative_error;
      const auto relative = it->path().lexically_relative(path);
      if (relative.empty()) {
        ++result.skipped;
        continue;
      }
      if (!add(it->path(), name + "/" + Utf8Of(relative)) && it->is_directory(relative_error))
        it.disable_recursion_pending();
    }
    if (ec) ++result.skipped;
  }
  return result;
}

LocalCopy ListSources(std::vector<NamedSource> files) {
  LocalCopy copy;
  copy.kind = Kind::Files;
  std::set<std::string> names;
  for (auto& file : files) {
    if (!file.source) continue;
    // The name comes from another program and must not turn into a folder.
    const auto clean = file_transfer::Session::SafeName(CleanUtf8(file.name));
    const auto dot = clean.rfind('.');
    const auto stem = dot == std::string::npos || !dot ? clean.size() : dot;
    FileEntry entry;
    entry.path = clean;
    for (int n = 2; !names.insert(entry.path).second; ++n)
      entry.path = clean.substr(0, stem) + " (" + std::to_string(n) + ")" + clean.substr(stem);
    entry.size = file.source->Size();
    entry.modified = file.source->Modified();
    if (copy.preview.names.size() < 8) copy.preview.names.push_back(entry.path);
    copy.entries.push_back(std::move(entry));
    copy.sources.push_back(std::move(file.source));
  }
  return copy;
}

}  // namespace crossdesk::clipsync

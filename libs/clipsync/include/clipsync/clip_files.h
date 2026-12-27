#ifndef CROSSDESK_CLIPSYNC_CLIP_FILES_H_
#define CROSSDESK_CLIPSYNC_CLIP_FILES_H_

#include <atomic>
#include <filesystem>
#include <vector>

#include "clipsync/clip_types.h"

namespace crossdesk::clipsync {

struct ScannedFiles {
  LocalCopy copy;       // Entries, their origins and the names for the preview.
  size_t skipped = 0;   // Links, devices and what could not be read.
  bool cancelled = false;
};

// Lists the copied files and everything in the copied folders. No contents are
// read. Links are not followed: they may lead out of the folder.
ScannedFiles ScanFiles(const std::vector<std::filesystem::path>& paths,
                       const std::atomic<bool>* cancel = nullptr);

struct NamedSource {
  std::string name;
  std::shared_ptr<FileSource> source;
};
// The same for files that are not read by their path.
LocalCopy ListSources(std::vector<NamedSource> files);

}  // namespace crossdesk::clipsync

#endif

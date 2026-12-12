#ifndef _UPDATER_DELTA_PATCH_H_
#define _UPDATER_DELTA_PATCH_H_

#include <filesystem>

namespace crossdesk::updater {
namespace fs = std::filesystem;

// Applies a YDLT1 binary delta patch to |old_file|, writing the reconstructed
// target file to |out_file|. Throws std::runtime_error on any format, I/O,
// bounds, or decompression error.
void ApplyYdlt1Delta(const fs::path& old_file, const fs::path& patch_file,
                     const fs::path& out_file);

}  // namespace crossdesk::updater

#endif

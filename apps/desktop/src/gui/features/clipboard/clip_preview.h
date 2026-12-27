#ifndef CROSSDESK_GUI_FEATURES_CLIPBOARD_CLIP_PREVIEW_H_
#define CROSSDESK_GUI_FEATURES_CLIPBOARD_CLIP_PREVIEW_H_

#include <filesystem>
#include <string>

#include "clipsync/clip_types.h"

namespace crossdesk {

// Small pictures for the card that another device shows. They take a moment, so
// call these on a background thread. An empty preview is a valid answer.
clipsync::Preview PreviewImage(const std::string& bytes);
// The picture itself or the first frame of a video, for one selected file.
clipsync::Preview PreviewFile(const std::filesystem::path& path);

// A TIFF is how macOS keeps a bitmap that has no format of its own. Sends it as
// a PNG, which loses nothing. Leaves other pictures alone.
void CompactImage(std::string& bytes, std::string& mime);

}  // namespace crossdesk

#endif

#include "features/clipboard/clip_card.h"

namespace crossdesk {
// What arrived is listed in the settings of the clipboard sync.
std::unique_ptr<ClipCard> CreateClipCard(std::function<void(const std::string&)>,
                                         std::function<void(const std::string&)>) {
  return nullptr;
}
}  // namespace crossdesk

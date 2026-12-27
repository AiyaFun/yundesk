#ifndef CROSSDESK_GUI_FEATURES_CLIPBOARD_CLIP_CARD_H_
#define CROSSDESK_GUI_FEATURES_CLIPBOARD_CLIP_CARD_H_

#include <functional>
#include <memory>
#include <string>

namespace crossdesk {

struct ClipCardView {
  std::string id, title, detail;
  std::string thumbnail;  // JPEG.
  double progress = -1;   // Below zero: nothing is running.
  std::string button;     // Empty: no button.
};

// A small card in the corner of the screen. It never takes the keyboard focus
// and goes away by itself, except while the mouse is on it.
class ClipCard {
 public:
  virtual ~ClipCard() = default;
  // The same item again only updates the card.
  virtual void Show(const ClipCardView& view) = 0;
  virtual void Hide() = 0;
  virtual bool Hovered() const = 0;
};
// Null on systems without one. `pressed` and `closed` get the item's ID.
std::unique_ptr<ClipCard> CreateClipCard(std::function<void(const std::string&)> pressed,
                                         std::function<void(const std::string&)> closed);

}  // namespace crossdesk

#endif

#ifndef CROSSDESK_SYSTEM_CURSOR_MAC_H_
#define CROSSDESK_SYSTEM_CURSOR_MAC_H_

#if defined(__APPLE__)

#include <optional>

namespace crossdesk {

// Whether the pointer, in whatever application it is, is the text cursor.
// Empty when macOS does not tell.
std::optional<bool> SystemCursorIsTextBeam();

}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_SYSTEM_CURSOR_MAC_H_

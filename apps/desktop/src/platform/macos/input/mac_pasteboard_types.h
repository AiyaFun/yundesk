#ifndef _MAC_PASTEBOARD_TYPES_H_
#define _MAC_PASTEBOARD_TYPES_H_

namespace crossdesk {

// Contents written while typing a controller's text. Never a user copy.
inline constexpr char kMacPasteboardTypedTextType[] = "com.yundesk.clipboard.typed";
// The user's earlier contents, put back after typing. Not a new copy.
inline constexpr char kMacPasteboardRestoredType[] = "com.yundesk.clipboard.restored";

}  // namespace crossdesk

#endif

#include "runtime/cursor_state_provider.h"

#include <remote_action.h>

#if defined(__APPLE__)

#import <AppKit/AppKit.h>
#import <CoreGraphics/CGRemoteOperation.h>
#import <dispatch/dispatch.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <cstdint>
#include <vector>

#include "runtime/cursor_position.h"
#include "../../privacy/privacy_cursor_mac.h"
#include "system_cursor_mac.h"

namespace crossdesk {
namespace {

// Quartz reports the arrow cursor's event hotspot. The visible apex in the
// current macOS system artwork is about 1.6 logical points above that hotspot
// (NSCursor.arrowCursor has a (5, 5) hotspot). Send this as presentation-only
// metadata so controllers can align their glyph without changing input.
constexpr double kDefaultArrowVisualTipYOffset = -1.6;

struct CursorFingerprint {
  uint64_t pixel_hash = 0;
  size_t width = 0;
  size_t height = 0;
  size_t bytes_per_row = 0;
  CFIndex pixel_bytes = 0;
  NSPoint hot_spot = NSZeroPoint;
};

struct KnownCursor {
  CursorFingerprint fingerprint;
  RemoteCursorShape shape = RemoteCursorShape::default_cursor;
};

bool FingerprintCursor(NSCursor* cursor, CursorFingerprint* fingerprint) {
  if (!cursor || !fingerprint || !cursor.image) return false;

  NSRect proposed_rect = {NSZeroPoint, cursor.image.size};
  CGImageRef image =
      [cursor.image CGImageForProposedRect:&proposed_rect
                                   context:nil
                                     hints:nil];
  if (!image) return false;

  CGDataProviderRef provider = CGImageGetDataProvider(image);
  if (!provider) return false;

  CFDataRef data = CGDataProviderCopyData(provider);
  if (!data) return false;

  // NSCursor.currentSystemCursor returns a fresh NSCursor/NSImage wrapper on
  // each query. Hash the decoded CGImage pixels so it can still be matched to
  // AppKit's semantic cursor instances without encoding a large TIFF every
  // frame.
  constexpr uint64_t kFnvOffsetBasis = 1469598103934665603ULL;
  constexpr uint64_t kFnvPrime = 1099511628211ULL;
  uint64_t hash = kFnvOffsetBasis;
  const UInt8* bytes = CFDataGetBytePtr(data);
  const CFIndex length = CFDataGetLength(data);
  for (CFIndex index = 0; index < length; ++index) {
    hash ^= bytes[index];
    hash *= kFnvPrime;
  }

  fingerprint->pixel_hash = hash;
  fingerprint->width = CGImageGetWidth(image);
  fingerprint->height = CGImageGetHeight(image);
  fingerprint->bytes_per_row = CGImageGetBytesPerRow(image);
  fingerprint->pixel_bytes = length;
  fingerprint->hot_spot = cursor.hotSpot;
  CFRelease(data);
  return true;
}

double MacCursorBackingScale(const std::vector<DisplayInfo>& displays, int index) {
  if (index < 0 || index >= int(displays.size())) return 0;
  const auto id = reinterpret_cast<uintptr_t>(displays[index].handle);
  if (id == 0) return 0;
  CGDisplayModeRef mode = CGDisplayCopyDisplayMode(static_cast<CGDirectDisplayID>(id));
  if (!mode) return 0;
  const auto width = CGDisplayModeGetWidth(mode);
  const auto pixels = CGDisplayModeGetPixelWidth(mode);
  CGDisplayModeRelease(mode);
  return width ? static_cast<double>(pixels) / width : 0;
}

std::shared_ptr<const CapturedCursorImage> ReadMacCursorImage(NSCursor* cursor, double scale) {
  NSImage* source = cursor.image;
  const NSSize size = source.size;
  if (size.width <= 0 || size.height <= 0) return {};
  NSRect rect = {NSZeroPoint, size};
  CGImageRef image = [source CGImageForProposedRect:&rect context:nil hints:nil];
  if (!image) return {};
  if (scale <= 0) scale = CGImageGetWidth(image) / size.width;
  const double pixel_width = size.width * scale;
  const double pixel_height = size.height * scale;
  if (!(pixel_width >= 1 && pixel_height >= 1 && pixel_width <= kMaxCursorImageEdge &&
        pixel_height <= kMaxCursorImageEdge))
    return {};
  const size_t width = std::lround(pixel_width);
  const size_t height = std::lround(pixel_height);
  auto distance = [&](CGImageRef candidate) {
    return std::abs(double(CGImageGetWidth(candidate)) - pixel_width) +
           std::abs(double(CGImageGetHeight(candidate)) - pixel_height);
  };
  for (NSImageRep* rep in source.representations) {
    if (![rep isKindOfClass:[NSBitmapImageRep class]]) continue;
    CGImageRef candidate = ((NSBitmapImageRep*)rep).CGImage;
    if (candidate && distance(candidate) < distance(image)) image = candidate;
  }

  auto bitmap = std::make_shared<CapturedCursorImage>();
  bitmap->width = width;
  bitmap->height = height;
  bitmap->scale_factor = width / size.width;
  // AppKit cursor hotspots use the top-left of the image, in points.
  bitmap->hotspot_x = std::clamp<int>(std::lround(cursor.hotSpot.x * width / size.width), 0, width);
  bitmap->hotspot_y = std::clamp<int>(std::lround(cursor.hotSpot.y * height / size.height), 0, height);
  bitmap->rgba.resize(width * height * 4);
  CGColorSpaceRef color = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  if (!color) return {};
  CGContextRef context = CGBitmapContextCreate(bitmap->rgba.data(), width, height, 8, width * 4,
      color, CGBitmapInfo(kCGImageAlphaPremultipliedLast) | kCGBitmapByteOrder32Big);
  CGColorSpaceRelease(color);
  if (!context) return {};
  CGContextSetBlendMode(context, kCGBlendModeCopy);
  CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
  CGContextRelease(context);
  for (size_t i = 0; i < bitmap->rgba.size(); i += 4) {
    const auto alpha = bitmap->rgba[i + 3];
    for (size_t channel = 0; channel < 3; ++channel)
      bitmap->rgba[i + channel] = StraightCursorChannel(bitmap->rgba[i + channel], alpha);
  }
  return bitmap;
}

bool SameCursor(const CursorFingerprint& left,
                const CursorFingerprint& right) {
  return left.pixel_hash == right.pixel_hash && left.width == right.width &&
         left.height == right.height &&
         left.bytes_per_row == right.bytes_per_row &&
         left.pixel_bytes == right.pixel_bytes &&
         NSEqualPoints(left.hot_spot, right.hot_spot);
}

void AddKnownCursor(std::vector<KnownCursor>* cursors, NSCursor* cursor,
                    RemoteCursorShape shape) {
  CursorFingerprint fingerprint;
  if (FingerprintCursor(cursor, &fingerprint)) {
    cursors->push_back({fingerprint, shape});
  }
}

std::vector<KnownCursor> BuildKnownCursors() {
  std::vector<KnownCursor> cursors;
  cursors.reserve(40);

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  AddKnownCursor(&cursors, NSCursor.arrowCursor,
                 RemoteCursorShape::default_cursor);
  AddKnownCursor(&cursors, NSCursor.pointingHandCursor,
                 RemoteCursorShape::pointer);
  AddKnownCursor(&cursors, NSCursor.crosshairCursor,
                 RemoteCursorShape::crosshair);
  AddKnownCursor(&cursors, NSCursor.IBeamCursor, RemoteCursorShape::text);
  AddKnownCursor(&cursors, NSCursor.IBeamCursorForVerticalLayout,
                 RemoteCursorShape::text);
  AddKnownCursor(&cursors, NSCursor.operationNotAllowedCursor,
                 RemoteCursorShape::not_allowed);
  AddKnownCursor(&cursors, NSCursor.dragLinkCursor, RemoteCursorShape::alias);
  AddKnownCursor(&cursors, NSCursor.dragCopyCursor, RemoteCursorShape::copy);
  AddKnownCursor(&cursors, NSCursor.openHandCursor, RemoteCursorShape::grab);
  AddKnownCursor(&cursors, NSCursor.closedHandCursor,
                 RemoteCursorShape::grabbing);
  AddKnownCursor(&cursors, NSCursor.resizeLeftRightCursor,
                 RemoteCursorShape::ew_resize);
  AddKnownCursor(&cursors, NSCursor.resizeUpDownCursor,
                 RemoteCursorShape::ns_resize);
  AddKnownCursor(&cursors, NSCursor.resizeUpCursor,
                 RemoteCursorShape::n_resize);
  AddKnownCursor(&cursors, NSCursor.resizeRightCursor,
                 RemoteCursorShape::e_resize);
  AddKnownCursor(&cursors, NSCursor.resizeDownCursor,
                 RemoteCursorShape::s_resize);
  AddKnownCursor(&cursors, NSCursor.resizeLeftCursor,
                 RemoteCursorShape::w_resize);
#pragma clang diagnostic pop

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
  if (@available(macOS 15.0, *)) {
    // Window-frame resize artwork differs from the legacy divider cursors
    // above. Include every edge/corner and both one-way variants. Inward
    // arrows point toward the frame's center; outward arrows point away.
    struct FrameResizeCursorMapping {
      NSCursorFrameResizePosition position;
      RemoteCursorShape bidirectional;
      RemoteCursorShape inward;
      RemoteCursorShape outward;
    };
    constexpr FrameResizeCursorMapping mappings[] = {
        {NSCursorFrameResizePositionTop, RemoteCursorShape::ns_resize,
         RemoteCursorShape::s_resize, RemoteCursorShape::n_resize},
        {NSCursorFrameResizePositionLeft, RemoteCursorShape::ew_resize,
         RemoteCursorShape::e_resize, RemoteCursorShape::w_resize},
        {NSCursorFrameResizePositionBottom, RemoteCursorShape::ns_resize,
         RemoteCursorShape::n_resize, RemoteCursorShape::s_resize},
        {NSCursorFrameResizePositionRight, RemoteCursorShape::ew_resize,
         RemoteCursorShape::w_resize, RemoteCursorShape::e_resize},
        {NSCursorFrameResizePositionTopLeft, RemoteCursorShape::nwse_resize,
         RemoteCursorShape::se_resize, RemoteCursorShape::nw_resize},
        {NSCursorFrameResizePositionTopRight, RemoteCursorShape::nesw_resize,
         RemoteCursorShape::sw_resize, RemoteCursorShape::ne_resize},
        {NSCursorFrameResizePositionBottomLeft, RemoteCursorShape::nesw_resize,
         RemoteCursorShape::ne_resize, RemoteCursorShape::sw_resize},
        {NSCursorFrameResizePositionBottomRight, RemoteCursorShape::nwse_resize,
         RemoteCursorShape::nw_resize, RemoteCursorShape::se_resize},
    };
    for (const FrameResizeCursorMapping& mapping : mappings) {
      AddKnownCursor(
          &cursors,
          [NSCursor frameResizeCursorFromPosition:mapping.position
                                    inDirections:NSCursorFrameResizeDirectionsAll],
          mapping.bidirectional);
      AddKnownCursor(
          &cursors,
          [NSCursor frameResizeCursorFromPosition:mapping.position
                                    inDirections:NSCursorFrameResizeDirectionsInward],
          mapping.inward);
      AddKnownCursor(
          &cursors,
          [NSCursor frameResizeCursorFromPosition:mapping.position
                                    inDirections:NSCursorFrameResizeDirectionsOutward],
          mapping.outward);
    }
  }
#endif

  return cursors;
}

RemoteCursorShape ShapeFromMacCursor(const CursorFingerprint& fingerprint) {

  // Cache the catalog on the sampling queue so only the current cursor
  // needs to be decoded on subsequent frames.
  static const std::vector<KnownCursor> known_cursors = BuildKnownCursors();
  for (const KnownCursor& known : known_cursors) {
    if (SameCursor(fingerprint, known.fingerprint)) return known.shape;
  }
  return RemoteCursorShape::default_cursor;
}

// The opacity of a cursor image, stretched to a fixed size. The same shape gives
// the same mask in every pointer size and color of the accessibility settings.
constexpr size_t kCursorMaskEdge = 48;
std::vector<uint8_t> CursorMask(NSCursor* cursor) {
  std::vector<uint8_t> mask(kCursorMaskEdge * kCursorMaskEdge);
  NSRect rect = {NSZeroPoint, cursor.image.size};
  CGImageRef image = [cursor.image CGImageForProposedRect:&rect context:nil hints:nil];
  if (!image) return {};
  CGContextRef context =
      CGBitmapContextCreate(mask.data(), kCursorMaskEdge, kCursorMaskEdge, 8,
                            kCursorMaskEdge, nullptr, CGBitmapInfo(kCGImageAlphaOnly));
  if (!context) return {};
  CGContextDrawImage(context, CGRectMake(0, 0, kCursorMaskEdge, kCursorMaskEdge), image);
  CGContextRelease(context);
  return mask;
}

bool SameCursorShape(NSCursor* left, NSCursor* right) {
  const std::vector<uint8_t> a = CursorMask(left);
  const std::vector<uint8_t> b = CursorMask(right);
  if (a.empty() || a.size() != b.size()) return false;
  uint64_t common = 0;
  uint64_t either = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    common += std::min(a[i], b[i]);
    either += std::max(a[i], b[i]);
  }
  return either > 0 && common * 10 >= either * 7;
}

}  // namespace

std::optional<bool> SystemCursorIsTextBeam() {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  NSCursor* cursor = NSCursor.currentSystemCursor;
#pragma clang diagnostic pop
  CursorFingerprint fingerprint;
  if (!cursor || !FingerprintCursor(cursor, &fingerprint)) return std::nullopt;
  if (ShapeFromMacCursor(fingerprint) == RemoteCursorShape::text) return true;
  return SameCursorShape(cursor, NSCursor.IBeamCursor) ||
         SameCursorShape(cursor, NSCursor.IBeamCursorForVerticalLayout);
}

dispatch_queue_t CursorSamplingQueue() {
  static dispatch_queue_t queue = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    dispatch_queue_attr_t attr = dispatch_queue_attr_make_with_qos_class(
        DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0);
    queue = dispatch_queue_create("cn.iyunci.yundesk.cursor-sample", attr);
  });
  return queue;
}

bool ReadCurrentCursorLocation(CGPoint* out) {
  if (!out) return false;
  CGEventRef event = CGEventCreate(nullptr);
  if (!event) return false;
  *out = CGEventGetLocation(event);
  CFRelease(event);
  return true;
}

struct CursorStateProvider::Impl {
  using Clock = std::chrono::steady_clock;
  struct Snapshot {
    std::vector<DisplayInfo> displays;
    int preferred_display = -1;
    CursorState state{};
    std::shared_ptr<const CapturedCursorImage> bitmap;
    Clock::time_point requested_at{};
  };

  void Capture(Snapshot& snapshot, bool needs_bitmap, bool query_shape);

  std::mutex mutex;
  Snapshot latest;
  bool in_flight = false;
  bool has_polled_location = false;
  CGPoint last_polled_location{0, 0};
  Clock::time_point last_shape_query_at{};
  bool has_shape = false;
  bool cached_visible = false;
  RemoteCursorShape cached_shape = RemoteCursorShape::default_cursor;
  CursorFingerprint cached_fingerprint;
  std::shared_ptr<const CapturedCursorImage> cached_bitmap;
  bool has_fingerprint = false;
  double scale = 0;
};

CursorStateProvider::CursorStateProvider() : impl_(std::make_shared<Impl>()) {}
CursorStateProvider::~CursorStateProvider() = default;

void CursorStateProvider::Impl::Capture(Snapshot& snapshot, bool needs_bitmap,
                                        bool query_shape) {
  const auto& displays = snapshot.displays;
  auto* state = &snapshot.state;
  const int preferred_display = snapshot.preferred_display;

  state->seq = 0;
  ResetCursorPosition(state);
  CGPoint location{};
  const bool have_location = ReadCurrentCursorLocation(&location);
  if (have_location) {
    NormalizeCursorPosition(location.x, location.y, displays,
                            preferred_display, state);
  }

  if (query_shape || !has_shape) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSCursor* cursor = NSCursor.currentSystemCursor;
    const bool privacy_hidden = IsMacPrivacyCursorHidden();
    const bool visible = CGCursorIsVisible() || privacy_hidden;
    if (!cursor && privacy_hidden) cursor = NSCursor.arrowCursor;
#pragma clang diagnostic pop

    cached_visible = visible && cursor != nil;
    CursorFingerprint fingerprint;
    const bool got_fingerprint =
        cached_visible && FingerprintCursor(cursor, &fingerprint);
    cached_shape = !cached_visible ? RemoteCursorShape::none
                   : got_fingerprint ? ShapeFromMacCursor(fingerprint)
                                     : RemoteCursorShape::default_cursor;
    has_shape = true;
    last_shape_query_at = snapshot.requested_at;

    if (needs_bitmap && got_fingerprint) {
      const double backing_scale =
          MacCursorBackingScale(displays, state->display_id);
      if (!this->has_fingerprint ||
          !SameCursor(fingerprint, cached_fingerprint) ||
          backing_scale != scale) {
        cached_fingerprint = fingerprint;
        this->has_fingerprint = true;
        scale = backing_scale;
        cached_bitmap = ReadMacCursorImage(cursor, backing_scale);
      }
    } else if (!cached_visible) {
      cached_bitmap.reset();
    }
  }

  state->visible = cached_visible;
  state->shape = cached_shape;
  if (state->position_valid && state->visible &&
      state->shape == RemoteCursorShape::default_cursor &&
      state->display_id >= 0 &&
      state->display_id < static_cast<int>(displays.size())) {
    const double display_height =
        std::max(displays[state->display_id].height, 1);
    state->visual_offset_y = static_cast<float>(
        kDefaultArrowVisualTipYOffset / display_height);
  }
  if (needs_bitmap && state->visible) {
    snapshot.bitmap = cached_bitmap;
  }
}

bool CursorStateProvider::Sample(const std::vector<DisplayInfo>& displays,
                                 int preferred_display, CursorState* state,
                                 std::shared_ptr<const CapturedCursorImage>* bitmap) {
  if (bitmap) bitmap->reset();
  if (!state) return false;

  const auto now = Impl::Clock::now();
  CGPoint current_location{};
  const bool have_location = ReadCurrentCursorLocation(&current_location);
  const auto impl = impl_;
  std::lock_guard lock(impl->mutex);
  const auto& latest = impl->latest;
  const bool same_display = latest.displays == displays &&
                            latest.preferred_display == preferred_display;
  const bool moved =
      !have_location || !impl->has_polled_location ||
      current_location.x != impl->last_polled_location.x ||
      current_location.y != impl->last_polled_location.y;
  const auto min_interval =
      moved ? std::chrono::milliseconds(33) : std::chrono::milliseconds(200);
  const auto shape_interval =
      moved ? std::chrono::milliseconds(66) : std::chrono::milliseconds(200);
  const auto age = now - latest.requested_at;
  const bool fresh = same_display && age < std::chrono::milliseconds(1000);
  if (!impl->in_flight && (!same_display || age >= min_interval)) {
    impl->in_flight = true;
    if (have_location) {
      impl->last_polled_location = current_location;
      impl->has_polled_location = true;
    }
    const auto next = Impl::Snapshot{displays, preferred_display, {}, {}, now};
    const bool needs_bitmap = bitmap != nullptr;
    const bool query_shape =
        !same_display || !impl->has_shape ||
        (now - impl->last_shape_query_at) >= shape_interval;
    // Serialize cursor queries onto one dedicated queue so multiple sessions
    // never fan out into concurrent high-QoS WindowServer IPC threads.
    dispatch_async(CursorSamplingQueue(), ^{
      @autoreleasepool {
        auto captured = next;
        impl->Capture(captured, needs_bitmap, query_shape);
        std::lock_guard publish(impl->mutex);
        impl->latest = std::move(captured);
        impl->in_flight = false;
      }
    });
  }
  if (!fresh) return false;
  *state = latest.state;
  if (bitmap) *bitmap = latest.bitmap;
  return true;
}

}  // namespace crossdesk

#endif

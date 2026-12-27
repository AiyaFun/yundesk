#include "features/clipboard/clip_preview.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace crossdesk {
namespace {
constexpr int kEdge = 320;
constexpr size_t kMaxThumbnail = 32 * 1024;

std::string Encode(CGImageRef image, CFStringRef type, double quality) {
  NSMutableData* data = [NSMutableData data];
  CGImageDestinationRef target =
      CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data, type, 1, nullptr);
  if (!target) return {};
  CGImageDestinationAddImage(
      target, image,
      (__bridge CFDictionaryRef) @{(id)kCGImageDestinationLossyCompressionQuality : @(quality)});
  const bool ok = CGImageDestinationFinalize(target);
  CFRelease(target);
  return ok ? std::string(static_cast<const char*>(data.bytes), data.length) : std::string{};
}
std::string Thumbnail(CGImageRef image) {
  for (const double quality : {0.75, 0.5, 0.25}) {
    auto bytes = Encode(image, (__bridge CFStringRef)UTTypeJPEG.identifier, quality);
    if (!bytes.empty() && bytes.size() <= kMaxThumbnail) return bytes;
  }
  return {};
}
clipsync::Preview FromSource(CGImageSourceRef source) {
  clipsync::Preview preview;
  if (!source) return preview;
  NSDictionary* properties = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr));
  uint32_t width = [properties[(id)kCGImagePropertyPixelWidth] unsignedIntValue];
  uint32_t height = [properties[(id)kCGImagePropertyPixelHeight] unsignedIntValue];
  // Photos are often stored on their side.
  if ([properties[(id)kCGImagePropertyOrientation] intValue] >= 5) std::swap(width, height);
  CGImageRef small = CGImageSourceCreateThumbnailAtIndex(
      source, 0, (__bridge CFDictionaryRef) @{
        (id)kCGImageSourceCreateThumbnailFromImageAlways : @YES,
        (id)kCGImageSourceCreateThumbnailWithTransform : @YES,
        (id)kCGImageSourceThumbnailMaxPixelSize : @(kEdge)
      });
  if (!small) return preview;
  preview.width = width;
  preview.height = height;
  preview.thumbnail = Thumbnail(small);
  CGImageRelease(small);
  return preview;
}
}  // namespace

clipsync::Preview PreviewImage(const std::string& bytes) {
  @autoreleasepool {
    NSData* data = [NSData dataWithBytesNoCopy:const_cast<char*>(bytes.data())
                                        length:bytes.size()
                                  freeWhenDone:NO];
    CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)data, nullptr);
    auto preview = FromSource(source);
    if (source) CFRelease(source);
    return preview;
  }
}

clipsync::Preview PreviewFile(const std::filesystem::path& path) {
  @autoreleasepool {
    NSURL* url = [NSURL fileURLWithPath:@(path.c_str())];
    UTType* type = [UTType typeWithFilenameExtension:url.pathExtension];
    if ([type conformsToType:UTTypeImage]) {
      CGImageSourceRef source = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
      auto preview = FromSource(source);
      if (source) CFRelease(source);
      return preview;
    }
    clipsync::Preview preview;
    if (![type conformsToType:UTTypeMovie]) return preview;
    AVURLAsset* asset = [AVURLAsset assetWithURL:url];
    AVAssetImageGenerator* generator = [AVAssetImageGenerator assetImageGeneratorWithAsset:asset];
    generator.appliesPreferredTrackTransform = YES;
    generator.maximumSize = CGSizeMake(kEdge, kEdge);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    // This runs in the background, so waiting for the answer is fine.
    CGImageRef frame = [generator copyCGImageAtTime:kCMTimeZero actualTime:nullptr error:nil];
    AVAssetTrack* track = [asset tracksWithMediaType:AVMediaTypeVideo].firstObject;
    const CGSize size = CGSizeApplyAffineTransform(track.naturalSize, track.preferredTransform);
#pragma clang diagnostic pop
    if (!frame) return preview;
    const double seconds = CMTimeGetSeconds(asset.duration);
    if (seconds > 0 && seconds < 1e7) preview.duration_ms = static_cast<uint64_t>(seconds * 1000);
    preview.width = static_cast<uint32_t>(std::abs(size.width));
    preview.height = static_cast<uint32_t>(std::abs(size.height));
    preview.thumbnail = Thumbnail(frame);
    CGImageRelease(frame);
    return preview;
  }
}

void CompactImage(std::string& bytes, std::string& mime) {
  if (mime != "image/tiff") return;
  @autoreleasepool {
    NSData* data = [NSData dataWithBytesNoCopy:bytes.data() length:bytes.size() freeWhenDone:NO];
    CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)data, nullptr);
    if (!source) return;
    NSMutableData* png = [NSMutableData data];
    CGImageDestinationRef target = CGImageDestinationCreateWithData(
        (__bridge CFMutableDataRef)png, (__bridge CFStringRef)UTTypePNG.identifier, 1, nullptr);
    bool ok = false;
    if (target) {
      // With its resolution, so that a Retina screenshot keeps its size.
      CGImageDestinationAddImageFromSource(target, source, 0, nullptr);
      ok = CGImageDestinationFinalize(target);
      CFRelease(target);
    }
    CFRelease(source);
    if (!ok || !png.length) return;
    bytes.assign(static_cast<const char*>(png.bytes), png.length);
    mime = "image/png";
  }
}

}  // namespace crossdesk

#ifndef CROSSDESK_VIRTUAL_DISPLAY_API_H_
#define CROSSDESK_VIRTUAL_DISPLAY_API_H_

// Private CoreGraphics declarations, originally from FreeDisplay via Snug (MIT).
// See apps/desktop/resources/macos/Snug-LICENSE.txt.
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

// Look up the classes at runtime so a macOS change cannot prevent app launch.
@interface CDVirtualDisplayDescriptor : NSObject
@property(copy) NSString* name;
@property CGSize sizeInMillimeters;
@property uint32_t maxPixelsWide, maxPixelsHigh, vendorID, productID, serialNum;
@end

@interface CDVirtualDisplayMode : NSObject
- (instancetype)initWithWidth:(NSUInteger)width height:(NSUInteger)height
                  refreshRate:(double)rate;
@end

@interface CDVirtualDisplaySettings : NSObject
@property BOOL hiDPI;
@property(copy) NSArray* modes;
@end

@interface CDVirtualDisplay : NSObject
- (instancetype)initWithDescriptor:(CDVirtualDisplayDescriptor*)descriptor;
- (BOOL)applySettings:(CDVirtualDisplaySettings*)settings;
@property(readonly) CGDirectDisplayID displayID;
@end

namespace crossdesk {
inline constexpr uint32_t kMacVirtualDisplayVendor = 0x4352;
inline constexpr uint32_t kMacVirtualDisplayProduct = 1;
}  // namespace crossdesk

#endif  // CROSSDESK_VIRTUAL_DISPLAY_API_H_

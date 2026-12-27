#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_TRANSCODER_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_TRANSCODER_MAC_H_

#if defined(__APPLE__)

#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>

#include "features/capture/video_plan.h"

// Writes a part of a screen recording as a new MP4 with the given size and rate.
// AVAssetExportSession does neither: it copies recordings that are not larger
// than its preset unchanged, and keeps what was cut from the beginning in the
// file, where some players show it. Recordings have no sound.
@interface YDVideoTranscoder : NSObject
@property(atomic, readonly) double progress;  // 0 to 1

- (instancetype)initWithAsset:(AVAsset*)asset
                        range:(CMTimeRange)range
                         plan:(crossdesk::capture::VideoPlan)plan
                       output:(NSURL*)output;
// Calls back once on the main queue. After an error, or `cancel`, which reports
// NSUserCancelledError, there is no file.
- (void)startWithCompletion:(void (^)(NSError* error))completion;
- (void)cancel;
@end

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_VIDEO_TRANSCODER_MAC_H_

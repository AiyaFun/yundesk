#include "features/capture/video_transcoder_mac.h"

#if defined(__APPLE__)

#include <algorithm>
#include <atomic>

@interface YDVideoTranscoder ()
@property(atomic, readwrite) double progress;
@end

@implementation YDVideoTranscoder {
  AVAsset* asset_;
  CMTimeRange range_;
  crossdesk::capture::VideoPlan plan_;
  NSURL* output_;
  std::atomic<bool> cancelled_;
}

- (instancetype)initWithAsset:(AVAsset*)asset
                        range:(CMTimeRange)range
                         plan:(crossdesk::capture::VideoPlan)plan
                       output:(NSURL*)output {
  self = [super init];
  if (self) {
    asset_ = asset;
    range_ = range;
    plan_ = plan;
    output_ = output;
    cancelled_ = false;
  }
  return self;
}

- (void)cancel { cancelled_ = true; }

- (void)startWithCompletion:(void (^)(NSError* error))completion {
  // The blocks below keep this object until the file is finished.
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    NSError* error = nil;
    @autoreleasepool {
      error = [self run];
    }
    if (error) [NSFileManager.defaultManager removeItemAtURL:self->output_ error:nil];
    dispatch_async(dispatch_get_main_queue(), ^{ completion(error); });
  });
}

static NSError* Unknown(NSError* error) {
  return error ?: [NSError errorWithDomain:AVFoundationErrorDomain code:AVErrorUnknown userInfo:nil];
}

// On a background thread; returns when the file is finished.
- (NSError*)run {
  NSError* error = nil;
  AVAssetTrack* track = [asset_ tracksWithMediaType:AVMediaTypeVideo].firstObject;
  AVAssetReader* reader = track ? [AVAssetReader assetReaderWithAsset:asset_ error:&error] : nil;
  if (!reader) return Unknown(error);
  AVAssetReaderTrackOutput* source = [AVAssetReaderTrackOutput
      assetReaderTrackOutputWithTrack:track
                       outputSettings:@{
                         (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey :
                             @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
                       }];
  source.alwaysCopiesSampleData = NO;
  if (![reader canAddOutput:source]) return Unknown(nil);
  [reader addOutput:source];
  reader.timeRange = range_;

  AVAssetWriter* writer = [AVAssetWriter assetWriterWithURL:output_
                                                   fileType:AVFileTypeMPEG4
                                                      error:&error];
  if (!writer) return Unknown(error);
  AVAssetWriterInput* target = [AVAssetWriterInput
      assetWriterInputWithMediaType:AVMediaTypeVideo
                     outputSettings:@{
                       AVVideoCodecKey : AVVideoCodecTypeH264,
                       AVVideoWidthKey : @(plan_.width),
                       AVVideoHeightKey : @(plan_.height),
                       AVVideoScalingModeKey : AVVideoScalingModeResize,
                       AVVideoCompressionPropertiesKey : @{
                         AVVideoAverageBitRateKey : @(static_cast<long>(plan_.bits_per_second)),
                         AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel,
                         AVVideoMaxKeyFrameIntervalDurationKey : @2,
                       },
                     }];
  target.expectsMediaDataInRealTime = NO;
  target.transform = track.preferredTransform;
  if (![writer canAddInput:target]) return Unknown(nil);
  [writer addInput:target];

  if (![reader startReading]) return Unknown(reader.error);
  if (![writer startWriting]) {
    [reader cancelReading];
    return Unknown(writer.error);
  }
  [writer startSessionAtSourceTime:range_.start];

  const double begin = CMTimeGetSeconds(range_.start);
  const double length = std::max(0.001, CMTimeGetSeconds(range_.duration));
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  dispatch_queue_t queue = dispatch_queue_create("cn.iyunci.yundesk.transcode", DISPATCH_QUEUE_SERIAL);
  __block bool finished = false;
  [target requestMediaDataWhenReadyOnQueue:queue usingBlock:^{
    while (!finished && target.readyForMoreMediaData) {
      CMSampleBufferRef sample = self->cancelled_ ? nullptr : [source copyNextSampleBuffer];
      if (sample) {
        const double seconds = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample));
        self.progress = std::clamp((seconds - begin) / length, 0.0, 1.0);
        const BOOL appended = [target appendSampleBuffer:sample];
        CFRelease(sample);
        if (appended) continue;
      }
      finished = true;
      [target markAsFinished];
      dispatch_semaphore_signal(done);
    }
  }];
  // A failed encoder does not ask for more data, so its state is looked at too.
  while (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC)) != 0) {
    if (cancelled_ || writer.status != AVAssetWriterStatusWriting) break;
  }

  if (cancelled_ || reader.status == AVAssetReaderStatusFailed ||
      writer.status != AVAssetWriterStatusWriting) {
    dispatch_sync(queue, ^{ finished = true; });
    NSError* reason = cancelled_ ? [NSError errorWithDomain:NSCocoaErrorDomain
                                                       code:NSUserCancelledError
                                                   userInfo:nil]
                                 : Unknown(reader.error ?: writer.error);
    [reader cancelReading];
    [writer cancelWriting];
    return reason;
  }
  [writer endSessionAtSourceTime:CMTimeRangeGetEnd(range_)];
  dispatch_semaphore_t written = dispatch_semaphore_create(0);
  [writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(written); }];
  dispatch_semaphore_wait(written, DISPATCH_TIME_FOREVER);
  if (writer.status != AVAssetWriterStatusCompleted) return Unknown(writer.error);
  self.progress = 1.0;
  return nil;
}

@end

#endif  // __APPLE__

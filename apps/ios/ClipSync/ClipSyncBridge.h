#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

// Objective-C face of clipsync::ClipService, for the app and its extensions.
// Everything here is immutable and may be passed between threads.

typedef NS_ENUM(NSInteger, ClipKind) { ClipKindText, ClipKindImage, ClipKindFiles };
typedef NS_ENUM(NSInteger, ClipDeviceState) {
  ClipDeviceStateLinked,
  ClipDeviceStateOff,
  ClipDeviceStateKeyChanged,
  ClipDeviceStateBackground,
  ClipDeviceStateConnecting,
  ClipDeviceStateNotFound,
  ClipDeviceStateAccountUnreachable,
};
typedef NS_ENUM(NSInteger, ClipTransferState) {
  ClipTransferStateWaiting,
  ClipTransferStateReceiving,
  ClipTransferStatePaused,
  ClipTransferStateCompleted,
  ClipTransferStateFailed,
  ClipTransferStateCancelled,
};

@interface ClipItem : NSObject
@property(nonatomic, readonly) NSString *identifier;
@property(nonatomic, readonly) ClipKind kind;
@property(nonatomic, readonly) NSString *mime;
@property(nonatomic, readonly) uint64_t size;
@property(nonatomic, readonly) NSUInteger count;
@property(nonatomic, readonly) int64_t stamp;  // Milliseconds since 1970.
@property(nonatomic, readonly) NSString *replaces;
@property(nonatomic, readonly) NSString *previewText;
@property(nonatomic, readonly, nullable) NSData *thumbnail;
@property(nonatomic, readonly) NSUInteger width, height;
@property(nonatomic, readonly) uint64_t durationMs;
@property(nonatomic, readonly) NSArray<NSString *> *names;
@end

@interface ClipDevice : NSObject
@property(nonatomic, readonly) NSString *key;
@property(nonatomic, readonly) NSString *name;
@property(nonatomic, readonly) NSString *platform;
@property(nonatomic, readonly) BOOL paired;  // Otherwise signed in to the same account.
@property(nonatomic, readonly) BOOL enabled;
@property(nonatomic, readonly) ClipDeviceState state;
@end

@interface ClipNearby : NSObject
@property(nonatomic, readonly) NSString *instance;
@property(nonatomic, readonly) NSString *name;
@end

@interface ClipPairing : NSObject
@property(nonatomic, readonly) BOOL open;
@property(nonatomic, readonly) NSArray<ClipNearby *> *nearby;
@property(nonatomic, readonly) NSString *peerName;
@property(nonatomic, readonly) NSString *digits;
@property(nonatomic, readonly) BOOL confirmed;
@end

@interface ClipTransfer : NSObject
@property(nonatomic, readonly) NSString *item;
@property(nonatomic, readonly) ClipTransferState state;
@property(nonatomic, readonly) BOOL noSpace;
@property(nonatomic, readonly) uint64_t done, total;
@end

// Something copied here that another device has asked for.
@interface ClipDelivery : NSObject
@property(nonatomic, readonly) NSString *item;
@property(nonatomic, readonly) NSString *key;
@property(nonatomic, readonly) uint64_t done, total;
@property(nonatomic, readonly) BOOL completed;
@property(nonatomic, readonly) BOOL active;  // NO once it is completed or no longer asked for.
@end

@interface ClipAccountEntry : NSObject
- (instancetype)initWithDeviceKey:(NSString *)deviceKey
                      identityKey:(NSString *)identityKey
                             name:(NSString *)name
                         platform:(NSString *)platform NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;
@property(nonatomic, readonly) NSString *deviceKey, *identityKey, *name, *platform;
@end

@interface ClipSyncConfiguration : NSObject
@property(nonatomic, copy) NSString *deviceName;
@property(nonatomic, copy) NSURL *inbox;  // Private cache for received files.
@property(nonatomic, copy, nullable) NSString *savedDevices;
@property(nonatomic) BOOL text, images, files;
@property(nonatomic) BOOL receives;       // Off for a sheet that only sends.
@property(nonatomic) uint64_t fetchImages, fetchFiles;  // Larger ones wait for -fetch:.
@property(nonatomic) uint64_t memory;     // Larger texts and pictures arrive as files.
@property(nonatomic) BOOL listens, discovers;
@property(nonatomic) NSUInteger port;     // Zero: the usual one.
@property(nonatomic) int64_t baseline;    // Age of what the clipboard holds already.
@end

@class ClipSyncBridge;

// Called on the main queue, never after -stop.
NS_SWIFT_UI_ACTOR
@protocol ClipSyncBridgeDelegate <NSObject>
// Answer with -applied:ok:. One of text, image and files is set.
- (void)clipBridge:(ClipSyncBridge *)bridge
             apply:(ClipItem *)item
              text:(nullable NSString *)text
             image:(nullable NSData *)image
             files:(nullable NSArray<NSURL *> *)files;
// -fetch: has brought something that is not the newest copy any more.
- (void)clipBridge:(ClipSyncBridge *)bridge
          received:(ClipItem *)item
              text:(nullable NSString *)text
             image:(nullable NSData *)image
             files:(nullable NSArray<NSURL *> *)files;
- (void)clipBridge:(ClipSyncBridge *)bridge
           arrived:(ClipItem *)item
              from:(NSString *)device
          fetching:(BOOL)fetching;
- (void)clipBridge:(ClipSyncBridge *)bridge transfer:(ClipTransfer *)transfer;
- (void)clipBridge:(ClipSyncBridge *)bridge delivery:(ClipDelivery *)delivery;
- (void)clipBridge:(ClipSyncBridge *)bridge devices:(NSArray<ClipDevice *> *)devices;
- (void)clipBridge:(ClipSyncBridge *)bridge pairing:(ClipPairing *)pairing;
- (void)clipBridge:(ClipSyncBridge *)bridge joined:(NSString *)device;
- (void)clipBridge:(ClipSyncBridge *)bridge keyChanged:(NSString *)device;
- (void)clipBridge:(ClipSyncBridge *)bridge skipped:(NSUInteger)count;
// The user has not allowed the use of the local network, or has done so now.
- (void)clipBridge:(ClipSyncBridge *)bridge networkBlocked:(BOOL)blocked;
@end

@interface ClipSyncBridge : NSObject
// Nil without a signing identity. Extensions never create one.
+ (nullable NSString *)publicKeyCreating:(BOOL)create NS_SWIFT_NAME(publicKey(creating:));
// For the account's device list; see clipsync::Roster.
+ (NSString *)entryKeyForPublicKey:(NSString *)key;
+ (NSString *)entryHostForPublicKey:(NSString *)key;
// Empty for an old version.
+ (NSString *)publicKeyOfEntry:(ClipAccountEntry *)entry NS_SWIFT_NAME(publicKey(ofEntry:));
// Where a device at this address may be listening: "192.168.1.5:52911", or all
// the usual ports without one. Empty when it is not an address.
+ (NSArray<NSString *> *)endpointsForAddress:(NSString *)text;
// The saved list without the account's devices, for signing out while stopped.
+ (nullable NSString *)devicesAfterSignOut:(NSString *)saved
                                 publicKey:(NSString *)key
    NS_SWIFT_NAME(devices(afterSignOut:publicKey:));

// `saveDevices` is called on a thread of the engine. Nil for extensions, which
// must not overwrite the list of the app.
- (nullable instancetype)initWithConfiguration:(ClipSyncConfiguration *)configuration
                                createIdentity:(BOOL)create
                                   saveDevices:(nullable void (^)(NSString *text))saveDevices
                                      delegate:(id<ClipSyncBridgeDelegate>)delegate;
- (instancetype)init NS_UNAVAILABLE;
// Says goodbye to the other devices. Must be called before letting go of it.
- (void)stop;

- (void)configure:(ClipSyncConfiguration *)configuration;
- (void)setPaused:(BOOL)paused;
- (void)setAccountDevices:(NSArray<ClipAccountEntry *> *)entries;
- (void)signOut;

// Zero for `copiedAt` means now.
- (void)copiedText:(NSString *)text at:(int64_t)copiedAt;
- (void)copiedImage:(NSData *)data mime:(NSString *)mime at:(int64_t)copiedAt;
// The files are read from where they are, whenever another device asks for them.
- (void)copiedFiles:(NSArray<NSURL *> *)files;
// The clipboard changed to something that stays on this device.
- (void)copiedPrivately;
- (void)applied:(NSString *)item ok:(BOOL)ok;

- (void)fetch:(NSString *)item;
- (void)cancel:(NSString *)item;

- (void)setDevice:(NSString *)key enabled:(BOOL)enabled;
- (void)confirmDevice:(NSString *)key;
- (void)unpair:(NSString *)key;
- (void)setPairingOpen:(BOOL)open;
- (void)pairWith:(NSString *)instanceOrAddress;
- (void)confirmPairing:(BOOL)same;
- (void)addAddress:(NSString *)endpoint;

- (void)networkChanged;
- (void)retry;
- (void)enterBackground;
- (void)leaveBackground;
@end

NS_ASSUME_NONNULL_END

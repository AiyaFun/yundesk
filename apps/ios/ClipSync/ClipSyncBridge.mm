#import "ClipSyncBridge.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#import "../../desktop/src/gui/features/clipboard/clip_preview.h"
#import "DeviceIdentity.h"
#include "clipsync/clip_crypto.h"
#include "clipsync/clip_roster.h"
#include "clipsync/clip_service.h"
#include "clipsync/tls_transport.h"

using namespace crossdesk::clipsync;
using crossdesk::mobile_controller::DeviceTrustIdentity;

namespace {
constexpr char kPlatform[] = "ios";

NSString *Text(const std::string &text) {
  NSString *result = [[NSString alloc] initWithBytes:text.data()
                                              length:text.size()
                                            encoding:NSUTF8StringEncoding];
  return result ?: @"";
}
std::string Bytes8(NSString *text) {
  NSData *data = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
  return data ? std::string(static_cast<const char *>(data.bytes), data.length) : std::string{};
}
std::string BytesOf(NSData *data) {
  return std::string(static_cast<const char *>(data.bytes), data.length);
}
NSURL *Url(const std::filesystem::path &path) {
  return [NSURL fileURLWithPath:Text(path.string())];
}
Settings SettingsOf(ClipSyncConfiguration *c) {
  Settings settings;
  settings.send[0] = c.text, settings.receive[0] = c.text && c.receives;
  settings.send[1] = c.images, settings.receive[1] = c.images && c.receives;
  settings.send[2] = c.files, settings.receive[2] = c.files && c.receives;
  settings.fetch_images = c.fetchImages;
  settings.fetch_files = c.fetchFiles;
  settings.memory = c.memory;
  settings.reserve = 512ull << 20;
  settings.inbox = c.inbox.fileSystemRepresentation;
  return settings;
}
PeerInfo SelfOf(ClipSyncConfiguration *c) {
  PeerInfo self;
  self.name = Bytes8(c.deviceName);
  self.platform = kPlatform;
  return self;
}
}  // namespace

// --- Values ----------------------------------------------------------------

@implementation ClipItem
- (instancetype)initWithItem:(const Item &)item {
  if ((self = [super init])) {
    _identifier = Text(item.id);
    _kind = item.kind == Kind::Text    ? ClipKindText
            : item.kind == Kind::Image ? ClipKindImage
                                       : ClipKindFiles;
    _mime = Text(item.mime);
    _size = item.size;
    _count = item.count;
    _stamp = item.stamp;
    _replaces = Text(item.replaces);
    _previewText = Text(item.preview.text);
    if (!item.preview.thumbnail.empty())
      _thumbnail = [NSData dataWithBytes:item.preview.thumbnail.data()
                                  length:item.preview.thumbnail.size()];
    _width = item.preview.width;
    _height = item.preview.height;
    _durationMs = item.preview.duration_ms;
    NSMutableArray *names = [NSMutableArray array];
    for (const auto &name : item.preview.names) [names addObject:Text(name)];
    _names = [names copy];
  }
  return self;
}
@end

@implementation ClipDevice
- (instancetype)initWithStatus:(const DeviceStatus &)status {
  if ((self = [super init])) {
    using State = DeviceStatus::State;
    _key = Text(status.device.key);
    _name = Text(status.device.name);
    _platform = Text(status.device.platform);
    _paired = status.device.relation == Relation::Paired;
    _enabled = status.device.enabled;
    _state = ClipDeviceStateNotFound;  // Whatever a newer engine may add.
    switch (status.state) {
      case State::Linked: _state = ClipDeviceStateLinked; break;
      case State::Off: _state = ClipDeviceStateOff; break;
      case State::KeyChanged: _state = ClipDeviceStateKeyChanged; break;
      case State::Background: _state = ClipDeviceStateBackground; break;
      case State::Connecting: _state = ClipDeviceStateConnecting; break;
      case State::NotFound: _state = ClipDeviceStateNotFound; break;
      case State::AccountUnreachable: _state = ClipDeviceStateAccountUnreachable; break;
      case State::NoDirectPath: break;  // Only the local network is used here.
    }
  }
  return self;
}
@end

@implementation ClipNearby
- (instancetype)initWithCandidate:(const PairingStatus::Candidate &)candidate {
  if ((self = [super init])) {
    _instance = Text(candidate.instance);
    _name = Text(candidate.name);
  }
  return self;
}
@end

@implementation ClipPairing
- (instancetype)initWithStatus:(const PairingStatus &)status {
  if ((self = [super init])) {
    _open = status.open;
    NSMutableArray *nearby = [NSMutableArray array];
    for (const auto &candidate : status.nearby)
      [nearby addObject:[[ClipNearby alloc] initWithCandidate:candidate]];
    _nearby = [nearby copy];
    _peerName = Text(status.peer_name);
    _digits = Text(status.digits);
    _confirmed = status.confirmed;
  }
  return self;
}
@end

@implementation ClipTransfer
- (instancetype)initWithTransfer:(const Transfer &)transfer {
  if ((self = [super init])) {
    using State = Transfer::State;
    _item = Text(transfer.item);
    switch (transfer.state) {
      case State::Waiting: _state = ClipTransferStateWaiting; break;
      case State::Receiving: _state = ClipTransferStateReceiving; break;
      case State::Paused: _state = ClipTransferStatePaused; break;
      case State::Completed: _state = ClipTransferStateCompleted; break;
      case State::Failed: _state = ClipTransferStateFailed; break;
      case State::Cancelled: _state = ClipTransferStateCancelled; break;
    }
    _noSpace = transfer.error == Transfer::Error::NoSpace;
    _done = transfer.done;
    _total = transfer.total;
  }
  return self;
}
@end

@implementation ClipDelivery
- (instancetype)initWithDelivery:(const Delivery &)delivery {
  if ((self = [super init])) {
    _item = Text(delivery.item);
    _key = Text(delivery.key);
    _done = delivery.done;
    _total = delivery.total;
    _completed = delivery.completed;
    _active = delivery.active;
  }
  return self;
}
@end

@implementation ClipAccountEntry
- (instancetype)initWithDeviceKey:(NSString *)deviceKey
                      identityKey:(NSString *)identityKey
                             name:(NSString *)name
                         platform:(NSString *)platform {
  if ((self = [super init])) {
    _deviceKey = [deviceKey copy];
    _identityKey = [identityKey copy];
    _name = [name copy];
    _platform = [platform copy];
  }
  return self;
}
- (Roster::AccountEntry)entry {
  return {Bytes8(_deviceKey), Bytes8(_identityKey), Bytes8(_name), Bytes8(_platform)};
}
@end

@implementation ClipSyncConfiguration
- (instancetype)init {
  if ((self = [super init])) {
    _deviceName = @"iPhone";
    _inbox = [NSURL fileURLWithPath:NSTemporaryDirectory()];
    _text = _images = _files = _receives = _listens = _discovers = YES;
    _fetchImages = _memory = 64ull << 20;
  }
  return self;
}
@end

// --- Engine ----------------------------------------------------------------

@interface ClipSyncBridge ()
@property(atomic, readonly) BOOL stopped;
@end

// Turns callbacks on the engine's thread into messages on the main queue.
class BridgeObserver : public ClipObserver {
 public:
  __weak ClipSyncBridge *bridge = nil;
  __weak id<ClipSyncBridgeDelegate> delegate = nil;

  // Blocks keep what they are given, so nothing here is passed by reference.
  void Tell(void (^message)(ClipSyncBridge *, id<ClipSyncBridgeDelegate>)) {
    __weak ClipSyncBridge *weak_bridge = bridge;
    __weak id<ClipSyncBridgeDelegate> weak_delegate = delegate;
    dispatch_async(dispatch_get_main_queue(), ^{
      ClipSyncBridge *target = weak_bridge;
      id<ClipSyncBridgeDelegate> receiver = weak_delegate;
      if (target && receiver && !target.stopped) message(target, receiver);
    });
  }

  void Contain(const Item &item, const Contents &contents, bool newest) {
    @autoreleasepool {
      ClipItem *value = [[ClipItem alloc] initWithItem:item];
      NSString *text = nil;
      NSData *image = nil;
      NSMutableArray<NSURL *> *files = nil;
      if (!contents.files.empty()) {
        files = [NSMutableArray array];
        for (const auto &file : contents.files) [files addObject:Url(file)];
      } else if (contents.bytes && item.kind == Kind::Image) {
        // Keeps the engine's copy alive instead of making another one.
        auto *owner = new crossdesk::clipsync::Bytes(contents.bytes);
        image = [[NSData alloc] initWithBytesNoCopy:const_cast<char *>((*owner)->data())
                                             length:(*owner)->size()
                                        deallocator:^(void *, NSUInteger) { delete owner; }];
      } else if (contents.bytes) {
        text = Text(*contents.bytes);
      }
      Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) {
        if (newest) [d clipBridge:b apply:value text:text image:image files:files];
        else [d clipBridge:b received:value text:text image:image files:files];
      });
    }
  }
  void Apply(const Item &item, const Contents &contents) override {
    Contain(item, contents, true);
  }
  void Received(const Item &item, const Contents &contents) override {
    Contain(item, contents, false);
  }
  void ItemArrived(const Item &item, const std::string &device, bool fetching) override {
    ClipItem *value = [[ClipItem alloc] initWithItem:item];
    NSString *name = Text(device);
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) {
      [d clipBridge:b arrived:value from:name fetching:fetching];
    });
  }
  void TransferChanged(const Transfer &transfer) override {
    ClipTransfer *value = [[ClipTransfer alloc] initWithTransfer:transfer];
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) { [d clipBridge:b transfer:value]; });
  }
  void DeliveryChanged(const Delivery &delivery) override {
    ClipDelivery *value = [[ClipDelivery alloc] initWithDelivery:delivery];
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) { [d clipBridge:b delivery:value]; });
  }
  void DevicesChanged(const std::vector<DeviceStatus> &devices) override {
    NSMutableArray *values = [NSMutableArray array];
    for (const auto &device : devices)
      [values addObject:[[ClipDevice alloc] initWithStatus:device]];
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) { [d clipBridge:b devices:values]; });
  }
  void PairingChanged(const PairingStatus &status) override {
    ClipPairing *value = [[ClipPairing alloc] initWithStatus:status];
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) { [d clipBridge:b pairing:value]; });
  }
  void DeviceJoined(const Device &device) override {
    NSString *name = Text(device.name);
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) { [d clipBridge:b joined:name]; });
  }
  void DeviceKeyChanged(const Device &device) override {
    NSString *name = Text(device.name);
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) { [d clipBridge:b keyChanged:name]; });
  }
  void NetworkBlocked(bool blocked) override {
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) { [d clipBridge:b networkBlocked:blocked]; });
  }
  void FilesSkipped(size_t count) override {
    Tell(^(ClipSyncBridge *b, id<ClipSyncBridgeDelegate> d) { [d clipBridge:b skipped:count]; });
  }
};

@implementation ClipSyncBridge {
  std::unique_ptr<BridgeObserver> _observer;
  std::unique_ptr<ClipService> _service;
  dispatch_queue_t _work;  // Previews, in the order of the copies.
}

+ (NSString *)publicKeyCreating:(BOOL)create {
  try {
    return Text(LoadDeviceTrustIdentity(create)->PublicKey());
  } catch (const std::exception &) {
    return nil;
  }
}
+ (NSString *)entryKeyForPublicKey:(NSString *)key {
  return Text(Roster::PlaceholderKey(kPlatform, Bytes8(key)));
}
+ (NSString *)entryHostForPublicKey:(NSString *)key {
  return Text(Roster::PlaceholderHost(Bytes8(key)));
}
+ (NSString *)publicKeyOfEntry:(ClipAccountEntry *)entry {
  return Text(Roster::EntryKey([entry entry]));
}
+ (NSArray<NSString *> *)endpointsForAddress:(NSString *)text {
  std::string address;
  unsigned port = 0, other = 0;
  const auto trimmed = Bytes8(
      [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
  if (!ParseEndpoint(trimmed, address, port) || !ParseEndpoint(trimmed, address, other, 1)) return @[];
  NSMutableArray *endpoints = [NSMutableArray array];
  // Another program may have had the usual port on that device.
  const unsigned count = port == other ? 1 : TlsNetwork::kPorts;
  for (unsigned i = 0; i < count; ++i) [endpoints addObject:Text(FormatEndpoint(address, port + i))];
  return endpoints;
}
+ (NSString *)devicesAfterSignOut:(NSString *)saved publicKey:(NSString *)key {
  std::string result;
  Roster roster(Bytes8(key), [&result](const std::string &text) { result = text; });
  roster.Load(Bytes8(saved));
  roster.SignOut();
  return result.empty() ? nil : Text(result);
}

- (instancetype)initWithConfiguration:(ClipSyncConfiguration *)configuration
                       createIdentity:(BOOL)create
                          saveDevices:(void (^)(NSString *))saveDevices
                             delegate:(id<ClipSyncBridgeDelegate>)delegate {
  if (!(self = [super init])) return nil;
  try {
    std::shared_ptr<DeviceTrustIdentity> identity = LoadDeviceTrustIdentity(create);
    [NSFileManager.defaultManager createDirectoryAtURL:configuration.inbox
                           withIntermediateDirectories:YES
                                            attributes:nil
                                                 error:nil];
    ClipService::Options options;
    options.signer = {identity->PublicKey(),
                      [identity](std::string_view text) { return identity->Sign(text); }};
    options.self = SelfOf(configuration);
    options.settings = SettingsOf(configuration);
    if (configuration.savedDevices) options.saved_roster = Bytes8(configuration.savedDevices);
    if (saveDevices) {
      void (^save)(NSString *) = [saveDevices copy];
      options.save_roster = [save](const std::string &text) {
        @autoreleasepool {
          save(Text(text));
        }
      };
    }
    options.port = static_cast<unsigned>(configuration.port);
    options.listen = configuration.listens;
    options.discover = configuration.discovers;
    options.baseline = configuration.baseline;
    _work = dispatch_queue_create("cn.iyunci.yundesk.clip", DISPATCH_QUEUE_SERIAL);
    _observer = std::make_unique<BridgeObserver>();
    _observer->bridge = self;
    _observer->delegate = delegate;
    _service = std::make_unique<ClipService>(std::move(options), *_observer);
  } catch (const std::exception &error) {
    NSLog(@"Cannot start clipboard sync: %s", error.what());
    return nil;
  }
  return self;
}

- (void)dealloc {
  // Without -stop its thread would still use the observer.
  if (_service) _service->Stop();
}
- (void)stop {
  if (_stopped) return;
  _stopped = YES;
  // Previews that are being made use the service.
  dispatch_sync(_work, ^{});
  _service->Stop();
}
@synthesize stopped = _stopped;

- (void)configure:(ClipSyncConfiguration *)configuration {
  _service->Configure(SettingsOf(configuration));
  _service->SetSelf(SelfOf(configuration));
}
- (void)setPaused:(BOOL)paused { _service->SetPaused(paused); }
- (void)setAccountDevices:(NSArray<ClipAccountEntry *> *)entries {
  std::vector<Roster::AccountEntry> list;
  for (ClipAccountEntry *entry in entries) list.push_back([entry entry]);
  _service->SetAccountDevices(std::move(list));
}
- (void)signOut { _service->SignOut(); }

// Copies go through one queue, so that a text cannot overtake a picture whose
// preview is still being made.
- (void)copiedText:(NSString *)text at:(int64_t)copiedAt {
  NSString *copy = [text copy];
  dispatch_async(_work, ^{
    if (!self.stopped) self->_service->CopiedText(Bytes8(copy), {}, copiedAt);
  });
}
- (void)copiedImage:(NSData *)data mime:(NSString *)mime at:(int64_t)copiedAt {
  NSData *copy = [data copy];
  NSString *type = [mime copy];
  dispatch_async(_work, ^{
    if (self.stopped) return;
    auto bytes = BytesOf(copy);
    auto name = Bytes8(type);
    crossdesk::CompactImage(bytes, name);
    auto preview = crossdesk::PreviewImage(bytes);
    self->_service->CopiedImage(std::move(bytes), std::move(name), std::move(preview),
                                Source::Copy, copiedAt);
  });
}
- (void)copiedFiles:(NSArray<NSURL *> *)files {
  NSArray<NSURL *> *copy = [files copy];
  dispatch_async(_work, ^{
    if (self.stopped) return;
    std::vector<std::filesystem::path> paths;
    for (NSURL *file in copy) paths.emplace_back(file.fileSystemRepresentation);
    auto preview = paths.size() == 1 ? crossdesk::PreviewFile(paths[0]) : Preview{};
    self->_service->CopiedFiles(std::move(paths), std::move(preview), Source::Copy);
  });
}
- (void)copiedPrivately {
  dispatch_async(_work, ^{
    if (!self.stopped) self->_service->CopiedPrivately();
  });
}
- (void)applied:(NSString *)item ok:(BOOL)ok { _service->Applied(Bytes8(item), ok); }
- (void)fetch:(NSString *)item { _service->Fetch(Bytes8(item)); }
- (void)cancel:(NSString *)item { _service->Cancel(Bytes8(item)); }
- (void)setDevice:(NSString *)key enabled:(BOOL)enabled {
  _service->SetDeviceEnabled(Bytes8(key), enabled);
}
- (void)confirmDevice:(NSString *)key { _service->ConfirmDevice(Bytes8(key)); }
- (void)unpair:(NSString *)key { _service->Unpair(Bytes8(key)); }
- (void)setPairingOpen:(BOOL)open { _service->SetPairingOpen(open); }
- (void)pairWith:(NSString *)instance { _service->PairWith(Bytes8(instance)); }
- (void)confirmPairing:(BOOL)same { _service->ConfirmPairing(same); }
- (void)addAddress:(NSString *)endpoint { _service->AddAddress(Bytes8(endpoint)); }
- (void)networkChanged { _service->NetworkChanged(); }
- (void)retry { _service->Retry(); }
- (void)enterBackground { _service->EnterBackground(); }
- (void)leaveBackground { _service->LeaveBackground(); }
@end

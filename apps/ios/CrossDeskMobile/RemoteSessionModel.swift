import AVFoundation
import CoreImage
import CoreVideo
import CryptoKit
import Foundation
import Network
import Security
import UIKit
import UniformTypeIdentifiers
import UserNotifications

struct RemoteCursorBitmap {
    let image: UIImage
    let hotspot: CGPoint
}

enum MouseControlMode: String, CaseIterable, Identifiable, Codable {
    case relative
    case absolute

    private static let defaultsKey = "crossdesk.mobile.mouse-control-mode"

    var id: String { rawValue }

    var title: String {
        switch self {
        case .absolute: return NSLocalizedString("绝对位置", comment: "")
        case .relative: return NSLocalizedString("相对位置", comment: "")
        }
    }

    var detail: String {
        switch self {
        case .absolute:
            return NSLocalizedString("触摸位置直接对应远端屏幕位置，适合快速定位。", comment: "")
        case .relative:
            return NSLocalizedString("像触控板一样滑动光标，点击时操作当前光标位置。", comment: "")
        }
    }

    static var saved: MouseControlMode {
        guard let rawValue = UserDefaults.standard.string(forKey: defaultsKey),
              let mode = MouseControlMode(rawValue: rawValue) else {
            return .relative
        }
        return mode
    }

    func save() {
        UserDefaults.standard.set(rawValue, forKey: Self.defaultsKey)
    }
}

enum VideoAdaptationPolicy: String, CaseIterable, Identifiable, Codable {
    case frameRatePriority
    case qualityPriority
    case balanced

    private static let defaultsKey = "crossdesk.mobile.video-adaptation-policy"
    private static let hdDefaultRestoredKey = "crossdesk.mobile.hd-default-restored-v384"

    var id: String { rawValue }

    var title: String {
        switch self {
        case .frameRatePriority: return NSLocalizedString("帧率优先", comment: "")
        case .qualityPriority: return NSLocalizedString("画质优先", comment: "")
        case .balanced: return NSLocalizedString("平衡", comment: "")
        }
    }

    var detail: String {
        switch self {
        case .frameRatePriority:
            return NSLocalizedString("优先保持画面流畅，带宽或编码压力较大时会更积极地降低分辨率。", comment: "")
        case .qualityPriority:
            return NSLocalizedString("始终保持较高分辨率，带宽不足时通过降低帧率来保证画面清晰度。", comment: "")
        case .balanced:
            return NSLocalizedString("兼顾清晰度和流畅度，只在持续压力下逐步降低分辨率。", comment: "")
        }
    }

    var bridgeValue: CrossDeskVideoAdaptationPolicy {
        switch self {
        case .frameRatePriority: return .frameRatePriority
        case .qualityPriority: return .qualityPriority
        case .balanced: return .balanced
        }
    }

    static var saved: VideoAdaptationPolicy {
        let defaults = UserDefaults.standard
        if !defaults.bool(forKey: hdDefaultRestoredKey) {
            defaults.set(true, forKey: hdDefaultRestoredKey)
            if defaults.string(forKey: defaultsKey) == VideoAdaptationPolicy.balanced.rawValue {
                defaults.set(VideoAdaptationPolicy.qualityPriority.rawValue, forKey: defaultsKey)
            }
        }
        guard let rawValue = defaults.string(forKey: defaultsKey),
              let policy = VideoAdaptationPolicy(rawValue: rawValue) else {
            return .qualityPriority
        }
        return policy
    }

    func save() {
        UserDefaults.standard.set(rawValue, forKey: Self.defaultsKey)
    }
}

/// Phone session orientation. Raw values are persisted per device profile.
enum SessionOrientationMode: Int, CaseIterable, Identifiable, Codable {
    case auto = 0
    case landscape = 1
    case portrait = 2

    var id: Int { rawValue }

    var title: String {
        switch self {
        case .auto: return NSLocalizedString("自动旋转", comment: "")
        case .landscape: return NSLocalizedString("横屏", comment: "")
        case .portrait: return NSLocalizedString("竖屏", comment: "")
        }
    }

    var symbol: String {
        switch self {
        case .auto: return "rotate.right"
        case .landscape: return "rectangle"
        case .portrait: return "rectangle.portrait"
        }
    }

    var next: SessionOrientationMode {
        switch self {
        case .auto: return .landscape
        case .landscape: return .portrait
        case .portrait: return .auto
        }
    }
}

struct MobileSessionPreferences: Codable {
    var mouseControlMode = MouseControlMode.relative
    var virtualMouseVisible = true
    // Older device profiles omit this key and use the default docked buttons.
    private var storedMouseBarFollowsPointer: Bool?
    var mouseBarFollowsPointer: Bool {
        get { storedMouseBarFollowsPointer ?? false }
        set { storedMouseBarFollowsPointer = newValue }
    }
    // Profiles saved before this option used the global landscape lock.
    private static var legacyAutoRotate: Bool {
        !UserDefaults.standard.bool(forKey: "crossdesk.mobile.auto-landscape")
    }
    // Read only to migrate profiles saved before the three-state orientation.
    private var storedAutoRotate: Bool?
    private var storedOrientationMode: SessionOrientationMode?
    var orientationMode: SessionOrientationMode {
        get { storedOrientationMode ?? ((storedAutoRotate ?? Self.legacyAutoRotate) ? .auto : .landscape) }
        set { storedOrientationMode = newValue }
    }
    var fixedPicture = false
    var gameMode = false
    var nativeTouch = false
    var videoAdaptationPolicy = VideoAdaptationPolicy.qualityPriority
    var savedVideoQuality = -1
    var savedVideoRate = 60

    static var global: Self {
        let defaults = UserDefaults.standard
        let rate = defaults.integer(forKey: "crossdesk.mobile.video-frame-rate")
        return Self(mouseControlMode: .saved,
                    virtualMouseVisible: defaults.object(forKey: "crossdesk.mobile.virtual-mouse-visible") as? Bool ?? true,
                    storedMouseBarFollowsPointer: defaults.object(forKey: "crossdesk.mobile.mouse-bar-follows-pointer") as? Bool,
                    storedAutoRotate: defaults.object(forKey: "crossdesk.mobile.auto-rotate") as? Bool ?? legacyAutoRotate,
                    storedOrientationMode: (defaults.object(forKey: "crossdesk.mobile.orientation-mode") as? Int)
                        .flatMap(SessionOrientationMode.init(rawValue:)),
                    fixedPicture: defaults.bool(forKey: "crossdesk.mobile.fixed-picture"),
                    gameMode: defaults.bool(forKey: "crossdesk.mobile.game-mode"),
                    nativeTouch: defaults.bool(forKey: "crossdesk.mobile.native-touch"),
                    videoAdaptationPolicy: .saved,
                    savedVideoQuality: defaults.object(forKey: "crossdesk.mobile.video-quality") as? Int ?? -1,
                    savedVideoRate: RemoteVideoSettings.frameRates.contains(rate) ? rate : 60)
    }

    func saveGlobal() {
        let defaults = UserDefaults.standard
        mouseControlMode.save()
        videoAdaptationPolicy.save()
        defaults.set(virtualMouseVisible, forKey: "crossdesk.mobile.virtual-mouse-visible")
        defaults.set(mouseBarFollowsPointer, forKey: "crossdesk.mobile.mouse-bar-follows-pointer")
        defaults.set(orientationMode.rawValue, forKey: "crossdesk.mobile.orientation-mode")
        defaults.set(fixedPicture, forKey: "crossdesk.mobile.fixed-picture")
        defaults.set(gameMode, forKey: "crossdesk.mobile.game-mode")
        defaults.set(nativeTouch, forKey: "crossdesk.mobile.native-touch")
        defaults.set(savedVideoQuality, forKey: "crossdesk.mobile.video-quality")
        defaults.set(savedVideoRate, forKey: "crossdesk.mobile.video-frame-rate")
    }
}

private struct RemoteVideoFrame {
    let pixelBuffer: CVPixelBuffer
    let encodedSize: CGSize
    let id: UInt64
    let captureUptime: TimeInterval
}

private enum RecentConnectionStore {
    private static let thumbnails = ThumbnailFileStore(directory:
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("RecentConnectionThumbnails", isDirectory: true))
    private static let context = CIContext(options: [.cacheIntermediates: false])

    static func thumbnailURL(fileName: String) -> URL {
        thumbnails.url(for: fileName)
    }

    static func captureThumbnail(from pixelBuffer: CVPixelBuffer, name: String,
                                 completion: @escaping (String?) -> Void) {
        thumbnails.save(fileName: name, makeData: {
            let image = CIImage(cvPixelBuffer: pixelBuffer)
            let targetSize = CGSize(width: 640, height: 360)
            guard image.extent.width > 0, image.extent.height > 0 else { return nil }
            // Scale before materializing a bitmap to avoid a full-size frame copy.
            let scale = max(targetSize.width / image.extent.width,
                            targetSize.height / image.extent.height)
            let scaled = image.transformed(by: CGAffineTransform(scaleX: scale, y: scale))
            let cropRect = CGRect(x: scaled.extent.midX - targetSize.width / 2,
                                  y: scaled.extent.midY - targetSize.height / 2,
                                  width: targetSize.width, height: targetSize.height).integral
            guard let thumbnailImage = context.createCGImage(scaled.cropped(to: cropRect),
                                                              from: cropRect) else { return nil }
            return UIImage(cgImage: thumbnailImage).jpegData(compressionQuality: 0.78)
        }) { name in
            DispatchQueue.main.async { completion(name) }
        }
    }

    static func removeLegacyThumbnails() {
        thumbnails.removeLegacyFiles()
    }

    static func removeThumbnail(named name: String) {
        thumbnails.remove(fileName: name)
    }

    static func removeAllThumbnails(completion: @escaping (Bool) -> Void) {
        thumbnails.removeAll { success in
            DispatchQueue.main.async { completion(success) }
        }
    }

}

private enum ConnectionCredentialStore {
    private static let service = "cn.crossdesk.mobile.saved-password"

    static func password(for account: String) -> String? {
        var attributes = query(for: account)
        attributes[kSecReturnData as String] = true
        attributes[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: CFTypeRef?
        guard SecItemCopyMatching(attributes as CFDictionary, &result) == errSecSuccess,
              let data = result as? Data else { return nil }
        return String(data: data, encoding: .utf8)
    }

    private static func query(for account: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: service,
         kSecAttrAccount as String: account]
    }

    @discardableResult
    static func save(password: String, for account: String) -> Bool {
        let query = query(for: account)
        let value = [kSecValueData as String: Data(password.utf8)]
        let status = SecItemUpdate(query as CFDictionary, value as CFDictionary)
        if status != errSecItemNotFound { return status == errSecSuccess }
        var attributes = query.merging(value) { _, new in new }
        attributes[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        return SecItemAdd(attributes as CFDictionary, nil) == errSecSuccess
    }

    @discardableResult
    static func removePassword(for account: String) -> Bool {
        let status = SecItemDelete(query(for: account) as CFDictionary)
        return status == errSecSuccess || status == errSecItemNotFound
    }

}

private final class RemoteAudioPlayer {
    private let engine = AVAudioEngine()
    private let player = AVAudioPlayerNode()
    private let queue = DispatchQueue(label: "cn.crossdesk.mobile.audio")
    // Older iOS audio units can reject an Int16 player-to-mixer connection
    // with an Objective-C exception. Use the standard Float32 graph format.
    private let format = AVAudioFormat(standardFormatWithSampleRate: 48_000,
                                       channels: 1)!
    private var enabled = true
    private var queuedBuffers = 0

    init() {
        engine.attach(player)
        engine.connect(player, to: engine.mainMixerNode, format: format)
    }

    func setEnabled(_ value: Bool) {
        queue.async {
            self.enabled = value
            if value {
                self.startIfNeeded()
            } else {
                self.player.stop()
                self.engine.stop()
                self.queuedBuffers = 0
            }
        }
    }

    func endSession() {
        queue.async {
            self.enabled = false
            self.player.stop()
            self.engine.stop()
            self.queuedBuffers = 0
            try? AVAudioSession.sharedInstance().setActive(false, options: [.notifyOthersOnDeactivation])
        }
    }

    func enqueue(_ data: Data) {
        guard !data.isEmpty, data.count.isMultiple(of: MemoryLayout<Int16>.size),
              let frameCount = AVAudioFrameCount(exactly: data.count / MemoryLayout<Int16>.size) else { return }
        queue.async {
            guard self.enabled, self.queuedBuffers < 80 else { return }
            self.startIfNeeded()
            guard self.engine.isRunning,
                  let buffer = AVAudioPCMBuffer(pcmFormat: self.format,
                                                frameCapacity: frameCount),
                  let samples = buffer.floatChannelData?[0] else { return }
            buffer.frameLength = buffer.frameCapacity
            data.withUnsafeBytes { bytes in
                // MiniRTC delivers native-endian signed 16-bit PCM. Data's
                // storage may be unaligned, including for short inline values.
                for index in 0..<Int(frameCount) {
                    let sample = bytes.loadUnaligned(
                        fromByteOffset: index * MemoryLayout<Int16>.size, as: Int16.self)
                    samples[index] = Float(sample) / 32_768.0
                }
            }
            self.queuedBuffers += 1
            self.player.scheduleBuffer(buffer) {
                self.queue.async {
                    self.queuedBuffers = max(0, self.queuedBuffers - 1)
                }
            }
            if !self.player.isPlaying {
                self.player.play()
            }
        }
    }

    private func startIfNeeded() {
        guard enabled, !engine.isRunning else { return }
        do {
            let session = AVAudioSession.sharedInstance()
            try session.setCategory(.playback, mode: .moviePlayback,
                                    options: [.mixWithOthers])
            try session.setActive(true)
            try engine.start()
            player.play()
        } catch {
            // The next PCM packet retries activation after route changes.
        }
    }
}

struct SignalServerConfiguration: Equatable {
    let host: String
    let signalPort: Int

    var historyEndpoint: String { CrossDeskRTCBridge.historyEndpoint(host, port: signalPort) }
    var history: ConnectionHistory { ConnectionHistory(endpoint: historyEndpoint) }

    static let official = Self(host: "yundesk-pub.iyunci.cn", signalPort: 443)
    private static let customServerKey = "crossdesk.mobile.custom-signal-server"
    private static let lastCustomServerKey = "crossdesk.mobile.last-custom-signal-server"

    var encryptedAccessCode: String? {
        CrossDeskRTCBridge.encryptServerEndpoint(host: host, port: signalPort)
    }

    static func parse(hostInput: String, portInput: String) -> Self? {
        let trimmedHost = hostInput.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmedHost.isEmpty else { return nil }
        if let dec = CrossDeskRTCBridge.decryptServerEndpoint(trimmedHost),
           let dh = dec["host"] as? String,
           let dp = (dec["port"] as? NSNumber)?.intValue,
           !dh.isEmpty, (1...65535).contains(dp) {
            return Self(host: dh, signalPort: dp)
        }
        if trimmedHost.uppercased().contains("YDS-") || trimmedHost.uppercased().contains("YDS:") {
            return nil
        }
        var h = trimmedHost
        var pStr = portInput.trimmingCharacters(in: .whitespacesAndNewlines)
        if !h.hasPrefix("["), let colon = h.lastIndex(of: ":"), h.firstIndex(of: ":") == colon {
            let candidatePort = String(h[h.index(after: colon)...])
            if let p = Int(candidatePort), (1...65535).contains(p) {
                h = String(h[..<colon]).trimmingCharacters(in: .whitespacesAndNewlines)
                pStr = String(p)
            }
        }
        guard !h.isEmpty, let portNum = Int(pStr), (1...65535).contains(portNum) else { return nil }
        return Self(host: h, signalPort: portNum)
    }

    private static func decodeSavedDictionary(_ saved: [String: Any]?) -> Self? {
        guard let saved else { return nil }
        if let sealed = saved["sealed"] as? String,
           let dec = CrossDeskRTCBridge.decryptServerEndpoint(sealed),
           let dh = dec["host"] as? String,
           let dp = (dec["port"] as? NSNumber)?.intValue,
           !dh.isEmpty, (1...65535).contains(dp) {
            return Self(host: dh, signalPort: dp)
        }
        guard let host = (saved["host"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines),
              !host.isEmpty,
              let port = saved["port"] as? Int, (1...65535).contains(port) else { return nil }
        return Self(host: host, signalPort: port)
    }

    static func loadCustom() -> Self? {
        decodeSavedDictionary(UserDefaults.standard.dictionary(forKey: customServerKey))
    }

    static func loadLastCustom() -> Self? {
        decodeSavedDictionary(UserDefaults.standard.dictionary(forKey: lastCustomServerKey))
    }

    static func saveCustom(_ server: Self?) {
        if let server {
            let dict: [String: Any]
            if let sealed = server.encryptedAccessCode {
                dict = ["sealed": sealed]
            } else {
                dict = ["host": server.host, "port": server.signalPort]
            }
            UserDefaults.standard.set(dict, forKey: customServerKey)
            UserDefaults.standard.set(dict, forKey: lastCustomServerKey)
        } else {
            UserDefaults.standard.removeObject(forKey: customServerKey)
        }
    }
}

final class RemoteSessionModel: NSObject, ObservableObject, CrossDeskRTCBridgeDelegate {
    private let privacyPreferences = PrivacyPreferences()
    @Published private(set) var hasNetworkConsent = PrivacyPreferences().hasNetworkConsent
    @Published private var privacyNotice = PrivacyNoticeState(
        hasNetworkConsent: PrivacyPreferences().hasNetworkConsent
    )
    @Published private(set) var savesConnectionThumbnails = PrivacyPreferences().savesThumbnails
    @Published private(set) var thumbnailCleanupInProgress = false
    @Published private(set) var thumbnailCleanupError: String?
    private var thumbnailGeneration = UUID()

    private static let proxyKey = "crossdesk.mobile.signaling-proxy"
    @Published private(set) var signalingProxy = UserDefaults.standard.string(forKey: RemoteSessionModel.proxyKey) ?? ""
    @Published private(set) var customServer = SignalServerConfiguration.loadCustom()
    @Published private(set) var preferences = MobileSessionPreferences.global
    private var activeProfileKey: String?

    func profileKey(for remote: String) -> String? {
        remote.isEmpty ? nil : "crossdesk.mobile.session-profile." + history.account(for: remote)
    }

    func devicePreferences(for key: String?) -> MobileSessionPreferences? {
        guard let key, let data = UserDefaults.standard.data(forKey: key),
              var decoded = try? JSONDecoder().decode(MobileSessionPreferences.self, from: data) else { return nil }
        let migrationKey = "crossdesk.mobile.hd-profile-v384." + key
        if !UserDefaults.standard.bool(forKey: migrationKey) {
            UserDefaults.standard.set(true, forKey: migrationKey)
            if decoded.videoAdaptationPolicy == .balanced {
                decoded.videoAdaptationPolicy = .qualityPriority
                if let updated = try? JSONEncoder().encode(decoded) {
                    UserDefaults.standard.set(updated, forKey: key)
                }
            }
        }
        return decoded
    }

    func savePreferences(_ value: MobileSessionPreferences, for key: String?) {
        if let key {
            guard let data = try? JSONEncoder().encode(value) else { return }
            UserDefaults.standard.set(data, forKey: key)
        } else {
            value.saveGlobal()
        }
        if key == activeProfileKey {
            if sessionVisible && value.orientationMode != preferences.orientationMode {
                AppOrientation.setSessionOrientation(value.orientationMode)
            }
            preferences = value
        } else { objectWillChange.send() }
    }

    func removeDevicePreferences(for key: String) {
        UserDefaults.standard.removeObject(forKey: key)
        objectWillChange.send()
    }

    func editSessionPreferences(_ update: (inout MobileSessionPreferences) -> Void) {
        var value = preferences
        update(&value)
        savePreferences(value, for: activeProfileKey)
    }
    var recommendedVideoQuality: Int {
        let size = UIScreen.main.nativeBounds.size
        // Default mobile controllers to High quality (2) whenever native screen
        // edge > 1280 px so pinch-zooming into Retina/2K/4K desktops stays crisp.
        let edge = max(size.width, size.height)
        return edge > 1280 ? 2 : RemoteVideoSettings.recommendation(longEdge: edge)
    }
    @Published private(set) var videoSettings = RemoteVideoSettingsState()
    @Published private(set) var displayResolutions = RemoteDisplayResolutionState()
    @Published var privacyScreen = RemotePrivacyScreen() {
        didSet {
            let warning = privacyScreen.sessionWarning(at: privacyClock)
            if warning != lastPrivacyWarning {
                lastPrivacyWarning = warning
                visiblePrivacyWarning = warning
            }
        }
    }
    private var lastPrivacyWarning = ""
    @Published private(set) var visiblePrivacyWarning = ""
    @Published private(set) var privacyClock = ProcessInfo.processInfo.systemUptime
    private var privacyTimer: Timer?
    @Published var remoteID = ""
    @Published var sessionServerOverride: SignalServerConfiguration?
    @Published var password = ""
    @Published private(set) var signalStatus = NSLocalizedString("等待隐私授权", comment: "")
    @Published private(set) var connectionStatus = NSLocalizedString("未连接", comment: "")
    private var lastSignalStateCode: Int?
    @Published private(set) var localIdentity = ""
    @Published private(set) var identityStorageWarning: String?
    @Published private(set) var isConnecting = false
    @Published private(set) var isConnected = false
    @Published private(set) var sessionVisible = false
    @Published private(set) var isReconnectingInPlace = false
    @Published private(set) var reconnectTitle = ""
    @Published private(set) var reconnectSubtitle = ""
    private var reconnectAttempts = 0
    private var waitingForNetworkReconnect = false
    private var reconnectTask: Task<Void, Never>?
    private static let reconnectBackoffSeconds: [Double] = [0.15, 0.4, 0.9, 1.8, 3.5, 6.0]
    var canStartConnection: Bool { !isConnecting && !isConnected && !sessionVisible }
    @Published private var videoFrame: RemoteVideoFrame?
    @Published private(set) var remoteCursorShape = 0
    @Published private(set) var remoteCursorBitmap: RemoteCursorBitmap?
    @Published private(set) var remoteCursorPosition: CGPoint?
    @Published private(set) var remoteCursorPositionRevision: UInt64 = 0
    @Published private(set) var remoteCursorVisualOffset = CGPoint.zero
    private var networkStatistics = RemoteNetworkStatistics()
    private var videoFrameID: UInt64 = 0
    @Published private(set) var displays: [String] = [NSLocalizedString("显示器 1", comment: "")]
    @Published private(set) var displaySizes: [CGSize] = []
    @Published var selectedDisplay = 0
    lazy var phone = PhoneSession(self)
    @Published var viewOnly = false {
        didSet {
            bridge.viewOnly = viewOnly
            if phone.screen.version > 0 { phone.configure(device: resolutionPreferenceKey) }
        }
    }
    @Published var audioEnabled = true
    struct SessionChatEntry: Identifiable {
        let id: String
        let outgoing: Bool
        let kind: String
        let text: String
        let fileName: String
        let fileSize: UInt64
        var localURL: URL?
        let timestamp: String
        var ready: Bool
    }

    @Published private(set) var clipboardStatus = ""
    private var copyRequestUptime: TimeInterval?
    private var lastSyncedPasteboardChangeCount: Int = UIPasteboard.general.changeCount
    private static let maxClipboardTextBytes = 2 * 1024 * 1024
    @Published private(set) var chatMessages: [SessionChatEntry] = []
    @Published var chatAutoPasteRemote = false
    @Published private(set) var chatUnreadCount = 0
    @Published private(set) var keyboardInputStatus = ""
    @Published private(set) var imeToastText = ""
    private var imeToastTask: Task<Void, Never>?
    @Published private(set) var remoteTextFocusTick: UInt64 = 0
    private var lastRemoteClickUptime: TimeInterval = 0
    private var lastKeyboardCloseUptime: TimeInterval = 0
    @Published private(set) var remoteAutostartEnabled = true
    @Published private(set) var remoteAutologinEnabled = false
    @Published private(set) var remoteBootUsername = ""
    @Published private(set) var remoteBootStatusMessage = ""
    @Published var wakeStatusMessage: String?
    private var pendingUnlockSecret = ""
    private var pendingUnlockSilentSkip = false
    private var pendingUnlockFallbackTask: Task<Void, Never>?
    private var lastAutoUnlockSentUptime: TimeInterval = 0
    @Published private(set) var hasSavedUnlockPassword = false
    var nativeTouchEnabled: Bool { !viewOnly && supportsNativeTouch && preferences.nativeTouch }
    @Published private(set) var supportsNativePen = false
    @Published private(set) var supportsNativeTouch = false
    @Published private(set) var supportsRelativeMouse = false
    @Published private(set) var supportsTextInput = false
    @Published private(set) var controlStatus = ""
    private var fileTransferSessionID = UUID()
    @Published private(set) var transferStatus = ""
    @Published private(set) var transferProgress = 0.0
    @Published private(set) var receivedFileURL: URL?
    @Published private(set) var frameCount: UInt64 = 0
    @Published private(set) var history = SignalServerConfiguration.official.history
    @Published private(set) var recentConnections: [RecentConnection] = []
    private var activeHistory: ConnectionHistory?
    private var pendingCaptures: [String: UUID] = [:]
    @Published private(set) var recentConnectionPresence: [String: Bool] = [:]
    @Published private(set) var deviceOfflineAlertVisible = false
    @Published private(set) var connectionFailureMessage: String?
    @Published private(set) var remoteUpdateMessage: String?
    @Published private(set) var remotePlatform: RemoteHostPlatform = .unknown

    let bridge = CrossDeskRTCBridge()
    private let networkPath = NWPathMonitor()
    let pictureInPicture = RemotePictureInPicture()
    let announcements = AnnouncementInbox()
    let appUpdates = AppUpdateChecker()
    private var appIsActive = false
    private var signalingResumePending = false
    private lazy var audioPlayer = RemoteAudioPlayer()
    private var activeRemoteID = ""
    private var resolutionPreferenceKey = ""
    private var remoteAppVersion = ""
    private var remoteHostInfoReceived = false
    private var remoteVersionCheckAttempted = false
    private var remoteVersionCheckGeneration = UUID()
    private var remoteVersionCheckTask: URLSessionDataTask?
    private static let remoteUpdateNotice = NSLocalizedString("被控端版本过低，请升级到最新版本。", comment: "")
    private var pendingRememberPassword = false
    private var expectedHostKey = ""
    private var verifiedHostKey = ""
    private var usingSavedCredential = false
    struct HostKeyChange: Equatable {
        let target: String
        let expected: String
        let observed: String
    }
    @Published var hostKeyChange: HostKeyChange?
    struct ConnectionPasswordPrompt: Equatable {
        let target: String
        let expectedKey: String
    }
    @Published var requestedPasswordPrompt: ConnectionPasswordPrompt?
    @Published var rejectedPasswordPrompt: ConnectionPasswordPrompt?
    private var connectionRecorded = false
    private var shouldCaptureThumbnail = false
    private var activeDisplayName = ""
    private var remoteServiceAvailable = false
    private var videoWasBackgrounded = false
    private var videoRecoveryTask: Task<Void, Never>?
    private var videoSettingsTimeoutTask: Task<Void, Never>?
    private var displayResolutionTimeoutTask: Task<Void, Never>?
    private var pendingPresenceRemoteID: String?
    private var presenceProbeGeneration: UInt64 = 0
    @Published private(set) var signalConnected = false
    @Published private(set) var signalHasError = false
    private var presenceIsForeground = false
    private var awaitingPresenceSnapshot = true
    private var presenceUpdatedAt: [String: ContinuousClock.Instant] = [:]
    private var lastPresenceRefreshAt: ContinuousClock.Instant?
    private var presenceTimer: Timer?
    private let presenceClock = ContinuousClock()
    private static let presenceRefreshInterval: Duration = .seconds(10)
    private static let presenceMaxAge: Duration = .seconds(25)

    private var bridgeConfiguration: SignalServerConfiguration?

    var pixelBuffer: CVPixelBuffer? { videoFrame?.pixelBuffer }
    var currentVideoFrameID: UInt64 { videoFrame?.id ?? 0 }
    var frameCaptureUptime: TimeInterval { videoFrame?.captureUptime ?? 0 }
    var frameSize: CGSize { videoFrame?.encodedSize ?? .zero }
    var displayGeometrySize: CGSize {
        guard displaySizes.indices.contains(selectedDisplay) else {
            return frameSize
        }
        let size = displaySizes[selectedDisplay]
        return size.width > 0 && size.height > 0 ? size : frameSize
    }

    override init() {
        super.init()
        history = (customServer ?? .official).history
        history.adoptLegacyHistory()
        recentConnections = history.load()
        RecentConnectionStore.removeLegacyThumbnails()
        bridge.delegate = self
        networkPath.pathUpdateHandler = { [weak self] path in
            guard path.status == .satisfied else { return }
            DispatchQueue.main.async { [weak self] in
                self?.verifySignalingIfReachable()
            }
        }
        networkPath.start(queue: DispatchQueue(label: "crossdesk.signaling.path"))
        pictureInPicture.requestFrame = { [weak self] in
            guard let self, self.isConnected else { return }
            self.bridge.requestKeyFrame()
        }
        pictureInPicture.restoreInterface = { [weak self] in
            guard let self, self.isConnected else { return false }
            self.sessionVisible = true
            return true
        }
        pictureInPicture.playbackChanged = { [weak self] playing in
            guard let self, self.isConnected else { return }
            self.audioPlayer.setEnabled(playing && self.audioEnabled)
        }
        pictureInPicture.failed = { [weak self] in
            self?.controlStatus = NSLocalizedString("画中画未能开启，请保持应用在前台后重试。", comment: "")
        }
        announcements.send = { [weak bridge] data, requestID in
            bridge?.sendAnnouncementRequest(data, requestID: requestID)
        }
        PublicAccountManager.shared.onAuthStateChanged = { [weak self] in
            self?.configureBridge()
        }
        if !savesConnectionThumbnails { clearConnectionThumbnails() }
        if hasNetworkConsent { configureBridge() }
        withClipboard { $0.setAllowed(hasNetworkConsent) }
    }

    deinit {
        networkPath.cancel()
        privacyTimer?.invalidate()
        presenceTimer?.invalidate()
        remoteVersionCheckTask?.cancel()
    }

    var privacyNoticeVisible: Bool { privacyNotice.isVisible }

    private func verifySignalingIfReachable() {
        guard appIsActive, hasNetworkConsent, networkPath.currentPath.status == .satisfied else { return }
        bridge.verifySignaling(afterBackground: signalingResumePending)
        signalingResumePending = false
    }

    func applicationDidBecomeActive() {
        privacyClock = ProcessInfo.processInfo.systemUptime
        privacyScreen.tick(at: privacyClock)
        appIsActive = true
        verifySignalingIfReachable()
        AppOrientation.resume()
        pictureInPicture.didBecomeActive()
        appUpdates.setEnabled(hasNetworkConsent)
        privacyNotice.didBecomeActive(hasNetworkConsent: hasNetworkConsent)
        refreshRecentConnectionPresenceAfterForeground()
        refreshAnnouncements()
        resumeVideoAfterForeground()
        autoSyncClipboardOnForegroundIfNeeded()
        withClipboard { $0.didBecomeActive() }
    }

    func applicationDidEnterBackground() {
        appIsActive = false
        withClipboard { $0.didEnterBackground() }
        signalingResumePending = hasNetworkConsent
        appUpdates.setEnabled(false)
        privacyNotice.didEnterBackground()
        suspendVideoForBackground()
        suspendPresenceMonitoring()
    }

    func showPrivacyNotice() {
        privacyNotice.show()
    }

    func dismissPrivacyNotice() {
        privacyNotice.dismiss()
    }

    func acceptNetworkConsent() {
        privacyPreferences.setNetworkConsent(true)
        hasNetworkConsent = true
        appUpdates.setEnabled(appIsActive)
        privacyNotice.dismiss()
        configureBridge()
        withClipboard { $0.setAllowed(true) }
    }

    func declineNetworkConsent() {
        revokeNetworkConsent()
        privacyNotice.dismiss()
    }

    func revokeNetworkConsent() {
        privacyPreferences.setNetworkConsent(false)
        hasNetworkConsent = false
        withClipboard { $0.setAllowed(false) }
        signalingResumePending = false
        appUpdates.setEnabled(false)
        signalConnected = false
        stopPresenceMonitoring()
        invalidatePresence()
        resetConnection()
        // disconnect() only closes the remote session. Consent withdrawal must
        // also destroy the persistent signaling peer and its reconnect loop.
        bridge.stopNetworking()
        announcements.reset()
        bridgeConfiguration = nil
        localIdentity = ""
        signalStatus = NSLocalizedString("等待隐私授权", comment: ""); signalHasError = false
        savesConnectionThumbnails = false
        clearConnectionThumbnails()
    }

    func setSavesConnectionThumbnails(_ allowed: Bool) {
        privacyPreferences.setSavesThumbnails(allowed)
        savesConnectionThumbnails = privacyPreferences.savesThumbnails
        if !savesConnectionThumbnails { clearConnectionThumbnails() }
        // Enabling applies on the next connection, never to a frame captured
        // before the user opted in.
    }

    func clearConnectionThumbnails() {
        thumbnailGeneration = UUID()
        shouldCaptureThumbnail = false
        pendingCaptures.removeAll()
        ConnectionHistory.clearThumbnailReferences()
        recentConnections = history.load()
        thumbnailCleanupInProgress = true
        thumbnailCleanupError = nil
        let generation = thumbnailGeneration
        RecentConnectionStore.removeAllThumbnails { [weak self] success in
            guard let self, self.thumbnailGeneration == generation else { return }
            self.thumbnailCleanupInProgress = false
            self.thumbnailCleanupError = success
                ? nil
                : NSLocalizedString("部分预览图未能清除，请重试。", comment: "")
        }
    }

    func setNetworkSettings(server: SignalServerConfiguration?, proxy: String) {
        let proxyChanged = proxy != signalingProxy
        guard server != customServer || proxyChanged else { return }
        SignalServerConfiguration.saveCustom(server)
        customServer = server
        UserDefaults.standard.set(proxy, forKey: Self.proxyKey)
        signalingProxy = proxy
        let selected = (server ?? .official).history
        if selected != history || proxyChanged {
            if !canStartConnection { resetConnection() }
            if bridgeConfiguration != nil {
                bridge.stopNetworking()
                bridgeConfiguration = nil
            }
        }
        if selected != history {
            activeHistory = nil
            activeRemoteID = ""
            shouldCaptureThumbnail = false
            pendingRememberPassword = false
            password = ""
            remoteID = ""
            history = selected
            recentConnections = selected.load()
            invalidatePresence()
        }
        configureBridge()
    }

    @discardableResult
    func configureBridge() -> Bool {
        guard hasNetworkConsent else {
            lastSignalStateCode = nil
            signalStatus = NSLocalizedString("等待隐私授权", comment: ""); signalHasError = false
            return false
        }
        if sessionServerOverride == nil && customServer == nil && !PublicAccountManager.shared.isSignedIn {
            stopPresenceMonitoring()
            invalidatePresence()
            cancelPendingPresenceConnection()
            if bridgeConfiguration != nil {
                bridge.stopNetworking()
                bridgeConfiguration = nil
            }
            signalConnected = false
            localIdentity = ""
            announcements.reset()
            lastSignalStateCode = nil
            signalStatus = NSLocalizedString("请先登录或切换自有部署", comment: "")
            signalHasError = false
            return false
        }
        if sessionServerOverride == nil && customServer == nil {
            // Connect the WebSocket immediately while validating the account heartbeat
            // in parallel so cold launches never pay a serial HTTP round-trip first.
            applySelectedBridgeConfiguration()
            Task { @MainActor [weak self] in
                let ok = await PublicAccountManager.shared.heartbeat()
                guard let self, self.hasNetworkConsent,
                      self.sessionServerOverride == nil,
                      self.customServer == nil else { return }
                if ok && PublicAccountManager.shared.isSignedIn {
                    self.applySelectedBridgeConfiguration()
                } else if !PublicAccountManager.shared.isSignedIn {
                    _ = self.configureBridge()
                }
            }
            return true
        }
        applySelectedBridgeConfiguration()
        return true
    }

    private func applySelectedBridgeConfiguration() {
        let selected = sessionServerOverride ?? customServer ?? .official
        // Keep the live peer for equivalent spellings of the same endpoint.
        let configuration = bridgeConfiguration.flatMap {
            $0.historyEndpoint == selected.historyEndpoint ? $0 : nil
        } ?? selected
        if bridgeConfiguration != configuration {
            bridgeConfiguration = configuration
            signalConnected = false
            localIdentity = ""
            announcements.reset()
            lastSignalStateCode = 0
            signalStatus = NSLocalizedString("正在连接信令服务", comment: ""); signalHasError = false
            stopPresenceMonitoring()
            invalidatePresence()
            cancelPendingPresenceConnection()
        } else if signalConnected {
            lastSignalStateCode = 1
            signalStatus = NSLocalizedString("已连接服务器", comment: ""); signalHasError = false
        }
        bridge.setVideoAdaptationPolicy(preferences.videoAdaptationPolicy.bridgeValue)
        bridge.configure(withSignalHost: configuration.host,
                         signalPort: configuration.signalPort, proxy: signalingProxy)
    }

    func connectionTarget(_ input: String) -> String? {
        if input.range(of: "^[0-9]{9}$", options: .regularExpression) != nil { return input }
        if let endpoint = CrossDeskRTCBridge.directEndpoint(input) { return endpoint }
        connectionFailureMessage = NSLocalizedString("请输入设备 ID、IP 或域名", comment: "")
        return nil
    }

    func connect(password: String, rememberPassword: Bool, saved: Bool = false, replacement: String? = nil) {
        guard canStartConnection else { return }
        guard let target = connectionTarget(remoteID.trimmingCharacters(in: .whitespacesAndNewlines)) else { return }
        expectedHostKey = replacement ?? recentConnections.first(where: { $0.id == target })?.boundFingerprint ?? ""
        usingSavedCredential = saved
        verifiedHostKey = ""
        hostKeyChange = nil
        rejectedPasswordPrompt = nil
        self.password = password
        pendingRememberPassword = rememberPassword
        connect()
    }

    private func connect() {
        guard hasNetworkConsent else {
            showPrivacyNotice()
            return
        }
        connectionFailureMessage = nil
        guard let identifier = connectionTarget(remoteID.trimmingCharacters(in: .whitespacesAndNewlines)) else { return }
        remoteID = identifier
        guard configureBridge() else {
            connectionStatus = signalStatus
            return
        }
        if !password.isEmpty || identifier.contains(":") || isDeviceOnline(identifier) {
            beginRemoteConnection(identifier)
        } else {
            beginPresenceProbe(identifier)
        }
    }

    private func beginRemoteConnection(_ identifier: String) {
        guard let configuration = bridgeConfiguration else { return }
        fileTransferSessionID = UUID()
        AppOrientation.endSession()
        networkStatistics = RemoteNetworkStatistics()
        resetRemoteHostInfo()
        cancelVideoRecovery()
        viewOnly = false
        let key = profileKey(for: identifier)
        let device = devicePreferences(for: key)
        activeProfileKey = device == nil ? nil : key
        preferences = device ?? .global
        bridge.setVideoAdaptationPolicy(preferences.videoAdaptationPolicy.bridgeValue)
        resetVideoSettings()
        cancelPresenceProbe()
        activeHistory = history
        activeRemoteID = identifier
        resolutionPreferenceKey = RemoteDisplayResolutionStore.key(host: configuration.host,
            port: configuration.signalPort, remoteID: identifier)
        activeDisplayName = ""
        displaySizes = []
        connectionRecorded = false
        shouldCaptureThumbnail = savesConnectionThumbnails
        isConnecting = true
        isConnected = false
        sessionVisible = false
        lastAutoUnlockSentUptime = 0
        lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
        resetRemoteCursorState()
        connectionStatus = NSLocalizedString("正在准备连接…", comment: "")
        bridge.connect(toRemoteID: identifier, password: password, expectedKey: expectedHostKey, saved: usingSavedCredential,
                       displayResolutions: RemoteDisplayResolutionStore.message(key: resolutionPreferenceKey))
    }

    private func beginPresenceProbe(_ identifier: String) {
        guard hasNetworkConsent, signalConnected, presenceIsForeground else {
            showDeviceOffline()
            return
        }

        presenceProbeGeneration &+= 1
        let generation = presenceProbeGeneration
        pendingPresenceRemoteID = identifier
        isConnecting = true
        isConnected = false
        sessionVisible = false
        lastAutoUnlockSentUptime = 0
        connectionStatus = NSLocalizedString("正在确认设备状态…", comment: "")
        requestPresenceProbe(identifier)

        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { [weak self] in
            guard let self,
                  self.presenceProbeGeneration == generation,
                  self.pendingPresenceRemoteID == identifier else {
                return
            }
            self.cancelPresenceProbe()
            self.beginRemoteConnection(identifier)
        }
    }

    private func cancelPresenceProbe() {
        presenceProbeGeneration &+= 1
        pendingPresenceRemoteID = nil
    }

    private func cancelPendingPresenceConnection() {
        guard pendingPresenceRemoteID != nil else { return }
        cancelPresenceProbe()
        isConnecting = false
        connectionStatus = NSLocalizedString("未连接", comment: "")
    }

    private func requestPresenceProbe(_ identifier: String) {
        guard hasNetworkConsent, signalConnected, presenceIsForeground else { return }
        // Older servers ignore subscribe=false and replace the watched list.
        var identifiers = recentDeviceIDs
        if !identifiers.contains(identifier) { identifiers.append(identifier) }
        bridge.requestPresence(remoteIDs: identifiers, subscribe: false)
    }

    private func showDeviceOffline() {
        isConnecting = false
        isConnected = false
        sessionVisible = false
        connectionStatus = NSLocalizedString("设备离线", comment: "")
        deviceOfflineAlertVisible = true
    }

    func dismissDeviceOfflineAlert() {
        deviceOfflineAlertVisible = false
    }

    func dismissConnectionFailure() {
        guard connectionFailureMessage != nil else { return }
        connectionFailureMessage = nil
        hostKeyChange = nil
        rejectedPasswordPrompt = nil
    }

    private func finishConnection(withError message: String) {
        // Cleanup may emit Closed. Preserve the terminal reason independently
        // of the progress view and invalidate those callbacks in the bridge.
        resetConnection()
        connectionStatus = message
        connectionFailureMessage = message
    }

    func disconnect() {
        resetConnection()
    }

    func showConnectionError(_ message: String) {
        connectionFailureMessage = message
    }

    private func resetConnection() {
        cancelInPlaceReconnect()
        fileTransferSessionID = UUID()
        pictureInPicture.endSession()
        clipboardStatus = ""
        controlStatus = ""
        lastAutoUnlockSentUptime = 0
        transferStatus = ""
        transferProgress = 0
        receivedFileURL = nil
        resetRemoteHostInfo()
        activeProfileKey = nil
        preferences = .global
        resetVideoSettings()
        connectionFailureMessage = nil
        cancelVideoRecovery()
        let wasCheckingPresence = pendingPresenceRemoteID != nil
        cancelPresenceProbe()
        if wasCheckingPresence {
            refreshRecentConnectionPresence()
        }
        bridge.disconnect()
        let hadOverride = sessionServerOverride != nil
        sessionServerOverride = nil
        if hadOverride {
            _ = configureBridge()
        }
        remoteID = ""
        password = ""
        imeToastTask?.cancel()
        imeToastText = ""
        pendingUnlockFallbackTask?.cancel()
        pendingUnlockFallbackTask = nil
        pendingUnlockSecret = ""
        pendingUnlockSilentSkip = false
        remoteBootStatusMessage = ""
        remoteBootUsername = ""
        remoteAutostartEnabled = true
        remoteAutologinEnabled = false
        isConnecting = false
        isConnected = false
        sessionVisible = false
        videoFrame = nil
        resetRemoteCursorState()
        frameCount = 0
        networkStatistics = RemoteNetworkStatistics()
        displays = [NSLocalizedString("显示器 1", comment: "")]
        displaySizes = []
        selectedDisplay = 0
        connectionStatus = NSLocalizedString("未连接", comment: "")
        audioPlayer.endSession()
        AppOrientation.endSession()
        appUpdates.checkIfNeeded()
    }

    func retry() {
        resetRemoteHostInfo()
        cancelVideoRecovery()
        bridge.disconnect()
        let hadOverride = sessionServerOverride != nil
        sessionServerOverride = nil
        if hadOverride {
            _ = configureBridge()
        }
        connect()
    }

    func triggerManualReconnect() {
        guard sessionVisible, !activeRemoteID.isEmpty else {
            retry()
            return
        }
        reconnectTask?.cancel()
        reconnectTask = nil
        isReconnectingInPlace = true
        waitingForNetworkReconnect = false
        reconnectAttempts = 0
        reconnectTitle = NSLocalizedString("正在重新连接…", comment: "")
        reconnectSubtitle = NSLocalizedString("画面已保留，正在建立连接", comment: "")
        performInPlaceReconnectAttempt()
    }

    private func cancelInPlaceReconnect() {
        reconnectTask?.cancel()
        reconnectTask = nil
        isReconnectingInPlace = false
        waitingForNetworkReconnect = false
        reconnectAttempts = 0
        reconnectTitle = ""
        reconnectSubtitle = ""
    }

    private func enterInPlaceReconnect(reason: String) {
        reconnectTask?.cancel()
        reconnectTask = nil
        isReconnectingInPlace = true
        isConnecting = false
        isConnected = false
        let isDirect = activeRemoteID.contains(":")
        if !isDirect && !signalConnected {
            waitingForNetworkReconnect = true
            reconnectAttempts = 0
            reconnectTitle = ""
            reconnectSubtitle = ""
            return
        }
        let delay = Self.reconnectBackoffSeconds[min(reconnectAttempts, Self.reconnectBackoffSeconds.count - 1)]
        reconnectAttempts += 1
        reconnectTitle = ""
        reconnectSubtitle = ""
        reconnectTask = Task { [weak self] in
            try? await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000))
            guard !Task.isCancelled, let self, self.isReconnectingInPlace else { return }
            await MainActor.run {
                self.performInPlaceReconnectAttempt()
            }
        }
    }

    private func performInPlaceReconnectAttempt() {
        guard isReconnectingInPlace, sessionVisible, !activeRemoteID.isEmpty else { return }
        if !activeRemoteID.contains(":") && !signalConnected {
            waitingForNetworkReconnect = true
            reconnectTitle = NSLocalizedString("网络已断开，等待恢复…", comment: "")
            reconnectSubtitle = NSLocalizedString("画面已保留，恢复网络后将自动重连", comment: "")
            return
        }
        waitingForNetworkReconnect = false
        resetRemoteHostInfo()
        cancelVideoRecovery()
        bridge.disconnect()
        let hadOverride = sessionServerOverride != nil
        sessionServerOverride = nil
        if hadOverride {
            _ = configureBridge()
        }
        connect()
        // Watchdog: if this silent reconnect attempt stalls in connecting for 12s,
        // retry automatically so the screen never stays frozen after network return.
        reconnectTask?.cancel()
        reconnectTask = Task { [weak self] in
            try? await Task.sleep(nanoseconds: 12_000_000_000)
            guard !Task.isCancelled, let self, self.isReconnectingInPlace, !self.isConnected else { return }
            await MainActor.run {
                self.enterInPlaceReconnect(reason: NSLocalizedString("连接超时，正在重试", comment: ""))
            }
        }
    }

    func dismissRemoteUpdate() {
        remoteUpdateMessage = nil
    }

    private func resetRemoteHostInfo() {
        phone.reset()
        remoteFramePortrait = nil
        setRemoteMacPortrait(false)
        remoteServiceAvailable = false
        remoteVersionCheckTask?.cancel()
        remoteVersionCheckTask = nil
        remoteVersionCheckGeneration = UUID()
        remoteVersionCheckAttempted = false
        remoteAppVersion = ""
        remotePlatform = .unknown
        supportsNativeTouch = false
        supportsNativePen = false
        supportsRelativeMouse = false
        supportsTextInput = false
        keyboardInputStatus = ""
        remoteHostInfoReceived = false
        remoteUpdateMessage = nil
    }

    private func checkRemoteVersionIfNeeded() {
        guard hasNetworkConsent, isConnected, remoteHostInfoReceived,
              !remoteVersionCheckAttempted else { return }
        remoteVersionCheckAttempted = true
        if remoteAppVersion.isEmpty {
            remoteUpdateMessage = Self.remoteUpdateNotice
            return
        }
        let generation = remoteVersionCheckGeneration
        let appVersion = remoteAppVersion
        // Only public release metadata is fetched; no peer ID or version is sent.
        guard let url = URL(string: "https://api.github.com/repos/AiyaFun/yundesk/releases/latest") else { return }
        let request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData,
                                 timeoutInterval: 15)
        remoteVersionCheckTask = URLSession.shared.dataTask(with: request) {
            [weak self] data, response, error in
            let latest: String?
            if error == nil, let data,
               (response as? HTTPURLResponse)?.statusCode == 200 {
                latest = CrossDeskRTCBridge.availableUpdate(appVersion: appVersion,
                                                            releaseJSON: data)
            } else {
                latest = nil
            }
            DispatchQueue.main.async { [weak self] in
                guard let self,
                      self.remoteVersionCheckGeneration == generation,
                      self.isConnected else { return }
                self.remoteVersionCheckTask = nil
                guard latest != nil else { return }
                self.remoteUpdateMessage = Self.remoteUpdateNotice
            }
        }
        remoteVersionCheckTask?.resume()
    }

    private func credentialAccount(for remoteID: String) -> String {
        let record = recentConnections.first { $0.id == remoteID }
        if let ref = record?.credentialRef {
            return history.account(for: remoteID) + ":domain-v1:" + ref
        }
        if record?.usesLegacyPassword == true {
            return remoteID
        }
        return history.account(for: remoteID)
    }

    func savedCredential(for remoteID: String) -> String? {
        guard let record = recentConnections.first(where: { $0.id == remoteID }),
              record.remembersPassword, !record.savedPasswordRejected else { return nil }
        let value = ConnectionCredentialStore.password(for: credentialAccount(for: remoteID))
        guard CrossDeskRTCBridge.isDomainEndpoint(remoteID) else { return value }
        guard record.credentialRef != nil,
              let pin = record.boundFingerprint, let value, value.hasPrefix(pin + ":") else { return nil }
        let password = String(value.dropFirst(65))
        return password.range(of: "^[A-Za-z0-9]{6}$", options: .regularExpression) != nil ? password : nil
    }

    func remembersPassword(for remoteID: String) -> Bool {
        recentConnections.first(where: { $0.remoteID == remoteID })?
            .remembersPassword == true
    }

    func thumbnailImage(for connection: RecentConnection) -> UIImage? {
        guard savesConnectionThumbnails,
              let fileName = connection.thumbnailFileName,
              fileName == history.thumbnailName(for: connection.id) else {
            return nil
        }
        return UIImage(contentsOfFile: RecentConnectionStore.thumbnailURL(fileName: fileName).path)
    }

    private var extraWatchedDeviceIDs: [String] = []

    func setExtraWatchedDeviceIDs(_ ids: [String]) {
        let cleaned = Array(Set(ids.map { $0.filter(\.isNumber) }.filter { $0.count == 9 })).sorted()
        guard cleaned != extraWatchedDeviceIDs else { return }
        extraWatchedDeviceIDs = cleaned
        refreshRecentConnectionPresence()
    }

    func knownDeviceOnline(_ identifier: String) -> Bool? {
        let digits = identifier.filter(\.isNumber)
        guard hasNetworkConsent, signalConnected, presenceIsForeground, !awaitingPresenceSnapshot,
              recentDeviceIDs.contains(digits) else { return nil }
        guard let updatedAt = presenceUpdatedAt[digits],
              updatedAt.duration(to: presenceClock.now) < Self.presenceMaxAge else { return false }
        return recentConnectionPresence[digits] == true
    }

    func refreshPresenceNow() {
        if hasNetworkConsent {
            bridge.verifySignaling(afterBackground: true)
        }
        presenceIsForeground = true
        invalidatePresence()
        startPresenceMonitoring()
        refreshRecentConnectionPresence()
    }

    func isRecentConnectionOnline(_ connection: RecentConnection) -> Bool {
        isDeviceOnline(connection.remoteID)
    }

    private func isDeviceOnline(_ identifier: String) -> Bool {
        guard hasNetworkConsent, signalConnected, presenceIsForeground, !awaitingPresenceSnapshot,
              recentConnectionPresence[identifier] == true,
              let updatedAt = presenceUpdatedAt[identifier] else { return false }
        return updatedAt.duration(to: presenceClock.now) < Self.presenceMaxAge
    }

    private var recentDeviceIDs: [String] {
        var seen = Set<String>()
        var result: [String] = []
        for id in recentConnections.map(\.remoteID) + extraWatchedDeviceIDs where !id.contains(":") && !id.isEmpty {
            if seen.insert(id).inserted {
                result.append(id)
            }
        }
        return result
    }

    private func refreshRecentConnectionPresence() {
        guard hasNetworkConsent, signalConnected, presenceIsForeground else { return }
        lastPresenceRefreshAt = presenceClock.now
        bridge.requestPresence(remoteIDs: recentDeviceIDs,
                               subscribe: true)
    }

    private func invalidatePresence() {
        bridge.invalidatePresence()
        recentConnectionPresence = [:]
        presenceUpdatedAt = [:]
        awaitingPresenceSnapshot = true
        lastPresenceRefreshAt = nil
    }

    private func startPresenceMonitoring() {
        guard hasNetworkConsent, signalConnected, presenceIsForeground, presenceTimer == nil else { return }
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in
            self?.maintainPresence()
        }
        RunLoop.main.add(timer, forMode: .common)
        presenceTimer = timer
    }

    private func stopPresenceMonitoring() {
        presenceTimer?.invalidate()
        presenceTimer = nil
    }

    private func maintainPresence() {
        guard hasNetworkConsent, signalConnected, presenceIsForeground else { return }
        let now = presenceClock.now
        let expired = presenceUpdatedAt.compactMap { identifier, updatedAt in
            updatedAt.duration(to: now) >= Self.presenceMaxAge ? identifier : nil
        }
        if !expired.isEmpty {
            var updated = recentConnectionPresence
            for identifier in expired {
                updated.removeValue(forKey: identifier)
                presenceUpdatedAt.removeValue(forKey: identifier)
            }
            recentConnectionPresence = updated
        }
        if lastPresenceRefreshAt.map({ $0.duration(to: now) >= Self.presenceRefreshInterval }) ?? true {
            refreshRecentConnectionPresence()
        }
    }

    func suspendPresenceMonitoring() {
        presenceIsForeground = false
        stopPresenceMonitoring()
        invalidatePresence()
        cancelPendingPresenceConnection()
    }

    func suspendVideoForBackground() {
        videoWasBackgrounded = true
        networkStatistics.resetVideo()
        cancelVideoRecovery()
    }

    func resumeVideoAfterForeground() {
        guard videoWasBackgrounded else { return }
        videoWasBackgrounded = false
        guard isConnected, sessionVisible else { return }

        cancelVideoRecovery()
        NSLog("CrossDesk resuming foreground video, requesting key frame")
        bridge.requestKeyFrame()
        // The first request can race transport resumption. Retry briefly until
        // a decoded frame arrives, and never carry retries into another session.
        videoRecoveryTask = Task { @MainActor [weak self] in
            for delay in [500_000_000, 1_000_000_000, 2_000_000_000] as [UInt64] {
                do {
                    try await Task.sleep(nanoseconds: delay)
                } catch {
                    return
                }
                guard !Task.isCancelled, let self,
                      !self.videoWasBackgrounded,
                      self.isConnected, self.sessionVisible else { return }
                self.bridge.requestKeyFrame()
            }
        }
    }

    private func cancelVideoRecovery() {
        videoRecoveryTask?.cancel()
        videoRecoveryTask = nil
    }

    func refreshRecentConnectionPresenceAfterForeground() {
        presenceIsForeground = true
        invalidatePresence()
        startPresenceMonitoring()
        refreshRecentConnectionPresence()
        if let pendingPresenceRemoteID {
            requestPresenceProbe(pendingPresenceRemoteID)
        }
    }

    func editRecentConnection(_ id: String, alias: String? = nil, groups: [String]? = nil) {
        guard let index = recentConnections.firstIndex(where: { $0.id == id }) else { return }
        if let alias {
            recentConnections[index].alias = alias.trimmingCharacters(in: .whitespacesAndNewlines)
        }
        if let groups {
            recentConnections[index].groups = Array(Set(groups)).sorted()
        }
        history.save(recentConnections)
    }

    func deleteGroup(_ name: String, in scope: ConnectionHistory) {
        guard scope == history, !name.isEmpty else { return }
        var updated = recentConnections
        for index in updated.indices { updated[index].groups.removeAll { $0 == name } }
        guard history.save(updated) else {
            connectionFailureMessage = NSLocalizedString("保存失败，请重试", comment: "")
            return
        }
        recentConnections = updated
    }

    func removeRecentConnection(_ connection: RecentConnection) {
        let account = credentialAccount(for: connection.id)
        let updated = recentConnections.filter { $0.remoteID != connection.remoteID }
        if connection.credentialRef != nil {
            guard history.save(updated) else { return }
            recentConnections = updated
            if activeRemoteID == connection.id { connectionRecorded = true }
        }
        guard ConnectionCredentialStore.removePassword(for: account) else {
            connectionFailureMessage = NSLocalizedString("安全存储不可用，请解锁设备后重试", comment: "")
            return
        }
        _ = ConnectionCredentialStore.removePassword(for: unlockCredentialAccount(for: connection.id))
        recentConnections = updated
        if activeRemoteID == connection.id { connectionRecorded = true }
        recentConnectionPresence.removeValue(forKey: connection.remoteID)
        presenceUpdatedAt.removeValue(forKey: connection.remoteID)
        history.save(recentConnections)
        if let key = profileKey(for: connection.id) { removeDevicePreferences(for: key) }
        pendingCaptures.removeValue(forKey: history.account(for: connection.id))
        if activeRemoteID == connection.id { shouldCaptureThumbnail = false }
        RecentConnectionStore.removeThumbnail(named: history.thumbnailName(for: connection.id))
        refreshRecentConnectionPresence()
    }

    private func recordSuccessfulConnectionIfNeeded() {
        guard activeHistory == history, !connectionRecorded, !activeRemoteID.isEmpty else { return }
        connectionRecorded = true

        let previous = recentConnections.first { $0.remoteID == activeRemoteID }
        let oldAccount = credentialAccount(for: activeRemoteID)
        let domain = CrossDeskRTCBridge.isDomainEndpoint(activeRemoteID)
        let ref = domain && pendingRememberPassword ? UUID().uuidString : nil
        let account = ref.map { history.account(for: activeRemoteID) + ":domain-v1:" + $0 } ?? oldAccount
        let secret = domain ? verifiedHostKey + ":" + password : password
        let remembered = pendingRememberPassword && (!domain || verifiedHostKey.count == 64) &&
            ConnectionCredentialStore.save(password: secret, for: account)
        if domain && pendingRememberPassword && !remembered { return }
        let title = activeDisplayName.isEmpty
            ? (previous?.hostName ?? activeRemoteID)
            : activeDisplayName
        var connection = RecentConnection(
            remoteID: activeRemoteID,
            displayName: title,
            lastConnectedAt: Date(),
            remembersPassword: remembered,
            thumbnailFileName: previous?.thumbnailFileName,
            platform: remoteHostInfoReceived ? remotePlatform : (previous?.platform ?? .unknown),
            alias: previous?.alias ?? "",
            groups: previous?.groups ?? []
        )
        connection.usesLegacyPassword = previous?.usesLegacyPassword
        connection.credentialRef = ref
        connection.fingerprint = domain && remembered ? verifiedHostKey : nil
        var updated = recentConnections.filter { $0.remoteID != activeRemoteID }
        updated.insert(connection, at: 0)
        guard history.save(updated) else {
            if ref != nil { ConnectionCredentialStore.removePassword(for: account) }
            return
        }
        recentConnections = updated
        if !pendingRememberPassword || (domain && previous?.credentialRef != nil && account != oldAccount) {
            ConnectionCredentialStore.removePassword(for: oldAccount)
        }
        refreshRecentConnectionPresence()
        let activeSrv = sessionServerOverride ?? customServer ?? .official
        let savedId = activeRemoteID
        let savedName = title
        let savedPlat = connection.platform.rawValue
        Task {
            await PublicAccountManager.shared.registerSavedDevice(
                peerID: savedId,
                signalHost: activeSrv.host,
                signalPort: activeSrv.signalPort,
                deviceName: savedName,
                platform: savedPlat
            )
        }
    }

    private func updateActiveConnectionHostInfo(_ name: String) {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard activeHistory == history, !activeRemoteID.isEmpty else { return }
        if !trimmed.isEmpty { activeDisplayName = trimmed }
        guard let index = recentConnections.firstIndex(where: {
            $0.remoteID == activeRemoteID
        }) else { return }
        recentConnections[index].updateHostInfo(name: trimmed, platform: remotePlatform)
        history.save(recentConnections)
    }

    private func captureRecentThumbnailIfNeeded(_ pixelBuffer: CVPixelBuffer) {
        guard hasNetworkConsent, savesConnectionThumbnails,
              let scope = activeHistory, scope == history, shouldCaptureThumbnail, !activeRemoteID.isEmpty else { return }
        shouldCaptureThumbnail = false
        let identifier = activeRemoteID
        let account = scope.account(for: identifier)
        let token = UUID()
        pendingCaptures[account] = token
        RecentConnectionStore.captureThumbnail(from: pixelBuffer, name: scope.thumbnailName(for: identifier)) { [weak self] name in
            guard let self, self.pendingCaptures[account] == token else { return }
            self.pendingCaptures.removeValue(forKey: account)
            guard let name, self.savesConnectionThumbnails else { return }
            var records = scope.load()
            guard let index = records.firstIndex(where: { $0.id == identifier }) else { return }
            records[index].thumbnailFileName = name
            scope.save(records)
            if self.history == scope { self.recentConnections = records }
        }
    }

    @Published private(set) var remoteMacPortrait = false
    private var remoteFramePortrait: Bool?

    func toggleRemoteMacPortrait() {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        guard !phone.screen.on else { return }
        bridge.toggleRemoteDisplayOrientation(selectedDisplay)
    }

    private func setRemoteMacPortrait(_ portrait: Bool) {
        if remoteMacPortrait != portrait { remoteMacPortrait = portrait }
    }

    private func syncRemoteOrientationFromDisplay() {
        guard remoteFramePortrait == nil, displaySizes.indices.contains(selectedDisplay) else { return }
        let size = displaySizes[selectedDisplay]
        if size.width > 0, size.height > 0 {
            setRemoteMacPortrait(size.height > size.width)
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didReceiveDisplayOrientation orientation: Int,
                   displayID: Int,
                   accepted: Bool) {
        guard hasNetworkConsent, isConnected, !viewOnly, displayID == selectedDisplay else { return }
        if accepted {
            setRemoteMacPortrait(orientation == 90 || orientation == 270)
        } else {
            controlStatus = NSLocalizedString("指令发送失败，请重试", comment: "")
        }
    }

    func selectDisplay(_ index: Int) {
        guard (!phone.screen.on || index == 0), displays.indices.contains(index) else { return }
        if selectedDisplay != index {
            selectedDisplay = index
            remoteFramePortrait = nil
            syncRemoteOrientationFromDisplay()
        }
        networkStatistics.resetVideo()
        resetRemoteCursorState()
        frameCount = 0
        bridge.switch(toDisplay: index)
    }

    var canChangeVideoSettings: Bool {
        isConnected && videoSettings.supported
    }

    var videoSettingsFeedback: String {
        if !canChangeVideoSettings {
            return NSLocalizedString("连接建立后可调整，需被控端支持。", comment: "")
        }
        if videoSettings.failed { return NSLocalizedString("调整失败，请重试。", comment: "") }
        return ""
    }

    func updateVideoSettings(quality: Int? = nil, frameRate: Int? = nil,
                             preference: Int? = nil) {
        var settings = videoSettings.selection
        if let quality { settings.quality = quality }
        if let frameRate { settings.frameRate = frameRate }
        if let preference { settings.preference = preference }
        var fields: VideoDefaultFields = []
        if quality != nil { fields.insert(.quality) }
        if frameRate != nil { fields.insert(.frameRate) }
        if preference != nil { fields.insert(.preference) }
        sendVideoSettings(settings, saving: fields)
    }

    func retryVideoSettings() {
        guard videoSettings.failed else { return }
        sendVideoSettings(videoSettings.lastRequested, saving: videoSettings.lastSaveFields)
    }

    private func sendVideoSettings(_ settings: RemoteVideoSettings, saving fields: VideoDefaultFields) {
        guard hasNetworkConsent, canChangeVideoSettings,
              let requestID = videoSettings.begin(settings, saving: fields) else { return }
        videoSettingsTimeoutTask?.cancel()
        bridge.sendVideoSettings(quality: settings.quality,
                                 frameRate: settings.frameRate,
                                 preference: settings.preference,
                                 requestID: requestID)
        videoSettingsTimeoutTask = Task { @MainActor [weak self] in
            do {
                try await Task.sleep(nanoseconds: 5_000_000_000)
            } catch { return }
            self?.videoSettings.expire(requestID: requestID)
        }
    }

    func updateDisplayResolution(_ resolution: RemoteDisplayResolution, displayID: Int, displayKey: String) {
        guard hasNetworkConsent, isConnected, !viewOnly, !phone.screen.on, selectedDisplay == displayID,
              let display = displayResolutions.display(displayID), display.display_key == displayKey else { return }
        if !displayResolutions.pending, display.current == resolution, display.modes.contains(resolution) {
            RemoteDisplayResolutionStore.remember(display.preference, key: resolutionPreferenceKey)
            return
        }
        guard let request = displayResolutions.begin(displayID: selectedDisplay, resolution: resolution) else { return }
        displayResolutionTimeoutTask?.cancel()
        bridge.sendDisplayResolution(displayID: request.display_id, displayKey: request.display_key,
                                     width: request.width, height: request.height, requestID: request.request_id)
        displayResolutionTimeoutTask = Task { @MainActor [weak self] in
            do { try await Task.sleep(nanoseconds: 10_000_000_000) } catch { return }
            self?.displayResolutions.expire(requestID: request.request_id)
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceiveDisplayResolutions message: Data) {
        // Host information can arrive before the connection-state callback.
        // The bridge already rejects callbacks from previous sessions.
        guard hasNetworkConsent else { return }
        if let confirmed = displayResolutions.receive(message) {
            RemoteDisplayResolutionStore.remember(confirmed, key: resolutionPreferenceKey)
        }
        if !displayResolutions.pending {
            displayResolutionTimeoutTask?.cancel(); displayResolutionTimeoutTask = nil
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didFailDisplayResolutionRequest requestID: UInt32) {
        guard hasNetworkConsent, isConnected else { return }
        displayResolutions.expire(requestID: requestID)
        if !displayResolutions.pending {
            displayResolutionTimeoutTask?.cancel(); displayResolutionTimeoutTask = nil
        }
    }

    private func resetVideoSettings() {
        displayResolutionTimeoutTask?.cancel(); displayResolutionTimeoutTask = nil
        displayResolutions = RemoteDisplayResolutionState()
        privacyTimer?.invalidate(); privacyTimer = nil
        privacyScreen = RemotePrivacyScreen()
        privacyClock = ProcessInfo.processInfo.systemUptime
        videoSettingsTimeoutTask?.cancel()
        videoSettingsTimeoutTask = nil
        videoSettings = RemoteVideoSettingsState(
            preference: preferences.videoAdaptationPolicy.bridgeValue.rawValue, recommended: recommendedVideoQuality,
            savedQuality: preferences.savedVideoQuality, savedRate: preferences.savedVideoRate)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didReceiveVideoSettingsQuality quality: Int,
                   frameRate: Int, preference: Int,
                   requestID: UInt32, accepted: Bool) {
        guard hasNetworkConsent, isConnected else { return }
        let confirmed = RemoteVideoSettings(quality: quality, frameRate: frameRate, preference: preference)
        let fields = videoSettings.receive(confirmed, requestID: requestID, accepted: accepted)
        if !fields.isEmpty {
            editSessionPreferences { value in
                if fields.contains(.quality) { value.savedVideoQuality = quality }
                if fields.contains(.frameRate) { value.savedVideoRate = frameRate }
                if fields.contains(.preference),
                   let policy = VideoAdaptationPolicy.allCases.first(where: { $0.bridgeValue.rawValue == preference }) {
                    value.videoAdaptationPolicy = policy
                }
            }
        }
        if !videoSettings.pending {
            videoSettingsTimeoutTask?.cancel()
            videoSettingsTimeoutTask = nil
        }
    }

    private func resetRemoteCursorState() {
        remoteCursorShape = 0
        remoteCursorBitmap = nil
        remoteCursorPosition = nil
        remoteCursorPositionRevision &+= 1
        remoteCursorVisualOffset = .zero
    }

    func toggleAudio() {
        audioEnabled.toggle()
        audioPlayer.setEnabled(audioEnabled)
        bridge.setAudioEnabled(audioEnabled)
    }

    private static func isImagePlaceholderText(_ raw: String?) -> Bool {
        guard let raw else { return true }
        let cleaned = raw
            .replacingOccurrences(of: "\u{FFFC}", with: "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        if cleaned.isEmpty { return true }
        let placeholders: Set<String> = [
            "[图片]", "[Image]", "[image]", "[图片消息]",
            "[动画表情]", "[表情]", "[Sticker]", "[sticker]",
            "[Photo]", "[photo]", "[截图]"
        ]
        return placeholders.contains(cleaned)
    }

    private static func shouldPreferPasteboardTextOverImage() -> Bool {
        guard UIPasteboard.general.hasStrings,
              let text = UIPasteboard.general.string,
              !isImagePlaceholderText(text),
              !text.hasPrefix("\u{01}YUNDESK_IMG_PNG:") else {
            return false
        }
        guard UIPasteboard.general.hasImages else { return true }
        let types = UIPasteboard.general.types
        var textIndex: Int?
        var imageIndex: Int?
        var hasRichText = false
        for (idx, identifier) in types.enumerated() {
            let lower = identifier.lowercased()
            if lower.contains("html") || lower.contains("rtf") {
                hasRichText = true
            }
            if textIndex == nil {
                if let ut = UTType(identifier),
                   (ut.conforms(to: .text) || ut.conforms(to: .plainText) || ut.conforms(to: .html) || ut.conforms(to: .rtf)) {
                    textIndex = idx
                } else if lower.contains("text") || lower.contains("string") || lower.contains("html") || lower.contains("rtf") {
                    textIndex = idx
                }
            }
            if imageIndex == nil {
                if let ut = UTType(identifier), ut.conforms(to: .image) {
                    imageIndex = idx
                } else if lower.contains("image") || lower.contains("png") || lower.contains("jpeg") || lower.contains("tiff") {
                    imageIndex = idx
                }
            }
        }
        if hasRichText { return true }
        if let tIdx = textIndex, let iIdx = imageIndex {
            return tIdx <= iIdx
        }
        return imageIndex == nil
    }

    private func autoSyncClipboardOnForegroundIfNeeded() {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        let currentCount = UIPasteboard.general.changeCount
        // What came from the user's own devices is not for this computer.
        guard currentCount != lastSyncedPasteboardChangeCount,
              !withClipboard({ $0.controller.isOwnWrite(currentCount) }) else { return }
        lastSyncedPasteboardChangeCount = currentCount
        guard UIPasteboard.general.hasStrings,
              Self.shouldPreferPasteboardTextOverImage(),
              let text = UIPasteboard.general.string,
              !text.isEmpty,
              !text.unicodeScalars.contains(where: { $0.value == 0 }),
              text.lengthOfBytes(using: .utf8) <= Self.maxClipboardTextBytes else {
            return
        }
        bridge.sendClipboardText(text)
        clipboardStatus = NSLocalizedString("已发送本机剪贴板", comment: "")
    }

    func sendClipboard() {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        let preferText = Self.shouldPreferPasteboardTextOverImage()
        if !preferText, let image = UIPasteboard.general.image, let png = image.pngData() {
            let dir = FileManager.default.temporaryDirectory.appendingPathComponent("yundesk_ios_clip", isDirectory: true)
            try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            let url = dir.appendingPathComponent("ios_img_\(Int(Date().timeIntervalSince1970 * 1000)).png")
            if (try? png.write(to: url)) != nil {
                lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
                sendChatFile(url, kind: "image", autoPaste: true)
                clipboardStatus = NSLocalizedString("已发送剪贴板图片", comment: "")
                return
            }
        }
        guard let text = UIPasteboard.general.string,
              !text.isEmpty,
              !text.hasPrefix("\u{01}YUNDESK_IMG_PNG:") else {
            clipboardStatus = NSLocalizedString("剪贴板中没有文本或图片", comment: "")
            return
        }
        guard text.lengthOfBytes(using: .utf8) <= Self.maxClipboardTextBytes else {
            clipboardStatus = NSLocalizedString("剪贴板文本超过 2 MiB", comment: "")
            return
        }
        lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
        bridge.sendClipboardText(text)
        clipboardStatus = NSLocalizedString("已发送本机剪贴板", comment: "")
    }

    private static func chatTimeLabel() -> String {
        let fmt = DateFormatter()
        fmt.dateFormat = "HH:mm"
        return fmt.string(from: Date())
    }

    private static func detectChatKind(for name: String) -> String {
        let ext = (name as NSString).pathExtension.lowercased()
        if ["png", "jpg", "jpeg", "webp", "gif", "heic", "bmp"].contains(ext) { return "image" }
        if ["mp4", "mov", "mkv", "webm", "m4v", "avi"].contains(ext) { return "video" }
        return "file"
    }

    func markChatRead() {
        chatUnreadCount = 0
    }

    func sendChatText(_ text: String, autoPaste: Bool? = nil) {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard hasNetworkConsent, isConnected, !viewOnly, !trimmed.isEmpty else { return }
        let paste = autoPaste ?? chatAutoPasteRemote
        bridge.sendSessionChatKind("text", text: trimmed, fileName: "", fileSize: 0, autoPaste: paste)
        chatMessages.append(SessionChatEntry(
            id: UUID().uuidString, outgoing: true, kind: "text", text: trimmed,
            fileName: "", fileSize: 0, localURL: nil, timestamp: Self.chatTimeLabel(), ready: true))
    }

    func sendChatFile(_ url: URL, kind: String? = nil, autoPaste: Bool? = nil) {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        let name = url.lastPathComponent.isEmpty ? "file" : url.lastPathComponent
        let resolvedKind = kind ?? Self.detectChatKind(for: name)
        let size = (try? FileManager.default.attributesOfItem(atPath: url.path)[.size] as? UInt64) ?? 0
        let paste = autoPaste ?? chatAutoPasteRemote
        sendFile(url)
        bridge.sendSessionChatKind(resolvedKind, text: "", fileName: name, fileSize: size, autoPaste: paste)
        chatMessages.append(SessionChatEntry(
            id: UUID().uuidString, outgoing: true, kind: resolvedKind, text: "",
            fileName: name, fileSize: size, localURL: url, timestamp: Self.chatTimeLabel(), ready: true))
    }

    func sendChatClipboard() {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        let preferText = Self.shouldPreferPasteboardTextOverImage()
        if !preferText, let image = UIPasteboard.general.image, let png = image.pngData() {
            let dir = FileManager.default.temporaryDirectory.appendingPathComponent("yundesk_ios_clip", isDirectory: true)
            try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            let url = dir.appendingPathComponent("ios_img_\(Int(Date().timeIntervalSince1970 * 1000)).png")
            if (try? png.write(to: url)) != nil {
                lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
                sendChatFile(url, kind: "image")
                return
            }
        }
        if let text = UIPasteboard.general.string,
           !text.isEmpty,
           !text.hasPrefix("\u{01}YUNDESK_IMG_PNG:") {
            lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
            if text.lengthOfBytes(using: .utf8) <= Self.maxClipboardTextBytes {
                bridge.sendClipboardText(text)
            }
            sendChatText(text)
        }
    }

    func copyChatItem(_ item: SessionChatEntry) {
        if item.kind == "text" {
            UIPasteboard.general.string = item.text
        } else if item.kind == "image", let url = item.localURL,
                  let data = try? Data(contentsOf: url), let image = UIImage(data: data) {
            UIPasteboard.general.image = image
        } else if let url = item.localURL {
            UIPasteboard.general.url = url
        }
        lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
    }

    func sendFile(_ url: URL, completion: (() -> Void)? = nil) {
        guard hasNetworkConsent, isConnected, !viewOnly else {
            completion?()
            return
        }
        transferStatus = String(format: NSLocalizedString("正在发送 %1$@", comment: ""), String(describing: url.lastPathComponent))
        transferProgress = 0
        bridge.sendFile(at: url, completion: completion)
    }

    func sendDroppedFiles(_ providers: [NSItemProvider]) -> Bool {
        guard hasNetworkConsent, isConnected, !viewOnly else { return false }
        let sessionID = fileTransferSessionID
        var accepted = false
        for provider in providers {
            let suggestedName = provider.suggestedName
            let fileType = provider.registeredTypeIdentifiers.first { identifier in
                guard suggestedName != nil, let type = UTType(identifier) else { return false }
                return type.conforms(to: .data) && !type.conforms(to: .url)
            }
            let finish: (URL?) -> Void = { [weak self] source in
                // Providers may delete the representation as soon as their callback returns.
                let staged = source.flatMap { Self.stageDroppedFile($0, suggestedName: suggestedName) }
                DispatchQueue.main.async {
                    let cleanup = { [staged] in
                        if let staged { try? FileManager.default.removeItem(at: staged.deletingLastPathComponent()) }
                    }
                    guard let self, self.fileTransferSessionID == sessionID, self.isConnected, !self.viewOnly else {
                        cleanup()
                        return
                    }
                    if let staged {
                        self.sendFile(staged, completion: cleanup)
                    } else {
                        self.fileImportFailed()
                    }
                }
            }
            if let fileType {
                provider.loadFileRepresentation(forTypeIdentifier: fileType) { url, _ in finish(url) }
                accepted = true
            } else if provider.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier) {
                provider.loadItem(forTypeIdentifier: UTType.fileURL.identifier) { item, _ in
                    if let data = item as? Data {
                        finish(URL(dataRepresentation: data, relativeTo: nil))
                    } else {
                        finish(item as? URL)
                    }
                }
                accepted = true
            }
        }
        return accepted
    }

    private static func stageDroppedFile(_ source: URL, suggestedName: String?) -> URL? {
        guard source.isFileURL else { return nil }
        let scoped = source.startAccessingSecurityScopedResource()
        defer { if scoped { source.stopAccessingSecurityScopedResource() } }
        guard (try? source.resourceValues(forKeys: [.isRegularFileKey]))?.isRegularFile == true else { return nil }
        let manager = FileManager.default
        let directory = manager.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        let candidate = suggestedName.map { ($0 as NSString).lastPathComponent } ?? source.lastPathComponent
        var name = ["", ".", "..", "/"].contains(candidate) ? "file" : candidate
        if (name as NSString).pathExtension.isEmpty && !source.pathExtension.isEmpty {
            name += "." + source.pathExtension
        }
        let staged = directory.appendingPathComponent(name)
        do {
            try manager.createDirectory(at: directory, withIntermediateDirectories: false)
            try manager.copyItem(at: source, to: staged)
            return staged
        } catch {
            try? manager.removeItem(at: directory)
            return nil
        }
    }

    private func startPrivacyMonitoring() {
        guard privacyTimer == nil else { return }
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in
            guard let self else { return }
            self.privacyClock = ProcessInfo.processInfo.systemUptime
            self.privacyScreen.tick(at: self.privacyClock)
        }
        RunLoop.main.add(timer, forMode: .common)
        privacyTimer = timer
    }

    func lockPrivacyScreen() { sendPrivacyScreen(lock: true) }
    func dismissPrivacyWarning() { visiblePrivacyWarning = "" }
    func togglePrivacyScreen() { sendPrivacyScreen(lock: false) }
    private func sendPrivacyScreen(lock: Bool) {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        privacyClock = ProcessInfo.processInfo.systemUptime
        let enable = !privacyScreen.active
        guard let request = privacyScreen.begin(at: privacyClock, lock: lock) else { return }
        bridge.sendPrivacyCommand(enable, lock: lock, blockLocalInput: true, requestID: request)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceivePrivacyStatus data: Data) {
        guard isConnected || isConnecting else { return }
        privacyClock = ProcessInfo.processInfo.systemUptime
        privacyScreen.receive(data, at: privacyClock)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didSendPrivacyRequest requestID: UInt32, success: Bool) {
        if !success { privacyScreen.failed(request: requestID) }
    }

    func sendSecureAttention() {
        guard hasNetworkConsent, isConnected, !viewOnly, remotePlatform == .windows else { return }
        guard remoteServiceAvailable else {
            controlStatus = NSLocalizedString("Ctrl+Alt+Del 需要远端启用 Windows 系统服务", comment: "")
            return
        }
        bridge.sendSecureAttentionSequence()
        controlStatus = NSLocalizedString("正在发送 Ctrl+Alt+Del…", comment: "")
    }

    func fileImportFailed() {
        transferStatus = NSLocalizedString("无法读取所选文件，请重试", comment: "")
        transferProgress = 0
    }

    /// Validate the full edit before deleting anything at the remote caret.
    /// Corrections and dictation revisions share the ordered keyboard stream.
    func sendSystemTextEdit(deleting count: Int, inserting text: String) -> Bool {
        guard hasNetworkConsent, isConnected, !viewOnly else { return false }
        guard (0...16 * 1024).contains(count), text.utf8.count <= 16 * 1024, !text.unicodeScalars.contains(where: { $0.value == 0 }) else {
            keyboardInputStatus = NSLocalizedString("单次输入最多 16 KiB，且不能包含空字符", comment: "")
            return false
        }
        let isASCII = text.unicodeScalars.allSatisfy({
            (0x20...0x7e).contains($0.value) || [9, 10, 13].contains($0.value)
        })
        guard supportsTextInput || isASCII else {
            keyboardInputStatus = NSLocalizedString("被控端不支持直接输入中文，请更新 macOS 被控端；也可先复制文字，通过远控菜单的剪贴板发送后粘贴", comment: "")
            return false
        }
        for _ in 0..<count { sendKeyStroke(0x08) }
        if !text.isEmpty {
            if supportsTextInput {
                bridge.sendCommittedText(text)
            } else {
                bridge.sendText(text.replacingOccurrences(of: "\r\n", with: "\n")
                    .replacingOccurrences(of: "\r", with: "\n"))
            }
        }
        keyboardInputStatus = ""
        return true
    }

    func sendKeyStroke(_ keyCode: UInt) {
        sendKeyChord(keyCode, modifiers: [])
    }

    func sendKeyChord(_ keyCode: UInt, modifiers: [UInt]) {
        guard hasNetworkConsent, isConnected, !viewOnly, !privacyScreen.unlockNotice else { return }
        bridge.sendKeyChord(keyCode, modifiers: RemoteShortcut.modifierKeys.filter(modifiers.contains).map { NSNumber(value: $0) })
    }

    func showKeyboardCompositionHint() {
        keyboardInputStatus = NSLocalizedString("请先选词或取消组词", comment: "")
    }

    func clearKeyboardInputStatus() { keyboardInputStatus = "" }

    /// Copies what is selected on the remote desktop. Its text arrives with the clipboard.
    func copyRemoteSelection() {
        copyRequestUptime = ProcessInfo.processInfo.systemUptime
        sendKeyChord(67, modifiers: [remotePlatform == .macos ? 91 : 17])
    }

    func sendShortcut(_ item: RemoteShortcut) {
        guard hasNetworkConsent, isConnected, !viewOnly, !privacyScreen.unlockNotice,
              item.platform == remotePlatform.rawValue else { return }
        keyboardInputStatus = ""
        if item.service {
            sendSecureAttention()
            keyboardInputStatus = controlStatus
        } else {
            sendKeyChord(item.key, modifiers: item.modifiers)
        }
    }

    func sendKeyState(_ keyCode: UInt, isDown: Bool) {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        bridge.sendWindowsKeyCode(keyCode, isDown: isDown)
    }

    func switchRemoteInputMethod() {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        bridge.switchRemoteInputMethod()
        showImeToast(NSLocalizedString("正在切换远端输入法…", comment: ""))
    }

    func noteRemotePrimaryClick() {
        lastRemoteClickUptime = ProcessInfo.processInfo.systemUptime
    }

    func noteKeyboardDismissed() {
        lastKeyboardCloseUptime = ProcessInfo.processInfo.systemUptime
    }

    private func isRemoteHostAtLeast(_ major: Int, _ minor: Int, _ patch: Int) -> Bool {
        let parts = remoteAppVersion
            .trimmingCharacters(in: .whitespacesAndNewlines)
            .trimmingCharacters(in: CharacterSet(charactersIn: "vV"))
            .split(separator: "-")
            .first?
            .split(separator: ".")
            .compactMap { Int($0) } ?? []
        guard parts.count >= 3 else { return false }
        if parts[0] != major { return parts[0] > major }
        if parts[1] != minor { return parts[1] > minor }
        return parts[2] >= patch
    }

    func showRemoteDesktop() {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        bridge.sendControlJSON(["type": "yundesk_show_desktop"])
        if !isRemoteHostAtLeast(3, 6, 8) {
            if remotePlatform == .macos {
                bridge.sendKeyChord(0x46, modifiers: [0x11, 0x5B])
            } else {
                bridge.sendKeyChord(0x44, modifiers: [0x5B])
            }
        }
        showImeToast(NSLocalizedString("已切换电脑桌面", comment: ""))
    }

    func queryRemoteBootStatus() {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        remoteBootStatusMessage = ""
        bridge.sendControlJSON(["type": "yundesk_boot_control", "op": "query"])
    }

    func setRemoteAutostart(_ enabled: Bool) {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        remoteAutostartEnabled = enabled
        bridge.sendControlJSON([
            "type": "yundesk_boot_control",
            "op": "set_autostart",
            "enabled": enabled
        ])
    }

    func setRemoteAutologin(enabled: Bool, password: String) {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        bridge.sendControlJSON([
            "type": "yundesk_boot_control",
            "op": "set_autologin",
            "enabled": enabled,
            "password": password
        ])
    }

    private func unlockCredentialAccount(for remoteID: String) -> String {
        let trimmed = remoteID.trimmingCharacters(in: .whitespacesAndNewlines)
        if CrossDeskRTCBridge.isDomainEndpoint(trimmed) {
            return "unlock:v1:" + trimmed.lowercased()
        }
        let digits = Self.compactPeerDigits(trimmed)
        return "unlock:v1:" + (digits.isEmpty ? trimmed : digits)
    }

    func savedUnlockPassword(for remoteID: String? = nil) -> String {
        let target = (remoteID ?? activeRemoteID).trimmingCharacters(in: .whitespacesAndNewlines)
        guard !target.isEmpty else { return "" }
        return ConnectionCredentialStore.password(for: unlockCredentialAccount(for: target)) ?? ""
    }

    func refreshSavedUnlockPasswordState() {
        hasSavedUnlockPassword = !savedUnlockPassword().isEmpty
    }

    func saveUnlockPassword(_ password: String) {
        let target = activeRemoteID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !target.isEmpty, !password.isEmpty, password.utf8.count <= 256 else { return }
        _ = ConnectionCredentialStore.save(password: password, for: unlockCredentialAccount(for: target))
        refreshSavedUnlockPasswordState()
    }

    func clearSavedUnlockPassword() {
        let target = activeRemoteID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !target.isEmpty else { return }
        _ = ConnectionCredentialStore.removePassword(for: unlockCredentialAccount(for: target))
        refreshSavedUnlockPasswordState()
        showImeToast(NSLocalizedString("已清除保存的锁屏密码", comment: ""))
    }

    func triggerAutomaticUnlockIfSaved() {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        if ProcessInfo.processInfo.systemUptime - lastAutoUnlockSentUptime < 1.5 {
            return
        }
        let saved = savedUnlockPassword()
        guard !saved.isEmpty else { return }
        sendRemoteAutoUnlock(password: saved, remember: false, silentSkip: true)
    }

    func sendRemoteAutoUnlock(password: String, remember: Bool = true, silentSkip: Bool = false) {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        guard !password.isEmpty, password.utf8.count <= 256 else { return }
        if remember {
            saveUnlockPassword(password)
        }
        pendingUnlockFallbackTask?.cancel()
        pendingUnlockSecret = password
        pendingUnlockSilentSkip = silentSkip
        bridge.sendControlJSON(["type": "yundesk_auto_unlock_req"])
        pendingUnlockFallbackTask = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: 1_500_000_000)
            guard !Task.isCancelled, let self else { return }
            self.pendingUnlockSecret = ""
            self.pendingUnlockSilentSkip = false
        }
    }

    private static func dataFromHex(_ hex: String) -> Data? {
        guard !hex.isEmpty, hex.count % 2 == 0 else { return nil }
        var data = Data(capacity: hex.count / 2)
        var idx = hex.startIndex
        while idx < hex.endIndex {
            let next = hex.index(idx, offsetBy: 2)
            guard let byte = UInt8(hex[idx..<next], radix: 16) else { return nil }
            data.append(byte)
            idx = next
        }
        return data
    }

    private static func hexString(_ data: Data) -> String {
        data.map { String(format: "%02x", $0) }.joined()
    }

    private static func compactPeerDigits(_ peerId: String) -> String {
        peerId.filter(\.isNumber)
    }

    private static func normalizeMacAddress(_ raw: String) -> String? {
        let hexChars = raw.uppercased().filter {
            ("0"..."9").contains($0) || ("A"..."F").contains($0)
        }
        guard hexChars.count == 12 else { return nil }
        let chars = Array(hexChars)
        var pairs: [String] = []
        pairs.reserveCapacity(6)
        for i in stride(from: 0, to: 12, by: 2) {
            pairs.append(String(chars[i...i + 1]))
        }
        let normalized = pairs.joined(separator: ":")
        if normalized == "00:00:00:00:00:00" || normalized == "FF:FF:FF:FF:FF:FF" {
            return nil
        }
        return normalized
    }

    private static func buildWolMagicPacket(mac: String) -> Data? {
        guard let norm = normalizeMacAddress(mac) else { return nil }
        let parts = norm.split(separator: ":")
        guard parts.count == 6 else { return nil }
        var macBytes: [UInt8] = []
        macBytes.reserveCapacity(6)
        for part in parts {
            guard let b = UInt8(part, radix: 16) else { return nil }
            macBytes.append(b)
        }
        var packet = Data(repeating: 0xFF, count: 6)
        for _ in 0..<16 {
            packet.append(contentsOf: macBytes)
        }
        return packet
    }

    func hasSavedWakeInfo(for peerId: String) -> Bool {
        let digits = Self.compactPeerDigits(peerId)
        guard !digits.isEmpty,
              let dict = UserDefaults.standard.dictionary(forKey: "yundesk.wol.\(digits)"),
              let mac = dict["mac"] as? String else {
            return false
        }
        return Self.normalizeMacAddress(mac) != nil
    }

    func wakeRemoteDevice(peerId: String) {
        let digits = Self.compactPeerDigits(peerId)
        guard !digits.isEmpty,
              let dict = UserDefaults.standard.dictionary(forKey: "yundesk.wol.\(digits)"),
              let rawMac = dict["mac"] as? String,
              let mac = Self.normalizeMacAddress(rawMac),
              let packet = Self.buildWolMagicPacket(mac: mac) else {
            wakeStatusMessage = NSLocalizedString("该设备尚未记录网卡信息，请在其开机在线时连接一次后即可自动记住并支持远程唤醒。", comment: "")
            return
        }
        let broadcast = (dict["broadcast"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        if isConnected {
            bridge.sendControlJSON([
                "type": "yundesk_wol_relay",
                "mac": mac,
                "broadcast": broadcast.isEmpty ? "255.255.255.255" : broadcast,
                "port": 9
            ])
        }
        DispatchQueue.global(qos: .userInitiated).async {
            let fd = Darwin.socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)
            guard fd >= 0 else { return }
            defer { Darwin.close(fd) }
            var yes: Int32 = 1
            _ = Darwin.setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, socklen_t(MemoryLayout<Int32>.size))
            var targets: [(String, UInt16)] = [("255.255.255.255", 9), ("255.255.255.255", 7)]
            if !broadcast.isEmpty && broadcast != "255.255.255.255" {
                targets.append((broadcast, 9))
                targets.append((broadcast, 7))
            }
            packet.withUnsafeBytes { rawBuf in
                guard let base = rawBuf.baseAddress else { return }
                for (host, port) in targets {
                    var addr = sockaddr_in()
                    addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
                    addr.sin_family = sa_family_t(AF_INET)
                    addr.sin_port = port.bigEndian
                    let ok = host.withCString { cstr in
                        Darwin.inet_pton(AF_INET, cstr, &addr.sin_addr)
                    }
                    guard ok == 1 else { continue }
                    withUnsafePointer(to: &addr) { ptr in
                        ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { sa in
                            _ = Darwin.sendto(fd, base, rawBuf.count, 0, sa, socklen_t(MemoryLayout<sockaddr_in>.size))
                        }
                    }
                }
            }
        }
        let feedback = String(format: NSLocalizedString("已发送远程唤醒指令（%@）", comment: ""), mac)
        if sessionVisible {
            showImeToast(feedback)
        } else {
            wakeStatusMessage = feedback
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceiveControlJSON json: [String: Any]) {
        guard hasNetworkConsent, isConnected else { return }
        guard let type = json["type"] as? String else { return }
        if type == "yundesk_phone_screen_status" || type == "yundesk_apps_status" {
            phone.receive(json)
            return
        }
        if type == "yundesk_text_focus" {
            let focused = (json["focused"] as? Bool) ?? ((json["focused"] as? NSNumber)?.boolValue ?? false)
            if focused && !viewOnly {
                let now = ProcessInfo.processInfo.systemUptime
                if now - lastRemoteClickUptime <= 1.4 && now - lastKeyboardCloseUptime > 0.22 {
                    remoteTextFocusTick &+= 1
                }
            }
            return
        }
        if type == "yundesk_boot_status" {
            if let autostart = (json["autostart"] as? Bool) ?? (json["autostart"] as? NSNumber)?.boolValue {
                remoteAutostartEnabled = autostart
            }
            if let autologin = (json["autologin"] as? Bool) ?? (json["autologin"] as? NSNumber)?.boolValue {
                remoteAutologinEnabled = autologin
            }
            if let user = json["username"] as? String {
                remoteBootUsername = user
            }
            if let msg = json["message"] as? String, !msg.isEmpty {
                remoteBootStatusMessage = msg
                showImeToast(msg)
            }
            return
        }
        if type == "yundesk_net_info" {
            let rawMac = (json["mac"] as? String) ?? ""
            if let mac = Self.normalizeMacAddress(rawMac) {
                let digits = Self.compactPeerDigits(activeRemoteID)
                if !digits.isEmpty {
                    let lanIp = (json["lan_ip"] as? String) ?? ""
                    let bcast = (json["broadcast"] as? String) ?? ""
                    UserDefaults.standard.set([
                        "mac": mac,
                        "lan_ip": lanIp,
                        "broadcast": bcast
                    ], forKey: "yundesk.wol.\(digits)")
                }
            }
            return
        }
        if type == "yundesk_wol_status" {
            if let ok = (json["ok"] as? Bool) ?? (json["ok"] as? NSNumber)?.boolValue, ok {
                showImeToast(NSLocalizedString("已通过在线设备中继局域网唤醒指令", comment: ""))
            }
            return
        }
        if type == "yundesk_lock_state" {
            let locked = (json["locked"] as? Bool) ?? ((json["locked"] as? NSNumber)?.boolValue ?? false)
            let hasProactiveChallenge = (json["proactive_challenge"] as? Bool) ?? false
            if locked && !hasProactiveChallenge {
                triggerAutomaticUnlockIfSaved()
            }
            return
        }
        if type == "yundesk_auto_unlock_skip" {
            let silent = pendingUnlockSilentSkip
            pendingUnlockFallbackTask?.cancel()
            pendingUnlockFallbackTask = nil
            pendingUnlockSecret = ""
            pendingUnlockSilentSkip = false
            if !silent {
                showImeToast(NSLocalizedString("远端屏幕已解锁，无需输入密码", comment: ""))
            }
            return
        }
        if type == "yundesk_auto_unlock_challenge" {
            pendingUnlockFallbackTask?.cancel()
            pendingUnlockFallbackTask = nil
            var secret = pendingUnlockSecret
            let isAutomatic = secret.isEmpty || pendingUnlockSilentSkip
            pendingUnlockSecret = ""
            pendingUnlockSilentSkip = false
            if secret.isEmpty {
                let lockVerified = (json["lock_verified"] as? Bool) ?? ((json["lock_verified"] as? NSNumber)?.boolValue ?? false)
                guard lockVerified, !viewOnly else { return }
                secret = savedUnlockPassword()
            }
            guard !secret.isEmpty else { return }
            let nowUptime = ProcessInfo.processInfo.systemUptime
            if isAutomatic && (nowUptime - lastAutoUnlockSentUptime) < 1.5 {
                return
            }
            if isAutomatic {
                lastAutoUnlockSentUptime = nowUptime
            }
            let pubHex = (json["pub"] as? String) ?? ""
            let nonceHex = (json["nonce"] as? String) ?? ""
            if #available(iOS 17.0, *),
               nonceHex.count == 32,
               let pubData = Self.dataFromHex(pubHex),
               pubData.count == 32,
               let pk = try? Curve25519.KeyAgreement.PublicKey(rawRepresentation: pubData) {
                let suite = HPKE.Ciphersuite(kem: .Curve25519_HKDF_SHA256, kdf: .HKDF_SHA256, aead: .AES_GCM_128)
                let info = Data("yundesk.auto-unlock.v2:\(nonceHex)".utf8)
                if var sender = try? HPKE.Sender(recipientKey: pk, ciphersuite: suite, info: info),
                   let ct = try? sender.seal(Data(secret.utf8)) {
                    bridge.sendControlJSON([
                        "type": "yundesk_auto_unlock",
                        "v": 2,
                        "auto": isAutomatic,
                        "nonce": nonceHex,
                        "enc": Self.hexString(sender.encapsulatedKey),
                        "ciphertext": Self.hexString(ct)
                    ])
                    showImeToast(NSLocalizedString("已发送解锁密码", comment: ""))
                    return
                }
            }
            bridge.sendControlJSON([
                "type": "yundesk_auto_unlock",
                "v": 1,
                "auto": isAutomatic,
                "password": secret
            ])
            showImeToast(NSLocalizedString("已发送解锁密码", comment: ""))
        }
    }

    private func showImeToast(_ message: String) {
        imeToastTask?.cancel()
        imeToastText = message
        imeToastTask = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            guard !Task.isCancelled else { return }
            self?.imeToastText = ""
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didReceiveRemoteInputMethodStatus label: String,
                   accepted: Bool) {
        guard hasNetworkConsent, isConnected else { return }
        let trimmed = label.trimmingCharacters(in: .whitespacesAndNewlines)
        if accepted {
            let text = trimmed.isEmpty
                ? NSLocalizedString("已切换远端输入法", comment: "")
                : String(format: NSLocalizedString("远端输入法：%1$@", comment: ""), trimmed)
            showImeToast(text)
        } else {
            showImeToast(NSLocalizedString("被控端暂不支持输入法切换", comment: ""))
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didChangeIdentityStorageError hasError: Bool) {
        identityStorageWarning = hasError
            ? NSLocalizedString("本机登录凭据暂时无法安全存取。请解锁设备后，在设置中点击“应用”重试。", comment: "")
            : nil
    }

    private func applyLocalizedSignalStatus(for rawCode: Int) {
        switch rawCode {
        case 0: signalStatus = NSLocalizedString("正在连接信令服务", comment: ""); signalHasError = false
        case 1: signalStatus = NSLocalizedString("已连接服务器", comment: ""); signalHasError = false
        case 2: signalStatus = NSLocalizedString("信令连接失败", comment: ""); signalHasError = true
        case 3: signalStatus = NSLocalizedString("信令连接已关闭", comment: ""); signalHasError = true
        case 4: signalStatus = NSLocalizedString("信令服务重连中", comment: ""); signalHasError = false
        case 5: signalStatus = NSLocalizedString("信令服务器已关闭连接", comment: ""); signalHasError = true
        case 6: signalStatus = NSLocalizedString("TLS 证书校验失败", comment: ""); signalHasError = true
        case 7: signalStatus = NSLocalizedString("无法访问本机登录凭据，请解锁后重试", comment: ""); signalHasError = true
        default: signalStatus = NSLocalizedString("未知信令状态", comment: ""); signalHasError = true
        }
    }

    func refreshLocalizedStatus() {
        if !hasNetworkConsent {
            signalStatus = NSLocalizedString("等待隐私授权", comment: "")
            signalHasError = false
        } else if customServer == nil && !PublicAccountManager.shared.isSignedIn {
            signalStatus = NSLocalizedString("请先登录或切换自有部署", comment: "")
            signalHasError = false
        } else if let code = lastSignalStateCode {
            applyLocalizedSignalStatus(for: code)
        } else if signalConnected {
            applyLocalizedSignalStatus(for: 1)
        } else {
            applyLocalizedSignalStatus(for: 0)
        }
        if !isConnecting && !isConnected {
            connectionStatus = NSLocalizedString("未连接", comment: "")
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didChange state: CrossDeskSignalState) {
        guard hasNetworkConsent else { return }
        signalConnected = state.rawValue == 1
        announcements.setConnected(signalConnected)
        invalidatePresence()
        lastSignalStateCode = Int(state.rawValue)
        applyLocalizedSignalStatus(for: Int(state.rawValue))
        if signalConnected {
            startPresenceMonitoring()
            refreshRecentConnectionPresence()
            if let pendingPresenceRemoteID {
                requestPresenceProbe(pendingPresenceRemoteID)
            }
            if isReconnectingInPlace && waitingForNetworkReconnect {
                waitingForNetworkReconnect = false
                reconnectAttempts = 0
                performInPlaceReconnectAttempt()
            }
        } else {
            stopPresenceMonitoring()
            cancelPendingPresenceConnection()
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, joinDelivery status: String, remoteID: String) {
        guard isConnecting, remoteID == activeRemoteID else { return }
        if status == "unresponsive" {
            finishConnection(withError: NSLocalizedString("对端未响应，请确认设备在线后重试。", comment: ""))
        } else {
            connectionStatus = status == "checking" ? NSLocalizedString("正在确认设备状态…", comment: "")
                : NSLocalizedString("正在建立远程连接", comment: "")
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didChange state: CrossDeskConnectionState,
                   remoteID: String, detail: String) {
        guard isConnecting || isConnected || sessionVisible,
              remoteID.isEmpty || remoteID == activeRemoteID else {
            return
        }
        if isConnected && state.rawValue != 1 { phone.reset() }
        isConnected = state.rawValue == 1
        if isConnected && phone.screen.version > 0 { phone.configure(device: resolutionPreferenceKey) }
        if !isConnected {
            cancelVideoRecovery()
        }
        isConnecting = [0, 2].contains(state.rawValue)
        switch state.rawValue {
        case 0: connectionStatus = NSLocalizedString("正在建立远程连接", comment: "")
        case 1:
            cancelInPlaceReconnect()
            verifiedHostKey = detail
            connectionStatus = NSLocalizedString("已连接", comment: "")
            startPrivacyMonitoring()
            sessionVisible = true
            pictureInPicture.beginSession()
            if videoSettings.requestID == 0 { updateVideoSettings() }
            checkRemoteVersionIfNeeded()
            recordSuccessfulConnectionIfNeeded()
            audioPlayer.setEnabled(audioEnabled)
            bridge.setAudioEnabled(audioEnabled)
            AppOrientation.setSessionOrientation(preferences.orientationMode)
            refreshSavedUnlockPasswordState()
            triggerAutomaticUnlockIfSaved()
        case 2: connectionStatus = NSLocalizedString("正在收集 ICE 候选", comment: "")
        case 3:
            if sessionVisible || isReconnectingInPlace {
                enterInPlaceReconnect(reason: NSLocalizedString("网络连接已中断", comment: ""))
            } else {
                finishConnection(withError: NSLocalizedString("网络连接已中断，请重新连接。", comment: ""))
            }
        case 4:
            if detail.hasPrefix("HostKeyChanged:") {
                let key = String(detail.dropFirst(15))
                let change = HostKeyChange(target: activeRemoteID, expected: expectedHostKey, observed: key)
                finishConnection(withError: NSLocalizedString("设备身份已变化。核对以下公钥指纹后，重新输入密码。", comment: "") + "\n" + expectedHostKey + "\n↓\n" + key)
                hostKeyChange = change
                return
            }
            if !detail.isEmpty {
                let lines = detail.components(separatedBy: "\n").map { NSLocalizedString($0, comment: "") }
                if sessionVisible || isReconnectingInPlace {
                    enterInPlaceReconnect(reason: lines.joined(separator: "\n"))
                } else {
                    finishConnection(withError: lines.joined(separator: "\n"))
                }
                return
            }
            let message = activeRemoteID.contains(":") ? NSLocalizedString("IP 直连失败，请检查电脑的直连地址和网络。", comment: "") :
                NSLocalizedString("P2P/TURN 建链失败，请检查网络后重试。", comment: "")
            if sessionVisible || isReconnectingInPlace {
                enterInPlaceReconnect(reason: message)
            } else {
                finishConnection(withError: message)
            }
        case 5:
            finishConnection(withError: NSLocalizedString("远程连接已结束。", comment: ""))
        case 6:
            let target = activeRemoteID
            let retry = ConnectionPasswordPrompt(target: target, expectedKey: expectedHostKey)
            if usingSavedCredential, activeHistory == history,
               let index = recentConnections.firstIndex(where: { $0.id == target }) {
                recentConnections[index].savedPasswordRejected = true
                history.save(recentConnections)
            }
            finishConnection(withError: NSLocalizedString("访问密码错误，请重新输入。", comment: ""))
            rejectedPasswordPrompt = retry
        case 7:
            if !remoteID.isEmpty {
                recentConnectionPresence[remoteID] = false
                presenceUpdatedAt.removeValue(forKey: remoteID)
            }
            finishConnection(withError: NSLocalizedString("远程设备 ID 不存在，请检查设备 ID。", comment: ""))
        case 8:
            if !remoteID.isEmpty {
                recentConnectionPresence[remoteID] = false
                presenceUpdatedAt.removeValue(forKey: remoteID)
            }
            finishConnection(withError: NSLocalizedString("远程设备当前不可用，请稍后重试。", comment: ""))
        default: connectionStatus = NSLocalizedString("未知连接状态", comment: "")
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didProvisionIdentity identity: String) {
        guard hasNetworkConsent else { return }
        localIdentity = identity.split(separator: "@").first.map(String.init) ?? identity
        if let configuration = bridgeConfiguration {
            announcements.configure(host: configuration.host, port: configuration.signalPort,
                                    deviceID: localIdentity)
        }
        refreshRecentConnectionPresence()
        if let pendingPresenceRemoteID {
            requestPresenceProbe(pendingPresenceRemoteID)
        }
    }

    var announcementsConnected: Bool { hasNetworkConsent && signalConnected }

    func refreshAnnouncements() {
        guard announcementsConnected else { return }
        announcements.refresh()
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceiveAnnouncementMessage message: Data) {
        guard announcementsConnected else { return }
        let object = (try? JSONSerialization.jsonObject(with: message)) as? [String: Any]
        if object?["type"] as? String == "announcements_changed" {
            announcements.catalogChanged(resetPages: object?["reset_pages"] as? Bool == true)
        } else {
            announcements.receive(message)
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didFailAnnouncementRequest requestID: String) {
        guard hasNetworkConsent else { return }
        announcements.failed(requestID: requestID)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didReceivePresence presence: [String: NSNumber],
                   snapshot: Bool) {
        guard hasNetworkConsent, signalConnected, presenceIsForeground,
              snapshot || !awaitingPresenceSnapshot else { return }
        var updated = snapshot ? [:] : recentConnectionPresence
        if snapshot {
            presenceUpdatedAt = [:]
            awaitingPresenceSnapshot = false
        }
        let now = presenceClock.now
        let watched = Set(recentDeviceIDs)
        for (remoteID, online) in presence
            where watched.contains(remoteID) || pendingPresenceRemoteID == remoteID {
            updated[remoteID] = online.boolValue
            presenceUpdatedAt[remoteID] = now
        }
        recentConnectionPresence = updated

        guard let pendingRemoteID = pendingPresenceRemoteID,
              let online = presence[pendingRemoteID]?.boolValue else {
            return
        }
        cancelPresenceProbe()
        refreshRecentConnectionPresence()
        if online {
            beginRemoteConnection(pendingRemoteID)
        } else {
            showDeviceOffline()
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didReceive pixelBuffer: CVPixelBuffer,
                   width: Int,
                   height: Int,
                   captureUptime: TimeInterval) {
        guard hasNetworkConsent, isConnected else { return }
        if videoWasBackgrounded {
            // Feed PiP directly, without publishing background SwiftUI updates.
            if pictureInPicture.display(pixelBuffer) {
                videoFrameID &+= 1
                networkStatistics.recordSubmittedFrame(id: videoFrameID, captureUptime: captureUptime,
                                                       at: ProcessInfo.processInfo.systemUptime)
            }
            return
        }
        cancelVideoRecovery()
        if width > 0, height > 0 {
            let portrait = height > width
            if remoteFramePortrait != portrait {
                remoteFramePortrait = portrait
                setRemoteMacPortrait(portrait)
            }
        }
        // Buffer and encoded dimensions must be one observable value. Adaptive
        // resolution changes must never expose a new frame with the previous
        // frame's geometry to SwiftUI.
        videoFrameID &+= 1
        videoFrame = RemoteVideoFrame(
            pixelBuffer: pixelBuffer,
            encodedSize: CGSize(width: width, height: height),
            id: videoFrameID,
            captureUptime: captureUptime
        )
        frameCount &+= 1
        captureRecentThumbnailIfNeeded(pixelBuffer)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didReceiveHostName hostName: String,
                   appVersion: String,
                   platform: String,
                   displayNames remoteDisplayNames: [String],
                   displaySizes remoteDisplaySizes: [NSValue],
                   supportsVideoSettings: Bool, supportsHighFrameRate: Bool,
                   supportsTextInput: Bool, supportsRelativeMouse: Bool, supportsNativeTouch: Bool,
                   supportsNativePen: Bool, phoneScreenVersion: Int) {
        if phoneScreenVersion > 0 || phone.screen.version > 0 {
            phone.configure(version: phoneScreenVersion, device: resolutionPreferenceKey)
        }
        self.supportsNativePen = supportsNativePen
        self.supportsNativeTouch = supportsNativeTouch
        self.supportsRelativeMouse = supportsRelativeMouse
        self.supportsTextInput = supportsTextInput
        let previouslySupported = videoSettings.supported
        videoSettings.setSupported(supportsVideoSettings, highFrameRate: supportsHighFrameRate)
        if !supportsVideoSettings {
            videoSettingsTimeoutTask?.cancel()
            videoSettingsTimeoutTask = nil
        } else if !previouslySupported {
            updateVideoSettings()
        }
        remoteHostInfoReceived = true
        remoteAppVersion = appVersion
        remotePlatform = RemoteHostPlatform(rawValue: platform) ?? .unknown
        let lowerPlat = platform.lowercased()
        if !lowerPlat.contains("ios") && !lowerPlat.contains("android") {
            bridge.sendControlJSON(["type": "yundesk_net_info_req"])
        }
        checkRemoteVersionIfNeeded()
        updateActiveConnectionHostInfo(hostName)
        let names = remoteDisplayNames.enumerated().map { index, displayName in
            let name = displayName.trimmingCharacters(in: .whitespacesAndNewlines)
            return name.isEmpty ? String(format: NSLocalizedString("显示器 %1$@", comment: ""), String(describing: index + 1)) : name
        }
        if !names.isEmpty {
            displays = names
            displaySizes = remoteDisplaySizes.map(\.cgSizeValue)
            let display = min(selectedDisplay, names.count - 1)
            if selectedDisplay != display {
                selectedDisplay = display
                remoteFramePortrait = nil
            }
            syncRemoteOrientationFromDisplay()
            bridge.switch(toDisplay: selectedDisplay)
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didReceiveCursorShape shape: Int,
                   bitmap: UIImage?,
                   hotspot: CGPoint,
                   positionUpdate: Bool,
                   positionValid: Bool,
                   x: Float,
                   y: Float,
                   visualOffsetX: Float,
                   visualOffsetY: Float,
                   display displayIndex: Int) {
        if remoteCursorShape != shape {
            remoteCursorShape = shape
            if shape == 7 && !viewOnly {
                let now = ProcessInfo.processInfo.systemUptime
                if now - lastRemoteClickUptime <= 1.0 && now - lastKeyboardCloseUptime > 0.22 {
                    remoteTextFocusTick &+= 1
                }
            }
        }
        if remoteCursorBitmap?.image !== bitmap || (bitmap != nil && remoteCursorBitmap?.hotspot != hotspot) {
            remoteCursorBitmap = bitmap.map { RemoteCursorBitmap(image: $0, hotspot: hotspot) }
        }
        remoteCursorVisualOffset = CGPoint(x: CGFloat(visualOffsetX),
                                           y: CGFloat(visualOffsetY))
        if positionUpdate {
            if positionValid, displayIndex == selectedDisplay {
                remoteCursorPosition = CGPoint(
                    x: CGFloat(min(max(x, 0), 1)),
                    y: CGFloat(min(max(y, 0), 1))
                )
            } else {
                remoteCursorPosition = nil
            }
            remoteCursorPositionRevision &+= 1
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceiveAudioPCM pcmData: Data) {
        guard hasNetworkConsent, isConnected else { return }
        audioPlayer.enqueue(pcmData)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceiveClipboardText text: String) {
        guard hasNetworkConsent, isConnected, !viewOnly else { return }
        guard !text.hasPrefix("\u{01}YUNDESK_IMG_PNG:") else { return }
        UIPasteboard.general.string = text
        lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
        withClipboard { $0.controller.ignoreCurrentClipboard() }
        clipboardStatus = NSLocalizedString("已接收远端剪贴板", comment: "")
        if let requested = copyRequestUptime, ProcessInfo.processInfo.systemUptime - requested <= 3 {
            showImeToast(NSLocalizedString("已复制到剪贴板", comment: ""))
        }
        copyRequestUptime = nil
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceiveServiceAvailable available: Bool,
                   interactiveStage stage: String) {
        guard hasNetworkConsent, isConnecting || isConnected else { return }
        remoteServiceAvailable = available
        privacyScreen.setInteractiveStage(stage)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didSendSecureAttention success: Bool) {
        guard hasNetworkConsent, isConnected else { return }
        controlStatus = success ? NSLocalizedString("已发送 Ctrl+Alt+Del", comment: "") : NSLocalizedString("指令发送失败，请重试", comment: "")
        keyboardInputStatus = controlStatus
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didUpdateFileTransfer fileName: String,
                   progress: Double,
                   sending: Bool) {
        guard hasNetworkConsent, isConnected else { return }
        if progress < 0 {
            transferStatus = String(format: NSLocalizedString("%1$@ 传输失败", comment: ""), String(describing: fileName))
            transferProgress = 0
            return
        }
        transferProgress = progress
        let percent = Int((progress * 100).rounded())
        transferStatus = "\(NSLocalizedString(sending ? "发送" : "接收", comment: "")) \(fileName) · \(percent)%"
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceiveFileAt fileURL: URL) {
        guard hasNetworkConsent, isConnected else { return }
        receivedFileURL = fileURL
        transferStatus = String(format: NSLocalizedString("已接收 %1$@", comment: ""), String(describing: fileURL.lastPathComponent))
        transferProgress = 1
        let name = fileURL.lastPathComponent
        if let idx = chatMessages.lastIndex(where: { !$0.outgoing && !$0.ready && $0.fileName == name }) {
            chatMessages[idx].localURL = fileURL
            chatMessages[idx].ready = true
        }
        presentOrNotifyReceivedFile(fileURL)
    }

    private func presentOrNotifyReceivedFile(_ fileURL: URL) {
        if let image = UIImage(contentsOfFile: fileURL.path) {
            UIPasteboard.general.image = image
            lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
            withClipboard { $0.controller.ignoreCurrentClipboard() }
        }
        if UIApplication.shared.applicationState == .active {
            presentShareSheet(for: fileURL)
        } else {
            let content = UNMutableNotificationContent()
            content.title = NSLocalizedString("收到桌面文件", comment: "")
            content.body = String(format: NSLocalizedString("%1$@ · 点击分享到微信/飞书等任意应用", comment: ""), fileURL.lastPathComponent)
            content.sound = .default
            let request = UNNotificationRequest(identifier: "yundesk-file-\(UUID().uuidString)", content: content, trigger: nil)
            UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in
                UNUserNotificationCenter.current().add(request)
            }
        }
    }

    func presentShareSheet(for fileURL: URL) {
        guard let scene = UIApplication.shared.connectedScenes
            .compactMap({ $0 as? UIWindowScene })
            .first(where: { $0.activationState == .foregroundActive }),
              var top = scene.windows.first(where: { $0.isKeyWindow })?.rootViewController else { return }
        while let presented = top.presentedViewController { top = presented }
        let activity = UIActivityViewController(activityItems: [fileURL], applicationActivities: nil)
        if let pop = activity.popoverPresentationController {
            pop.sourceView = top.view
            pop.sourceRect = CGRect(x: top.view.bounds.midX, y: top.view.bounds.midY, width: 1, height: 1)
            pop.permittedArrowDirections = []
        }
        top.present(activity, animated: true)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge, didReceiveSessionChatJSON data: Data) {
        guard hasNetworkConsent, isConnected else { return }
        guard let obj = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              let chat = obj["session_chat"] as? [String: Any] else { return }
        let kind = (chat["kind"] as? String) ?? "text"
        if kind == "drop_paste" { return }
        let id = (chat["id"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? UUID().uuidString
        let text = (chat["text"] as? String) ?? ""
        let fileName = (chat["file_name"] as? String) ?? ""
        let fileSize = (chat["file_size"] as? NSNumber)?.uint64Value ?? 0
        let autoPaste = (chat["auto_paste"] as? Bool) ?? false
        let matchedURL: URL? = (receivedFileURL?.lastPathComponent == fileName && !fileName.isEmpty) ? receivedFileURL : nil
        chatMessages.append(SessionChatEntry(
            id: id, outgoing: false, kind: kind, text: text,
            fileName: fileName, fileSize: fileSize, localURL: matchedURL,
            timestamp: Self.chatTimeLabel(), ready: kind == "text" || matchedURL != nil))
        chatUnreadCount += 1
        if autoPaste && kind == "text" && !text.isEmpty {
            UIPasteboard.general.string = text
            lastSyncedPasteboardChangeCount = UIPasteboard.general.changeCount
            withClipboard { $0.controller.ignoreCurrentClipboard() }
        }
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didUpdateRemoteVideoEncoder encoder: String) {
        guard hasNetworkConsent, isConnected else { return }
        networkStatistics.receiveRemoteVideoEncoder(encoder)
    }

    func rtcBridge(_ bridge: CrossDeskRTCBridge,
                   didUpdateNetworkStats stats: CrossDeskNetworkStats,
                   localDecoder: String, localEndpoint: String, remoteEndpoint: String) {
        guard hasNetworkConsent, isConnected else { return }
        func traffic(_ value: CrossDeskTrafficStats) -> RemoteTrafficStatistics {
            RemoteTrafficStatistics(inboundBitrate: value.inboundBitrate,
                                    outboundBitrate: value.outboundBitrate,
                                    lossRate: value.lossRate)
        }
        let mode: RemoteNetworkReport.Mode
        switch stats.traversalMode {
        case .direct: mode = .direct
        case .relay: mode = .relay
        default: mode = .unknown
        }
        networkStatistics.receive(RemoteNetworkReport(
            video: traffic(stats.video), audio: traffic(stats.audio),
            data: traffic(stats.data), total: traffic(stats.total), mode: mode,
            srtpActive: stats.srtpActive.boolValue, rttMilliseconds: stats.rttMilliseconds,
            localVideoDecoder: localDecoder, localEndpoint: localEndpoint, remoteEndpoint: remoteEndpoint
        ), at: ProcessInfo.processInfo.systemUptime)
    }

    // Called after the exact frame enters AVSampleBufferDisplayLayer. Keep this
    // accumulator unpublished: submitting pixels occurs during a SwiftUI update.
    func recordVideoFrameSubmission(id: UInt64, captureUptime: TimeInterval) {
        guard isConnected, !videoWasBackgrounded, id == videoFrame?.id else { return }
        networkStatistics.recordSubmittedFrame(id: id, captureUptime: captureUptime,
                                               at: ProcessInfo.processInfo.systemUptime)
    }

    var networkSnapshot: RemoteNetworkSnapshot {
        guard isConnected else { return RemoteNetworkSnapshot() }
        return networkStatistics.displaySnapshot(at: ProcessInfo.processInfo.systemUptime)
    }

    var videoStatus: String {
        if frameCount > 0 {
            return String(format: NSLocalizedString("视频 %1$@×%2$@ · %3$@ 帧", comment: ""), String(describing: Int(frameSize.width)), String(describing: Int(frameSize.height)), String(describing: frameCount))
        }
        return isConnected ? NSLocalizedString("正在取回远程画面…", comment: "") : NSLocalizedString("等待连接", comment: "")
    }
}

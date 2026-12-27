import AVFoundation
import Combine
import Network
import UIKit
import UniformTypeIdentifiers
import UserNotifications

final class SystemPasteboard: ClipPasteboard {
    private var board: UIPasteboard { .general }

    var changeCount: Int { board.changeCount }
    var types: [String] { board.types }
    var itemCount: Int { board.numberOfItems }

    func readText() -> String? {
        if board.numberOfItems > 1, let strings = board.strings, !strings.isEmpty { return strings.joined(separator: "\n") }
        return board.string ?? board.url?.absoluteString
    }
    func readPicture(type: String) -> Data? { board.data(forPasteboardType: type) }
    func readFiles(into folder: URL, completion: @escaping ([URL]) -> Void) {
        ClipFileLoader.load(board.itemProviders, into: folder, completion: completion)
    }
    // Local only: Universal Clipboard would carry it to the user's Mac, which
    // would take it for a new copy and send it back here.
    func write(text: String) {
        board.setItems([[UTType.utf8PlainText.identifier: text]], options: [.localOnly: true])
    }
    func write(picture: Data, type: String) {
        var item: [String: Any] = [type: picture]
        if !ClipTypes.isPastableEverywhere(type), let png = UIImage(data: picture)?.pngData() {
            item[UTType.png.identifier] = png
        }
        board.setItems([item], options: [.localOnly: true])
    }
}

extension ClipSyncController {
    static let shared: ClipSyncController = {
        let controller = ClipSyncController(pasteboard: SystemPasteboard(), store: .open())
        controller.deviceName = UIDevice.current.name
        return controller
    }()

    // Received files, for pasting into other apps.
    func copyFiles(of record: ClipRecord) {
        let urls = files(of: record)
        guard !urls.isEmpty else { return }
        if record.isPicture, let url = urls.first, let type = ClipTypes.type(ofFile: url.path),
           let data = try? Data(contentsOf: url, options: .mappedIfSafe) {
            UIPasteboard.general.setItems([[type.identifier: data]], options: [.localOnly: true])
        } else {
            UIPasteboard.general.setItemProviders(urls.compactMap { NSItemProvider(contentsOf: $0) },
                                                  localOnly: true, expirationDate: nil)
        }
        wroteFiles()
    }
}

// For RemoteSessionModel, which lives on the main thread without declaring it.
func withClipboard<Result>(_ body: @MainActor (ClipSyncApp) -> Result) -> Result {
    MainActor.assumeIsolated { body(ClipSyncApp.shared) }
}

// Ties the clipboard to the life of the app.
@MainActor
final class ClipSyncApp {
    static let shared = ClipSyncApp()

    let controller = ClipSyncController.shared
    private let path = NWPathMonitor()
    private let keepAlive = ClipKeepAlive()
    private var leaving: Task<Void, Never>?
    private var polling: Task<Void, Never>?
    private var watching: AnyCancellable?
    private var background = UIBackgroundTaskIdentifier.invalid

    private init() {
        path.pathUpdateHandler = { _ in
            Task { @MainActor in ClipSyncController.shared.networkChanged() }
        }
        path.start(queue: DispatchQueue(label: "cn.iyunci.yundesk.clip.path"))
        watching = controller.$records.map { $0.first?.id }.removeDuplicates().dropFirst().sink { [weak self] _ in
            // The list is set after this call.
            Task { @MainActor in self?.announce() }
        }
    }

    func setAllowed(_ allowed: Bool) {
        controller.setAllowed(allowed)
        if !PublicAccountManager.shared.isSignedIn { controller.setAccount(nil) }
    }
    func didBecomeActive() {
        leaving?.cancel()
        leaving = nil
        keepAlive.stop()
        endBackground()
        controller.activate()
        if polling == nil { pollAccount() }
    }
    // Other devices join the account, or leave it.
    private func pollAccount() {
        polling?.cancel()
        polling = Task { @MainActor in
            while !Task.isCancelled, self.controller.options.enabled {
                let account = PublicAccountManager.shared
                await account.refreshClipDevices()
                try? await Task.sleep(nanoseconds: account.clipListIsDue ? 3_000_000_000 : 60_000_000_000)
            }
            if !Task.isCancelled { self.polling = nil }
        }
    }
    func didEnterBackground() {
        polling?.cancel()
        polling = nil
        controller.deactivate()
        guard controller.running, leaving == nil else { return }
        if controller.options.keepAlive, keepAlive.start() { return controller.wake() }
        // What is on its way may still arrive, as long as the system allows it.
        background = UIApplication.shared.beginBackgroundTask(withName: "clipboard") { [weak self] in
            MainActor.assumeIsolated {
                self?.controller.suspend()
                self?.endBackground()
            }
        }
        leaving = Task { @MainActor in
            try? await Task.sleep(nanoseconds: 1_000_000_000)
            while !Task.isCancelled, self.controller.isBusy, UIApplication.shared.backgroundTimeRemaining > 5 {
                try? await Task.sleep(nanoseconds: 300_000_000)
            }
            guard !Task.isCancelled else { return }
            self.controller.suspend()
            // Time to say goodbye.
            try? await Task.sleep(nanoseconds: 300_000_000)
            guard !Task.isCancelled else { return }
            self.leaving = nil
            self.endBackground()
        }
    }
    private func endBackground() {
        guard background != .invalid else { return }
        UIApplication.shared.endBackgroundTask(background)
        background = .invalid
    }

    func setEnabled(_ on: Bool) {
        controller.setEnabled(on)
        // Puts this phone on the account's list, or takes it off.
        if on { return pollAccount() }
        Task { await PublicAccountManager.shared.refreshClipDevices() }
    }
    func setKeepAlive(_ on: Bool) {
        controller.change { $0.keepAlive = on }
        if on { UNUserNotificationCenter.current().requestAuthorization(options: [.alert]) { _, _ in } }
    }
    // Kept alive in the background: say that something is there, but not what,
    // because anybody can see the lock screen.
    private func announce() {
        guard !controller.active, controller.options.keepAlive, let record = controller.records.first,
              Date().timeIntervalSince(record.arrived) < 5 else { return }
        let content = UNMutableNotificationContent()
        content.title = NSLocalizedString("跨设备复制粘贴", comment: "")
        content.body = clipText("来自 {0}", record.device.isEmpty ? "YunDesk" : record.device)
        content.interruptionLevel = .passive
        UNUserNotificationCenter.current().add(.init(identifier: "yundesk-clip", content: content, trigger: nil))
    }
}

// Plays silence so that the system lets the app go on in the background. It
// costs battery, so it is off unless the user asks for it.
@MainActor
private final class ClipKeepAlive {
    private let engine = AVAudioEngine()
    private let player = AVAudioPlayerNode()
    private var interruption: NSObjectProtocol?
    private var attached = false

    func start() -> Bool {
        if engine.isRunning { return true }
        do {
            let session = AVAudioSession.sharedInstance()
            // Music of other apps goes on.
            try session.setCategory(.playback, options: .mixWithOthers)
            try session.setActive(true)
            guard let format = AVAudioFormat(standardFormatWithSampleRate: 8000, channels: 1),
                  let silence = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: 8000) else { return false }
            silence.frameLength = silence.frameCapacity
            if !attached {
                engine.attach(player)
                engine.connect(player, to: engine.mainMixerNode, format: format)
                attached = true
            }
            try engine.start()
            player.scheduleBuffer(silence, at: nil, options: .loops)
            player.play()
        } catch {
            stop()
            return false
        }
        if interruption == nil {
            interruption = NotificationCenter.default.addObserver(
                forName: AVAudioSession.interruptionNotification, object: nil, queue: .main) { [weak self] note in
                let kind = (note.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt).flatMap(AVAudioSession.InterruptionType.init)
                MainActor.assumeIsolated {
                    // After a call.
                    if kind == .ended, let self, self.interruption != nil { _ = self.start() }
                }
            }
        }
        return true
    }
    func stop() {
        if let interruption { NotificationCenter.default.removeObserver(interruption) }
        interruption = nil
        guard engine.isRunning else { return }
        player.stop()
        engine.stop()
        // The sound of a remote session uses the same audio session.
    }
}

import Foundation
import UIKit

// The engine inside the keyboard and the share sheet. The app has disconnected
// by the time one of them is on screen, so they reach the computers themselves,
// with the identity and the devices of the app. They never change either.
@MainActor
final class ClipExtensionLink: NSObject, ObservableObject {
    enum Problem: Equatable {
        case noGroup     // Signed without the App Group: nothing is shared with the app.
        case off, paused, noDevices
        case noIdentity  // The keychain item of the app cannot be read.
        case blocked     // No permission to use the local network.

        var text: String {
            switch self {
            case .noGroup, .noIdentity:
                return NSLocalizedString("这份 YunDesk 的签名不支持扩展共享数据，请在 YunDesk 里使用剪贴板同步。", comment: "")
            case .blocked: return NSLocalizedString("系统没有允许 YunDesk 使用本地网络，找不到其他设备。请在系统设置里打开“本地网络”。", comment: "")
            case .off: return NSLocalizedString("请先在 YunDesk 的设置里开启“在我的设备之间共用剪贴板”。", comment: "")
            case .paused: return NSLocalizedString("剪贴板同步已暂停，请在 YunDesk 里继续。", comment: "")
            case .noDevices: return NSLocalizedString("还没有可以同步的设备，请先在 YunDesk 里登录账号或配对。", comment: "")
            }
        }
    }

    @Published private(set) var problem: Problem?
    @Published private(set) var devices: [ClipDevice] = []
    @Published private(set) var deliveries: [String: ClipDelivery] = [:]  // By device.
    @Published private(set) var delivered: Set<String> = []

    let store: ClipSyncStore
    let options: ClipSyncOptions
    var arrived: ((ClipRecord) -> Void)?
    var received: ((ClipItem, String?, Data?) -> Void)?
    var failed: ((String) -> Void)?
    private let owner = UUID().uuidString
    private let receives: Bool
    private var bridge: ClipSyncBridge?
    private var renewal: Timer?

    var linked: [ClipDevice] { devices.filter { $0.state == .linked } }

    // `memory`: contents above it are left to the app. A keyboard gets about
    // 60 MB in all.
    init(receives: Bool) {
        self.receives = receives
        store = .open()
        options = store.loadOptions()
    }

    func start(memory: UInt64) {
        guard bridge == nil else { return }
        guard store.shared else { return problem = .noGroup }
        guard options.enabled else { return problem = .off }
        guard !options.isPaused() else { return problem = .paused }
        guard store.loadDevices() != nil else { return problem = .noDevices }
        let configuration = ClipSyncConfiguration(options: options, store: store, deviceName: UIDevice.current.name)
        configuration.receives = receives
        if receives {
            configuration.files = false
        } else {
            // Sharing is a decision of its own, whatever is synced otherwise.
            configuration.text = true
            configuration.images = true
            configuration.files = true
        }
        configuration.memory = memory
        configuration.fetchImages = memory
        // It is gone again in a moment, so there is no point in being found.
        configuration.listens = false
        bridge = ClipSyncBridge(configuration: configuration, createIdentity: false, saveDevices: nil, delegate: self)
        guard let bridge else { return problem = .noIdentity }
        problem = nil
        options.addresses.flatMap(ClipSyncBridge.endpoints(forAddress:)).forEach(bridge.addAddress)
        renew()
        // The engine reports devices only if there are any.
        Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: 1_000_000_000)
            if let self, self.bridge != nil, self.devices.isEmpty { self.problem = .noDevices }
        }
        renewal = Timer.scheduledTimer(withTimeInterval: 2, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.renew() }
        }
    }
    func stop() {
        renewal?.invalidate()
        renewal = nil
        guard let bridge else { return }
        bridge.stop()
        self.bridge = nil
        store.endLease(of: owner)
        devices = []
    }
    private func renew() { store.takeLease(for: owner, until: Date().addingTimeInterval(5)) }

    func send(text: String) { bridge?.copiedText(text, at: 0) }
    func send(files: [URL]) { bridge?.copiedFiles(files) }
    func fetch(_ id: String) { bridge?.fetch(id) }
    func retry() { bridge?.retry() }
}

extension ClipExtensionLink: ClipSyncBridgeDelegate {
    func clipBridge(_ bridge: ClipSyncBridge, apply item: ClipItem, text: String?, image: Data?, files: [URL]?) {
        received?(item, text, image)
        bridge.applied(item.identifier, ok: true)
    }
    func clipBridge(_ bridge: ClipSyncBridge, received item: ClipItem, text: String?, image: Data?, files: [URL]?) {
        received?(item, text, image)
    }
    func clipBridge(_ bridge: ClipSyncBridge, arrived item: ClipItem, from device: String, fetching: Bool) {
        arrived?(ClipRecord(item: item, device: device, fetching: fetching, now: Date()))
    }
    func clipBridge(_ bridge: ClipSyncBridge, transfer: ClipTransfer) {
        if transfer.state == .failed { failed?(transfer.item) }
    }
    func clipBridge(_ bridge: ClipSyncBridge, delivery: ClipDelivery) {
        deliveries[delivery.key] = delivery.active || delivery.completed ? delivery : nil
        if delivery.completed { delivered.insert(delivery.key) }
    }
    func clipBridge(_ bridge: ClipSyncBridge, devices: [ClipDevice]) {
        self.devices = devices
        if devices.isEmpty { problem = .noDevices } else if problem == .noDevices { problem = nil }
    }
    func clipBridge(_ bridge: ClipSyncBridge, pairing: ClipPairing) {}
    func clipBridge(_ bridge: ClipSyncBridge, joined device: String) {}
    func clipBridge(_ bridge: ClipSyncBridge, keyChanged device: String) {}
    func clipBridge(_ bridge: ClipSyncBridge, skipped count: UInt) {}
    func clipBridge(_ bridge: ClipSyncBridge, networkBlocked blocked: Bool) {
        if blocked { problem = .blocked } else if problem == .blocked { problem = nil }
    }
}

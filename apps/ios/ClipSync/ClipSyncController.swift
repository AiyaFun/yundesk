import Combine
import Foundation

// The system clipboard, as far as the sync needs it. `changeCount`, `types` and
// `itemCount` never ask the user for permission; reading may.
protocol ClipPasteboard: AnyObject {
    var changeCount: Int { get }
    var types: [String] { get }
    var itemCount: Int { get }
    func readText() -> String?
    func readPicture(type: String) -> Data?
    // Copied files as files, without loading them into memory. Those that have
    // no place of their own are put into `folder`.
    func readFiles(into folder: URL, completion: @escaping ([URL]) -> Void)
    // Contents from another device: only for this one, so that the system does
    // not pass them on to the user's other devices once more.
    func write(text: String)
    func write(picture: Data, type: String)
}

// Keeps the clipboard of this phone the same as those of the user's computers
// while the app is open. UIKit stays outside, see ClipSyncApp.swift.
@MainActor
final class ClipSyncController: NSObject, ObservableObject {
    enum Notice: Equatable {
        case joined(String), keyChanged(String), skipped(Int), sent
        case unreadable  // The user, or a setting, did not allow reading.
    }
    // What the page says first.
    enum Status: Equatable {
        case paused, linked(Int)
        case blocked   // No permission to use the local network.
        case unlisted  // The account service does not pass the keys on.
        case alone
    }
    static let recent: TimeInterval = 600  // Settings::catch_up_ms
    static let memory: UInt64 = 64 << 20   // Larger contents are handled as files.

    @Published private(set) var options: ClipSyncOptions
    @Published private(set) var devices: [ClipDevice] = []
    @Published private(set) var pairing: ClipPairing?
    @Published private(set) var records: [ClipRecord] = []
    // Something new both here and there: the ID of the other device's copy.
    @Published private(set) var conflict: String?
    @Published private(set) var sendingProgress: Double?
    @Published private(set) var networkBlocked = false
    @Published private(set) var status = Status.alone
    @Published var notice: Notice?
    @Published private(set) var running = false

    let store: ClipSyncStore
    var deviceName = "iPhone"
    var listensOnPort: UInt = 0
    var discovers = true
    private let pasteboard: ClipPasteboard
    private let now: () -> Date
    private var bridge: ClipSyncBridge?
    private var allowed = false
    private(set) var active = false
    private var awake = false      // Working without the app on screen.
    private var suspended = false  // The engine has said goodbye for now.
    private var yielded = false    // An extension uses the identity.
    private var watcher: ClipWatcher
    private var arrival = ClipArrival()
    private var arrivalCount = 0
    private var unwritten: String?  // Arrived while the clipboard was out of reach.
    private var ownWrite: Int?
    private var loadingFiles = 0
    private var fetchedByUser: Set<String> = []
    private var deliveries: [String: ClipDelivery] = [:]
    private var delivered: Set<String> = []
    private var account: [ClipAccountEntry]?
    private var unlistedSince: Date?
    private var timer: Timer?

    init(pasteboard: ClipPasteboard, store: ClipSyncStore, now: @escaping () -> Date = Date.init) {
        self.pasteboard = pasteboard
        self.store = store
        self.now = now
        options = store.loadOptions()
        watcher = store.loadWatcher()
        super.init()
        records = store.loadRecords(now: now())
        store.removeUnused(keeping: records)
        removeOutgoing(except: nil)
    }

    // MARK: Life

    var linkedDevices: [ClipDevice] { devices.filter { $0.state == .linked } }
    var isBusy: Bool {
        loadingFiles > 0 || !deliveries.isEmpty || records.contains { $0.state == .receiving }
    }
    // The change count of contents that came from another device. The clipboard
    // of a remote session must not take them for a copy of the user either.
    func isOwnWrite(_ count: Int) -> Bool { ownWrite == count }

    // Consent to use the network at all.
    func setAllowed(_ allowed: Bool) {
        guard self.allowed != allowed else { return }
        self.allowed = allowed
        update()
    }
    func activate() {
        guard !active else { return }
        active = true
        // The keyboard adds to the list while the app is in the background.
        reloadRecords()
        lookAfterAbsence()
        if bridge != nil, suspended {
            suspended = false
            bridge?.leaveBackground()
            bridge?.retry()
        }
        yielded = false
        update()
        if let id = unwritten, !arrival.pending { useReceived(id) }
        unwritten = nil
        startTimer()
    }
    // The app left the screen. `suspend` follows unless it is kept alive.
    func deactivate() {
        guard active else { return }
        active = false
        watcher.confirm(count: pasteboard.changeCount, now: now())
        store.save(watcher)
        saveRecords()
    }
    func suspend() {
        awake = false
        guard !active, !suspended, bridge != nil else { return }
        timer?.invalidate()
        timer = nil
        suspended = true
        bridge?.enterBackground()
    }
    // For work without the app on screen: shortcuts and the background mode.
    func wake() {
        awake = true
        if suspended {
            suspended = false
            bridge?.leaveBackground()
        }
        update()
        startTimer()
    }

    private func update() {
        let wanted = allowed && options.enabled
        if wanted, bridge == nil, active || awake { start() }
        if !wanted, bridge != nil { stop() }
    }
    private func start() {
        let count = pasteboard.changeCount
        let configuration = ClipSyncConfiguration(options: options, store: store, deviceName: deviceName)
        configuration.port = listensOnPort
        configuration.discovers = discovers
        configuration.baseline = watcher.baseline(count: count, now: now())
        if watcher.seen == nil {
            // What is on the clipboard now was copied before, and stays.
            settle(count, stamp: configuration.baseline)
        }
        bridge = ClipSyncBridge(configuration: configuration, createIdentity: true, saveDevices: { [store] text in
            try? store.save(devices: text)
        }, delegate: self)
        running = bridge != nil
        guard let bridge else { return }
        add(options.addresses, to: bridge)
        if let account { bridge.setAccountDevices(account) }
        if options.isPaused(at: now()) { bridge.setPaused(true) }
        startTimer()
    }
    private func stop() {
        bridge?.stop()
        bridge = nil
        timer?.invalidate()
        timer = nil
        running = false
        devices = []
        pairing = nil
        conflict = nil
        networkBlocked = false
        sendingProgress = nil
        deliveries = [:]
        arrival.end()
        yielded = false
        suspended = false
    }
    private func startTimer() {
        guard timer == nil, active || awake, bridge != nil else { return }
        timer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
    }

    // Twice a second while the app is connected. In the background it only makes
    // way for the extensions: the clipboard can be read on screen alone.
    func tick() {
        guard let bridge else { return }
        updateStatus()
        if let until = options.pausedUntil, now().timeIntervalSince1970 >= until { resume() }
        let lease = store.lease(at: now()) != nil
        if lease != yielded {
            yielded = lease
            if lease {
                bridge.enterBackground()
            } else {
                bridge.leaveBackground()
                reloadRecords()
            }
        }
        guard active, options.pausedUntil == nil else { return }
        let count = pasteboard.changeCount
        if conflict != nil {
            // Waits for the user, who may as well answer with a new copy.
            if count != arrivalCount { send() }
        } else if arrival.pending {
            if count != arrivalCount || arrival.step(linked: !linkedDevices.isEmpty, now: now()) == .send { send() }
        } else if watcher.look(count: count, watching: true) == .copied {
            send()
        } else {
            watcher.confirm(count: count, now: now())
        }
    }

    private func updateStatus() {
        let linked = linkedDevices.count
        let new: Status
        if options.isPaused(at: now()) {
            new = .paused
        } else if linked > 0 {
            new = .linked(linked)
        } else if networkBlocked {
            new = .blocked
        } else if let unlistedSince, now().timeIntervalSince(unlistedSince) > 120 {
            new = .unlisted
        } else {
            new = .alone
        }
        if new != status { status = new }
    }

    // MARK: Settings

    func change(_ edit: (inout ClipSyncOptions) -> Void) {
        var changed = options
        edit(&changed)
        guard changed != options else { return }
        let previous = options
        options = changed
        try? store.save(changed)
        update()
        guard let bridge else {
            if previous.enabled, !changed.enabled { clear() }
            return
        }
        bridge.configure(ClipSyncConfiguration(options: changed, store: store, deviceName: deviceName))
        add(changed.addresses.filter { !previous.addresses.contains($0) }, to: bridge)
    }
    func setEnabled(_ enabled: Bool) {
        if enabled, !options.enabled { watcher = ClipWatcher() }
        change {
            $0.enabled = enabled
            $0.asked = true
            $0.pausedUntil = nil
        }
    }
    // Nil: until it is resumed.
    func pause(for duration: TimeInterval?) {
        change { $0.pausedUntil = duration.map { self.now().timeIntervalSince1970 + $0 } ?? ClipSyncOptions.forever }
        arrival.end()
        conflict = nil
        bridge?.setPaused(true)
        updateStatus()
    }
    func resume() {
        guard options.pausedUntil != nil else { return }
        change { $0.pausedUntil = nil }
        // Nothing from the pause goes out.
        settle(pasteboard.changeCount, stamp: ClipWatcher.milliseconds(now()))
        bridge?.copiedPrivately()
        bridge?.setPaused(false)
        updateStatus()
    }
    // False when it is not an address.
    func addAddress(_ text: String) -> Bool {
        let address = text.trimmingCharacters(in: .whitespacesAndNewlines)
        let endpoints = ClipSyncBridge.endpoints(forAddress: address)
        guard !endpoints.isEmpty else { return false }
        if !options.addresses.contains(address) { change { $0.addresses.append(address) } }
        bridge?.retry()
        // A device that is not known yet has to be paired first.
        if pairing?.open == true { endpoints.forEach { bridge?.pair(with: $0) } }
        return true
    }
    func removeAddress(_ address: String) { change { $0.addresses.removeAll { $0 == address } } }
    private func add(_ addresses: [String], to bridge: ClipSyncBridge) {
        addresses.flatMap(ClipSyncBridge.endpoints(forAddress:)).forEach(bridge.addAddress)
    }

    // MARK: Devices

    // The account's list, or nil when signed out.
    func setAccount(_ entries: [ClipAccountEntry]?) {
        account = entries
        // Without its own key in the list, this phone is a stranger to the others.
        let key = options.enabled && entries != nil ? ClipSyncBridge.publicKey(creating: false) : nil
        if let key, let entries, !entries.contains(where: { ClipSyncBridge.publicKey(ofEntry: $0) == key }) {
            unlistedSince = unlistedSince ?? now()
        } else {
            unlistedSince = nil
        }
        if let bridge {
            if let entries { bridge.setAccountDevices(entries) } else { bridge.signOut() }
        } else if entries == nil, let saved = store.loadDevices(), let key = ClipSyncBridge.publicKey(creating: false),
                  let rest = ClipSyncBridge.devices(afterSignOut: saved, publicKey: key) {
            // Own devices must not come back when it is switched on again.
            try? store.save(devices: rest)
        }
    }
    func setDevice(_ key: String, enabled: Bool) { bridge?.setDevice(key, enabled: enabled) }
    func confirmDevice(_ key: String) { bridge?.confirmDevice(key) }
    func unpair(_ key: String) { bridge?.unpair(key) }
    func setPairing(open: Bool) { bridge?.setPairingOpen(open) }
    func pair(with instance: String) { bridge?.pair(with: instance) }
    func confirmPairing(same: Bool) { bridge?.confirmPairing(same) }
    func retry() { bridge?.retry() }
    func networkChanged() { bridge?.networkChanged() }

    // MARK: Copied here

    private func lookAfterAbsence() {
        let count = pasteboard.changeCount
        guard options.enabled, !options.isPaused(at: now()),
              watcher.look(count: count, watching: false) == .copiedSometime else { return }
        arrival.begin()
        arrivalCount = count
    }
    private func settle(_ count: Int, stamp: Int64) {
        watcher.settle(count: count, stamp: stamp, now: now())
        store.save(watcher)
    }
    // Another part of the app wrote something that is not the user's own copy.
    func ignoreCurrentClipboard() {
        guard bridge != nil else { return }
        arrival.end()
        settle(pasteboard.changeCount, stamp: ClipWatcher.milliseconds(now()))
        bridge?.copiedPrivately()
    }

    // Reads the clipboard and offers it to the other devices.
    func send() {
        guard let bridge else { return }
        arrival.end()
        conflict = nil
        let count = pasteboard.changeCount
        let stamp = ClipWatcher.milliseconds(now())
        settle(count, stamp: stamp)
        func keep(_ notice: Notice? = nil) {
            bridge.copiedPrivately()
            if let notice { self.notice = notice }
        }
        switch ClipTypes.choose(types: pasteboard.types, items: pasteboard.itemCount) {
        case .nothing, .secret:
            keep()
        case .text:
            guard options.text else { return keep() }
            guard let text = pasteboard.readText(), !text.isEmpty else { return keep(.unreadable) }
            // The desktop's way to pass a picture through the clipboard of a session.
            guard !text.hasPrefix("\u{01}YUNDESK_IMG_PNG:") else { return keep() }
            bridge.copiedText(text, at: stamp)
        case .picture:
            guard options.images else { return keep() }
            guard let type = ClipTypes.picture(in: pasteboard.types) else { return sendFiles() }
            guard let data = pasteboard.readPicture(type: type.type), !data.isEmpty else { return keep(.unreadable) }
            bridge.copiedImage(data, mime: type.mime, at: stamp)
        case .files:
            guard options.files else { return keep() }
            sendFiles()
        }
    }
    private func sendFiles() {
        let folder = store.root.appendingPathComponent("outgoing/" + UUID().uuidString, isDirectory: true)
        let count = pasteboard.changeCount
        bridge?.copiedPrivately()
        loadingFiles += 1
        pasteboard.readFiles(into: folder) { [weak self] files in
            guard let self else { return }
            self.loadingFiles -= 1
            // Something else was copied while they were being fetched.
            guard self.pasteboard.changeCount == count else { return }
            guard !files.isEmpty else {
                self.notice = .unreadable
                return
            }
            self.removeOutgoing(except: folder)
            self.bridge?.copiedFiles(files)
        }
    }
    // Only the latest files can still be asked for.
    private func removeOutgoing(except folder: URL?) {
        let all = store.root.appendingPathComponent("outgoing", isDirectory: true)
        for old in (try? FileManager.default.contentsOfDirectory(at: all, includingPropertiesForKeys: nil)) ?? []
        where old.lastPathComponent != folder?.lastPathComponent {
            try? FileManager.default.removeItem(at: old)
        }
    }
    // From a shortcut or the share sheet inside the app.
    func send(text: String) { bridge?.copiedText(text, at: 0) }
    func send(files: [URL]) { bridge?.copiedFiles(files) }

    // MARK: Copied elsewhere

    func record(_ id: String) -> ClipRecord? { records.first { $0.id == id } }
    private func edit(_ id: String, _ change: (inout ClipRecord) -> Void) {
        guard let index = records.firstIndex(where: { $0.id == id }) else { return }
        change(&records[index])
    }
    private func saveRecords() { try? store.save(records) }
    private func reloadRecords() {
        let running = records.filter { $0.state == .receiving || $0.state == .waiting }
        var saved = store.loadRecords(now: now())
        for record in running {
            if let index = saved.firstIndex(where: { $0.id == record.id }) { saved[index] = record } else { saved.append(record) }
        }
        saved.sort { $0.arrived > $1.arrived }
        if saved != records { records = saved }
    }

    // Puts a received copy on the clipboard. False for files, see `files(of:)`.
    @discardableResult
    func useReceived(_ id: String) -> Bool {
        guard let record = record(id), record.size <= Self.memory, let file = store.files(of: record).first else { return false }
        if conflict == id {
            conflict = nil
            arrival.end()
        }
        let before = pasteboard.changeCount
        switch record.kind {
        case .text:
            guard let text = store.text(of: record) else { return false }
            pasteboard.write(text: text)
        case .image:
            guard record.contents.count == 1, let data = try? Data(contentsOf: file, options: .mappedIfSafe) else { return false }
            pasteboard.write(picture: data, type: ClipTypes.pasteboardType(mime: record.mime, data: data))
        case .files:
            return false
        }
        return wrote(since: before, stamp: ClipWatcher.milliseconds(now()))
    }
    private func wrote(since before: Int, stamp: Int64) -> Bool {
        let count = pasteboard.changeCount
        guard count != before else { return false }  // Not allowed in the background.
        ownWrite = count
        settle(count, stamp: stamp)
        return true
    }
    // Files were put on the clipboard by the views.
    func wroteFiles() {
        ownWrite = pasteboard.changeCount
        settle(pasteboard.changeCount, stamp: ClipWatcher.milliseconds(now()))
    }
    func files(of record: ClipRecord) -> [URL] { store.files(of: record) }

    // The user decides which of two new copies counts.
    func resolveConflict(useReceived received: Bool) {
        guard let id = conflict else { return }
        conflict = nil
        guard received else { return send() }
        settle(pasteboard.changeCount, stamp: ClipWatcher.milliseconds(now()))
        guard let record = record(id) else { return }
        if record.state == .waiting || record.state == .failed { return fetch(id) }
        if record.state == .receiving { fetchedByUser.insert(id) } else { useReceived(id) }
    }
    func fetch(_ id: String) {
        fetchedByUser.insert(id)
        edit(id) {
            $0.state = .receiving
            $0.progress = 0
        }
        bridge?.fetch(id)
    }
    func cancel(_ id: String) { bridge?.cancel(id) }
    func remove(_ id: String) {
        bridge?.cancel(id)
        if conflict == id { conflict = nil }
        records.removeAll { $0.id == id }
        saveRecords()
        store.removeUnused(keeping: records)
    }
    func clear() {
        for record in records where record.state == .receiving { bridge?.cancel(record.id) }
        records = []
        conflict = nil
        store.removeContents()
    }

    // MARK: Shortcuts

    func waitUntil(_ seconds: TimeInterval, _ condition: () -> Bool) async -> Bool {
        let end = Date().addingTimeInterval(seconds)
        while !condition() {
            if Date() >= end { return false }
            try? await Task.sleep(nanoseconds: 50_000_000)
        }
        return true
    }
    func waitUntilLinked(_ seconds: TimeInterval = 8) async -> Bool {
        await waitUntil(seconds) { !linkedDevices.isEmpty }
    }
    // Names of the devices that took it. Large files wait until somebody opens
    // them on the computer, so a shortcut cannot always wait for the end.
    func waitForDelivery(_ seconds: TimeInterval) async -> [String] {
        delivered = []
        _ = await waitUntil(seconds) { !delivered.isEmpty && deliveries.isEmpty }
        return devices.filter { delivered.contains($0.key) }.map(\.name)
    }
    // The newest copy of the other devices, once it has arrived.
    func latest(_ seconds: TimeInterval) async -> ClipRecord? {
        // A device tells about its last copy right after it has connected.
        _ = await waitUntil(1) { false }
        _ = await waitUntil(seconds) { records.first?.state != .receiving }
        return records.first
    }
}

extension ClipSyncController: ClipSyncBridgeDelegate {
    func clipBridge(_ bridge: ClipSyncBridge, arrived item: ClipItem, from device: String, fetching: Bool) {
        let record = ClipRecord(item: item, device: device, fetching: fetching, now: now())
        var dropped = records.filter { $0.id == item.replaces }.map(\.id)
        records.removeAll { $0.id == item.replaces || $0.id == record.id }
        // Offered only now, but copied before what is shown on top already.
        let age = now().timeIntervalSince1970 - Double(item.stamp) / 1000
        records.insert(record, at: 0)
        while records.count > ClipSyncStore.maxRecords { dropped.append(records.removeLast().id) }
        saveRecords()
        if !dropped.isEmpty { store.removeUnused(keeping: records) }
        if (arrival.pending || conflict != nil), age < Self.recent {
            arrival.end()
            conflict = record.id
        }
    }
    func clipBridge(_ bridge: ClipSyncBridge, apply item: ClipItem, text: String?, image: Data?, files: [URL]?) {
        let id = item.identifier
        keep(item, text: text, image: image, files: files)
        let wanted = fetchedByUser.remove(id) != nil
        // Files wait in the list for a tap. A text or picture that was too large
        // for memory arrives as a file as well.
        if files != nil { return bridge.applied(id, ok: true) }
        guard conflict != id || wanted else { return bridge.applied(id, ok: false) }
        let count = pasteboard.changeCount
        if active, !wanted, watcher.look(count: count, watching: true) == .copied {
            // The user has just copied something. That is newer.
            bridge.applied(id, ok: false)
            return send()
        }
        if let text { pasteboard.write(text: text) }
        if let image { pasteboard.write(picture: image, type: ClipTypes.pasteboardType(mime: item.mime, data: image)) }
        let ok = wrote(since: count, stamp: item.stamp)
        if !ok { unwritten = id }
        bridge.applied(id, ok: ok)
    }
    func clipBridge(_ bridge: ClipSyncBridge, received item: ClipItem, text: String?, image: Data?, files: [URL]?) {
        keep(item, text: text, image: image, files: files)
        // An older copy goes to the clipboard because somebody tapped it.
        if fetchedByUser.remove(item.identifier) != nil, active { useReceived(item.identifier) }
    }
    private func keep(_ item: ClipItem, text: String?, image: Data?, files: [URL]?) {
        let id = item.identifier
        var contents: [String]?
        if let files {
            contents = try? store.adopt(files, for: id)
        } else if let text {
            contents = (try? store.save(Data(text.utf8), for: id, extension: "txt")).map { [$0] }
        } else if let image {
            let type = ClipTypes.pasteboardType(mime: item.mime, data: image)
            contents = (try? store.save(image, for: id, extension: ClipTypes.fileExtension(ofPasteboardType: type))).map { [$0] }
        }
        edit(id) {
            $0.contents = contents ?? []
            $0.state = contents == nil ? .failed : .ready
            $0.progress = 1
        }
        saveRecords()
    }
    func clipBridge(_ bridge: ClipSyncBridge, transfer: ClipTransfer) {
        edit(transfer.item) {
            switch transfer.state {
            case .receiving, .paused, .waiting:
                $0.state = .receiving
                $0.progress = transfer.total > 0 ? Double(transfer.done) / Double(transfer.total) : 0
            case .completed: $0.progress = 1  // The contents follow.
            case .cancelled: $0.state = .waiting
            case .failed:
                $0.state = .failed
                $0.noSpace = transfer.noSpace
            @unknown default: break
            }
        }
        if transfer.state == .cancelled || transfer.state == .failed { fetchedByUser.remove(transfer.item) }
    }
    func clipBridge(_ bridge: ClipSyncBridge, delivery: ClipDelivery) {
        let id = delivery.key + delivery.item
        deliveries[id] = delivery.active ? delivery : nil
        if delivery.completed {
            delivered.insert(delivery.key)
            if deliveries.isEmpty { notice = .sent }
        }
        let total = deliveries.values.reduce(0) { $0 + Double($1.total) }
        sendingProgress = total > 0 ? deliveries.values.reduce(0) { $0 + Double($1.done) } / total : nil
    }
    func clipBridge(_ bridge: ClipSyncBridge, devices: [ClipDevice]) {
        self.devices = devices
        // What a lost connection was carrying is asked for again later.
        let linked = Set(linkedDevices.map(\.key))
        deliveries = deliveries.filter { linked.contains($0.value.key) }
        if deliveries.isEmpty { sendingProgress = nil }
        updateStatus()
    }
    func clipBridge(_ bridge: ClipSyncBridge, pairing: ClipPairing) { self.pairing = pairing }
    func clipBridge(_ bridge: ClipSyncBridge, joined device: String) { notice = .joined(device) }
    func clipBridge(_ bridge: ClipSyncBridge, keyChanged device: String) { notice = .keyChanged(device) }
    func clipBridge(_ bridge: ClipSyncBridge, skipped count: UInt) { notice = .skipped(Int(count)) }
    func clipBridge(_ bridge: ClipSyncBridge, networkBlocked blocked: Bool) {
        networkBlocked = blocked
        updateStatus()
    }
}

import Foundation
import UniformTypeIdentifiers

// Rules of the clipboard sync that need neither UIKit nor the network. The app,
// the keyboard and the share extension use them; tests run them on a Mac.

// MARK: - Settings

struct ClipSyncOptions: Codable, Equatable {
    var enabled = false
    var asked = false  // The offer to turn it on was shown.
    var text = true
    var images = true
    var files = true
    var previews = true
    var keepAlive = false
    var addresses: [String] = []
    // Seconds since 1970, or `forever`. Nil while it is running.
    var pausedUntil: Double?

    static let forever = Double.greatestFiniteMagnitude

    init() {}

    // Added settings must not discard older files, and a damaged one must not
    // switch anything on.
    init(from decoder: Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        let fallback = ClipSyncOptions()
        func flag(_ key: CodingKeys, _ other: Bool) -> Bool {
            (try? values.decodeIfPresent(Bool.self, forKey: key)) ?? other
        }
        enabled = flag(.enabled, false)
        asked = flag(.asked, false)
        text = flag(.text, fallback.text)
        images = flag(.images, fallback.images)
        files = flag(.files, fallback.files)
        previews = flag(.previews, fallback.previews)
        keepAlive = flag(.keepAlive, false)
        addresses = (try? values.decodeIfPresent([String].self, forKey: .addresses)) ?? []
        pausedUntil = (try? values.decodeIfPresent(Double.self, forKey: .pausedUntil)) ?? nil
    }

    func isPaused(at now: Date = Date()) -> Bool {
        guard let pausedUntil else { return false }
        return now.timeIntervalSince1970 < pausedUntil
    }
}

// MARK: - What was received

struct ClipRecord: Codable, Identifiable, Equatable {
    enum Kind: String, Codable { case text, image, files }
    enum State: String, Codable { case waiting, receiving, ready, failed }

    var id: String
    var kind: Kind
    var device: String
    var arrived: Date
    var mime = ""
    var size: UInt64 = 0
    var count = 0
    var width = 0
    var height = 0
    var durationMs: UInt64 = 0
    var names: [String] = []
    var previewText = ""
    var thumbnail: Data?
    var state = State.waiting
    var progress = 0.0
    var noSpace = false
    // Contents, relative to the store. A text or a picture that fits in memory
    // is one file; files keep their names.
    var contents: [String] = []

    var isVideo: Bool {
        durationMs > 0 || (names.count == 1 && ClipTypes.type(ofFile: names[0])?.conforms(to: .movie) == true)
    }
    var isPicture: Bool {
        kind == .image || (kind == .files && count <= 1 && names.count == 1 &&
                           ClipTypes.type(ofFile: names[0])?.conforms(to: .image) == true)
    }
    // After a restart nothing is on its way any more.
    func restored() -> ClipRecord {
        var record = self
        if record.state == .receiving || record.state == .waiting { record.state = .failed }
        record.progress = record.state == .ready ? 1 : 0
        return record
    }
}

// MARK: - Files

// Where everything is kept. The app and its extensions meet in the App Group's
// folder. Without that group, for example in a copy that was signed again, the
// app keeps working with a folder of its own and only the extensions stop.
struct ClipSyncStore {
    static let groupKey = "YunDeskAppGroup"  // In every Info.plist, from Config/YunDesk.xcconfig.
    static let maxRecords = 20
    static let recordLifetime: TimeInterval = 24 * 3600

    let root: URL
    let shared: Bool

    static func open(bundle: Bundle = .main, files: FileManager = .default) -> ClipSyncStore {
        let group = (bundle.object(forInfoDictionaryKey: groupKey) as? String) ?? ""
        let own = privateRoot(files)
        guard !group.isEmpty,
              let container = files.containerURL(forSecurityApplicationGroupIdentifier: group) else {
            return ClipSyncStore(root: own, shared: false).prepared()
        }
        let store = ClipSyncStore(root: container.appendingPathComponent("ClipSync", isDirectory: true),
                                  shared: true).prepared()
        // The group appeared with an update: take the paired devices along.
        for name in ["options.json", "devices.json"] {
            let old = own.appendingPathComponent(name), new = store.root.appendingPathComponent(name)
            if files.fileExists(atPath: old.path), !files.fileExists(atPath: new.path) {
                try? files.moveItem(at: old, to: new)
            }
        }
        return store
    }
    private static func privateRoot(_ files: FileManager) -> URL {
        (files.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? files.temporaryDirectory).appendingPathComponent("ClipSync", isDirectory: true)
    }

    func prepared() -> ClipSyncStore {
        for folder in [root, items, inbox] {
            try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        }
        // Other people's texts and pictures do not belong in a backup.
        var values = URLResourceValues()
        values.isExcludedFromBackup = true
        var folder = root
        try? folder.setResourceValues(values)
        return self
    }

    var items: URL { root.appendingPathComponent("items", isDirectory: true) }
    var inbox: URL { root.appendingPathComponent("inbox", isDirectory: true) }
    private var optionsFile: URL { root.appendingPathComponent("options.json") }
    private var devicesFile: URL { root.appendingPathComponent("devices.json") }
    private var recordsFile: URL { root.appendingPathComponent("records.json") }
    private var watcherFile: URL { root.appendingPathComponent("clipboard.json") }
    private var leaseFile: URL { root.appendingPathComponent("lease.json") }

    // The app and an extension may write at the same time, so a file is replaced
    // as a whole. Readable while the phone is locked: something may still arrive.
    static func write(_ data: Data, to file: URL) throws {
        let part = file.appendingPathExtension(UUID().uuidString)
        do {
            try data.write(to: part, options: .completeFileProtectionUntilFirstUserAuthentication)
            guard rename(part.path, file.path) == 0 else { throw CocoaError(.fileWriteUnknown) }
        } catch {
            try? FileManager.default.removeItem(at: part)
            throw error
        }
    }

    func loadOptions() -> ClipSyncOptions {
        guard let data = try? Data(contentsOf: optionsFile),
              let options = try? JSONDecoder().decode(ClipSyncOptions.self, from: data) else {
            return ClipSyncOptions()
        }
        return options
    }
    func save(_ options: ClipSyncOptions) throws {
        try Self.write(JSONEncoder().encode(options), to: optionsFile)
    }
    func loadDevices() -> String? { try? String(contentsOf: devicesFile, encoding: .utf8) }
    func save(devices: String) throws { try Self.write(Data(devices.utf8), to: devicesFile) }

    func loadWatcher() -> ClipWatcher {
        (try? Data(contentsOf: watcherFile)).flatMap { try? JSONDecoder().decode(ClipWatcher.self, from: $0) }
            ?? ClipWatcher()
    }
    func save(_ watcher: ClipWatcher) { try? Self.write(JSONEncoder().encode(watcher), to: watcherFile) }

    func loadRecords(now: Date = Date()) -> [ClipRecord] {
        guard let data = try? Data(contentsOf: recordsFile),
              let records = try? JSONDecoder().decode([ClipRecord].self, from: data) else { return [] }
        return records.filter { now.timeIntervalSince($0.arrived) < Self.recordLifetime }.map { $0.restored() }
    }
    func save(_ records: [ClipRecord]) throws {
        try Self.write(JSONEncoder().encode(records), to: recordsFile)
    }
    // Contents of a text or a picture. Returns the path for ClipRecord.contents.
    func save(_ data: Data, for id: String, extension type: String) throws -> String {
        let name = "items/" + id + (type.isEmpty ? "" : "." + type)
        try Self.write(data, to: root.appendingPathComponent(name))
        return name
    }
    // The engine clears its inbox soon after the next copy. What the list still
    // shows has to stay, so the files move out of it.
    func adopt(_ files: [URL], for id: String) throws -> [String] {
        let folder = items.appendingPathComponent(id, isDirectory: true)
        try? FileManager.default.removeItem(at: folder)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        return try files.map { file in
            try FileManager.default.moveItem(at: file, to: folder.appendingPathComponent(file.lastPathComponent))
            return "items/" + id + "/" + file.lastPathComponent
        }
    }
    // Empty once the cache has been cleaned.
    func files(of record: ClipRecord) -> [URL] {
        let urls = record.contents.map { root.appendingPathComponent($0) }
        return urls.allSatisfy { FileManager.default.fileExists(atPath: $0.path) } ? urls : []
    }
    func text(of record: ClipRecord) -> String? {
        guard record.kind == .text, let file = files(of: record).first else { return nil }
        return try? String(contentsOf: file, encoding: .utf8)
    }
    // Contents that no record refers to any more.
    func removeUnused(keeping records: [ClipRecord]) {
        // "items/<name>" or "items/<folder>/<name>"
        let used = Set(records.flatMap(\.contents).map { $0.split(separator: "/").prefix(2).joined(separator: "/") })
        for file in (try? FileManager.default.contentsOfDirectory(at: items, includingPropertiesForKeys: nil)) ?? []
        where !used.contains("items/" + file.lastPathComponent) {
            try? FileManager.default.removeItem(at: file)
        }
    }
    func removeContents() {
        try? FileManager.default.removeItem(at: recordsFile)
        try? FileManager.default.removeItem(at: items)
        try? FileManager.default.removeItem(at: inbox)
        _ = prepared()
    }

    // One identity can hold one connection to each computer. While an extension
    // works next to the open app, for example in Split View, the app steps back.
    func takeLease(for owner: String, until: Date) {
        guard let data = try? JSONEncoder().encode(ClipLease(owner: owner, until: until.timeIntervalSince1970)) else { return }
        try? Self.write(data, to: leaseFile)
    }
    func endLease(of owner: String) {
        if lease()?.owner == owner { try? FileManager.default.removeItem(at: leaseFile) }
    }
    func lease(at now: Date = Date()) -> ClipLease? {
        guard let data = try? Data(contentsOf: leaseFile),
              let lease = try? JSONDecoder().decode(ClipLease.self, from: data) else { return nil }
        // A crashed extension or a clock that was set back must not hold it forever.
        let left = lease.until - now.timeIntervalSince1970
        return left > 0 && left <= ClipLease.longest ? lease : nil
    }
}

struct ClipLease: Codable, Equatable {
    static let longest: TimeInterval = 10
    var owner: String
    var until: Double
}

// MARK: - Formats

enum ClipTypes {
    // What other devices can show, without converting anything.
    private static let common: [(type: String, mime: String)] = [
        ("public.png", "image/png"), ("public.jpeg", "image/jpeg"), ("com.compuserve.gif", "image/gif"),
        ("org.webmproject.webp", "image/webp"),
    ]
    private static let others: [(type: String, mime: String)] = [
        ("public.heic", "image/heic"), ("public.heif", "image/heif"), ("public.avif", "image/avif"),
        ("public.tiff", "image/tiff"), ("com.microsoft.bmp", "image/bmp"),
    ]

    // The picture to pass on, from the types that the clipboard offers. The
    // original of the first common format wins over its converted neighbours.
    static func picture(in types: [String]) -> (type: String, mime: String)? {
        for list in [common, others] {
            for type in types {
                if let known = list.first(where: { $0.type == type }) { return known }
            }
        }
        return nil
    }
    static func pasteboardType(mime: String, data: Data) -> String {
        if let known = (common + others).first(where: { $0.mime == mime.lowercased() }) { return known.type }
        // Old versions send no format.
        let head = [UInt8](data.prefix(12))
        if head.starts(with: [0x89, 0x50, 0x4E, 0x47]) { return "public.png" }
        if head.starts(with: [0xFF, 0xD8, 0xFF]) { return "public.jpeg" }
        if head.starts(with: [0x47, 0x49, 0x46]) { return "com.compuserve.gif" }
        if head.count == 12, head.starts(with: [0x52, 0x49, 0x46, 0x46]), Array(head[8...]) == [0x57, 0x45, 0x42, 0x50] {
            return "org.webmproject.webp"
        }
        return "public.png"
    }
    static func fileExtension(ofPasteboardType type: String) -> String {
        UTType(type)?.preferredFilenameExtension ?? "png"
    }
    // Every app can paste these two and animations. The rest gets a copy as PNG.
    static func isPastableEverywhere(_ type: String) -> Bool {
        ["public.png", "public.jpeg", "com.compuserve.gif"].contains(type)
    }
    static func type(ofFile name: String) -> UTType? {
        UTType(filenameExtension: (name as NSString).pathExtension)
    }

    enum Choice: Equatable { case nothing, secret, text, picture, files }

    // Decides from the names of the types alone. Looking at them, unlike reading
    // the contents, never asks the user for permission.
    static func choose(types: [String], items: Int) -> Choice {
        if types.contains(where: { $0.hasPrefix("org.nspasteboard.Concealed") || $0.hasPrefix("org.nspasteboard.Transient") }) {
            return .secret
        }
        // `file`: a copied file or video. `other`: data that some apps add for
        // themselves, which counts only when there is nothing else.
        var text: Int?, picture: Int?, file: Int?, rich = false, other = false
        for (index, name) in types.enumerated() where !name.hasPrefix("dyn.") {
            guard let type = UTType(name) else { continue }
            if type.conforms(to: .fileURL) || type.conforms(to: .audiovisualContent) {
                file = file ?? index
            } else if type.conforms(to: .image) {
                picture = picture ?? index
            } else if type.conforms(to: .text) {
                text = text ?? index
                rich = rich || type.conforms(to: .html) || type.conforms(to: .rtf)
            } else if type.conforms(to: .url) {
                text = text ?? index
            } else if type.conforms(to: .data), !name.hasPrefix("com.apple.") {
                other = true
            }
        }
        if items > 1, picture != nil || file != nil || (other && text == nil) { return .files }
        // A live photo is a picture with a video behind it.
        if let file, file < (picture ?? .max) { return .files }
        if let text, let picture {
            // Web pages and documents add a picture of the text to the text.
            return rich || text < picture ? .text : .picture
        }
        if picture != nil { return .picture }
        if text != nil { return .text }
        return other ? .files : .nothing
    }
}

// MARK: - The clipboard of this device

// Tells copies of the user from everything that this app has written. iOS says
// how often the clipboard has changed but not when, so after a time in the
// background the moment of a copy is known only as a span.
struct ClipWatcher: Codable, Equatable {
    // Change count that needs no more attention.
    private(set) var seen: Int?
    private(set) var seenAt: Double = 0
    // When the contents behind `seen` were copied.
    private(set) var stamp: Int64 = 0

    enum Change: Equatable {
        case none
        case copied               // Just now, while the app was watching.
        case copiedSometime       // While nobody was watching.
    }

    // `watching`: this app was in front when it happened.
    func look(count: Int, watching: Bool) -> Change {
        guard let seen, seen != count else { return .none }
        return watching ? .copied : .copiedSometime
    }
    // Everything up to `count` is dealt with. Contents that were already there
    // when the sync was switched on stay on this device.
    mutating func settle(count: Int, stamp: Int64, now: Date = Date()) {
        seen = count
        self.stamp = stamp
        seenAt = now.timeIntervalSince1970
    }
    // Nothing has changed until now.
    mutating func confirm(count: Int, now: Date = Date()) {
        if seen == count { seenAt = now.timeIntervalSince1970 }
    }
    // Nothing copied elsewhere before this moment may replace the clipboard.
    func baseline(count: Int, now: Date = Date()) -> Int64 {
        guard let seen else { return Self.milliseconds(now) }
        // Computers tell about their last copy with every connection. The clocks
        // are compared anew each time, so the same moment differs a little.
        return seen == count ? stamp + 1000 : Int64(seenAt * 1000)
    }
    static func milliseconds(_ date: Date) -> Int64 { Int64(date.timeIntervalSince1970 * 1000) }
}

// A copy of unknown age waits here until the computers had their say. If one of
// them has something new as well, only the user knows which is the later one.
struct ClipArrival: Equatable {
    static let patience: TimeInterval = 0.8  // After the first connection.

    enum Step: Equatable { case wait, send }

    private(set) var pending = false
    private var linkedAt: Date?

    mutating func begin() {
        pending = true
        linkedAt = nil
    }
    mutating func end() {
        pending = false
        linkedAt = nil
    }
    // Without a connection nobody could receive it, and reading the clipboard
    // may ask the user for permission. So it is not read before there is one.
    mutating func step(linked: Bool, now: Date = Date()) -> Step {
        guard pending, linked else {
            linkedAt = nil
            return .wait
        }
        guard let linkedAt else {
            self.linkedAt = now
            return .wait
        }
        return now.timeIntervalSince(linkedAt) >= Self.patience ? .send : .wait
    }
}

// MARK: - The keyboard

enum ClipChunks {
    // Apps drop or garble very long insertions, so a long text goes in piece by
    // piece. Characters are never torn apart.
    static let size = 1500

    static func next(of text: Substring, limit: Int = size) -> Substring {
        var end = text.startIndex, units = 0
        while end < text.endIndex {
            let following = text.index(after: end)
            let length = text[end..<following].utf16.count
            if units > 0, units + length > limit { break }
            units += length
            end = following
        }
        return text[..<end]
    }
}

// MARK: - The account's device list

// Keeps the public key of this phone in the account's list, so that the user's
// other devices recognize it. Same rules as KeepClipEntry() on the desktop.
struct ClipEntryKeeper {
    struct Identity: Equatable {
        var publicKey = "", entryKey = "", entryHost = "", name = ""
    }
    struct Entry: Equatable {
        var deviceKey = "", identityKey = ""
    }
    struct Plan: Equatable {
        var register = false
        var remove: String?
    }
    static let pause: TimeInterval = 300

    private(set) var identity: Identity?
    // The next list is worth asking for at once.
    private(set) var lookAgain = false
    private var old: String?
    private var next = Date.distantPast
    private var missing = 0  // Lists in a row without the key.

    // Nil switches the sync off.
    mutating func use(_ identity: Identity?) {
        guard identity != self.identity else { return }
        if identity == nil { old = self.identity?.entryKey } else { old = nil }
        self.identity = identity
        next = .distantPast
        missing = 0
    }
    // Called with every list from the server.
    mutating func plan(for entries: [Entry], now: Date = Date()) -> Plan {
        var plan = Plan()
        if let old {
            if entries.contains(where: { $0.deviceKey == old }) { plan.remove = old }
            self.old = nil
        }
        lookAgain = false
        guard let identity else { return plan }
        let listed = entries.contains {
            $0.identityKey == identity.publicKey || $0.deviceKey == identity.entryKey
        }
        missing = listed ? 0 : missing + 1
        // One list may be incomplete, or older than the last registration.
        plan.register = missing >= 2 && now >= next
        if plan.register { next = now.addingTimeInterval(Self.pause) }
        lookAgain = missing == 1 || plan.register
        return plan
    }
    // An entry like the one below, of any device. It is not a computer to connect to.
    static func isPlaceholder(_ deviceKey: String) -> Bool { deviceKey.hasPrefix("clip1-") }
    static func registration(of identity: Identity) -> [String: Any] {
        ["device_key": identity.entryKey, "identity_key": identity.publicKey,
         "peer_id": "000000000", "signal_host": identity.entryHost, "signal_port": 9099,
         "device_name": identity.name, "platform": "clip", "can_host": false]
    }
}

// MARK: - Texts

// Texts from the shared catalog count their values as {0}.
func clipText(_ key: String, _ value: String? = nil) -> String {
    let text = NSLocalizedString(key, comment: "")
    return value.map { text.replacingOccurrences(of: "{0}", with: $0) } ?? text
}

extension ClipRecord {
    var title: String {
        switch kind {
        case .text: return previewText
        case .image:
            return clipText("图片") + (width > 0 ? " \(width)×\(height)" : "")
        case .files:
            return names.count == 1 ? names[0] : clipText("{0} 个文件", String(max(count, names.count)))
        }
    }
    var detail: String {
        if state == .failed {
            return clipText(noSpace ? "磁盘空间不足" : "接收失败，对方可能已离线或文件已改动")
        }
        let bytes = ByteCountFormatter.string(fromByteCount: Int64(clamping: size), countStyle: .file)
        if state == .receiving {
            return clipText("正在接收 {0}", "\(Int(progress * 100))%") + (kind == .text ? "" : " · " + bytes)
        }
        var parts = [clipText("来自 {0}", device.isEmpty ? "YunDesk" : device)]
        if durationMs > 0 {
            parts.append(String(format: "%d:%02d", Int(durationMs / 60000), Int(durationMs / 1000 % 60)))
        }
        if kind != .text { parts.append(bytes) }
        return parts.joined(separator: " · ")
    }
}

import CryptoKit
import Foundation

// The controller of the app with its real engine, connected over TLS to a
// computer in another process (clip_peer). Only the clipboard and the Keychain
// are stand-ins. Run by clipsync_test.py.

func check(_ condition: @autoclosure () -> Bool, _ message: String, line: UInt = #line) {
    if !condition() {
        FileHandle.standardError.write(Data("line \(line): \(message)\n".utf8))
        exit(1)
    }
}
@MainActor func wait(_ message: String, _ seconds: TimeInterval = 10, line: UInt = #line, until condition: () -> Bool) {
    let end = Date().addingTimeInterval(seconds)
    while !condition() {
        check(Date() < end, "timed out: " + message, line: line)
        RunLoop.main.run(until: Date().addingTimeInterval(0.02))
    }
}
@MainActor func pass(_ seconds: TimeInterval) { RunLoop.main.run(until: Date().addingTimeInterval(seconds)) }
// Below the ports that systems hand out to outgoing connections.
func freePort() -> Int { Int.random(in: 20000...30000) }
func hash(_ data: Data) -> String { SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined() }

final class FakePasteboard: ClipPasteboard {
    private(set) var changeCount = 41
    private(set) var types: [String] = []
    private(set) var itemCount = 0
    private(set) var reads = 0, writes = 0
    var text: String?, picture: Data?, files: [URL] = []
    var refuses = false

    func copy(text: String) { set(["public.utf8-plain-text"], text: text) }
    func copy(picture: Data) { set(["public.png"], picture: picture) }
    func copy(files: [URL]) { set(["public.mpeg-4"], files: files) }
    private func set(_ types: [String], text: String? = nil, picture: Data? = nil, files: [URL] = []) {
        changeCount += 1
        self.types = types
        self.text = text
        self.picture = picture
        self.files = files
        itemCount = max(1, files.count)
    }
    func readText() -> String? { reads += 1; return text }
    func readPicture(type: String) -> Data? { reads += 1; return picture }
    func readFiles(into folder: URL, completion: @escaping ([URL]) -> Void) {
        reads += 1
        completion(files)
    }
    func write(text: String) {
        guard !refuses else { return }
        writes += 1
        copy(text: text)
    }
    func write(picture: Data, type: String) {
        guard !refuses else { return }
        writes += 1
        copy(picture: picture)
    }
}

final class Computer {
    private let process = Process(), input = Pipe(), output = Pipe()
    private var buffer = Data()
    private(set) var lines: [String] = []

    init(_ path: String, port: Int, folder: URL) throws {
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = [String(port), folder.path]
        process.standardInput = input
        process.standardOutput = output
        output.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let data = handle.availableData
            DispatchQueue.main.async { self?.take(data) }
        }
        try process.run()
    }
    private func take(_ data: Data) {
        buffer.append(data)
        while let end = buffer.firstIndex(of: 10) {
            lines.append(String(decoding: buffer[buffer.startIndex..<end], as: UTF8.self))
            buffer = Data(buffer[(end + 1)...])
        }
    }
    func say(_ line: String) { input.fileHandleForWriting.write(Data((line + "\n").utf8)) }
    func has(_ prefix: String) -> Bool { lines.contains { $0.hasPrefix(prefix) } }
    func count(_ prefix: String) -> Int { lines.filter { $0.hasPrefix(prefix) }.count }
    func value(_ prefix: String) -> String? {
        lines.last { $0.hasPrefix(prefix) }.map { String($0.dropFirst(prefix.count)) }
    }
    func quit() {
        say("quit")
        process.waitUntilExit()
    }
}

@main enum FlowTests {
    static func main() throws {
        try MainActor.assumeIsolated { try run() }
    }

    @MainActor static func run() throws {
        let place = URL(fileURLWithPath: CommandLine.arguments[2]).appendingPathComponent("flow-" + UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: place) }
        let port = freePort()
        let mac = try Computer(CommandLine.arguments[1], port: port, folder: place.appendingPathComponent("mac"))
        let board = FakePasteboard()
        let store = ClipSyncStore(root: place.appendingPathComponent("phone"), shared: true).prepared()
        board.copy(text: "from before")

        let phone = ClipSyncController(pasteboard: board, store: store)
        phone.listensOnPort = UInt(port + 1000)
        phone.discovers = false
        phone.activate()
        pass(0.1)
        check(!phone.running, "off until the user turns it on")
        phone.setEnabled(true)
        check(!phone.running, "not without consent to use the network")
        phone.setAllowed(true)
        check(phone.running, "running")

        // Pairing by address, as over a VPN. Both users compare the digits.
        mac.say("pair")
        phone.setPairing(open: true)
        wait("pairing opens") { phone.pairing?.open == true && mac.has("pairing 1") }
        check(!phone.addAddress("not an address!"), "no address")
        check(ClipSyncBridge.endpoints(forAddress: "10.0.0.2:99") == ["10.0.0.2:99"], "one port")
        let usual = ClipSyncBridge.endpoints(forAddress: " fe80::1%en0 ")
        check(usual.count == 10 && usual.first == "[fe80::1%en0]:52910" && usual.last == "[fe80::1%en0]:52919", "usual ports")
        check(ClipSyncBridge.endpoints(forAddress: "10.0.0.2:52910").count == 1, "the usual port, but only that")
        check(phone.addAddress(" 127.0.0.1:\(port) "), "address")
        wait("digits") { phone.pairing?.digits.count == 6 && mac.has("pairing 1 \(phone.pairing!.digits)") }
        check(phone.pairing?.peerName == "Test Mac" && phone.linkedDevices.isEmpty, "nothing before both have agreed")
        phone.confirmPairing(same: true)
        mac.say("same")
        wait("link") { phone.linkedDevices.count == 1 }
        check(phone.status == .linked(1), "status")
        check(phone.linkedDevices[0].paired && phone.linkedDevices[0].platform == "macos", "paired")
        pass(0.5)
        check(!mac.has("text") && board.reads == 0, "what was there before stays here")

        // Both ways, without an echo.
        board.copy(text: "from the phone")
        wait("text on the computer") { mac.has("text text/plain from the phone") }
        mac.say("text from the computer")
        wait("text on the phone") { board.text == "from the computer" }
        check(phone.records.first?.title == "from the computer" && phone.records.first?.device == "Test Mac", "listed")
        check(phone.isOwnWrite(board.changeCount), "not the user's copy")
        pass(1.2)
        check(mac.count("text ") == 1 && board.reads == 1, "nothing comes back")

        // Away and back: the latest copy is there at once.
        phone.deactivate()
        phone.suspend()
        wait("asleep") { mac.lines.last { $0.hasPrefix("devices") } == "devices ios:3" }
        mac.say("text while away")
        pass(0.3)
        check(board.text != "while away", "asleep")
        phone.activate()
        wait("what was missed") { board.text == "while away" }

        // Copied in another app meanwhile.
        phone.deactivate()
        phone.suspend()
        board.copy(text: "copied elsewhere")
        phone.activate()
        check(board.reads == 1, "not read before there is somebody to send it to")
        wait("copy from another app") { mac.has("text text/plain copied elsewhere") }

        // Both sides have something new. iOS does not say when, so ask.
        func bothCopy(_ mine: String, _ theirs: String) {
            phone.deactivate()
            phone.suspend()
            wait("asleep") { mac.lines.last { $0.hasPrefix("devices") } == "devices ios:3" }
            board.copy(text: mine)
            mac.say("text " + theirs)
            pass(0.2)
            phone.activate()
            wait("conflict") { phone.conflict != nil }
            pass(1.2)
        }
        var reads = board.reads
        bothCopy("mine 1", "theirs 1")
        check(board.text == "mine 1" && board.reads == reads && !mac.has("text text/plain mine 1"), "nobody is overruled")
        phone.resolveConflict(useReceived: true)
        check(board.text == "theirs 1" && phone.conflict == nil, "theirs")
        pass(0.8)
        check(!mac.has("text text/plain theirs 1"), "nothing comes back")
        reads = board.reads
        bothCopy("mine 2", "theirs 2")
        phone.resolveConflict(useReceived: false)
        wait("mine") { mac.has("text text/plain mine 2") }
        check(board.text == "mine 2" && board.reads == reads + 1, "stays")

        // Pictures keep their bytes.
        let picture = Data(base64Encoded: "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==")!
        board.copy(picture: picture)
        wait("picture on the computer") { mac.has("image image/png " + hash(picture)) }
        let other = place.appendingPathComponent("other.png")
        try (picture + Data("trailer".utf8)).write(to: other)
        mac.say("image " + other.path)
        wait("picture on the phone") { board.picture == picture + Data("trailer".utf8) }
        check(phone.records.first?.kind == .image && phone.records.first?.state == .ready, "listed")

        // Files wait for a tap and stay in the list.
        var movie = Data(count: 6_000_000)
        for index in stride(from: 0, to: movie.count, by: 997) { movie[index] = UInt8(truncatingIfNeeded: index / 997) }
        let source = place.appendingPathComponent("clip.mp4")
        try movie.write(to: source)
        let writes = board.writes
        mac.say("files " + source.path)
        wait("offer") { phone.records.first?.names == ["clip.mp4"] }
        pass(0.4)
        let offered = phone.records[0]
        check(offered.state == .waiting && phone.files(of: offered).isEmpty, "only offered")
        phone.fetch(offered.id)
        wait("download") { phone.records.first?.state == .ready }
        check((try? Data(contentsOf: phone.files(of: phone.records[0])[0])) == movie, "same contents")
        check(board.writes == writes, "the clipboard is left alone")
        board.copy(files: [source])
        wait("file on the computer") { mac.has("file clip.mp4 " + hash(movie)) }
        wait("finished") { !phone.isBusy && phone.notice == .sent && phone.sendingProgress == nil }
        check(!phone.files(of: phone.records[0]).isEmpty, "still there after the next copy")

        // The clipboard is out of reach.
        board.refuses = true
        mac.say("text refused at first")
        wait("arrival") { phone.records.first?.title == "refused at first" && phone.records.first?.state == .ready }
        phone.deactivate()
        phone.suspend()
        board.refuses = false
        phone.activate()
        check(board.text == "refused at first", "written as soon as possible")

        // Paused.
        phone.pause(for: 3600)
        wait("pause") { phone.linkedDevices.isEmpty }
        check(phone.status == .paused, "paused")
        board.copy(text: "during the pause")
        pass(0.8)
        phone.resume()
        wait("resumed") { phone.linkedDevices.count == 1 }
        pass(1.2)
        check(!mac.has("text text/plain during the pause"), "stays here")

        // An extension needs the connection.
        store.takeLease(for: "share", until: Date().addingTimeInterval(8))
        wait("step back") { phone.linkedDevices.isEmpty }
        store.endLease(of: "share")
        wait("return") { phone.linkedDevices.count == 1 }

        // The same while the app is kept alive in the background.
        phone.deactivate()
        phone.wake()
        mac.say("text heard in the background")
        wait("background") { phone.records.first?.title == "heard in the background" }
        reads = board.reads
        board.copy(text: "copied in another app")
        store.takeLease(for: "keyboard", until: Date().addingTimeInterval(8))
        wait("step back in the background") { phone.linkedDevices.isEmpty }
        store.endLease(of: "keyboard")
        wait("return in the background") { phone.linkedDevices.count == 1 }
        check(board.reads == reads, "the clipboard is read on screen only")
        phone.activate()
        wait("sent once on screen") { mac.has("text text/plain copied in another app") }

        // Signed in to the same account: no pairing any more.
        let key = mac.value("key ") ?? { mac.say("key"); wait("key") { mac.has("key ") }; return mac.value("key ")! }()
        let mine = ClipSyncBridge.publicKey(creating: false)!
        let entry = ClipAccountEntry(deviceKey: "mac-1", identityKey: key, name: "Office Mac", platform: "macos")
        check(ClipSyncBridge.publicKey(ofEntry: entry) == key, "key of an entry")
        let me = ClipAccountEntry(deviceKey: ClipSyncBridge.entryKey(forPublicKey: mine), identityKey: "", name: "iPhone", platform: "clip")
        check(ClipSyncBridge.publicKey(ofEntry: me) == mine && ClipEntryKeeper.isPlaceholder(me.deviceKey) && me.deviceKey.hasPrefix("clip1-ios-") && me.deviceKey.utf8.count <= 64, "key in a placeholder")
        mac.say("own " + mine)
        phone.setAccount([entry, me])
        wait("own device") { phone.devices.count == 1 && !phone.devices[0].paired && phone.devices[0].name == "Office Mac" }
        wait("linked as such") { phone.linkedDevices.count == 1 }
        phone.setAccount(nil)
        wait("signed out") { phone.devices.isEmpty }
        phone.setAccount([entry, me])
        wait("signed in again") { phone.linkedDevices.count == 1 }

        // Switched off: nothing is kept.
        phone.setEnabled(false)
        check(!phone.running && phone.records.isEmpty && store.loadRecords().isEmpty, "off")
        check(store.loadDevices()?.contains(key) == true, "devices are remembered")
        phone.setAccount(nil)
        check(store.loadDevices()?.contains(key) == false, "but not those of an account after signing out")
        mac.quit()

        try old(place, board)
        try endedBySystem(place, board)
        reasons(place, board)
        print("flow tests passed")
    }

    // iOS ends apps in the background. The next start neither misses nor repeats.
    @MainActor static func endedBySystem(_ place: URL, _ board: FakePasteboard) throws {
        let port = freePort()
        let mac = try Computer(CommandLine.arguments[1], port: port, folder: place.appendingPathComponent("mac3"))
        let store = ClipSyncStore(root: place.appendingPathComponent("phone3"), shared: true).prepared()
        mac.say("key")
        wait("key") { mac.has("key ") }
        mac.say("own " + ClipSyncBridge.publicKey(creating: false)!)
        func open() -> ClipSyncController {
            let phone = ClipSyncController(pasteboard: board, store: store)
            phone.listensOnPort = UInt(port + 1000)
            phone.discovers = false
            phone.setAllowed(true)
            phone.activate()
            return phone
        }
        var phone = open()
        phone.setEnabled(true)
        _ = phone.addAddress("127.0.0.1:\(port)")
        phone.setAccount([ClipAccountEntry(deviceKey: "m", identityKey: mac.value("key ")!, name: "Mac", platform: "macos")])
        wait("link") { phone.linkedDevices.count == 1 }
        mac.say("text before it ended")
        wait("text") { board.text == "before it ended" }

        func end() {
            phone.deactivate()
            phone.suspend()
            wait("asleep") { mac.lines.last { $0.hasPrefix("devices") } == "devices ios:3" }
        }
        end()
        var writes = board.writes
        phone = open()
        wait("link after a restart") { phone.linkedDevices.count == 1 }
        pass(1.2)
        check(board.writes == writes && !mac.has("text ") && phone.records.count == 1, "nothing is repeated")

        // Another process of this phone was told first and did nothing with it.
        end()
        mac.say("text told to the share sheet")
        let configuration = ClipSyncConfiguration(options: store.loadOptions(), store: store, deviceName: "iPhone")
        configuration.receives = false
        configuration.listens = false
        configuration.discovers = false
        let sheet = Silent()
        let link = ClipSyncBridge(configuration: configuration, createIdentity: false, saveDevices: nil, delegate: sheet)!
        link.addAddress("127.0.0.1:\(port)")
        wait("share sheet") { sheet.linked }
        pass(0.4)
        link.stop()
        writes = board.writes
        phone = open()
        wait("told again") { board.text == "told to the share sheet" }
        check(board.writes == writes + 1, "once")
        phone.setEnabled(false)
        mac.quit()
    }
    final class Silent: NSObject, ClipSyncBridgeDelegate {
        var linked = false
        func clipBridge(_ bridge: ClipSyncBridge, devices: [ClipDevice]) { linked = devices.contains { $0.state == .linked } }
        func clipBridge(_ bridge: ClipSyncBridge, apply item: ClipItem, text: String?, image: Data?, files: [URL]?) { check(false, "only sends") }
        func clipBridge(_ bridge: ClipSyncBridge, received item: ClipItem, text: String?, image: Data?, files: [URL]?) {}
        func clipBridge(_ bridge: ClipSyncBridge, arrived item: ClipItem, from device: String, fetching: Bool) { check(false, "only sends") }
        func clipBridge(_ bridge: ClipSyncBridge, transfer: ClipTransfer) {}
        func clipBridge(_ bridge: ClipSyncBridge, delivery: ClipDelivery) {}
        func clipBridge(_ bridge: ClipSyncBridge, pairing: ClipPairing) {}
        func clipBridge(_ bridge: ClipSyncBridge, joined device: String) {}
        func clipBridge(_ bridge: ClipSyncBridge, keyChanged device: String) {}
        func clipBridge(_ bridge: ClipSyncBridge, skipped count: UInt) {}
        func clipBridge(_ bridge: ClipSyncBridge, networkBlocked blocked: Bool) {}
    }

    // Why no other device is there.
    @MainActor static func reasons(_ place: URL, _ board: FakePasteboard) {
        let store = ClipSyncStore(root: place.appendingPathComponent("phone4"), shared: true).prepared()
        var later: TimeInterval = 0
        let phone = ClipSyncController(pasteboard: board, store: store, now: { Date().addingTimeInterval(later) })
        phone.discovers = false
        phone.setAllowed(true)
        phone.activate()
        phone.setEnabled(true)
        let other = ClipAccountEntry(deviceKey: "saved-1", identityKey: "", name: "PC", platform: "windows")
        phone.setAccount([other])
        phone.tick()
        check(phone.status == .alone, "the list may still change")
        later = 121
        phone.setAccount([other])
        phone.tick()
        check(phone.status == .unlisted, "the account service does not know the key")
        let engine = ClipSyncBridge(configuration: ClipSyncConfiguration(options: ClipSyncOptions(), store: store, deviceName: ""),
                                    createIdentity: false, saveDevices: nil, delegate: Silent())!
        phone.clipBridge(engine, networkBlocked: true)
        check(phone.status == .blocked, "no permission comes first")
        phone.clipBridge(engine, networkBlocked: false)
        engine.stop()
        let key = ClipSyncBridge.publicKey(creating: false)!
        phone.setAccount([other, ClipAccountEntry(deviceKey: ClipSyncBridge.entryKey(forPublicKey: key), identityKey: "", name: "", platform: "clip")])
        phone.tick()
        check(phone.status == .alone, "listed")
        phone.setEnabled(false)
    }

    // An older copy is shown, and fetched when somebody asks for it.
    @MainActor static func old(_ place: URL, _ board: FakePasteboard) throws {
        let port = freePort()
        let mac = try Computer(CommandLine.arguments[1], port: port, folder: place.appendingPathComponent("mac2"))
        let store = ClipSyncStore(root: place.appendingPathComponent("phone2"), shared: true).prepared()
        // Switched on long ago, and nothing was copied here since.
        var options = ClipSyncOptions()
        options.enabled = true
        try store.save(options)
        var watcher = ClipWatcher()
        watcher.settle(count: board.changeCount, stamp: ClipWatcher.milliseconds(Date().addingTimeInterval(-3600)))
        store.save(watcher)
        let phone = ClipSyncController(pasteboard: board, store: store)
        phone.listensOnPort = UInt(port + 1000)
        phone.discovers = false
        phone.setAllowed(true)
        _ = phone.addAddress("127.0.0.1:\(port)")
        mac.say("key")
        wait("key") { mac.has("key ") }
        mac.say("old copied before lunch")
        mac.say("own " + ClipSyncBridge.publicKey(creating: true)!)
        phone.setAccount([ClipAccountEntry(deviceKey: "m", identityKey: mac.value("key ")!, name: "Mac", platform: "macos")])
        phone.activate()
        wait("offer") { phone.records.first?.title == "copied before lunch" }
        pass(0.5)
        check(phone.records[0].state == .waiting && board.text != "copied before lunch", "shown only")
        phone.fetch(phone.records[0].id)
        wait("on the clipboard") { board.text == "copied before lunch" }
        pass(1.2)
        check(!mac.has("text "), "nothing comes back")
        phone.setEnabled(false)
        mac.quit()
    }
}

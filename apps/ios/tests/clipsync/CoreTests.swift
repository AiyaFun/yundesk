import Foundation

// Rules without a network. Run by clipsync_test.py.

func check(_ condition: @autoclosure () -> Bool, _ message: String, line: UInt = #line) {
    if !condition() {
        FileHandle.standardError.write(Data("line \(line): \(message)\n".utf8))
        exit(1)
    }
}

@main enum CoreTests {
    static func main() throws {
        try options()
        choices()
        watching()
        waiting()
        chunks()
        keeping()
        try storing()
        print("core tests passed")
    }

    static func options() throws {
        let decoder = JSONDecoder()
        let old = try decoder.decode(ClipSyncOptions.self, from: Data(#"{"enabled":true}"#.utf8))
        check(old.enabled && old.text && old.previews && !old.keepAlive, "added settings keep their defaults")
        let broken = try decoder.decode(ClipSyncOptions.self, from: Data(#"{"enabled":"yes","text":3,"pausedUntil":"x"}"#.utf8))
        check(!broken.enabled && broken.text && broken.pausedUntil == nil, "a damaged setting switches nothing on")
        var options = ClipSyncOptions()
        options.pausedUntil = 100
        check(options.isPaused(at: Date(timeIntervalSince1970: 99)), "paused before the end")
        check(!options.isPaused(at: Date(timeIntervalSince1970: 101)), "over after the end")
        options.pausedUntil = ClipSyncOptions.forever
        let again = try decoder.decode(ClipSyncOptions.self, from: JSONEncoder().encode(options))
        check(again == options && again.isPaused(), "a pause without an end survives")
    }

    static func choices() {
        func choose(_ types: [String], _ items: Int = 1) -> ClipTypes.Choice { ClipTypes.choose(types: types, items: items) }
        check(choose([]) == .nothing, "empty")
        check(choose(["public.utf8-plain-text"]) == .text, "text")
        check(choose(["public.url", "public.utf8-plain-text"]) == .text, "link")
        check(choose(["public.jpeg"]) == .picture, "photo")
        check(choose(["public.png", "public.utf8-plain-text"]) == .picture, "picture with a caption")
        check(choose(["public.utf8-plain-text", "public.png"]) == .text, "text with a picture of it")
        check(choose(["com.apple.flat-rtfd", "public.html", "public.png", "public.utf8-plain-text"]) == .text, "web page")
        check(choose(["com.apple.quicktime-movie"]) == .files && choose(["public.mpeg-4"]) == .files, "video")
        check(choose(["public.heic", "com.apple.quicktime-movie"]) == .picture, "live photo")
        check(choose(["com.adobe.pdf"]) == .files, "document")
        check(choose(["com.adobe.pdf", "public.utf8-plain-text"]) == .text, "text with a page of it")
        check(choose(["public.file-url", "public.utf8-plain-text"]) == .files, "file with its name")
        check(choose(["public.jpeg"], 3) == .files, "several photos")
        check(choose(["public.utf8-plain-text"], 3) == .text, "several texts")
        check(choose(["org.nspasteboard.ConcealedType", "public.utf8-plain-text"]) == .secret, "password")
        check(choose(["dyn.ah62d4rv4gu8y", "some.unknown.type"]) == .nothing, "private data")

        check(ClipTypes.picture(in: ["public.heic", "public.jpeg"])?.mime == "image/jpeg", "a common format wins")
        check(ClipTypes.picture(in: ["public.jpeg", "public.png"])?.type == "public.jpeg", "the original comes first")
        check(ClipTypes.picture(in: ["public.heic"])?.mime == "image/heic", "nothing is converted")
        check(ClipTypes.picture(in: ["com.apple.uikit.image"]) == nil, "no bytes to pass on")
        check(ClipTypes.pasteboardType(mime: "image/png", data: Data()) == "public.png", "by format")
        check(ClipTypes.pasteboardType(mime: "", data: Data([0xFF, 0xD8, 0xFF, 0xE0])) == "public.jpeg", "by contents")
        check(ClipTypes.fileExtension(ofPasteboardType: "public.jpeg") == "jpeg", "extension")
    }

    static func watching() {
        var watcher = ClipWatcher()
        let start = Date(timeIntervalSince1970: 1000)
        check(watcher.look(count: 5, watching: true) == .none, "what was there before stays")
        check(watcher.baseline(count: 5, now: start) == 1_000_000, "and is as old as the start")
        watcher.settle(count: 5, stamp: 900_000, now: start)
        check(watcher.look(count: 5, watching: false) == .none, "nothing new")
        check(watcher.baseline(count: 5, now: start.addingTimeInterval(500)) == 901_000, "age of the contents")
        check(watcher.look(count: 6, watching: true) == .copied, "copied in front of the app")
        check(watcher.look(count: 6, watching: false) == .copiedSometime, "copied somewhere else")
        watcher.confirm(count: 5, now: start.addingTimeInterval(60))
        watcher.confirm(count: 6, now: start.addingTimeInterval(90))
        check(watcher.baseline(count: 6, now: start.addingTimeInterval(500)) == 1_060_000,
              "not older than the last look at the previous contents")
        // The count starts again with the phone.
        check(watcher.look(count: 1, watching: false) == .copiedSometime, "restart of the phone")
    }

    static func waiting() {
        var arrival = ClipArrival()
        let t = Date(timeIntervalSince1970: 0)
        check(arrival.step(linked: true, now: t) == .wait, "nothing to send")
        arrival.begin()
        check(arrival.step(linked: false, now: t.addingTimeInterval(60)) == .wait, "nobody to send it to")
        check(arrival.step(linked: true, now: t.addingTimeInterval(61)) == .wait, "the computer speaks first")
        check(arrival.step(linked: true, now: t.addingTimeInterval(61.5)) == .wait, "still")
        check(arrival.step(linked: false, now: t.addingTimeInterval(61.7)) == .wait, "gone again")
        check(arrival.step(linked: true, now: t.addingTimeInterval(62.5)) == .wait, "starts over")
        check(arrival.step(linked: true, now: t.addingTimeInterval(63.5)) == .send, "it had nothing")
        arrival.end()
        check(arrival.step(linked: true, now: t.addingTimeInterval(70)) == .wait, "once")
    }

    static func chunks() {
        let family = "👨‍👩‍👧‍👦"
        let text = String(repeating: "汉字 and " + family + "\r\n", count: 900)
        var rest = Substring(text), joined = "", pieces = 0
        while !rest.isEmpty {
            let piece = ClipChunks.next(of: rest)
            check(!piece.isEmpty && piece.utf16.count <= ClipChunks.size, "size of a piece")
            joined += piece
            rest = rest[piece.endIndex...]
            pieces += 1
        }
        check(joined == text && pieces > 5, "nothing is lost")
        check(ClipChunks.next(of: Substring(family), limit: 2) == Substring(family), "a character stays whole")
        check(ClipChunks.next(of: "") == "", "empty")
    }

    static func keeping() {
        var keeper = ClipEntryKeeper()
        let me = ClipEntryKeeper.Identity(publicKey: "k", entryKey: "clip1-ios-k", entryHost: "h.invalid", name: "iPhone")
        let t = Date(timeIntervalSince1970: 0)
        let mac = ClipEntryKeeper.Entry(deviceKey: "mac", identityKey: "m")
        check(keeper.plan(for: [mac], now: t) == .init(), "switched off")
        keeper.use(me)
        check(!keeper.plan(for: [mac], now: t).register && keeper.lookAgain, "one list may be incomplete")
        check(keeper.plan(for: [mac], now: t.addingTimeInterval(3)).register && keeper.lookAgain, "missing twice")
        check(!keeper.plan(for: [mac], now: t.addingTimeInterval(25)).register && !keeper.lookAgain, "not with every list")
        check(keeper.plan(for: [mac], now: t.addingTimeInterval(304)).register, "again after a while")
        check(!keeper.plan(for: [mac, .init(deviceKey: "clip1-ios-k")], now: t.addingTimeInterval(700)).register, "listed by name")
        check(!keeper.plan(for: [.init(deviceKey: "x", identityKey: "k")], now: t.addingTimeInterval(1100)).register, "listed by key")
        check(!keeper.plan(for: [mac], now: t.addingTimeInterval(1500)).register, "counts anew after it was listed")
        keeper.use(nil)
        check(keeper.plan(for: [mac, .init(deviceKey: "clip1-ios-k")], now: t).remove == "clip1-ios-k", "taken off the list")
        check(keeper.plan(for: [mac, .init(deviceKey: "clip1-ios-k")], now: t).remove == nil, "once")
        keeper.use(me)
        keeper.use(nil)
        keeper.use(me)
        check(keeper.plan(for: [.init(deviceKey: "clip1-ios-k")], now: t) == .init(), "switched on again in time")
        let body = ClipEntryKeeper.registration(of: me)
        check(body["can_host"] as? Bool == false && body["peer_id"] as? String == "000000000" &&
              body["identity_key"] as? String == "k" && body["platform"] as? String == "clip" &&
              body["signal_port"] as? Int == 9099, "placeholder")
        check(ClipEntryKeeper.isPlaceholder("clip1-windows-abc") && !ClipEntryKeeper.isPlaceholder("saved-123456789@h:1"),
              "nothing to connect to")
    }

    static func storing() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("clip-core-" + UUID().uuidString)
        let place = ProcessInfo.processInfo.environment["TMPDIR"].map { URL(fileURLWithPath: $0).appendingPathComponent(root.lastPathComponent) } ?? root
        defer { try? FileManager.default.removeItem(at: place) }
        let store = ClipSyncStore(root: place, shared: true).prepared()
        check(!store.loadOptions().enabled && store.loadRecords().isEmpty && store.loadDevices() == nil, "empty")
        var options = ClipSyncOptions()
        options.enabled = true
        try store.save(options)
        check(store.loadOptions() == options, "options")

        let now = Date()
        var text = ClipRecord(id: "t", kind: .text, device: "Mac", arrived: now)
        text.contents = [try store.save(Data("你好".utf8), for: "t", extension: "txt")]
        text.state = .ready
        let inbox = store.inbox.appendingPathComponent("f/files", isDirectory: true)
        try FileManager.default.createDirectory(at: inbox, withIntermediateDirectories: true)
        try Data("movie".utf8).write(to: inbox.appendingPathComponent("a.mov"))
        var file = ClipRecord(id: "f", kind: .files, device: "Mac", arrived: now, names: ["a.mov"])
        file.contents = try store.adopt([inbox.appendingPathComponent("a.mov")], for: "f")
        file.state = .ready
        var running = ClipRecord(id: "r", kind: .files, device: "Mac", arrived: now)
        running.state = .receiving
        let stale = ClipRecord(id: "s", kind: .text, device: "Mac", arrived: now.addingTimeInterval(-25 * 3600))
        try store.save([text, file, running, stale])
        _ = try store.save(Data(), for: "orphan", extension: "png")

        let loaded = store.loadRecords()
        check(loaded.map(\.id) == ["t", "f", "r"], "yesterday's copies are gone")
        check(loaded[2].state == .failed, "nothing is on its way after a restart")
        check(store.text(of: loaded[0]) == "你好" && store.files(of: loaded[1]).first?.lastPathComponent == "a.mov", "contents")
        check(loaded[1].isVideo && !loaded[1].isPicture, "video")
        store.removeUnused(keeping: loaded)
        check(!FileManager.default.fileExists(atPath: store.items.appendingPathComponent("orphan.png").path), "leftovers")
        check(!store.files(of: loaded[1]).isEmpty && !store.files(of: loaded[0]).isEmpty, "the rest stays")

        store.takeLease(for: "share", until: now.addingTimeInterval(5))
        check(store.lease(at: now)?.owner == "share", "taken")
        store.endLease(of: "keyboard")
        check(store.lease(at: now) != nil && store.lease(at: now.addingTimeInterval(6)) == nil, "until it ends")
        check(store.lease(at: now.addingTimeInterval(-3600)) == nil, "a clock that was set back")
        store.endLease(of: "share")
        check(store.lease(at: now) == nil, "given back")
        store.removeContents()
        check(store.loadRecords().isEmpty && store.loadOptions().enabled, "contents go, settings stay")
        let names = try FileManager.default.contentsOfDirectory(atPath: place.path)
        check(!names.contains { $0.contains(".json.") }, "no partial files: \(names)")
    }
}

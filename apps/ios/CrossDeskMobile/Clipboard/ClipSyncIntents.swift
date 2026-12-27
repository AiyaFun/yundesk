import AppIntents
import Foundation

enum ClipIntentError: Error, CustomLocalizedStringResourceConvertible {
    case off, paused, notFound, nothing, files

    var localizedStringResource: LocalizedStringResource {
        switch self {
        case .off: return "请先在 YunDesk 的设置里开启“在我的设备之间共用剪贴板”。"
        case .paused: return "剪贴板同步已暂停，请在 YunDesk 里继续。"
        case .notFound: return "没有找到电脑。请确认电脑上开着 YunDesk，并且在同一局域网。"
        case .nothing: return "电脑上没有新复制的内容。"
        case .files: return "电脑上复制的是文件，请在 YunDesk 里下载。"
        }
    }
}

@MainActor
private func connected(_ clipboard: ClipSyncController) async throws {
    // A shortcut may start the app without its window.
    ClipSyncApp.shared.setAllowed(PrivacyPreferences().hasNetworkConsent)
    guard clipboard.options.enabled else { throw ClipIntentError.off }
    guard !clipboard.options.isPaused() else { throw ClipIntentError.paused }
    clipboard.wake()
    guard await clipboard.waitUntilLinked() else { throw ClipIntentError.notFound }
}

struct SendClipboardIntent: AppIntent {
    static let title: LocalizedStringResource = "发送剪贴板到电脑"
    static let description = IntentDescription("把剪贴板发到你的电脑，在电脑上直接粘贴。也可以指定要发送的文字或文件。")
    // iOS lets only the app on screen read the clipboard.
    static let openAppWhenRun = true
    @available(iOS 26.0, *)
    static var supportedModes: IntentModes { [.background, .foreground(.dynamic)] }

    @Parameter(title: "文字") var text: String?
    @Parameter(title: "文件") var files: [IntentFile]?

    @MainActor
    func perform() async throws -> some IntentResult & ProvidesDialog {
        let clipboard = ClipSyncController.shared
        let given = !(text ?? "").isEmpty || !(files ?? []).isEmpty
        if !given {
            if #available(iOS 26.0, *), !clipboard.active { try await continueInForeground(alwaysConfirm: false) }
            _ = await clipboard.waitUntil(5) { clipboard.active }
        }
        defer { if !clipboard.active { clipboard.suspend() } }
        try await connected(clipboard)
        if let files, !files.isEmpty {
            clipboard.send(files: try files.map(Self.url))
        } else if let text, !text.isEmpty {
            clipboard.send(text: text)
        } else {
            clipboard.send()
        }
        // The system ends a shortcut after about half a minute.
        let names = await clipboard.waitForDelivery(18)
        guard !names.isEmpty else { return .result(dialog: "已通知电脑，在电脑上粘贴或点“下载”时开始传输。") }
        return .result(dialog: "已发送到 \(names.joined(separator: "、"))")
    }

    private static func url(of file: IntentFile) throws -> URL {
        if let url = file.fileURL { return url }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let url = folder.appendingPathComponent((file.filename as NSString).lastPathComponent)
        try file.data.write(to: url)
        return url
    }
}

struct FetchClipboardIntent: AppIntent {
    static let title: LocalizedStringResource = "取回电脑剪贴板"
    static let description = IntentDescription("把电脑上最近复制的文字或图片放到这台设备的剪贴板。文字同时作为结果返回。")

    @MainActor
    func perform() async throws -> some IntentResult & ReturnsValue<String> & ProvidesDialog {
        let clipboard = ClipSyncController.shared
        defer { if !clipboard.active { clipboard.suspend() } }
        try await connected(clipboard)
        guard var record = await clipboard.latest(18) else { throw ClipIntentError.nothing }
        if record.state != .ready, record.kind != .files {
            // Copied a while ago, so it was only offered.
            clipboard.fetch(record.id)
            _ = await clipboard.waitUntil(8) { clipboard.record(record.id)?.state != .receiving }
            record = clipboard.record(record.id) ?? record
        }
        guard record.kind != .files else { throw ClipIntentError.files }
        guard record.state == .ready else { throw ClipIntentError.notFound }
        let written = clipboard.useReceived(record.id)
        let text = clipboard.store.text(of: record) ?? ""
        return .result(value: text, dialog: written ? "已放到剪贴板，可以直接粘贴了。" : "已收到，打开 YunDesk 后可以粘贴。")
    }
}

struct YunDeskShortcuts: AppShortcutsProvider {
    static var appShortcuts: [AppShortcut] {
        AppShortcut(intent: SendClipboardIntent(),
                    phrases: ["用\(.applicationName)发送剪贴板", "用\(.applicationName)把剪贴板发到电脑"],
                    shortTitle: "发送剪贴板到电脑", systemImageName: "arrow.up.doc.on.clipboard")
        AppShortcut(intent: FetchClipboardIntent(),
                    phrases: ["用\(.applicationName)取回剪贴板", "用\(.applicationName)取回电脑剪贴板"],
                    shortTitle: "取回电脑剪贴板", systemImageName: "arrow.down.doc")
    }
}

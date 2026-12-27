import SwiftUI
import UIKit
import UniformTypeIdentifiers

// "Share to YunDesk": photos, videos, files, texts and links go straight to the
// user's computers. Files are read from where they are, piece by piece.
@objc(ShareViewController)
final class ShareViewController: UIViewController {
    private let model = ShareModel()

    override func viewDidLoad() {
        super.viewDidLoad()
        model.finish = { [weak self] in self?.extensionContext?.completeRequest(returningItems: nil) }
        let host = UIHostingController(rootView: ShareView(model: model))
        addChild(host)
        host.view.frame = view.bounds
        host.view.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        view.addSubview(host.view)
        host.didMove(toParent: self)
        let providers = (extensionContext?.inputItems ?? [])
            .compactMap { $0 as? NSExtensionItem }.flatMap { $0.attachments ?? [] }
        model.start(providers)
    }
    override func viewDidDisappear(_ animated: Bool) {
        super.viewDidDisappear(animated)
        model.stop()
    }
}

@MainActor
final class ShareModel: ObservableObject {
    enum Step: Equatable { case loading, searching, sending, sent, failed(String) }

    @Published private(set) var step = Step.loading
    @Published private(set) var title = ""
    @Published private(set) var large = false
    let link = ClipExtensionLink(receives: false)
    var finish: () -> Void = {}
    private var text: String?
    private var files: [URL] = []
    private var folder: URL?
    private var work: Task<Void, Never>?

    func start(_ providers: [NSItemProvider]) {
        // The engine keeps nothing in memory for files.
        link.start(memory: 16 << 20)
        if let problem = link.problem { return step = .failed(problem.text) }
        work = Task { @MainActor in
            await load(providers)
            guard !Task.isCancelled else { return }
            guard text != nil || !files.isEmpty else {
                step = .failed(NSLocalizedString("读不到要分享的内容", comment: ""))
                return
            }
            await send()
        }
    }
    func stop() {
        work?.cancel()
        link.stop()
        if let folder { try? FileManager.default.removeItem(at: folder) }
    }
    func retry() {
        link.retry()
        work = Task { @MainActor in await send() }
    }

    private func load(_ providers: [NSItemProvider]) async {
        // A page comes as a link, selected words as a text. Anything else is a file.
        func isFile(_ provider: NSItemProvider) -> Bool {
            provider.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier) ||
                ClipTypes.choose(types: provider.registeredTypeIdentifiers, items: 1) != .text
        }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("share-" + UUID().uuidString, isDirectory: true)
        self.folder = folder
        files = await withCheckedContinuation { done in
            ClipFileLoader.load(providers.filter(isFile), into: folder) { done.resume(returning: $0) }
        }
        var parts: [String] = []
        for provider in providers where !isFile(provider) {
            if let part = await Self.text(of: provider), !parts.contains(part) { parts.append(part) }
        }
        if !parts.isEmpty { text = parts.joined(separator: "\n") }
        if let first = files.first {
            title = files.count == 1 ? first.lastPathComponent : clipText("{0} 个文件", String(files.count))
        } else {
            title = String((text ?? "").prefix(200))
        }
    }
    private static func text(of provider: NSItemProvider) async -> String? {
        if provider.canLoadObject(ofClass: URL.self) {
            return await withCheckedContinuation { done in
                _ = provider.loadObject(ofClass: URL.self) { url, _ in done.resume(returning: url?.absoluteString) }
            }
        }
        guard provider.canLoadObject(ofClass: String.self) else { return nil }
        return await withCheckedContinuation { done in
            _ = provider.loadObject(ofClass: String.self) { text, _ in done.resume(returning: text) }
        }
    }

    private func wait(_ seconds: TimeInterval, _ condition: () -> Bool) async -> Bool {
        let end = Date().addingTimeInterval(seconds)
        while !condition() {
            if Task.isCancelled || Date() > end { return false }
            try? await Task.sleep(nanoseconds: 100_000_000)
        }
        return true
    }
    private func send() async {
        step = .searching
        guard await wait(12, { !link.linked.isEmpty || link.problem != nil }), link.problem == nil else {
            if !Task.isCancelled {
                step = .failed(link.problem?.text ?? NSLocalizedString("没有找到电脑。请确认电脑上开着 YunDesk，并且在同一局域网。", comment: ""))
            }
            return
        }
        // Give the other computers a moment as well.
        _ = await wait(1) { link.linked.count == link.devices.filter(\.enabled).count }
        step = .sending
        if !files.isEmpty {
            link.send(files: files)
            // Computers fetch larger ones only when somebody opens them.
            let size = files.reduce(Int64(0)) { $0 + Int64((try? $1.resourceValues(forKeys: [.fileSizeKey]))?.fileSize ?? 0) }
            large = size > 256 << 20
        } else if let text {
            link.send(text: text)
        }
        // A lost connection comes back by itself and goes on where it stopped.
        while !Task.isCancelled {
            let waiting = link.linked.filter { !link.delivered.contains($0.key) }
            if waiting.isEmpty, !link.delivered.isEmpty { break }
            try? await Task.sleep(nanoseconds: 150_000_000)
        }
        guard !Task.isCancelled else { return }
        step = .sent
        try? await Task.sleep(nanoseconds: 900_000_000)
        if !Task.isCancelled { finish() }
    }
}

private struct ShareView: View {
    @ObservedObject var model: ShareModel
    @ObservedObject private var link: ClipExtensionLink

    init(model: ShareModel) {
        self.model = model
        link = model.link
    }

    var body: some View {
        NavigationStack {
            Form {
                if !model.title.isEmpty { Section { Text(model.title).lineLimit(4) } }
                Section {
                    switch model.step {
                    case .loading, .searching:
                        HStack(spacing: 10) {
                            ProgressView()
                            Text(NSLocalizedString("正在查找你的电脑…", comment: "")).foregroundStyle(.secondary)
                        }
                    case .failed(let reason):
                        Text(reason)
                        Button(NSLocalizedString("重试", comment: "")) { model.retry() }
                    case .sending, .sent:
                        ForEach(link.linked, id: \.key) { device in row(device) }
                    }
                } footer: {
                    if model.step == .sending, model.large {
                        Text(NSLocalizedString("文件较大，请在电脑上点“下载”。传完之前不要关闭这个页面。", comment: ""))
                    }
                }
            }
            .navigationTitle(NSLocalizedString("发送到电脑", comment: ""))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(NSLocalizedString("关闭", comment: "")) { model.finish() }
                }
            }
        }
    }
    @ViewBuilder private func row(_ device: ClipDevice) -> some View {
        let delivery = link.deliveries[device.key]
        HStack {
            VStack(alignment: .leading, spacing: 4) {
                Text(device.name.isEmpty ? "YunDesk" : device.name)
                if let delivery, !delivery.completed, delivery.total > 0 {
                    ProgressView(value: Double(delivery.done), total: Double(delivery.total))
                } else if !link.delivered.contains(device.key) {
                    Text(NSLocalizedString("等待电脑接收…", comment: "")).font(.caption).foregroundStyle(.secondary)
                }
            }
            Spacer()
            if link.delivered.contains(device.key) {
                Image(systemName: "checkmark.circle.fill").foregroundStyle(.green)
                    .accessibilityLabel(NSLocalizedString("已发送", comment: ""))
            }
        }
    }
}

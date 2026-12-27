import SwiftUI
import UIKit
import UniformTypeIdentifiers

// Pastes the newest copy of the user's computers into any app. Not a keyboard
// to type on: the globe goes back to the usual one.
final class KeyboardViewController: UIInputViewController {
    private let model = KeyboardModel()

    override func viewDidLoad() {
        super.viewDidLoad()
        model.insert = { [weak self] in self?.textDocumentProxy.insertText($0) }
        model.deleteBackward = { [weak self] in self?.textDocumentProxy.deleteBackward() }
        let host = UIHostingController(rootView: KeyboardView(model: model, next: nextKeyboardButton()))
        host.view.backgroundColor = .clear
        addChild(host)
        view.addSubview(host.view)
        host.view.translatesAutoresizingMaskIntoConstraints = false
        let height = view.heightAnchor.constraint(equalToConstant: 216)
        // The system adds a height of its own while the keyboard appears.
        height.priority = .init(999)
        NSLayoutConstraint.activate([
            height,
            host.view.topAnchor.constraint(equalTo: view.topAnchor),
            host.view.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            host.view.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            host.view.trailingAnchor.constraint(equalTo: view.trailingAnchor),
        ])
        host.didMove(toParent: self)
    }
    // The system handles a tap and a long press on it.
    private func nextKeyboardButton() -> UIButton {
        let button = UIButton(type: .system)
        button.setImage(UIImage(systemName: "globe"), for: .normal)
        button.tintColor = .label
        button.accessibilityLabel = NSLocalizedString("切换键盘", comment: "")
        button.addTarget(self, action: #selector(handleInputModeList(from:with:)), for: .allTouchEvents)
        return button
    }
    override func viewWillAppear(_ animated: Bool) {
        super.viewWillAppear(animated)
        model.needsGlobe = needsInputModeSwitchKey
        model.start(fullAccess: hasFullAccess)
    }
    override func viewDidDisappear(_ animated: Bool) {
        super.viewDidDisappear(animated)
        model.stop()
    }
}

@MainActor
final class KeyboardModel: ObservableObject {
    @Published private(set) var record: ClipRecord?
    @Published private(set) var problem: String?
    @Published private(set) var hint: String?
    @Published private(set) var progress: Double?  // Of a long text.
    @Published var needsGlobe = true
    var insert: (String) -> Void = { _ in }
    var deleteBackward: () -> Void = {}
    private var link: ClipExtensionLink?
    private var inserting: Task<Void, Never>?
    private var watching: Task<Void, Never>?

    // A keyboard is ended at about 60 MB, and showing a picture takes several
    // times the size of its file.
    private static let memory: UInt64 = 8 << 20

    var showsPreview: Bool { link?.options.previews ?? true }

    func start(fullAccess: Bool) {
        hint = nil
        guard fullAccess else {
            problem = NSLocalizedString("请在系统设置的“键盘”里为 YunDesk 打开“允许完全访问”，否则无法读取剪贴板同步的内容。", comment: "")
            return
        }
        let link = ClipExtensionLink(receives: true)
        self.link = link
        record = link.store.shared && link.options.enabled ? link.store.loadRecords().first { $0.kind != .files } : nil
        link.arrived = { [weak self] in self?.take($0) }
        link.received = { [weak self] in self?.fill($0, text: $1, image: $2) }
        // The computer has gone, or has something else on its clipboard by now.
        link.failed = { [weak self] id in if self?.record?.id == id { self?.record?.state = .failed } }
        link.start(memory: Self.memory)
        problem = link.problem?.text
        watching = Task { @MainActor [weak self, weak link] in
            guard let link else { return }
            for await value in link.$problem.values { self?.problem = value?.text }
        }
    }
    func stop() {
        inserting?.cancel()
        inserting = nil
        progress = nil
        watching?.cancel()
        link?.stop()
        link = nil
    }

    // Newest first, whichever way it came.
    private func take(_ new: ClipRecord) {
        guard let link, new.kind != .files else {
            if new.kind == .files { hint = NSLocalizedString("电脑上复制的是文件，请在 YunDesk 里下载。", comment: "") }
            return
        }
        if let old = link.store.loadRecords().first(where: { $0.id == new.id && $0.state == .ready }) {
            record = old
            return
        }
        hint = nil
        record = new
    }
    private func fill(_ item: ClipItem, text: String?, image: Data?) {
        guard let link, var record, record.id == item.identifier else { return }
        let store = link.store
        if let text {
            record.contents = (try? store.save(Data(text.utf8), for: record.id, extension: "txt")).map { [$0] } ?? []
        } else if let image {
            let type = ClipTypes.pasteboardType(mime: item.mime, data: image)
            record.contents = (try? store.save(image, for: record.id, extension: ClipTypes.fileExtension(ofPasteboardType: type))).map { [$0] } ?? []
        }
        record.state = record.contents.isEmpty ? .failed : .ready
        self.record = record
        // The app shows it as well when it is opened again.
        var records = store.loadRecords().filter { $0.id != record.id }
        records.insert(record, at: 0)
        try? store.save(Array(records.prefix(ClipSyncStore.maxRecords)))
    }

    func paste() {
        guard let link, let record else { return }
        guard record.state == .ready, let file = link.store.files(of: record).first else {
            if record.size > Self.memory, record.kind == .image {
                hint = NSLocalizedString("图片太大，请在 YunDesk 里打开。", comment: "")
            } else if record.state != .receiving {
                self.record?.state = .receiving
                link.fetch(record.id)
            }
            return
        }
        if record.kind == .text {
            guard let text = link.store.text(of: record) else { return }
            type(text)
        } else {
            // A keyboard can insert only text.
            guard let data = try? Data(contentsOf: file, options: .mappedIfSafe) else { return }
            let type = ClipTypes.pasteboardType(mime: record.mime, data: data)
            UIPasteboard.general.setItems([[type: data]], options: [.localOnly: true])
            hint = NSLocalizedString("图片已复制，长按输入框，选“粘贴”。", comment: "")
        }
    }
    // Long texts go in piece by piece, or the app on the other side loses some.
    private func type(_ text: String) {
        guard inserting == nil else { return }
        let total = Double(max(1, text.utf16.count))
        inserting = Task { @MainActor in
            var rest = Substring(text), done = 0
            while !rest.isEmpty, !Task.isCancelled {
                let piece = ClipChunks.next(of: rest)
                insert(String(piece))
                done += piece.utf16.count
                rest = rest[piece.endIndex...]
                guard !rest.isEmpty else { break }
                progress = Double(done) / total
                try? await Task.sleep(nanoseconds: 40_000_000)
            }
            progress = nil
            inserting = nil
        }
    }
    func cancelTyping() { inserting?.cancel() }
}

private struct KeyboardView: View {
    @ObservedObject var model: KeyboardModel
    let next: UIButton

    var body: some View {
        VStack(spacing: 8) {
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
            HStack(spacing: 6) {
                if model.needsGlobe { KeyboardButton(button: next).frame(width: 48) }
                key("space", label: NSLocalizedString("空格", comment: "")) { model.insert(" ") }
                key("return.left", label: NSLocalizedString("换行", comment: "")) { model.insert("\n") }.frame(width: 64)
                RepeatingKey(symbol: "delete.left", label: NSLocalizedString("删除", comment: "")) { model.deleteBackward() }
                    .frame(width: 64)
            }
            .frame(height: 42)
        }
        .padding(8)
    }

    @ViewBuilder private var content: some View {
        if let problem = model.problem {
            message(problem)
        } else if let progress = model.progress {
            VStack(spacing: 10) {
                ProgressView(value: progress)
                Button(NSLocalizedString("取消", comment: "")) { model.cancelTyping() }
            }
            .padding(.horizontal, 24)
        } else if let record = model.record {
            Button { model.paste() } label: {
                HStack(alignment: .top, spacing: 12) {
                    if model.showsPreview, let data = record.thumbnail, let image = UIImage(data: data) {
                        Image(uiImage: image).resizable().scaledToFill()
                            .frame(width: 72, height: 72)
                            .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
                    }
                    VStack(alignment: .leading, spacing: 4) {
                        Text(model.showsPreview ? record.title
                             : NSLocalizedString(record.kind == .text ? "文字" : "图片", comment: ""))
                            .lineLimit(3)
                            .multilineTextAlignment(.leading)
                            .foregroundStyle(.primary)
                        Text(model.hint ?? record.detail).font(.caption).foregroundStyle(.secondary)
                        Text(NSLocalizedString("点一下粘贴", comment: "")).font(.caption.weight(.semibold)).foregroundStyle(.blue)
                    }
                    Spacer(minLength: 0)
                }
                .padding(12)
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
                .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
            }
            .buttonStyle(.plain)
        } else {
            message(model.hint ?? NSLocalizedString("在电脑上复制后，这里会显示最近一条。", comment: ""))
        }
    }
    private func message(_ text: String) -> some View {
        Text(text).font(.footnote).multilineTextAlignment(.center).foregroundStyle(.secondary).padding(.horizontal, 16)
    }
    private func key(_ symbol: String, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(Color(.systemBackground).opacity(0.9), in: RoundedRectangle(cornerRadius: 6, style: .continuous))
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label)
    }
}

private struct KeyboardButton: UIViewRepresentable {
    let button: UIButton
    func makeUIView(context: Context) -> UIButton { button }
    func updateUIView(_ view: UIButton, context: Context) {}
}

private struct RepeatingKey: View {
    let symbol: String, label: String
    let action: () -> Void
    @State private var repeating: Task<Void, Never>?

    var body: some View {
        Image(systemName: symbol)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(Color(.systemBackground).opacity(0.9), in: RoundedRectangle(cornerRadius: 6, style: .continuous))
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { _ in
                    guard repeating == nil else { return }
                    action()
                    repeating = Task { @MainActor in
                        try? await Task.sleep(nanoseconds: 450_000_000)
                        while !Task.isCancelled {
                            action()
                            try? await Task.sleep(nanoseconds: 80_000_000)
                        }
                    }
                }
                .onEnded { _ in stop() })
            .onDisappear(perform: stop)
            .accessibilityLabel(label)
            .accessibilityAddTraits(.isButton)
            .accessibilityAction(.default, action)
    }
    private func stop() {
        repeating?.cancel()
        repeating = nil
    }
}

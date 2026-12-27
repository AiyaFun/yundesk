import QuickLook
import SwiftUI
import UIKit

private extension ClipDevice {
    var title: String { name.isEmpty ? "YunDesk" : name }
    var symbol: String {
        switch platform {
        case "ios", "android", "harmony": return "iphone"
        case "macos": return "desktopcomputer"
        default: return "pc"
        }
    }
    var status: String {
        switch state {
        case .linked: return NSLocalizedString("已连接", comment: "")
        case .off: return NSLocalizedString("已关闭同步", comment: "")
        case .keyChanged: return NSLocalizedString("密钥已变化，请确认是不是你的设备", comment: "")
        case .background: return NSLocalizedString("手机在后台，打开 YunDesk 后同步", comment: "")
        case .connecting: return NSLocalizedString("正在连接…", comment: "")
        case .accountUnreachable: return NSLocalizedString("连不上账号服务", comment: "")
        case .notFound: fallthrough
        @unknown default: return NSLocalizedString("未找到，可能不在同一网络", comment: "")
        }
    }
    var tint: Color {
        switch state {
        case .linked: return .green
        case .keyChanged, .accountUnreachable: return .orange
        default: return .secondary
        }
    }
}

// MARK: - The page

struct ClipSyncView: View {
    @ObservedObject private var clipboard = ClipSyncController.shared
    @State private var preview: URL?

    private var options: ClipSyncOptions { clipboard.options }

    private func option(_ key: WritableKeyPath<ClipSyncOptions, Bool>) -> Binding<Bool> {
        Binding(get: { clipboard.options[keyPath: key] },
                set: { value in clipboard.change { $0[keyPath: key] = value } })
    }

    var body: some View {
        Form {
            mainSection
            if options.enabled {
                receivedSection
                devicesSection
                addressSection
                kindsSection
                moreSection
            }
        }
        .readableContentWidth()
        .background(Color(.systemGroupedBackground).ignoresSafeArea())
        .navigationTitle(NSLocalizedString("跨设备复制粘贴", comment: ""))
        .navigationBarTitleDisplayMode(.inline)
        .quickLookPreview($preview)
        .onAppear { clipboard.retry() }
    }

    private var mainSection: some View {
        Section {
            Toggle(NSLocalizedString("在我的设备之间共用剪贴板", comment: ""), isOn: Binding(
                get: { options.enabled }, set: { ClipSyncApp.shared.setEnabled($0) }))
            if options.enabled {
                HStack {
                    let status = statusLabel
                    Label(status.text, systemImage: status.symbol).foregroundStyle(status.tint)
                    Spacer()
                    if options.pausedUntil != nil {
                        Button(NSLocalizedString("继续同步", comment: "")) { clipboard.resume() }
                    } else {
                        Menu(NSLocalizedString("暂停", comment: "")) {
                            Button(NSLocalizedString("暂停 1 小时", comment: "")) { clipboard.pause(for: 3600) }
                            Button(NSLocalizedString("暂停，直到手动继续", comment: "")) { clipboard.pause(for: nil) }
                        }
                    }
                }
                .buttonStyle(.borderless)
                if clipboard.status == .blocked { ClipSettingsButton() }
                if let progress = clipboard.sendingProgress {
                    ProgressView(value: progress) { Text(NSLocalizedString("正在发送", comment: "")).font(.caption) }
                }
            }
        } footer: {
            VStack(alignment: .leading, spacing: 6) {
                Text(NSLocalizedString("在一台设备上复制，在另一台直接粘贴。只在局域网内直接传输，不经过服务器。", comment: ""))
                if options.enabled {
                    Text(NSLocalizedString("iPhone 在后台时不能同步。打开 YunDesk 会立刻取回最近一条，并发出你刚复制的内容。", comment: ""))
                }
                if options.enabled, !clipboard.running {
                    Text(NSLocalizedString("本机身份密钥不可用，剪贴板同步没有启动。", comment: "")).foregroundStyle(.red)
                }
            }
        }
    }

    private var statusLabel: (text: String, symbol: String, tint: Color) {
        switch clipboard.status {
        case .paused: return (NSLocalizedString("已暂停", comment: ""), "pause.circle", .orange)
        case .linked(let count): return (clipText("已连接 {0} 台设备", String(count)), "checkmark.circle", .green)
        case .blocked: return (ClipSettingsButton.reason, "wifi.exclamationmark", .orange)
        case .unlisted:
            return (NSLocalizedString("账号服务暂不支持自动识别，请先配对", comment: ""), "person.crop.circle.badge.questionmark", .orange)
        case .alone: return (NSLocalizedString("没有已连接的设备", comment: ""), "circle.dotted", .secondary)
        }
    }

    private var receivedSection: some View {
        Section {
            if clipboard.records.isEmpty {
                Text(NSLocalizedString("还没有收到内容", comment: "")).foregroundStyle(.secondary)
            }
            ForEach(clipboard.records) { record in
                ClipRecordRow(record: record, showsPreview: options.previews) { preview = $0 }
            }
            .onDelete { offsets in offsets.map { clipboard.records[$0].id }.forEach(clipboard.remove) }
        } header: {
            HStack {
                Text(NSLocalizedString("最近收到", comment: ""))
                Spacer()
                if !clipboard.records.isEmpty {
                    Button(NSLocalizedString("清空", comment: "")) { clipboard.clear() }
                        .font(.caption)
                        .textCase(nil)
                }
            }
        }
    }

    private var devicesSection: some View {
        Section {
            ForEach(clipboard.devices, id: \.key) { device in
                ClipDeviceRow(device: device)
            }
            NavigationLink {
                ClipPairingView()
            } label: {
                Label(NSLocalizedString("配对新设备", comment: ""), systemImage: "plus")
            }
        } header: {
            Text(NSLocalizedString("我的设备", comment: ""))
        } footer: {
            Text(NSLocalizedString("同一账号的设备会自动出现在这里，不用配对。", comment: ""))
        }
    }

    private var addressSection: some View {
        Section {
            ForEach(options.addresses, id: \.self) { Text($0).monospacedDigit() }
                .onDelete { offsets in offsets.map { options.addresses[$0] }.forEach(clipboard.removeAddress) }
            ClipAddressField()
        } header: {
            Text(NSLocalizedString("找不到设备？填写对方的 IP 地址", comment: ""))
        }
    }

    private var kindsSection: some View {
        Section {
            Toggle(NSLocalizedString("文字", comment: ""), isOn: option(\.text))
            Toggle(NSLocalizedString("图片", comment: ""), isOn: option(\.images))
            Toggle(NSLocalizedString("视频和文件", comment: ""), isOn: option(\.files))
            Toggle(NSLocalizedString("显示内容预览", comment: ""), isOn: option(\.previews))
        } footer: {
            Text(NSLocalizedString("文字和 64 MB 以内的图片会自动接收，视频和文件点“下载”后才接收。", comment: ""))
        }
    }

    private var moreSection: some View {
        Section {
            Toggle(NSLocalizedString("在后台保持连接", comment: ""), isOn: Binding(
                get: { options.keepAlive }, set: { ClipSyncApp.shared.setKeepAlive($0) }))
            LabeledContent(NSLocalizedString("允许从其他 App 粘贴", comment: "")) { ClipSettingsButton() }
        } header: {
            Text(NSLocalizedString("更多", comment: ""))
        } footer: {
            VStack(alignment: .leading, spacing: 6) {
                Text(NSLocalizedString("在后台保持连接会持续播放无声音频，明显增加耗电。", comment: ""))
                Text(NSLocalizedString("每次都弹出粘贴许可时，在系统设置里把“从其他 App 粘贴”改成“允许”。", comment: ""))
                if clipboard.store.shared {
                    Text(NSLocalizedString("想在其他 App 里直接粘贴，请在系统设置的“键盘”里添加 YunDesk 键盘并允许完全访问。相册和文件可以用“分享”发到电脑。", comment: ""))
                } else {
                    Text(NSLocalizedString("这份 YunDesk 的签名不支持扩展共享数据，YunDesk 键盘和“分享到 YunDesk”不可用，其他功能不受影响。", comment: ""))
                }
            }
        }
    }
}

// MARK: - Rows

// The page of this app in Settings has both permissions, for the local network
// and for pasting.
private struct ClipSettingsButton: View {
    static var reason: String {
        NSLocalizedString("系统没有允许 YunDesk 使用本地网络，找不到其他设备。请在系统设置里打开“本地网络”。", comment: "")
    }
    var body: some View {
        Button(NSLocalizedString("打开系统设置", comment: "")) {
            if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) }
        }
        .buttonStyle(.borderless)
    }
}

private struct ClipDeviceRow: View {
    let device: ClipDevice

    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: device.symbol).foregroundStyle(.secondary).frame(width: 24)
            VStack(alignment: .leading, spacing: 2) {
                Text(device.title)
                Text(device.status).font(.caption).foregroundStyle(device.tint)
            }
            Spacer()
            if device.state == .keyChanged {
                Button(NSLocalizedString("是我的设备", comment: "")) {
                    ClipSyncController.shared.confirmDevice(device.key)
                }
                .buttonStyle(.bordered)
            } else {
                Toggle(device.title, isOn: Binding(
                    get: { device.enabled },
                    set: { ClipSyncController.shared.setDevice(device.key, enabled: $0) })).labelsHidden()
            }
        }
        .swipeActions {
            if device.paired {
                Button(NSLocalizedString("解除配对", comment: ""), role: .destructive) {
                    ClipSyncController.shared.unpair(device.key)
                }
            }
        }
    }
}

struct ClipRecordRow: View {
    let record: ClipRecord
    let showsPreview: Bool
    let open: (URL) -> Void
    @ObservedObject private var clipboard = ClipSyncController.shared
    @State private var sharing: ClipShare?
    @State private var exporting: ClipShare?

    private var symbol: String {
        if record.isVideo { return "film" }
        switch record.kind {
        case .text: return "text.alignleft"
        case .image: return "photo"
        case .files: return record.isPicture ? "photo" : record.count > 1 ? "folder" : "doc"
        }
    }
    private var title: String {
        guard !showsPreview else { return record.title }
        switch record.kind {
        case .text: return NSLocalizedString("文字", comment: "")
        case .image: return NSLocalizedString("图片", comment: "")
        case .files: return NSLocalizedString("文件", comment: "")
        }
    }

    var body: some View {
        // The cache may have been emptied by now.
        let files = record.state == .ready ? clipboard.files(of: record) : []
        VStack(alignment: .leading, spacing: 8) {
            HStack(alignment: .top, spacing: 12) {
                thumbnail
                VStack(alignment: .leading, spacing: 3) {
                    Text(title).lineLimit(3)
                    Text(record.detail).font(.caption).foregroundStyle(record.state == .failed ? Color.red : .secondary)
                }
                Spacer(minLength: 0)
            }
            .contentShape(Rectangle())
            .onTapGesture { if record.kind != .text, let file = files.first { open(file) } }
            if record.state == .receiving { ProgressView(value: record.progress) }
            actions(files)
        }
        .padding(.vertical, 2)
        .sheet(item: $sharing) { ClipShareSheet(items: $0.items) }
        .sheet(item: $exporting) { ClipExportSheet(files: $0.files) }
    }

    @ViewBuilder private var thumbnail: some View {
        Group {
            if showsPreview, let data = record.thumbnail, let image = UIImage(data: data) {
                Image(uiImage: image).resizable().scaledToFill()
                    .overlay {
                        if record.isVideo {
                            Image(systemName: "play.circle.fill").foregroundStyle(.white).shadow(radius: 2)
                        }
                    }
            } else {
                Image(systemName: symbol).foregroundStyle(.secondary)
            }
        }
        .frame(width: 48, height: 48)
        .background(Color(.tertiarySystemFill))
        .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
        .accessibilityHidden(true)
    }

    @ViewBuilder private func actions(_ files: [URL]) -> some View {
        HStack(spacing: 18) {
            switch record.state {
            case .receiving:
                Button(NSLocalizedString("取消", comment: "")) { clipboard.cancel(record.id) }
            case .waiting, .failed:
                Button(NSLocalizedString("下载", comment: "")) { clipboard.fetch(record.id) }
            case .ready where files.isEmpty:
                Text(NSLocalizedString("已从缓存清除，请重新复制", comment: "")).foregroundStyle(.secondary)
            case .ready:
                Button(NSLocalizedString("复制", comment: "")) {
                    if !clipboard.useReceived(record.id) { clipboard.copyFiles(of: record) }
                    UINotificationFeedbackGenerator().notificationOccurred(.success)
                }
                if record.kind != .text {
                    Button(NSLocalizedString("预览", comment: "")) { open(files[0]) }
                }
                Button(NSLocalizedString("分享", comment: "")) {
                    sharing = ClipShare(items: clipboard.store.text(of: record).map { [$0] } ?? files)
                }
                if record.kind != .text {
                    Button(NSLocalizedString("存到文件", comment: "")) { exporting = ClipShare(items: files) }
                }
            }
        }
        .font(.subheadline)
        .buttonStyle(.borderless)
    }
}

struct ClipShare: Identifiable {
    let id = UUID()
    let items: [Any]
    var files: [URL] { items.compactMap { $0 as? URL } }
}

private struct ClipShareSheet: UIViewControllerRepresentable {
    let items: [Any]
    func makeUIViewController(context: Context) -> UIActivityViewController {
        UIActivityViewController(activityItems: items, applicationActivities: nil)
    }
    func updateUIViewController(_ controller: UIActivityViewController, context: Context) {}
}

private struct ClipExportSheet: UIViewControllerRepresentable {
    let files: [URL]
    func makeUIViewController(context: Context) -> UIDocumentPickerViewController {
        UIDocumentPickerViewController(forExporting: files, asCopy: true)
    }
    func updateUIViewController(_ controller: UIDocumentPickerViewController, context: Context) {}
}

private struct ClipAddressField: View {
    @State private var text = ""
    @State private var refused = false
    @FocusState private var focused: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                TextField("192.168.1.5", text: $text)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .keyboardType(.numbersAndPunctuation)
                    .focused($focused)
                    .submitLabel(.done)
                    .onSubmit(add)
                Button(NSLocalizedString("添加", comment: ""), action: add)
                    .buttonStyle(.borderless)
                    .disabled(text.trimmingCharacters(in: .whitespaces).isEmpty)
            }
            if refused {
                Text(NSLocalizedString("请输入有效的 IP 或域名", comment: "")).font(.caption).foregroundStyle(.red)
            }
        }
    }
    private func add() {
        refused = !ClipSyncController.shared.addAddress(text)
        guard !refused else { return }
        text = ""
        focused = false
    }
}

// MARK: - Pairing

struct ClipPairingView: View {
    @ObservedObject private var clipboard = ClipSyncController.shared
    @Environment(\.dismiss) private var dismiss
    @State private var known: Set<String> = []

    var body: some View {
        let pairing = clipboard.pairing
        Form {
            if let digits = pairing?.digits, !digits.isEmpty {
                Section {
                    VStack(spacing: 16) {
                        Text(pairing?.peerName ?? "").font(.headline)
                        Text(digits.prefix(3) + " " + digits.suffix(3))
                            .font(.system(size: 44, weight: .bold, design: .rounded))
                            .monospacedDigit()
                            .accessibilityLabel(digits.map(String.init).joined(separator: " "))
                        if pairing?.confirmed == true {
                            ProgressView(NSLocalizedString("等待对方确认…", comment: ""))
                        } else {
                            Text(NSLocalizedString("两台设备显示的数字一样吗？", comment: ""))
                            HStack(spacing: 16) {
                                Button(NSLocalizedString("不一样", comment: ""), role: .destructive) {
                                    clipboard.confirmPairing(same: false)
                                }
                                .buttonStyle(.bordered)
                                Button(NSLocalizedString("一样", comment: "")) { clipboard.confirmPairing(same: true) }
                                    .buttonStyle(.borderedProminent)
                            }
                        }
                    }
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 12)
                }
            } else {
                Section {
                    ForEach(pairing?.nearby ?? [], id: \.instance) { device in
                        Button { clipboard.pair(with: device.instance) } label: {
                            Label(device.name.isEmpty ? "YunDesk" : device.name, systemImage: "desktopcomputer")
                        }
                    }
                    if clipboard.networkBlocked {
                        Text(ClipSettingsButton.reason).foregroundStyle(.orange)
                        ClipSettingsButton()
                    } else {
                        HStack(spacing: 10) {
                            ProgressView()
                            Text(NSLocalizedString("正在查找附近的设备…", comment: "")).foregroundStyle(.secondary)
                        }
                    }
                } footer: {
                    Text(NSLocalizedString("在对方设备上也打开这里并点“配对新设备”，然后在下面选择它。", comment: ""))
                }
                Section {
                    ClipAddressField()
                } header: {
                    Text(NSLocalizedString("找不到设备？填写对方的 IP 地址", comment: ""))
                }
            }
        }
        .readableContentWidth()
        .background(Color(.systemGroupedBackground).ignoresSafeArea())
        .navigationTitle(NSLocalizedString("配对新设备", comment: ""))
        .navigationBarTitleDisplayMode(.inline)
        .onAppear {
            known = Set(clipboard.devices.map(\.key))
            clipboard.setPairing(open: true)
        }
        .onDisappear { clipboard.setPairing(open: false) }
        .onValueChange(of: clipboard.devices.map(\.key)) { keys in
            // The new device is in the list on the page before.
            if !Set(keys).isSubset(of: known) { dismiss() }
        }
    }
}

// MARK: - Everywhere in the app

// The offer, the question about two new copies, and short notices.
struct ClipSyncOverlay: ViewModifier {
    let inSession: Bool
    let consent: Bool
    @ObservedObject private var clipboard = ClipSyncController.shared
    @EnvironmentObject private var publicAccount: PublicAccountManager
    @State private var notice: String?
    @State private var hiding: Task<Void, Never>?

    private var others: Int { publicAccount.cloudDevices.filter { !$0.deviceKey.hasPrefix("saved-") }.count }
    // Asked once, as soon as there is another device to share with.
    private var offers: Bool {
        !inSession && consent && !clipboard.options.enabled && !clipboard.options.asked &&
            publicAccount.isSignedIn && others > 0
    }

    func body(content: Content) -> some View {
        content
            .alert(NSLocalizedString("你的设备可以共用剪贴板了", comment: ""), isPresented: Binding(
                get: { offers }, set: { if !$0 { clipboard.change { $0.asked = true } } })) {
                Button(NSLocalizedString("暂不", comment: ""), role: .cancel) { clipboard.change { $0.asked = true } }
                Button(NSLocalizedString("开启", comment: "")) { ClipSyncApp.shared.setEnabled(true) }
            } message: {
                Text(clipText("账号下还有 {0} 台设备。开启后，在一台上复制，打开 YunDesk 就能在另一台粘贴。内容只在局域网内直接传输。", String(others)))
            }
            .alert(NSLocalizedString("两边都复制了新内容", comment: ""), isPresented: Binding(
                get: { clipboard.conflict != nil && !inSession }, set: { _ in }),
                   presenting: clipboard.conflict.flatMap(clipboard.record)) { record in
                Button(clipText("用 {0} 的", record.device.isEmpty ? "YunDesk" : record.device)) {
                    clipboard.resolveConflict(useReceived: true)
                }
                Button(NSLocalizedString("用本机的", comment: "")) { clipboard.resolveConflict(useReceived: false) }
            } message: { record in
                Text(clipboard.options.previews ? String(record.title.prefix(120)) : record.detail)
            }
            .overlay(alignment: .bottom) {
                if let notice, !inSession {
                    Text(notice)
                        .font(.subheadline)
                        .multilineTextAlignment(.center)
                        .padding(.horizontal, 16)
                        .padding(.vertical, 10)
                        .background(.regularMaterial, in: Capsule())
                        .shadow(color: .black.opacity(0.12), radius: 8, y: 2)
                        .padding(.horizontal, 24)
                        .padding(.bottom, 24)
                        .transition(.move(edge: .bottom).combined(with: .opacity))
                        .allowsHitTesting(false)
                }
            }
            .onValueChange(of: clipboard.notice) { value in
                guard let value else { return }
                clipboard.notice = nil
                show(value)
            }
    }

    private func show(_ value: ClipSyncController.Notice) {
        let text: String
        switch value {
        case .joined(let name): text = clipText("{0} 已加入跨设备复制粘贴", name)
        case .keyChanged(let name): text = clipText("{0} 的密钥变了，已停止与它同步", name)
        case .skipped(let count): text = clipText("有 {0} 个项目没有复制：快捷方式或没有读取权限", String(count))
        case .sent: text = NSLocalizedString("已发送到你的设备", comment: "")
        case .unreadable: text = NSLocalizedString("没有读取剪贴板的许可，这次复制没有发出", comment: "")
        }
        withAnimation { notice = text }
        UIAccessibility.post(notification: .announcement, argument: text)
        hiding?.cancel()
        hiding = Task { @MainActor in
            try? await Task.sleep(nanoseconds: 3_000_000_000)
            guard !Task.isCancelled else { return }
            withAnimation { notice = nil }
        }
    }
}

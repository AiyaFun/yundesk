import SwiftUI

struct PhoneAppsView: View {
    @ObservedObject var model: PhoneAppsModel
    @Environment(\.dismiss) private var dismiss
    @State private var all = false
    @State private var search = ""
    @State private var confirmation: Confirmation?
    private struct Confirmation: Identifiable {
        let id = UUID()
        let label: String
        let target: String
        let action: () -> Void
    }

    var body: some View {
        NavigationStack {
            VStack(spacing: 6) {
                Picker(NSLocalizedString("App", comment: ""), selection: $all) {
                    Text(NSLocalizedString("运行中", comment: "")).tag(false)
                    Text(NSLocalizedString("全部", comment: "")).tag(true)
                }
                .pickerStyle(.segmented)
                .frame(minHeight: 44)
                .padding(.horizontal)
                .onValueChange(of: all) { if $0 { model.load(.installed) } }
                if model.busy {
                    ProgressView(NSLocalizedString("正在处理…", comment: ""))
                }
                if !model.error.isEmpty {
                    Text(model.error).foregroundStyle(.red).padding(.horizontal)
                }
                ScrollView {
                    controls
                    if model.truncated.contains(all ? .installed : .list) {
                        Text(NSLocalizedString("列表过长，仅显示部分结果", comment: "")).font(.footnote)
                    }
                    if all {
                        LazyVGrid(columns: [GridItem(.adaptive(minimum: 94))], spacing: 16) {
                            ForEach(model.installed.filter { matches($0.name) }) { app in
                                Button {
                                    model.perform(.open, app: app.id)
                                } label: {
                                    VStack {
                                        icon(app)
                                        Text(name(app)).font(.caption).multilineTextAlignment(.center)
                                    }.frame(minWidth: 44, minHeight: 44)
                                }
                            }
                        }.padding()
                    } else {
                        LazyVStack(spacing: 12) {
                            ForEach(model.running.filter { app in
                                matches(app.name) || app.windows.contains { matches($0.title) }
                            }) { app in
                                group(app)
                            }
                        }.padding()
                    }
                }
                .disabled(model.busy)
                .refreshable { model.load(all ? .installed : .list) }
            }
            .navigationTitle(NSLocalizedString("App", comment: ""))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                Button { dismiss() } label: {
                    Text(NSLocalizedString("完成", comment: "")).frame(minWidth: 44, minHeight: 44)
                }
            }
            .searchable(text: $search, prompt: NSLocalizedString("搜索 App 或窗口", comment: ""))
            .confirmationDialog(confirmation?.target ?? "", isPresented: Binding(
                get: { confirmation != nil }, set: { if !$0 { confirmation = nil } }
            ), titleVisibility: .visible, presenting: confirmation) { item in
                Button(item.label, role: .destructive, action: item.action)
            }
        }
        .onValueChange(of: model.finished) { if $0 { dismiss() } }
        .onDisappear { model.stop() }
        .task {
            model.start()
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 500_000_000)
                if !Task.isCancelled { model.tick() }
            }
        }
    }

    private func name(_ app: PhoneApp) -> String { app.name.isEmpty ? app.id : app.name }
    private func matches(_ text: String) -> Bool { search.isEmpty || text.localizedCaseInsensitiveContains(search) }

    @ViewBuilder private var controls: some View {
        if let window = model.running.lazy.flatMap(\.windows).first(where: \.placed) {
            HStack {
                if window.zoom {
                    Button { model.perform(.zoom, steps: -1) } label: {
                        Text(verbatim: "A−").frame(minWidth: 44, minHeight: 44)
                    }.accessibilityLabel(NSLocalizedString("减小字号", comment: ""))
                    Button { model.perform(.zoom, steps: 1) } label: {
                        Text(verbatim: "A+").frame(minWidth: 44, minHeight: 44)
                    }.accessibilityLabel(NSLocalizedString("增大字号", comment: ""))
                }
                Button { model.perform(.restore) } label: {
                    Text(NSLocalizedString("还原窗口", comment: "")).frame(minWidth: 44, minHeight: 44)
                }
            }
        }
    }

    private func icon(_ app: PhoneApp) -> some View {
        Group {
            if let image = model.icons[app.id] {
                Image(uiImage: image).resizable()
            } else {
                Image(systemName: "app").resizable().foregroundStyle(.secondary)
            }
        }
        .frame(width: 44, height: 44)
        .accessibilityHidden(true)
        .onAppear { model.wantIcon(app.id) }
    }

    private func group(_ app: PhoneApp) -> some View {
        VStack(alignment: .leading) {
            Button { model.perform(.open, app: app.id) } label: {
                HStack {
                    icon(app)
                    Text(name(app)).font(.headline)
                    Spacer()
                    Text(String(format: NSLocalizedString("%1$ld 个窗口", comment: ""), app.windows.count))
                        .font(.subheadline).foregroundStyle(.secondary)
                }.contentShape(Rectangle())
            }.buttonStyle(.plain)
            HStack {
                Button { model.perform(.new_window, app: app.id) } label: {
                    Text(NSLocalizedString("新窗口", comment: "")).frame(minWidth: 44, minHeight: 44)
                }
                quit(app, force: false)
                if model.forceable.contains(app.id) { quit(app, force: true) }
            }
            ForEach(app.windows) { window in
                Divider()
                let title = window.title.isEmpty ? name(app) : window.title
                HStack {
                    Button { model.perform(.open, app: app.id, window: window.id) } label: {
                        HStack {
                            if window.placed { Image(systemName: "checkmark").accessibilityHidden(true) }
                            Text(title)
                            if window.minimized {
                                Text(NSLocalizedString("已最小化", comment: "")).font(.caption).foregroundStyle(.secondary)
                            }
                            Spacer()
                        }.frame(minHeight: 44).contentShape(Rectangle())
                    }
                    .accessibilityAddTraits(window.placed ? .isSelected : [])
                    let close = NSLocalizedString("关闭窗口", comment: "")
                    Button(role: .destructive) {
                        confirmation = Confirmation(label: close, target: title) {
                            model.perform(.close, app: app.id, window: window.id)
                        }
                    } label: {
                        Image(systemName: "xmark.circle").frame(width: 44, height: 44)
                    }.accessibilityLabel(close + " " + title)
                }
            }
        }
        .padding(12)
        .background(Color(uiColor: .secondarySystemBackground), in: RoundedRectangle(cornerRadius: 14))
    }

    private func quit(_ app: PhoneApp, force: Bool) -> some View {
        let label = force ? NSLocalizedString("强制退出", comment: "") : NSLocalizedString("退出", comment: "")
        return Button(role: .destructive) {
            confirmation = Confirmation(label: label, target: name(app)) {
                model.perform(.quit, app: app.id, force: force)
            }
        } label: {
            Text(label).frame(minWidth: 44, minHeight: 44)
        }.accessibilityLabel(label + " " + name(app))
    }
}

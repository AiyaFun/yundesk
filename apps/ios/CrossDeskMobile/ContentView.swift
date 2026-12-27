import SwiftUI
import UIKit

enum MobileLayout {
    static let twoColumnBreakpoint: CGFloat = 720
    static let homeMaximumWidth: CGFloat = 1200
    static let readableMaximumWidth: CGFloat = 720
}

extension View {
    // Keep change callbacks available on iOS 16 without using the deprecated
    // overload on newer systems. Neither branch fires on initial appearance.
    @ViewBuilder
    func onValueChange<Value: Equatable>(of value: Value,
                                         perform action: @escaping (Value) -> Void) -> some View {
        if #available(iOS 17.0, *) {
            onChange(of: value) { _, newValue in action(newValue) }
        } else {
            onChange(of: value, perform: action)
        }
    }

    func readableContentWidth() -> some View {
        frame(maxWidth: MobileLayout.readableMaximumWidth)
            .frame(maxWidth: .infinity)
    }
}

enum HomeDestination: Hashable {
    case settings
    case clipboard
    case announcements
    case announcement(AnnouncementSelection)
}

struct ContentView: View {
    @Environment(\.scenePhase) private var scenePhase
    @EnvironmentObject private var languageManager: AppLanguageManager
    @ObservedObject var session: RemoteSessionModel
    @State private var navigationPath = NavigationPath()

    var body: some View {
        Group {
            if session.sessionVisible {
                RemoteSessionView(session: session)
                    .id(languageManager.refreshID)
                    .transition(.opacity)
            } else {
                NavigationStack(path: $navigationPath) {
                    ConnectionHomeView(session: session)
                        .id(languageManager.refreshID)
                        .navigationTitle("")
                        .navigationBarTitleDisplayMode(.inline)
                        // Keep inbox and detail in the same value-based stack.
                        // Mixing an isPresented inbox with a value-based detail
                        // can reinsert the inbox above the detail on updates.
                        .navigationDestination(for: HomeDestination.self) { destination in
                            switch destination {
                            case .settings:
                                ServerSettingsView(session: session)
                                    .id(languageManager.refreshID)
                            case .clipboard:
                                ClipSyncView()
                                    .id(languageManager.refreshID)
                            case .announcements:
                                AnnouncementInboxView(session: session, inbox: session.announcements)
                                    .id(languageManager.refreshID)
                            case .announcement(let selection):
                                AnnouncementDetailView(inbox: session.announcements, selection: selection)
                                    .id(languageManager.refreshID)
                            }
                        }
                }
                .toolbarBackground(Color(.systemGroupedBackground), for: .navigationBar)
                .toolbarBackground(.visible, for: .navigationBar)
                .transition(.opacity)
            }
        }
        .animation(.easeInOut(duration: 0.2), value: session.sessionVisible)
        .modifier(ClipSyncOverlay(inSession: session.sessionVisible, consent: session.hasNetworkConsent))
        .environmentObject(session.appUpdates)
        .preferredColorScheme(session.sessionVisible ? .dark : .light)
        .sheet(isPresented: Binding(
            get: { session.privacyNoticeVisible },
            set: { if !$0 { session.dismissPrivacyNotice() } }
        )) {
            PrivacyConsentView(session: session)
                .presentationDetents([.large])
                .presentationDragIndicator(.hidden)
                .interactiveDismissDisabled()
        }
        .alert(NSLocalizedString("连接提示", comment: ""), isPresented: Binding(
            get: { session.connectionFailureMessage != nil },
            set: { if !$0 { session.dismissConnectionFailure() } }
        )) {
            if let change = session.hostKeyChange {
                Button(NSLocalizedString("连接新设备", comment: "")) {
                    session.requestedPasswordPrompt = .init(target: change.target, expectedKey: change.observed)
                }
                Button(NSLocalizedString("复制指纹", comment: "")) { UIPasteboard.general.string = change.expected + "\n" + change.observed }
            }
            if let retry = session.rejectedPasswordPrompt {
                Button(NSLocalizedString("重试", comment: "")) { session.requestedPasswordPrompt = retry }
            }
            Button(NSLocalizedString("确定", comment: ""), role: .cancel) { session.dismissConnectionFailure() }
        } message: {
            Text(session.connectionFailureMessage ?? "")
        }
        .onAppear {
            if !session.sessionVisible {
                AppOrientation.endSession()
            }
            if scenePhase == .active {
                session.applicationDidBecomeActive()
            }
        }
        .onValueChange(of: languageManager.refreshID) { _ in
            session.refreshLocalizedStatus()
        }
        .onValueChange(of: scenePhase) { phase in
            if phase == .active {
                if languageManager.selectedLanguage == .system {
                    let previousCode = languageManager.resolvedLanguageCode
                    languageManager.updateBundle(notify: false)
                    if languageManager.resolvedLanguageCode != previousCode {
                        languageManager.updateBundle(notify: true)
                    }
                }
                session.applicationDidBecomeActive()
            } else if phase == .background {
                session.applicationDidEnterBackground()
            }
        }
    }
}

private struct KeyboardDismissTapView: UIViewRepresentable {
    let onDismiss: () -> Void

    func makeCoordinator() -> Coordinator {
        Coordinator(onDismiss: onDismiss)
    }

    func makeUIView(context: Context) -> UIView {
        let view = UIView(frame: .zero)
        view.backgroundColor = .clear
        view.isUserInteractionEnabled = false
        installRecognizer(for: view, coordinator: context.coordinator)
        return view
    }

    func updateUIView(_ view: UIView, context: Context) {
        context.coordinator.onDismiss = onDismiss
        installRecognizer(for: view, coordinator: context.coordinator)
    }

    static func dismantleUIView(_ view: UIView, coordinator: Coordinator) {
        coordinator.uninstall()
    }

    private func installRecognizer(for view: UIView, coordinator: Coordinator) {
        DispatchQueue.main.async { [weak view, weak coordinator] in
            guard let window = view?.window else { return }
            coordinator?.install(in: window)
        }
    }

    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var onDismiss: () -> Void
        private weak var window: UIWindow?
        private var recognizer: UITapGestureRecognizer?

        init(onDismiss: @escaping () -> Void) {
            self.onDismiss = onDismiss
        }

        func install(in window: UIWindow) {
            guard self.window !== window || recognizer == nil else { return }
            uninstall()

            let recognizer = UITapGestureRecognizer(target: self,
                                                    action: #selector(didTapOutsideInput))
            recognizer.cancelsTouchesInView = false
            recognizer.delegate = self
            window.addGestureRecognizer(recognizer)
            self.window = window
            self.recognizer = recognizer
        }

        func uninstall() {
            if let recognizer {
                window?.removeGestureRecognizer(recognizer)
            }
            recognizer = nil
            window = nil
        }

        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                               shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer) -> Bool {
            true
        }

        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                               shouldReceive touch: UITouch) -> Bool {
            var touchedView = touch.view
            while let view = touchedView {
                if view is UITextField || view is UITextView {
                    return false
                }
                touchedView = view.superview
            }
            return true
        }

        @objc private func didTapOutsideInput() {
            onDismiss()
            window?.endEditing(true)
        }
    }
}

private struct ConnectionHomeView: View {
    @EnvironmentObject private var appUpdates: AppUpdateChecker
    @EnvironmentObject private var publicAccount: PublicAccountManager
    @ObservedObject private var clipboard = ClipSyncController.shared
    @ObservedObject var session: RemoteSessionModel
    @FocusState private var remoteIDFocused: Bool
    @State private var passwordPromptVisible = false
    @State private var promptRemoteID = ""
    @State private var replacementKey: String?
    @State private var promptPassword = ""
    @State private var promptRememberPassword = false
    @State private var groupFilter: String?
    @State private var groupDevice: RecentConnection?
    @State private var groupToDelete: (name: String, history: ConnectionHistory)?
    @State private var serverQuickConfigVisible = false
    @State private var pairingSheetVisible = false
    @State private var isManualRefreshingDevices = false
    @State private var devicesJustRefreshed = false

    private let connectionAccent = Color(red: 0.145, green: 0.388, blue: 0.922)
    private let connectionAccentEnd = Color(red: 0.114, green: 0.306, blue: 0.847)

    private var trimmedRemoteID: String {
        session.remoteID.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private var canSubmitRemoteID: Bool {
        PublicAccountManager.parseConnectTarget(trimmedRemoteID) != nil
            || PublicAccountManager.isCrossServerPassCode(trimmedRemoteID)
    }

    private var groupedRemoteID: Binding<String> {
        Binding(
            get: {
                let raw = session.remoteID
                if raw.contains("@") || raw.contains(":") || raw.contains("/") || raw.contains("?") || raw.contains("-") || raw.contains(where: \.isLetter) {
                    return raw
                }
                return formatRemoteID(raw)
            },
            set: { value in
                if value.count > 12,
                   let range = value.range(of: #"(?i)YD-[A-Z0-9]{4}-[A-Z0-9]{4}"#, options: .regularExpression) {
                    session.remoteID = String(value[range]).uppercased()
                    return
                }
                if value.contains("@") || value.contains(":") || value.contains("/") || value.contains("?") || value.contains("-") || value.contains(where: \.isLetter) {
                    session.remoteID = value.trimmingCharacters(in: .whitespacesAndNewlines)
                } else {
                    session.remoteID = String(value.filter(\.isNumber).prefix(9))
                }
            }
        )
    }

    private var signalIsConnected: Bool { session.signalConnected }
    private var signalHasError: Bool { session.signalHasError }

    private var signalTint: Color {
        if signalIsConnected { return .green }
        if signalHasError { return .red }
        return .orange
    }

    private var signalSymbol: String {
        if signalIsConnected { return "checkmark.circle.fill" }
        if signalHasError { return "exclamationmark.triangle.fill" }
        return "arrow.triangle.2.circlepath"
    }

    private func recentConnectionColumns(windowWidth: CGFloat) -> [GridItem] {
        if windowWidth >= 600 {
            return [GridItem(.adaptive(minimum: 180), spacing: 12, alignment: .top)]
        }
        return [
            GridItem(.flexible(), spacing: 12, alignment: .top),
            GridItem(.flexible(), spacing: 12, alignment: .top)
        ]
    }

    private var recentGroups: [String] {
        Set(session.recentConnections.flatMap(\.groups)).sorted()
    }

    private var orderedRecentConnections: [RecentConnection] {
        session.recentConnections.enumerated()
            .filter { entry in
                guard let groupFilter else { return true }
                return groupFilter.isEmpty ? entry.element.groups.isEmpty : entry.element.groups.contains(groupFilter)
            }
            .sorted { lhs, rhs in
                let lhsOnline = session.isRecentConnectionOnline(lhs.element)
                let rhsOnline = session.isRecentConnectionOnline(rhs.element)
                if lhsOnline != rhsOnline { return lhsOnline }
                return lhs.offset < rhs.offset
            }
            .map(\.element)
    }

    var body: some View {
        ZStack {
            Color(.systemGroupedBackground).ignoresSafeArea()

            GeometryReader { proxy in
                let isWide = proxy.size.width >= MobileLayout.twoColumnBreakpoint
                // AnyLayout keeps the fields, focus and scroll view alive when
                // rotation or iPad multitasking crosses the layout breakpoint.
                let layout = isWide
                    ? AnyLayout(HStackLayout(alignment: .top, spacing: 24))
                    : AnyLayout(VStackLayout(spacing: 20))

                ScrollView(.vertical) {
                    layout {
                        Group {
                            if session.hasNetworkConsent && session.customServer == nil && !publicAccount.isSignedIn {
                                DeploymentAuthCard(session: session)
                            } else {
                                remoteConnectionPanel
                            }
                        }
                        .frame(width: isWide ? 372 : nil)

                        if publicAccount.isSignedIn {
                            cloudDevicesPanel
                                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
                        } else {
                            VStack(alignment: .leading, spacing: 18) {
                                recentConnectionsPanel(windowWidth: proxy.size.width)
                                    .id(session.history.key)
                                    .alert(NSLocalizedString("删除分组", comment: ""),
                                           isPresented: Binding(get: { groupToDelete != nil },
                                                                set: { if !$0 { groupToDelete = nil } }),
                                           presenting: groupToDelete) { group in
                                        Button(NSLocalizedString("删除", comment: ""), role: .destructive) {
                                            session.deleteGroup(group.name, in: group.history)
                                        }
                                        Button(NSLocalizedString("取消", comment: ""), role: .cancel) {}
                                    } message: { group in
                                        Text(verbatim: group.name + "\n" + NSLocalizedString("组内设备和连接记录将保留。", comment: ""))
                                    }
                            }
                            .frame(maxHeight: .infinity)
                        }
                    }
                    .frame(maxWidth: MobileLayout.homeMaximumWidth)
                    // Short multitasking windows and the onscreen keyboard
                    // must not squeeze the recent list below a usable height.
                    .frame(height: max(isWide ? 260 : 420, proxy.size.height - 36),
                           alignment: .top)
                    .frame(maxWidth: .infinity)
                    .padding(.horizontal, 20)
                    .padding(.top, 24)
                    .padding(.bottom, 12)
                }
                .scrollDismissesKeyboard(.interactively)
                .refreshable {
                    await triggerManualDevicesRefresh()
                }
            }

            if session.isConnecting {
                connectionProgressOverlay
            }

        }
        .toolbar {
            if #available(iOS 26.0, *) {
                navigationToolbar.sharedBackgroundVisibility(.hidden)
            } else {
                navigationToolbar
            }
        }
        .background {
            KeyboardDismissTapView {
                remoteIDFocused = false
            }
            .allowsHitTesting(false)
        }
        .sheet(isPresented: $serverQuickConfigVisible) {
            CustomServerQuickSheet(session: session)
                .presentationDetents([.height(480), .large])
                .presentationDragIndicator(.visible)
        }
        .sheet(isPresented: $pairingSheetVisible) {
            NavigationStack {
                DevicePairingView(deviceID: session.localIdentity)
                    .toolbar {
                        ToolbarItem(placement: .cancellationAction) {
                            Button(NSLocalizedString("关闭", comment: "")) {
                                pairingSheetVisible = false
                            }
                        }
                    }
            }
            .presentationDetents([.medium, .large])
        }
        .task(id: publicAccount.isSignedIn) {
            if publicAccount.isSignedIn {
                await publicAccount.fetchDevices()
                syncCloudPresenceWatch()
                let activeSrv = session.customServer ?? .official
                let recents = session.recentConnections
                for (idx, item) in recents.enumerated() {
                    await publicAccount.registerSavedDevice(
                        peerID: item.remoteID,
                        signalHost: activeSrv.host,
                        signalPort: activeSrv.signalPort,
                        deviceName: item.alias.isEmpty ? item.displayName : item.alias,
                        platform: item.platform.rawValue,
                        refreshAfter: idx == recents.count - 1
                    )
                }
                syncCloudPresenceWatch()
            } else {
                session.setExtraWatchedDeviceIDs([])
            }
        }
        .onValueChange(of: publicAccount.cloudDevices) { _ in
            syncCloudPresenceWatch()
        }
        .onValueChange(of: session.customServer) { _ in
            syncCloudPresenceWatch()
        }
        .sheet(isPresented: $passwordPromptVisible) {
            PasswordPromptView(remoteID: promptRemoteID,
                               password: $promptPassword,
                               rememberPassword: $promptRememberPassword) {
                guard passwordPromptVisible, session.canStartConnection else { return }
                passwordPromptVisible = false
                session.remoteID = promptRemoteID
                session.connect(password: promptPassword,
                                rememberPassword: promptRememberPassword, replacement: replacementKey)
            }
            .presentationDetents([.height(340)])
            .presentationDragIndicator(.visible)
        }
        .onValueChange(of: session.requestedPasswordPrompt) { prompt in
            guard let prompt else { return }
            session.requestedPasswordPrompt = nil
            connectOrPromptForPassword(for: prompt.target, replacement: prompt.expectedKey)
        }
        .sheet(item: $groupDevice) { device in
            RecentGroupEditor(device: device, groups: recentGroups) { groups in
                session.editRecentConnection(device.id, groups: groups)
            }
            .presentationDetents([.medium, .large])
        }
        .onValueChange(of: session.history) { _ in
            passwordPromptVisible = false
            promptRemoteID = ""
            promptPassword = ""
            promptRememberPassword = false
            groupFilter = nil
            groupDevice = nil
            groupToDelete = nil
        }
        .onValueChange(of: recentGroups) { groups in
            if let groupFilter, !groupFilter.isEmpty, !groups.contains(groupFilter) {
                self.groupFilter = nil
            }
        }
        .alert(NSLocalizedString("设备离线", comment: ""), isPresented: Binding(
            get: { session.deviceOfflineAlertVisible },
            set: { visible in
                if !visible { session.dismissDeviceOfflineAlert() }
            }
        )) {
            Button(NSLocalizedString("确定", comment: "")) {
                session.dismissDeviceOfflineAlert()
            }
        }
        .alert(NSLocalizedString("远程唤醒", comment: ""), isPresented: Binding(
            get: { session.wakeStatusMessage != nil },
            set: { visible in
                if !visible { session.wakeStatusMessage = nil }
            }
        )) {
            Button(NSLocalizedString("确定", comment: "")) {
                session.wakeStatusMessage = nil
            }
        } message: {
            Text(session.wakeStatusMessage ?? "")
        }
        .onDisappear {
            remoteIDFocused = false
            passwordPromptVisible = false
        }
    }

    @ToolbarContentBuilder
    private var navigationToolbar: some ToolbarContent {
        ToolbarItem(placement: .navigationBarLeading) {
            if session.hasNetworkConsent {
                signalStatusBadge
                    .fixedSize(horizontal: true, vertical: false)
            } else {
                Button {
                    remoteIDFocused = false
                    session.showPrivacyNotice()
                } label: {
                    signalStatusBadge
                        .fixedSize(horizontal: true, vertical: false)
                }
                .buttonStyle(.plain)
                .accessibilityHint(NSLocalizedString("打开隐私政策", comment: ""))
            }
        }
        ToolbarItem(placement: .navigationBarTrailing) {
            if clipboard.options.enabled {
                NavigationLink(value: HomeDestination.clipboard) {
                    Image(systemName: "doc.on.clipboard")
                        .font(.system(size: 17, weight: .semibold))
                        .frame(width: 40, height: 40)
                        .background(Color(.secondarySystemGroupedBackground),
                                    in: RoundedRectangle(cornerRadius: 10, style: .continuous))
                }
                .foregroundStyle(clipboard.linkedDevices.isEmpty ? Color.secondary : connectionAccent)
                .accessibilityLabel(NSLocalizedString("跨设备复制粘贴", comment: ""))
            }
        }
        ToolbarItem(placement: .navigationBarTrailing) {
            NavigationLink(value: HomeDestination.settings) {
                Image(systemName: "gearshape")
                    .font(.system(size: 18, weight: .semibold))
                    .frame(width: 40, height: 40)
                    .background(Color(.secondarySystemGroupedBackground),
                                in: RoundedRectangle(cornerRadius: 10,
                                                     style: .continuous))
                    .overlay(alignment: .topTrailing) {
                        if appUpdates.updateAvailable {
                            Text("!")
                                .font(.system(size: 10, weight: .bold))
                                .foregroundStyle(.white)
                                .frame(width: 16, height: 16)
                                .background(.red, in: Circle())
                                .offset(x: 5, y: -3)
                                .accessibilityHidden(true)
                        }
                    }
            }
            .foregroundStyle(.primary)
            .disabled(session.isConnecting)
            .accessibilityLabel(appUpdates.updateAvailable ? NSLocalizedString("设置，有新版本", comment: "") : NSLocalizedString("设置", comment: ""))
        }
    }

    private var announcementPlacement: ToolbarItemPlacement {
        if #available(iOS 27.0, *) { return .topBarPinnedTrailing }
        return .navigationBarTrailing
    }

    private var signalStatusBadge: some View {
        HStack(spacing: 6) {
            if session.hasNetworkConsent {
                Image(systemName: signalSymbol)
                    .font(.caption.weight(.bold))
            }
            Text(session.signalStatus)
                .font(.caption.weight(.semibold))
                .lineLimit(1)
        }
        .foregroundStyle(signalTint)
        .padding(.horizontal, 11)
        // Leave room for both toolbar actions even when the status is an error.
        .frame(maxWidth: 196, minHeight: 34, maxHeight: 34, alignment: .leading)
        .background(signalTint.opacity(0.11), in: Capsule())
        .overlay {
            Capsule()
                .stroke(signalTint.opacity(0.22), lineWidth: 1)
        }
        .contentShape(Capsule())
    }

    private var remoteConnectionPanel: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 8) {
                ZStack {
                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                        .fill(LinearGradient(colors: [Color(red: 0.23, green: 0.51, blue: 0.96), connectionAccent],
                                             startPoint: .topLeading, endPoint: .bottomTrailing))
                        .frame(width: 26, height: 26)
                    Image(systemName: "desktopcomputer")
                        .font(.system(size: 12, weight: .bold))
                        .foregroundStyle(.white)
                }
                Text(NSLocalizedString("远程桌面", comment: ""))
                    .font(.headline.weight(.bold))
                Spacer()
                Button {
                    remoteIDFocused = false
                    serverQuickConfigVisible = true
                } label: {
                    HStack(spacing: 4) {
                        Image(systemName: publicAccount.isSignedIn ? "person.crop.circle.fill.badge.checkmark" : "person.crop.circle")
                            .font(.caption.weight(.semibold))
                        Text(publicAccount.signedInEmail ?? (session.customServer != nil
                             ? NSLocalizedString("自有部署 · 已加密", comment: "")
                             : NSLocalizedString("官方公共服务", comment: "")))
                            .font(.caption.weight(.semibold))
                            .lineLimit(1)
                    }
                    .foregroundStyle(connectionAccent)
                    .padding(.horizontal, 10)
                    .padding(.vertical, 5)
                    .background(Color.white.opacity(0.92), in: Capsule())
                    .overlay {
                        Capsule().stroke(Color(red: 0.78, green: 0.86, blue: 1.0), lineWidth: 1)
                    }
                }
                .buttonStyle(.plain)
            }

            HStack(spacing: 8) {
                TextField(NSLocalizedString("9 位 ID 或跨服码", comment: ""), text: groupedRemoteID)
                    .keyboardType(.asciiCapable)
                    .textContentType(.none)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .font(trimmedRemoteID.count > 12
                          ? .system(.subheadline, design: .rounded).weight(.semibold)
                          : .system(.title3, design: .rounded).weight(.semibold))
                    .monospacedDigit()
                    .focused($remoteIDFocused)
                    .padding(.horizontal, 14)
                    .frame(height: 50)
                    .background(Color.white,
                                in: RoundedRectangle(cornerRadius: 14,
                                                     style: .continuous))
                    .overlay {
                        RoundedRectangle(cornerRadius: 14, style: .continuous)
                            .stroke(remoteIDFocused
                                    ? connectionAccent
                                    : Color(red: 0.81, green: 0.88, blue: 0.99),
                                    lineWidth: remoteIDFocused ? 2 : 1)
                    }
                    .shadow(color: remoteIDFocused
                            ? connectionAccent.opacity(0.12) : .clear,
                            radius: 8, y: 2)

                Button {
                    connectOrPromptForPassword(for: trimmedRemoteID)
                } label: {
                    Text(NSLocalizedString("连接", comment: ""))
                        .font(.system(size: 16, weight: .bold))
                        .lineLimit(1)
                        .minimumScaleFactor(0.65)
                        .frame(width: 84, height: 50)
                        .foregroundStyle(.white)
                        .background(LinearGradient(colors: [
                            connectionAccent,
                            connectionAccentEnd
                        ], startPoint: .topLeading, endPoint: .bottomTrailing))
                        .clipShape(RoundedRectangle(cornerRadius: 14,
                                                    style: .continuous))
                        .shadow(color: connectionAccent.opacity(0.24),
                                radius: 8, y: 4)
                }
                .buttonStyle(.plain)
                .disabled(!canSubmitRemoteID || session.isConnecting)
                .opacity(!canSubmitRemoteID || session.isConnecting ? 0.45 : 1)
                .accessibilityLabel(NSLocalizedString("连接", comment: ""))
            }

            Divider()
                .opacity(0.6)

            HStack(spacing: 8) {
                Button {
                    remoteIDFocused = false
                    serverQuickConfigVisible = true
                } label: {
                    HStack(spacing: 6) {
                        Image(systemName: session.customServer != nil ? "lock.shield.fill" : "globe")
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(session.customServer != nil ? Color(red: 0.05, green: 0.56, blue: 0.36) : connectionAccent)
                        Text(session.customServer != nil
                             ? NSLocalizedString("自有服务器部署", comment: "")
                             : NSLocalizedString("官方公共服务", comment: ""))
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(session.customServer != nil ? Color(red: 0.05, green: 0.56, blue: 0.36) : connectionAccent)
                            .lineLimit(1)
                        Image(systemName: "chevron.right")
                            .font(.system(size: 10, weight: .bold))
                            .foregroundStyle((session.customServer != nil ? Color(red: 0.05, green: 0.56, blue: 0.36) : connectionAccent).opacity(0.75))
                    }
                    .frame(maxWidth: .infinity, minHeight: 38)
                    .background(Color.white.opacity(0.92), in: RoundedRectangle(cornerRadius: 11, style: .continuous))
                    .overlay {
                        RoundedRectangle(cornerRadius: 11, style: .continuous)
                            .stroke(Color(red: 0.78, green: 0.86, blue: 1.0), lineWidth: 1)
                    }
                }
                .buttonStyle(.plain)

                Button {
                    remoteIDFocused = false
                    pairingSheetVisible = true
                } label: {
                    HStack(spacing: 6) {
                        Image(systemName: "key.fill")
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(.secondary)
                        Text(NSLocalizedString("本机配对", comment: ""))
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(.primary)
                            .lineLimit(1)
                    }
                    .frame(maxWidth: .infinity, minHeight: 38)
                    .background(Color.white.opacity(0.92), in: RoundedRectangle(cornerRadius: 11, style: .continuous))
                    .overlay {
                        RoundedRectangle(cornerRadius: 11, style: .continuous)
                            .stroke(Color(red: 0.78, green: 0.86, blue: 1.0), lineWidth: 1)
                    }
                }
                .buttonStyle(.plain)
            }
        }
        .padding(16)
        .background(
            LinearGradient(
                colors: [
                    Color(red: 0.95, green: 0.97, blue: 1.0),
                    Color(red: 0.90, green: 0.94, blue: 1.0),
                    Color(red: 0.86, green: 0.91, blue: 1.0)
                ],
                startPoint: .topLeading,
                endPoint: .bottomTrailing
            ),
            in: RoundedRectangle(cornerRadius: 20, style: .continuous)
        )
        .overlay {
            RoundedRectangle(cornerRadius: 20, style: .continuous)
                .stroke(Color(red: 0.78, green: 0.86, blue: 1.0), lineWidth: 1)
        }
        .shadow(color: connectionAccent.opacity(0.10), radius: 16, y: 6)
    }

    private var recentGroupPicker: some View {
        let all = NSLocalizedString("全部设备", comment: "")
        let ungrouped = NSLocalizedString("未分组", comment: "")
        let selected = groupFilter.map { $0.isEmpty ? ungrouped : $0 } ?? all
        return Menu {
            Picker(NSLocalizedString("分组", comment: ""), selection: $groupFilter) {
                Text(all).tag(nil as String?)
                Text(ungrouped).tag(Optional(""))
                ForEach(recentGroups, id: \.self) { group in
                    Text(verbatim: group).tag(Optional(group))
                }
            }
            .pickerStyle(.inline)
            if !recentGroups.isEmpty {
                Divider()
                Menu {
                    ForEach(recentGroups, id: \.self) { name in
                        Button { groupToDelete = (name, session.history) } label: { Text(verbatim: name) }
                    }
                } label: {
                    Label(NSLocalizedString("删除分组", comment: ""), systemImage: "trash")
                }
            }
        } label: {
            HStack(spacing: 4) {
                Text(verbatim: selected).lineLimit(1)
                Image(systemName: "chevron.up.chevron.down")
                    .font(.caption2.weight(.semibold))
            }
            .font(.subheadline)
            .foregroundStyle(.tint)
            .frame(minHeight: 44)
            .contentShape(Rectangle())
        }
        .accessibilityLabel(NSLocalizedString("分组", comment: ""))
        .accessibilityValue(Text(verbatim: selected))
    }

    private func syncCloudPresenceWatch() {
        let activeSrv = session.customServer ?? .official
        let ids = publicAccount.cloudDevices.compactMap { dev -> String? in
            let sameHost = dev.signalHost.caseInsensitiveCompare(activeSrv.host) == .orderedSame
            return (sameHost && dev.signalPort == activeSrv.signalPort) ? dev.peerId : nil
        }
        session.setExtraWatchedDeviceIDs(ids)
    }

    private func effectiveCloudDeviceOnline(_ dev: PublicAccountManager.CloudDevice) -> Bool {
        let activeSrv = session.customServer ?? .official
        if dev.signalHost.caseInsensitiveCompare(activeSrv.host) == .orderedSame,
           dev.signalPort == activeSrv.signalPort,
           let live = session.knownDeviceOnline(dev.peerId) {
            return live
        }
        return dev.online
    }

    @MainActor
    private func triggerManualDevicesRefresh() async {
        guard !isManualRefreshingDevices else { return }
        isManualRefreshingDevices = true
        devicesJustRefreshed = false
        UIImpactFeedbackGenerator(style: .light).impactOccurred()
        session.refreshPresenceNow()
        if publicAccount.isSignedIn {
            await publicAccount.fetchDevices()
            syncCloudPresenceWatch()
            session.refreshPresenceNow()
        } else {
            try? await Task.sleep(nanoseconds: 320_000_000)
        }
        isManualRefreshingDevices = false
        if publicAccount.lastDevicesError.isEmpty {
            devicesJustRefreshed = true
            Task { @MainActor in
                try? await Task.sleep(nanoseconds: 1_600_000_000)
                devicesJustRefreshed = false
            }
        }
    }

    private var devicesRefreshButton: some View {
        let busy = isManualRefreshingDevices || publicAccount.isFetchingDevices
        let tint: Color = devicesJustRefreshed ? Color(red: 0.02, green: 0.59, blue: 0.41) : connectionAccent
        return Button {
            Task { await triggerManualDevicesRefresh() }
        } label: {
            HStack(spacing: 5) {
                if busy {
                    ProgressView()
                        .controlSize(.mini)
                        .tint(connectionAccent)
                } else {
                    Image(systemName: devicesJustRefreshed ? "checkmark" : "arrow.clockwise")
                        .font(.caption.weight(.bold))
                }
                Text(busy
                     ? NSLocalizedString("刷新中…", comment: "")
                     : (devicesJustRefreshed ? NSLocalizedString("已刷新", comment: "") : NSLocalizedString("刷新", comment: "")))
                    .font(.caption.weight(.semibold))
            }
            .foregroundStyle(tint)
            .padding(.horizontal, 12)
            .padding(.vertical, 6)
            .background(tint.opacity(0.12), in: Capsule())
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .disabled(busy)
    }

    private var cloudDevicesPanel: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text(NSLocalizedString("我的设备", comment: ""))
                    .font(.title3.bold())
                if !publicAccount.cloudDevices.isEmpty {
                    Text(String(format: NSLocalizedString("%1$@ 台设备", comment: ""), String(publicAccount.cloudDevices.count)))
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(.secondary)
                        .padding(.horizontal, 8)
                        .padding(.vertical, 3)
                        .background(Color(.tertiarySystemFill), in: Capsule())
                }
                Spacer()
                devicesRefreshButton
            }
            if !publicAccount.lastDevicesError.isEmpty {
                HStack(spacing: 8) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .font(.caption)
                        .foregroundStyle(.orange)
                    Text(publicAccount.lastDevicesError)
                        .font(.caption)
                        .foregroundStyle(.primary)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    Button(NSLocalizedString("重试", comment: "")) {
                        Task { await triggerManualDevicesRefresh() }
                    }
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(connectionAccent)
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 8)
                .background(Color.orange.opacity(0.12), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
            }
            if publicAccount.cloudDevices.isEmpty {
                Text(NSLocalizedString("在电脑端登录同一云磁账号后，设备会自动同步到这里，免输 ID 一键跨服直连。", comment: ""))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .padding(14)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 16, style: .continuous))
            } else {
                LazyVGrid(columns: [GridItem(.flexible(), spacing: 12), GridItem(.flexible(), spacing: 12)], spacing: 12) {
                    ForEach(publicAccount.cloudDevices) { dev in
                        let isOnline = effectiveCloudDeviceOnline(dev)
                        let plat = dev.platform.lowercased()
                        let gradColors: [Color] = plat.contains("win")
                            ? [Color(red: 0.11, green: 0.31, blue: 0.85), Color(red: 0.23, green: 0.51, blue: 0.96)]
                            : (plat.contains("mac") || plat.contains("darwin"))
                            ? [Color(red: 0.06, green: 0.09, blue: 0.16), Color(red: 0.20, green: 0.25, blue: 0.33)]
                            : plat.contains("android")
                            ? [Color(red: 0.06, green: 0.44, blue: 0.35), Color(red: 0.13, green: 0.62, blue: 0.49)]
                            : [Color(red: 0.12, green: 0.23, blue: 0.54), Color(red: 0.15, green: 0.39, blue: 0.92)]
                        let platTitle = plat.contains("win") ? "Windows"
                            : (plat.contains("mac") || plat.contains("darwin")) ? "macOS"
                            : plat.contains("android") ? "Android"
                            : plat.contains("linux") ? "Linux" : NSLocalizedString("远程电脑", comment: "")
                        Button {
                            let overrideSrv = SignalServerConfiguration(host: dev.signalHost, signalPort: dev.signalPort)
                            connectOrPromptForPassword(for: dev.peerId, overrideServer: overrideSrv, mutualToken: dev.mutualToken)
                        } label: {
                            VStack(alignment: .leading, spacing: 0) {
                                ZStack(alignment: .topLeading) {
                                    LinearGradient(colors: gradColors, startPoint: .topLeading, endPoint: .bottomTrailing)
                                        .aspectRatio(16.0 / 9.0, contentMode: .fill)
                                    Text(platTitle)
                                        .font(.headline.weight(.bold))
                                        .foregroundStyle(.white.opacity(0.92))
                                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                                    HStack(spacing: 4) {
                                        Circle()
                                            .fill(isOnline ? Color(red: 0.43, green: 0.91, blue: 0.72) : Color.white.opacity(0.6))
                                            .frame(width: 6, height: 6)
                                        Text(isOnline ? NSLocalizedString("在线", comment: "") : NSLocalizedString("离线", comment: ""))
                                            .font(.caption2.weight(.bold))
                                            .foregroundStyle(isOnline ? Color(red: 0.43, green: 0.91, blue: 0.72) : Color.white.opacity(0.85))
                                        if !dev.mutualToken.isEmpty {
                                            Text("· " + NSLocalizedString("免密互通", comment: ""))
                                                .font(.caption2.weight(.semibold))
                                                .foregroundStyle(.white.opacity(0.9))
                                        }
                                    }
                                    .padding(.horizontal, 8)
                                    .padding(.vertical, 3)
                                    .background(Color.black.opacity(0.45), in: Capsule())
                                    .padding(8)
                                }
                                .clipped()

                                VStack(alignment: .leading, spacing: 4) {
                                    Text(dev.deviceName.isEmpty ? formatRemoteID(dev.peerId) : dev.deviceName)
                                        .font(.subheadline.weight(.semibold))
                                        .foregroundStyle(.primary)
                                        .lineLimit(1)
                                    HStack(spacing: 6) {
                                        Text(formatRemoteID(dev.peerId))
                                            .font(.caption2.monospaced())
                                            .foregroundStyle(.secondary)
                                            .lineLimit(1)
                                        Spacer(minLength: 2)
                                        if !isOnline && !plat.contains("android") && !plat.contains("ios") {
                                            Button {
                                                session.wakeRemoteDevice(peerId: dev.peerId)
                                            } label: {
                                                Label(NSLocalizedString("唤醒", comment: ""), systemImage: "bolt.fill")
                                                    .font(.system(size: 10, weight: .semibold))
                                                    .foregroundStyle(Color(red: 0.11, green: 0.31, blue: 0.85))
                                                    .padding(.horizontal, 7)
                                                    .padding(.vertical, 2.5)
                                                    .background(Color(red: 0.11, green: 0.31, blue: 0.85).opacity(0.12), in: Capsule())
                                            }
                                            .buttonStyle(.plain)
                                        }
                                    }
                                }
                                .padding(10)
                            }
                            .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 16, style: .continuous))
                            .overlay {
                                RoundedRectangle(cornerRadius: 16, style: .continuous)
                                    .stroke(Color(.separator).opacity(0.25), lineWidth: 1)
                            }
                            .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
                        }
                        .buttonStyle(.plain)
                        .contextMenu {
                            Button {
                                let overrideSrv = SignalServerConfiguration(host: dev.signalHost, signalPort: dev.signalPort)
                                connectOrPromptForPassword(for: dev.peerId, overrideServer: overrideSrv, mutualToken: dev.mutualToken)
                            } label: {
                                Label(NSLocalizedString("连接", comment: ""), systemImage: "arrow.right")
                            }
                            if !plat.contains("android") && !plat.contains("ios") {
                                Button {
                                    session.wakeRemoteDevice(peerId: dev.peerId)
                                } label: {
                                    Label(NSLocalizedString("远程唤醒", comment: ""), systemImage: "bolt.horizontal.circle")
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    @ViewBuilder
    private func recentConnectionsPanel(windowWidth: CGFloat) -> some View {
        let connections = orderedRecentConnections
        let title = Text(NSLocalizedString("我的设备", comment: "")).font(.title3.bold())
        VStack(alignment: .leading, spacing: 14) {
            if session.recentConnections.isEmpty {
                HStack {
                    title
                    Spacer()
                    devicesRefreshButton
                }
            } else {
                let count = Text(String(format: NSLocalizedString("%1$@ 台设备", comment: ""), String(connections.count)))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                ViewThatFits(in: .horizontal) {
                    HStack(alignment: .center, spacing: 8) {
                        title
                        Spacer(minLength: 8)
                        count
                        recentGroupPicker
                        devicesRefreshButton
                    }
                    VStack(alignment: .trailing, spacing: 4) {
                        HStack(alignment: .center, spacing: 8) {
                            title
                            Spacer(minLength: 8)
                            count
                            devicesRefreshButton
                        }
                        recentGroupPicker
                    }
                }
            }

            if session.recentConnections.isEmpty {
                VStack(spacing: 10) {
                    Image(systemName: "clock.arrow.circlepath")
                        .font(.system(size: 30, weight: .medium))
                        .foregroundStyle(.tertiary)
                    Text(NSLocalizedString("还没有连接记录", comment: ""))
                        .font(.headline)
                    Text(NSLocalizedString("成功连接后，这里会显示远端桌面的缩略图。", comment: ""))
                        .font(.footnote)
                        .foregroundStyle(.secondary)
                        .multilineTextAlignment(.center)
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else if connections.isEmpty {
                Text(NSLocalizedString("该分组暂无近期连接", comment: ""))
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                ScrollView(.vertical) {
                    LazyVGrid(columns: recentConnectionColumns(windowWidth: windowWidth), spacing: 12) {
                        ForEach(connections) { connection in
                            RecentConnectionCard(
                                connection: connection,
                                thumbnail: session.thumbnailImage(for: connection),
                                online: session.isRecentConnectionOnline(connection),
                                isSelfHosted: session.customServer != nil,
                                canWake: !connection.remoteID.contains(":") && connection.platform != .ios,
                                connect: { connectOrPromptForPassword(for: connection.remoteID) },
                                wake: { session.wakeRemoteDevice(peerId: connection.remoteID) },
                                rename: { session.editRecentConnection(connection.id, alias: $0) },
                                editGroups: { groupDevice = connection },
                                delete: {
                                    session.removeRecentConnection(connection)
                                }
                            )
                        }
                    }
                    .padding(.bottom, 2)
                }
            }
        }
        .padding(16)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .background(Color(.secondarySystemGroupedBackground),
                    in: RoundedRectangle(cornerRadius: 18, style: .continuous))
        .overlay {
            RoundedRectangle(cornerRadius: 18, style: .continuous)
                .stroke(Color(.separator).opacity(0.35), lineWidth: 1)
        }
    }

    private var connectionProgressOverlay: some View {
        ZStack {
            Color.clear
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture { }

            VStack(spacing: 0) {
                VStack(spacing: 14) {
                    ProgressView()
                        .controlSize(.large)
                        .tint(connectionAccent)

                    VStack(spacing: 6) {
                        Text(NSLocalizedString("正在连接", comment: ""))
                            .font(.title3.weight(.semibold))
                            .foregroundStyle(.primary)
                        Text(session.connectionStatus)
                            .font(.subheadline)
                            .foregroundStyle(.secondary)
                            .multilineTextAlignment(.center)
                            .lineLimit(2)
                            .frame(minHeight: 36)
                    }
                }
                .padding(.horizontal, 26)
                .padding(.top, 24)
                .padding(.bottom, 20)

                Divider()

                Button(role: .cancel, action: session.disconnect) {
                    Text(NSLocalizedString("取消连接", comment: ""))
                        .font(.subheadline.weight(.semibold))
                        .foregroundStyle(Color.red)
                        .frame(maxWidth: .infinity)
                        .frame(height: 46)
                }
                .buttonStyle(.plain)
            }
            .frame(width: 292)
            .background(Color.white,
                        in: RoundedRectangle(cornerRadius: 24,
                                             style: .continuous))
            .overlay {
                RoundedRectangle(cornerRadius: 24, style: .continuous)
                    .stroke(Color(.separator).opacity(0.24), lineWidth: 0.8)
            }
            .shadow(color: .black.opacity(0.22), radius: 28, y: 10)
        }
        .transition(.opacity.combined(with: .scale(scale: 0.96)))
    }

    private func connectOrPromptForPassword(for identifier: String,
                                            overrideServer: SignalServerConfiguration? = nil,
                                            replacement: String? = nil,
                                            mutualToken: String = "") {
        guard !passwordPromptVisible, session.canStartConnection else { return }
        guard session.hasNetworkConsent else {
            remoteIDFocused = false
            session.showPrivacyNotice()
            return
        }
        if PublicAccountManager.isCrossServerPassCode(identifier) {
            remoteIDFocused = false
            Task { @MainActor in
                if let resolved = await publicAccount.resolveCrossServerPass(identifier),
                   let host = resolved.host, let port = resolved.port {
                    let srv = SignalServerConfiguration(host: host, signalPort: port)
                    connectOrPromptForPassword(for: resolved.peerId, overrideServer: srv, replacement: replacement)
                } else {
                    session.showConnectionError(NSLocalizedString("一次性跨服凭证已失效或已被使用", comment: ""))
                }
            }
            return
        }
        guard let parsed = PublicAccountManager.parseConnectTarget(identifier) else {
            remoteIDFocused = true
            return
        }
        remoteIDFocused = false
        let target = parsed.peerId
        if let overrideServer {
            let active = session.customServer ?? .official
            session.sessionServerOverride = (overrideServer.host == active.host && overrideServer.signalPort == active.signalPort) ? nil : overrideServer
        } else if let host = parsed.host, let port = parsed.port {
            let parsedSrv = SignalServerConfiguration(host: host, signalPort: port)
            let active = session.customServer ?? .official
            session.sessionServerOverride = (parsedSrv.host == active.host && parsedSrv.signalPort == active.signalPort) ? nil : parsedSrv
        } else {
            session.sessionServerOverride = nil
        }
        session.remoteID = target
        if replacement == nil {
            if !mutualToken.isEmpty,
               let email = publicAccount.signedInEmail,
               let mutualPwd = CrossDeskRTCBridge.unsealMutualPassword(email: email, peerID: target, token: mutualToken),
               !mutualPwd.isEmpty {
                session.connect(password: mutualPwd, rememberPassword: true, saved: false)
                return
            }
            if let saved = session.savedCredential(for: target) {
                session.connect(password: saved, rememberPassword: true, saved: true)
                return
            }
        }
        replacementKey = replacement
        promptRemoteID = target
        promptPassword = ""
        promptRememberPassword = session.remembersPassword(for: target)
        passwordPromptVisible = true
    }

    private func formatRemoteID(_ value: String) -> String {
        guard value.count <= 9, value.allSatisfy({ $0.isNumber }) else { return value }
        let digits = Array(value)
        return stride(from: 0, to: digits.count, by: 3)
            .map { start in
                String(digits[start..<min(start + 3, digits.count)])
            }
            .joined(separator: " ")
    }
}

private struct RecentConnectionCard: View {
    let connection: RecentConnection
    let thumbnail: UIImage?
    let online: Bool
    var isSelfHosted: Bool = false
    var canWake: Bool = false
    let connect: () -> Void
    var wake: (() -> Void)? = nil
    let rename: (String) -> Void
    let editGroups: () -> Void
    let delete: () -> Void
    @State private var renaming = false
    @State private var nameDraft = ""

    private var platformColors: [Color] {
        switch connection.platform {
        case .windows:
            return [Color(red: 0.12, green: 0.38, blue: 0.70),
                    Color(red: 0.20, green: 0.48, blue: 0.77)]
        case .linux:
            return [Color(red: 0.63, green: 0.31, blue: 0.08),
                    Color(red: 0.73, green: 0.39, blue: 0.12)]
        case .macos:
            return [Color(red: 0.43, green: 0.29, blue: 0.68),
                    Color(red: 0.55, green: 0.39, blue: 0.77)]
        case .ios:
            return [Color(red: 0.08, green: 0.43, blue: 0.40),
                    Color(red: 0.12, green: 0.51, blue: 0.47)]
        case .unknown:
            return [Color(red: 0.35, green: 0.40, blue: 0.46),
                    Color(red: 0.45, green: 0.49, blue: 0.55)]
        }
    }

    var body: some View {
        Button(action: connect) {
            VStack(alignment: .leading, spacing: 0) {
                ZStack {
                    if let thumbnail {
                        Image(uiImage: thumbnail)
                            .resizable()
                            .scaledToFill()
                    } else {
                        LinearGradient(colors: platformColors,
                                       startPoint: .topLeading,
                                       endPoint: .bottomTrailing)
                        Text(connection.platform.displayName)
                            .font(.title3.weight(.semibold))
                            .lineLimit(1)
                            .minimumScaleFactor(0.8)
                            .foregroundStyle(.white)
                            .padding(8)
                            .accessibilityLabel(String(format: NSLocalizedString("被控端平台：%1$@", comment: ""), String(describing: connection.platform.displayName)))
                    }
                }
                .frame(maxWidth: .infinity)
                .aspectRatio(16 / 9, contentMode: .fit)
                .clipped()
                .overlay(alignment: .topLeading) {
                    if !connection.remoteID.contains(":") {
                        Text(NSLocalizedString(isSelfHosted ? "自有部署" : "官方公共", comment: ""))
                            .font(.system(size: 9.5, weight: .semibold))
                            .foregroundStyle(.white)
                            .padding(.horizontal, 7)
                            .padding(.vertical, 2.5)
                            .background(
                                (isSelfHosted ? Color(red: 0.02, green: 0.37, blue: 0.27) : Color(red: 0.11, green: 0.31, blue: 0.85)).opacity(0.88),
                                in: Capsule()
                            )
                            .padding(8)
                    }
                }

                VStack(alignment: .leading, spacing: 3) {
                    Text(connection.displayName)
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(.primary)
                        .lineLimit(1)
                    if !connection.groups.isEmpty {
                        Text(connection.groups.joined(separator: " · "))
                            .font(.caption2)
                            .foregroundStyle(.secondary)
                            .lineLimit(1)
                    }
                    HStack(spacing: 5) {
                        Text(connection.remoteID.contains(":") ? connection.remoteID : "ID \(connection.remoteID)")
                            .font(.caption2.monospacedDigit())
                            .foregroundStyle(.secondary)
                            .lineLimit(1)
                        Spacer(minLength: 4)
                        if connection.remembersPassword {
                            Image(systemName: "key.fill")
                                .font(.system(size: 9, weight: .semibold))
                                .foregroundStyle(.secondary)
                                .accessibilityLabel(NSLocalizedString("已保存密码", comment: ""))
                        }
                        Text(connection.remoteID.contains(":") ? "IP" : online ? NSLocalizedString("在线", comment: "") : NSLocalizedString("离线", comment: ""))
                            .font(.caption2.weight(.semibold))
                            .foregroundStyle(online ? Color.green : Color.secondary)
                            .accessibilityLabel(connection.remoteID.contains(":") ? "IP" : online ? NSLocalizedString("在线", comment: "") : NSLocalizedString("离线", comment: ""))
                    }
                }
                .padding(9)
            }
            .background(Color(.secondarySystemGroupedBackground))
            .clipShape(RoundedRectangle(cornerRadius: 14, style: .continuous))
            .overlay {
                RoundedRectangle(cornerRadius: 14, style: .continuous)
                    .stroke(Color(.separator).opacity(0.35), lineWidth: 1)
            }
        }
        .buttonStyle(.plain)
        .contextMenu { actions }
        .overlay(alignment: .topTrailing) {
            Menu { actions } label: {
                Image(systemName: "ellipsis")
                    .font(.footnote.weight(.semibold))
                    .foregroundStyle(Color(uiColor: .label))
                    .padding(.horizontal, 6)
                    .frame(minWidth: 26, minHeight: 17)
                    .background(Color(uiColor: .secondarySystemBackground), in: Capsule())
                    .overlay {
                        Capsule().strokeBorder(Color(uiColor: .separator), lineWidth: 0.75)
                    }
                    .frame(width: 44, height: 44)
                    .contentShape(Rectangle())
            }
            .accessibilityLabel(NSLocalizedString("更多操作", comment: ""))
        }
        .alert(NSLocalizedString("修改名称", comment: ""), isPresented: $renaming) {
            TextField(connection.hostName, text: $nameDraft)
            Button(NSLocalizedString("取消", comment: ""), role: .cancel) {}
            Button(NSLocalizedString("保存", comment: "")) { rename(nameDraft) }
        } message: {
            Text(connection.remoteID.contains(":") ? connection.remoteID : "ID \(connection.remoteID)")
        }
    }

    @ViewBuilder private var actions: some View {
        Button(action: connect) { Label(NSLocalizedString("连接", comment: ""), systemImage: "arrow.right") }
        if canWake, let wake {
            Button(action: wake) { Label(NSLocalizedString("远程唤醒", comment: ""), systemImage: "bolt.horizontal.circle") }
        }
        Button {
            nameDraft = connection.displayName
            renaming = true
        } label: { Label(NSLocalizedString("修改名称", comment: ""), systemImage: "pencil") }
        Button(action: editGroups) { Label(NSLocalizedString("修改分组", comment: ""), systemImage: "folder") }
        Button(role: .destructive, action: delete) {
            Label(NSLocalizedString("删除记录", comment: ""), systemImage: "trash")
        }
    }
}

private struct RecentGroupEditor: View {
    let device: RecentConnection
    let groups: [String]
    let save: ([String]) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var selected: Set<String>
    @State private var newGroup = ""

    init(device: RecentConnection, groups: [String], save: @escaping ([String]) -> Void) {
        self.device = device
        self.groups = groups
        self.save = save
        _selected = State(initialValue: Set(device.groups))
    }

    private var trimmedGroup: String { newGroup.trimmingCharacters(in: .whitespacesAndNewlines) }

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    ForEach([""] + groups, id: \.self) { group in
                        let checked = group.isEmpty ? selected.isEmpty && trimmedGroup.isEmpty : selected.contains(group)
                        Button {
                            if group.isEmpty { selected.removeAll(); newGroup = "" }
                            else if selected.contains(group) { selected.remove(group) }
                            else { selected.insert(group) }
                        } label: {
                            HStack {
                                Text(group.isEmpty ? NSLocalizedString("未分组", comment: "") : group)
                                    .foregroundStyle(.primary)
                                Spacer()
                                if checked { Image(systemName: "checkmark") }
                            }
                        }
                        .accessibilityAddTraits(checked ? .isSelected : [])
                    }
                    TextField(NSLocalizedString("新建分组（可选）", comment: ""), text: $newGroup)
                } header: {
                    Text("\(device.displayName) · ID \(device.id)").textCase(nil)
                }
            }
            .navigationTitle(NSLocalizedString("修改分组", comment: ""))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(NSLocalizedString("取消", comment: "")) { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(NSLocalizedString("保存", comment: "")) {
                        if !trimmedGroup.isEmpty { selected.insert(trimmedGroup) }
                        save(Array(selected))
                        dismiss()
                    }
                }
            }
        }
    }
}

private struct PasswordPromptView: View {
    let remoteID: String
    @Binding var password: String
    @Binding var rememberPassword: Bool
    let connect: () -> Void

    @Environment(\.dismiss) private var dismiss
    @FocusState private var passwordFocused: Bool
    @State private var passwordVisible = false

    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            HStack {
                VStack(alignment: .leading, spacing: 4) {
                    Text(NSLocalizedString("连接远程桌面", comment: ""))
                        .font(.title2.bold())
                    Text(remoteID.contains(":") ? remoteID : String(format: NSLocalizedString("对端 ID  %1$@", comment: ""), remoteID))
                        .font(.subheadline.monospacedDigit())
                        .foregroundStyle(.secondary)
                }
                Spacer()
                Button {
                    dismiss()
                } label: {
                    Image(systemName: "xmark.circle.fill")
                        .font(.title2)
                        .foregroundStyle(.secondary)
                }
                .accessibilityLabel(NSLocalizedString("关闭", comment: ""))
            }

            HStack(spacing: 10) {
                Group {
                    if passwordVisible {
                        TextField(NSLocalizedString(remoteID.contains(":") ? "IP 直连密码" : "访问密码", comment: ""), text: $password)
                    } else {
                        SecureField(NSLocalizedString(remoteID.contains(":") ? "IP 直连密码" : "访问密码", comment: ""), text: $password)
                    }
                }
                .keyboardType(.asciiCapable)
                .textContentType(.password)
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
                .focused($passwordFocused)

                Button {
                    passwordVisible.toggle()
                } label: {
                    Image(systemName: passwordVisible ? "eye.slash" : "eye")
                        .foregroundStyle(.secondary)
                }
                .accessibilityLabel(passwordVisible ? NSLocalizedString("隐藏密码", comment: "") : NSLocalizedString("显示密码", comment: ""))
            }
            .padding(.horizontal, 13)
            .frame(height: 50)
            .background(Color(.secondarySystemGroupedBackground),
                        in: RoundedRectangle(cornerRadius: 10,
                                             style: .continuous))
            .overlay {
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .stroke(Color(.separator).opacity(0.5), lineWidth: 1)
            }

            Toggle(isOn: $rememberPassword) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(NSLocalizedString("保存密码", comment: ""))
                        .font(.subheadline.weight(.semibold))
                    Text(NSLocalizedString("密码将安全保存在本机 Keychain 中", comment: ""))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
            }

            Button(action: connect) {
                Text(NSLocalizedString("连接", comment: ""))
                    .font(.headline)
                    .frame(maxWidth: .infinity)
                    .frame(height: 48)
            }
            .disabled(remoteID.contains(":") && password.range(of: "^[A-Za-z0-9]{6}$", options: .regularExpression) == nil)
            .buttonStyle(.borderedProminent)
            .buttonBorderShape(.roundedRectangle(radius: 10))
        }
        .padding(22)
        .onAppear {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) {
                passwordFocused = true
            }
        }
    }
}

private struct DevicePairingView: View {
    let deviceID: String
    @State private var info: [String: String]?
    @State private var copied = false

    var body: some View {
        Form {
            Section {
                Text(NSLocalizedString("将配对信息添加到被控端的可信设备列表，并核对指纹。", comment: ""))
                if let info, let fingerprint = info["fingerprint"], let pairing = info["pairing"] {
                    Text(fingerprint.enumerated().map { index, character in
                        (index > 0 && index % 4 == 0 ? " " : "") + String(character)
                    }.joined()).font(.footnote.monospaced()).textSelection(.enabled)
                    Button(NSLocalizedString("复制配对信息", comment: "")) {
                        UIPasteboard.general.setItems([["public.utf8-plain-text": pairing]], options: [.localOnly: true])
                        copied = true
                    }
                    if copied { Text(NSLocalizedString("配对信息已复制。", comment: "")).foregroundStyle(.secondary) }
                } else {
                    Text(NSLocalizedString("安全存储不可用，请解锁设备后重试", comment: "")).foregroundStyle(.orange)
                    Button(NSLocalizedString("重试", comment: "")) { load() }
                }
            }
        }
        .navigationTitle(NSLocalizedString("本机配对信息", comment: ""))
        .navigationBarTitleDisplayMode(.inline)
        .task { load() }
    }
    private func load() { info = CrossDeskRTCBridge.deviceTrustInfo(forDeviceID: deviceID); copied = false }
}

struct VideoSettingSegments: UIViewRepresentable {
    let labels: [String]
    let selectedIndex: Int?
    let select: (Int) -> Void

    func makeUIView(context: Context) -> Control { Control() }

    func updateUIView(_ control: Control, context: Context) {
        control.select = select
        control.setLabels(labels)
        let index = selectedIndex ?? UISegmentedControl.noSegment
        if control.selectedSegmentIndex != index { control.selectedSegmentIndex = index }
        control.isEnabled = context.environment.isEnabled
    }

    func sizeThatFits(_ proposal: ProposedViewSize, uiView: Control, context: Context) -> CGSize? {
        guard let width = proposal.width, width.isFinite else { return nil }
        return CGSize(width: width, height: uiView.intrinsicContentSize.height)
    }

    final class Control: UISegmentedControl {
        private var labels: [String] = []
        private var minimumWidthForEqualSegments: CGFloat = 0
        var select: ((Int) -> Void)?

        func setLabels(_ titles: [String]) {
            guard labels != titles else { return }
            labels = titles
            removeAllSegments()
            for (index, title) in titles.enumerated() {
                let action = UIAction(title: title) { [weak self] _ in self?.select?(index) }
                insertSegment(action: action, at: index, animated: false)
            }
            apportionsSegmentWidthsByContent = false
            minimumWidthForEqualSegments = intrinsicContentSize.width
            setNeedsLayout()
        }

        override func layoutSubviews() {
            // Keep equal segments unless a localized title needs more room.
            let fitTitles = bounds.width < minimumWidthForEqualSegments
            if apportionsSegmentWidthsByContent != fitTitles { apportionsSegmentWidthsByContent = fitTitles }
            super.layoutSubviews()
        }
    }
}

private struct CustomServerQuickSheet: View {
    @EnvironmentObject private var publicAccount: PublicAccountManager
    @ObservedObject var session: RemoteSessionModel
    @Environment(\.dismiss) private var dismiss

    @State private var usesCustom: Bool
    @State private var host: String
    @State private var port: String
    @State private var errorText: String?

    @State private var email = ""
    @State private var code = ""
    @State private var authMessage: String?
    @State private var authIsError = false
    @State private var confirmDelete = false
    @State private var copiedEncryptedCode = false

    init(session: RemoteSessionModel) {
        self.session = session
        let current = session.customServer
        let remembered = current ?? SignalServerConfiguration.loadLastCustom()
        _usesCustom = State(initialValue: current != nil)
        _host = State(initialValue: remembered?.encryptedAccessCode ?? remembered?.host ?? "")
        _port = State(initialValue: remembered.map { String($0.signalPort) } ?? "9099")
    }

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Picker(NSLocalizedString("选择服务模式", comment: ""), selection: $usesCustom) {
                        Text(NSLocalizedString("官方公共服务", comment: "")).tag(false)
                        Text(NSLocalizedString("自有服务器部署", comment: "")).tag(true)
                    }
                    .pickerStyle(.segmented)

                    if usesCustom {
                        LabeledContent(NSLocalizedString("地址 / 接入码", comment: "")) {
                            TextField(NSLocalizedString("填写服务器地址或 YDS 加密码", comment: ""), text: $host)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                                .keyboardType(.URL)
                                .multilineTextAlignment(.trailing)
                        }
                        if !host.trimmingCharacters(in: .whitespacesAndNewlines).uppercased().hasPrefix("YDS-") {
                            LabeledContent(NSLocalizedString("端口", comment: "")) {
                                TextField(NSLocalizedString("填写端口", comment: ""), text: $port)
                                    .keyboardType(.numberPad)
                                    .multilineTextAlignment(.trailing)
                            }
                        }
                        if let parsed = SignalServerConfiguration.parse(hostInput: host, portInput: port),
                           let code = parsed.encryptedAccessCode {
                            Button {
                                UIPasteboard.general.string = code
                                host = code
                                copiedEncryptedCode = true
                            } label: {
                                HStack(spacing: 6) {
                                    Image(systemName: copiedEncryptedCode ? "checkmark.shield.fill" : "lock.shield")
                                    Text(copiedEncryptedCode
                                         ? NSLocalizedString("已加密隐藏域名并复制接入码", comment: "")
                                         : NSLocalizedString("一键加密域名并复制 YDS 接入码", comment: ""))
                                        .font(.caption.weight(.semibold))
                                }
                            }
                        }
                    } else if !publicAccount.isSignedIn {
                        if let ssoLabel = publicAccount.ssoCandidateLabel {
                            Button {
                                authMessage = nil
                                Task {
                                    if let err = await publicAccount.loginWithSso() {
                                        authIsError = true
                                        authMessage = err
                                    } else {
                                        if session.customServer == nil {
                                            session.setNetworkSettings(server: nil, proxy: session.signalingProxy)
                                        }
                                        dismiss()
                                    }
                                }
                            } label: {
                                HStack {
                                    Image(systemName: "person.badge.key.fill")
                                    Text("以 \(ssoLabel) 继续（免验证码）")
                                        .font(.subheadline.weight(.bold))
                                }
                                .frame(maxWidth: .infinity)
                            }
                            .buttonStyle(.borderedProminent)
                            .disabled(publicAccount.isVerifyingCode)
                        }
                        HStack(spacing: 8) {
                            TextField(NSLocalizedString("输入常用邮箱", comment: ""), text: $email)
                                .keyboardType(.emailAddress)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                            Button {
                                authMessage = nil
                                Task {
                                    if let err = await publicAccount.sendCode(to: email) {
                                        authIsError = true
                                        authMessage = err
                                    } else {
                                        authIsError = false
                                        authMessage = publicAccount.lastSendWasPhone
                                            ? NSLocalizedString("短信验证码已发送，请注意查收", comment: "")
                                            : NSLocalizedString("验证码已发送至邮箱，请查收", comment: "")
                                    }
                                }
                            } label: {
                                Text(publicAccount.cooldownSeconds > 0
                                     ? "\(publicAccount.cooldownSeconds)s"
                                     : NSLocalizedString("获取验证码", comment: ""))
                                    .font(.caption.weight(.semibold))
                            }
                            .buttonStyle(.borderedProminent)
                            .disabled(publicAccount.isSendingCode || publicAccount.cooldownSeconds > 0 || !PublicAccountManager.isValidAccountInput(email))
                        }
                        TextField(NSLocalizedString("6 位验证码", comment: ""), text: Binding(
                            get: { code },
                            set: { code = String($0.filter(\.isNumber).prefix(6)) }
                        ))
                        .keyboardType(.numberPad)
                        .textContentType(.oneTimeCode)
                        .monospacedDigit()
                    } else if let signedInEmail = publicAccount.signedInEmail {
                        LabeledContent(NSLocalizedString("云磁统一账户", comment: ""), value: signedInEmail)
                    }
                } footer: {
                    VStack(alignment: .leading, spacing: 6) {
                        if usesCustom {
                            Text(NSLocalizedString("使用您自行部署的信令与中转服务器，无需登录、不限速、低延迟高速直连。", comment: ""))
                        } else {
                            Text(NSLocalizedString("提示：官方公共服务采用小规格限流服务器，连接、画面与文件传输较慢，仅供基础连通体验。如需高速流畅远控，请切换至「自有服务器部署」。", comment: ""))
                        }
                        if let errorText {
                            Text(errorText).foregroundStyle(.red)
                        }
                        if let authMessage {
                            Text(authMessage).foregroundStyle(authIsError ? .red : .green)
                        }
                    }
                }

                if usesCustom {
                    Section {
                        Button {
                            applyAndClose()
                        } label: {
                            Text(NSLocalizedString("保存并直连", comment: ""))
                                .font(.subheadline.weight(.bold))
                                .frame(maxWidth: .infinity)
                        }
                    }
                } else if !publicAccount.isSignedIn {
                    Section {
                        Button {
                            authMessage = nil
                            Task {
                                if let err = await publicAccount.verifyCode(email: email, code: code) {
                                    authIsError = true
                                    authMessage = err
                                } else {
                                    if session.customServer == nil {
                                        session.setNetworkSettings(server: nil, proxy: session.signalingProxy)
                                    }
                                    dismiss()
                                }
                            }
                        } label: {
                            Text(NSLocalizedString("统一账户登录", comment: ""))
                                .font(.subheadline.weight(.bold))
                                .frame(maxWidth: .infinity)
                        }
                        .disabled(publicAccount.isVerifyingCode || code.count != 6 || !PublicAccountManager.isValidAccountInput(email))
                    }
                } else {
                    Section {
                        if session.customServer != nil {
                            Button {
                                session.setNetworkSettings(server: nil, proxy: session.signalingProxy)
                                dismiss()
                            } label: {
                                Text(NSLocalizedString("官方公共服务", comment: ""))
                                    .font(.subheadline.weight(.bold))
                                    .frame(maxWidth: .infinity)
                            }
                        }
                        Link(NSLocalizedString("管理统一账户", comment: ""), destination: publicAccount.manageAccountURL)
                        Button(NSLocalizedString("退出登录", comment: "")) {
                            Task {
                                await publicAccount.signOut()
                                dismiss()
                            }
                        }
                        Button(NSLocalizedString("移除本应用授权", comment: ""), role: .destructive) {
                            confirmDelete = true
                        }
                        .disabled(publicAccount.isDeletingAccount)
                    }
                }
            }
            .navigationTitle(NSLocalizedString("云磁统一账户", comment: ""))
            .navigationBarTitleDisplayMode(.inline)
            .task {
                if !publicAccount.isSignedIn {
                    await publicAccount.probeSharedSso()
                }
            }
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(NSLocalizedString("取消", comment: "")) { dismiss() }
                }
            }
            .alert(NSLocalizedString("注销并删除账号", comment: ""), isPresented: $confirmDelete) {
                Button(NSLocalizedString("注销并删除账号", comment: ""), role: .destructive) {
                    Task {
                        if await publicAccount.deleteAccount() {
                            dismiss()
                        }
                    }
                }
                Button(NSLocalizedString("取消", comment: ""), role: .cancel) {}
            } message: {
                Text(NSLocalizedString("删除后，您在官方公共服务登记的邮箱账号与所有登录会话将被立即永久清除，不可恢复。", comment: ""))
            }
        }
    }

    private func applyAndClose() {
        if !usesCustom {
            session.setNetworkSettings(server: nil, proxy: session.signalingProxy)
            dismiss()
            return
        }
        guard let parsed = SignalServerConfiguration.parse(hostInput: host, portInput: port) else {
            errorText = NSLocalizedString("请输入有效的服务器地址与端口，或粘贴 YDS- 加密接入码。", comment: "")
            return
        }
        errorText = nil
        session.setNetworkSettings(
            server: parsed,
            proxy: session.signalingProxy
        )
        dismiss()
    }
}

private struct DeploymentAuthCard: View {
    @EnvironmentObject private var publicAccount: PublicAccountManager
    @ObservedObject var session: RemoteSessionModel

    private enum Mode: String, CaseIterable, Identifiable {
        case publicService
        case selfHosted
        var id: String { rawValue }
    }

    @State private var mode: Mode = .publicService
    @State private var email = ""
    @State private var code = ""
    @State private var authMessage: String?
    @State private var authIsError = false

    @State private var customHost = ""
    @State private var customPort = "9099"
    @State private var customError: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(NSLocalizedString("选择服务模式", comment: ""))
                .font(.headline.weight(.bold))

            Picker(NSLocalizedString("选择服务模式", comment: ""), selection: $mode) {
                Text(NSLocalizedString("官方公共服务", comment: "")).tag(Mode.publicService)
                Text(NSLocalizedString("自有服务器部署", comment: "")).tag(Mode.selfHosted)
            }
            .pickerStyle(.segmented)

            if mode == .publicService {
                HStack(alignment: .top, spacing: 8) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .font(.footnote.weight(.semibold))
                        .foregroundStyle(.orange)
                        .padding(.top, 2)
                    Text(NSLocalizedString("提示：官方公共服务采用小规格限流服务器，连接、画面与文件传输较慢，仅供基础连通体验。如需高速流畅远控，请切换至「自有服务器部署」。", comment: ""))
                        .font(.caption)
                        .foregroundStyle(.primary.opacity(0.85))
                        .fixedSize(horizontal: false, vertical: true)
                }
                .padding(11)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.orange.opacity(0.12), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
                .overlay {
                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                        .stroke(Color.orange.opacity(0.32), lineWidth: 1)
                }

                VStack(spacing: 10) {
                    if let ssoLabel = publicAccount.ssoCandidateLabel {
                        Button {
                            authMessage = nil
                            Task {
                                if let err = await publicAccount.loginWithSso() {
                                    authIsError = true
                                    authMessage = err
                                }
                            }
                        } label: {
                            HStack(spacing: 6) {
                                Image(systemName: "person.badge.key.fill")
                                Text("以 \(ssoLabel) 继续（本机已登录免验证码）")
                                    .font(.subheadline.weight(.bold))
                            }
                            .frame(maxWidth: .infinity)
                            .frame(height: 44)
                        }
                        .buttonStyle(.borderedProminent)
                        .disabled(publicAccount.isVerifyingCode)
                    }

                    HStack(spacing: 8) {
                        TextField(NSLocalizedString("输入常用邮箱", comment: ""), text: $email)
                            .keyboardType(.emailAddress)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                            .padding(.horizontal, 12)
                            .frame(height: 44)
                            .background(Color(.systemGroupedBackground), in: RoundedRectangle(cornerRadius: 12, style: .continuous))

                        Button {
                            authMessage = nil
                            Task {
                                if let err = await publicAccount.sendCode(to: email) {
                                    authIsError = true
                                    authMessage = err
                                } else {
                                    authIsError = false
                                    authMessage = publicAccount.lastSendWasPhone
                                        ? NSLocalizedString("短信验证码已发送，请注意查收", comment: "")
                                        : NSLocalizedString("验证码已发送至邮箱，请查收", comment: "")
                                }
                            }
                        } label: {
                            Text(publicAccount.cooldownSeconds > 0
                                 ? "\(publicAccount.cooldownSeconds)s"
                                 : NSLocalizedString("获取验证码", comment: ""))
                                .font(.caption.weight(.semibold))
                                .padding(.horizontal, 12)
                                .frame(height: 44)
                        }
                        .buttonStyle(.borderedProminent)
                        .disabled(publicAccount.isSendingCode || publicAccount.cooldownSeconds > 0 || !PublicAccountManager.isValidAccountInput(email))
                    }

                    HStack(spacing: 8) {
                        TextField(NSLocalizedString("6 位验证码", comment: ""), text: Binding(
                            get: { code },
                            set: { code = String($0.filter(\.isNumber).prefix(6)) }
                        ))
                        .keyboardType(.numberPad)
                        .textContentType(.oneTimeCode)
                        .monospacedDigit()
                        .padding(.horizontal, 12)
                        .frame(height: 44)
                        .background(Color(.systemGroupedBackground), in: RoundedRectangle(cornerRadius: 12, style: .continuous))

                        Button {
                            authMessage = nil
                            Task {
                                if let err = await publicAccount.verifyCode(email: email, code: code) {
                                    authIsError = true
                                    authMessage = err
                                }
                            }
                        } label: {
                            Text(NSLocalizedString("统一账户登录", comment: ""))
                                .font(.subheadline.weight(.bold))
                                .padding(.horizontal, 16)
                                .frame(height: 44)
                        }
                        .buttonStyle(.borderedProminent)
                        .disabled(publicAccount.isVerifyingCode || code.count != 6 || !PublicAccountManager.isValidAccountInput(email))
                    }
                }
                .task {
                    if !publicAccount.isSignedIn {
                        await publicAccount.probeSharedSso()
                    }
                }

                if let authMessage {
                    Text(authMessage)
                        .font(.caption)
                        .foregroundStyle(authIsError ? .red : .green)
                }
            } else {
                Text(NSLocalizedString("使用您自行部署的信令与中转服务器，无需登录、不限速、低延迟高速直连。", comment: ""))
                    .font(.caption)
                    .foregroundStyle(.secondary)

                VStack(spacing: 10) {
                    TextField(NSLocalizedString("填写服务器地址或 YDS 加密码", comment: ""), text: $customHost)
                        .keyboardType(.URL)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .padding(.horizontal, 12)
                        .frame(height: 44)
                        .background(Color(.systemGroupedBackground), in: RoundedRectangle(cornerRadius: 12, style: .continuous))

                    if !customHost.trimmingCharacters(in: .whitespacesAndNewlines).uppercased().hasPrefix("YDS-") {
                        TextField(NSLocalizedString("填写端口", comment: ""), text: $customPort)
                            .keyboardType(.numberPad)
                            .padding(.horizontal, 12)
                            .frame(height: 44)
                            .background(Color(.systemGroupedBackground), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
                    }

                    Button {
                        guard let parsed = SignalServerConfiguration.parse(hostInput: customHost, portInput: customPort) else {
                            customError = NSLocalizedString("请输入有效的服务器地址与端口，或粘贴 YDS- 加密接入码。", comment: "")
                            return
                        }
                        customError = nil
                        session.setNetworkSettings(
                            server: parsed,
                            proxy: session.signalingProxy
                        )
                    } label: {
                        Text(NSLocalizedString("保存并直连", comment: ""))
                            .font(.subheadline.weight(.bold))
                            .frame(maxWidth: .infinity)
                            .frame(height: 44)
                    }
                    .buttonStyle(.borderedProminent)
                }

                if let customError {
                    Text(customError)
                        .font(.caption)
                        .foregroundStyle(.red)
                }
            }
        }
        .padding(18)
        .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 20, style: .continuous))
        .overlay {
            RoundedRectangle(cornerRadius: 20, style: .continuous)
                .stroke(Color(.separator).opacity(0.28), lineWidth: 1)
        }
        .shadow(color: .black.opacity(0.055), radius: 14, y: 5)
    }
}

private struct ServerSettingsView: View {
    @EnvironmentObject private var appUpdates: AppUpdateChecker
    @EnvironmentObject private var languageManager: AppLanguageManager
    @EnvironmentObject private var publicAccount: PublicAccountManager
    @ObservedObject var session: RemoteSessionModel
    @State private var confirmDeleteAccount = false
    @State private var deleteAccountFailed = false
    @State private var accountLoginSheetVisible = false
    @State private var profileDeviceID = ""
    @State private var proxyExpanded = false
    @State private var proxyAddress: String
    @State private var serverConfigurationError: String?
    @FocusState private var proxyFieldFocused: Bool

    @State private var toggleHelp: String?
    private let qualityTitles = [NSLocalizedString("低", comment: ""), NSLocalizedString("中", comment: ""),
                                 NSLocalizedString("高", comment: "")]

    private func settingsToggle(_ title: String, isOn: Binding<Bool>, help: String) -> some View {
        HStack {
            Text(title)
            Spacer()
            Toggle(title, isOn: isOn).labelsHidden().allowsHitTesting(false)
        }
        .contentShape(Rectangle())
        .gesture(LongPressGesture().exclusively(before: TapGesture()).onEnded { gesture in
            switch gesture {
            case .first: toggleHelp = help
            case .second: isOn.wrappedValue.toggle()
            }
        })
        .accessibilityRepresentation { Toggle(title, isOn: isOn).accessibilityHint(Text(help)) }
    }

    init(session: RemoteSessionModel) {
        self.session = session
        _proxyAddress = State(initialValue: session.signalingProxy)
    }

    private var profileKey: String? { session.profileKey(for: profileDeviceID) }
    private var profile: Binding<MobileSessionPreferences> {
        Binding(get: { session.devicePreferences(for: profileKey) ?? .global },
                set: { session.savePreferences($0, for: profileKey) })
    }

    @ViewBuilder private var sessionSettings: some View {
        Section {
            if UIDevice.current.userInterfaceIdiom == .phone {
                Picker(NSLocalizedString("屏幕方向", comment: ""), selection: profile.orientationMode) {
                    ForEach(SessionOrientationMode.allCases) { mode in
                        Text(mode.title).tag(mode)
                    }
                }
            }
            Toggle(NSLocalizedString("原生触控", comment: ""), isOn: profile.nativeTouch)
            Toggle(NSLocalizedString("显示虚拟鼠标", comment: ""), isOn: profile.virtualMouseVisible)
            Picker(NSLocalizedString("控制模式", comment: ""), selection: profile.mouseControlMode) {
                ForEach(MouseControlMode.allCases) { mode in
                    Text(mode.title).tag(mode)
                }
            }
            let recommended = session.recommendedVideoQuality
            VStack(alignment: .leading, spacing: 6) {
                Text(NSLocalizedString("画面质量", comment: "")).font(.subheadline)
                VideoSettingSegments(labels: qualityTitles,
                    selectedIndex: RemoteVideoSettings.quality(saved: profile.wrappedValue.savedVideoQuality, recommended: recommended)
                ) { profile.wrappedValue.savedVideoQuality = $0 }
            }
            VStack(alignment: .leading, spacing: 6) {
                Text(NSLocalizedString("采集帧率", comment: "")).font(.subheadline)
                Picker(NSLocalizedString("采集帧率", comment: ""), selection: profile.savedVideoRate) {
                    ForEach(RemoteVideoSettings.frameRates, id: \.self) { rate in
                        Text("\(rate)").tag(rate)
                    }
                }
                .pickerStyle(.segmented)
            }
        }
    }

    @ViewBuilder private var applicationSettings: some View {
        Section {
            Picker(NSLocalizedString("语言", comment: ""), selection: $languageManager.selectedLanguage) {
                ForEach(AppLanguage.allCases) { lang in
                    Text(lang.displayName).tag(lang)
                }
            }
        }
        Section {
            Button {
                accountLoginSheetVisible = true
            } label: {
                HStack {
                    Text(NSLocalizedString("当前服务模式", comment: ""))
                        .foregroundStyle(.primary)
                    Spacer()
                    Text(session.customServer != nil
                         ? NSLocalizedString("自有服务器部署 · 已加密", comment: "")
                         : NSLocalizedString("官方公共服务", comment: ""))
                        .font(.subheadline)
                        .foregroundStyle(session.customServer != nil ? Color(red: 0.05, green: 0.56, blue: 0.36) : .secondary)
                    Image(systemName: "chevron.right")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(.secondary)
                }
            }
            if publicAccount.isSignedIn, let signedInEmail = publicAccount.signedInEmail {
                LabeledContent(NSLocalizedString("云磁统一账户", comment: ""), value: signedInEmail)
                Link(NSLocalizedString("管理统一账户", comment: ""), destination: publicAccount.manageAccountURL)
                Button(NSLocalizedString("退出登录", comment: "")) {
                    Task { await publicAccount.signOut() }
                }
                Button(NSLocalizedString("移除本应用授权", comment: ""), role: .destructive) {
                    confirmDeleteAccount = true
                }
                .disabled(publicAccount.isDeletingAccount)
            } else {
                Button {
                    accountLoginSheetVisible = true
                } label: {
                    HStack {
                        Text(NSLocalizedString("云磁统一账户登录", comment: ""))
                        Spacer()
                        Image(systemName: "chevron.right")
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(.secondary)
                    }
                }
            }
            DisclosureGroup(isExpanded: $proxyExpanded) {
                VStack(alignment: .leading, spacing: 6) {
                    Text(NSLocalizedString("HTTP 代理", comment: ""))
                    TextField(NSLocalizedString("proxy:8080（留空直连）", comment: ""), text: $proxyAddress)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .keyboardType(.URL)
                        .focused($proxyFieldFocused)
                        .submitLabel(.done)
                        .onSubmit { proxyFieldFocused = false }
                        .accessibilityLabel(NSLocalizedString("HTTP 代理", comment: ""))
                }
            } label: {
                Text(NSLocalizedString("HTTP 代理", comment: ""))
            }
        } header: {
            Text(NSLocalizedString("账号与服务模式", comment: ""))
        } footer: {
            VStack(alignment: .leading, spacing: 6) {
                Text(NSLocalizedString("支持同设备共享钥匙串免验证码一键登录，也支持自有服务器域名加密保护。", comment: ""))
                if let serverConfigurationError {
                    Text(serverConfigurationError)
                        .foregroundStyle(.red)
                }
                if let warning = session.identityStorageWarning {
                    Text(warning)
                        .foregroundStyle(.orange)
                }
            }
        }
        .sheet(isPresented: $accountLoginSheetVisible) {
            CustomServerQuickSheet(session: session)
                .presentationDetents([.height(480), .large])
                .presentationDragIndicator(.visible)
        }
        Section {
            NavigationLink(value: HomeDestination.clipboard) {
                Text(NSLocalizedString("跨设备复制粘贴", comment: ""))
            }
        }
        Section {
            NavigationLink(NSLocalizedString("本机配对信息", comment: "")) {
                DevicePairingView(deviceID: session.localIdentity)
            }
        }
        PrivacySettingsSection(session: session)
        Section {
            if let ghURL = URL(string: "https://github.com/AiyaFun/yundesk") {
                Link(destination: ghURL) {
                    HStack {
                        Label(NSLocalizedString("GitHub 开源仓库", comment: ""), systemImage: "chevron.left.forwardslash.chevron.right")
                        Spacer()
                        Text("AiyaFun/yundesk")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                }
            }
            NavigationLink(NSLocalizedString("关于 YunDesk 与开源许可", comment: "")) {
                ThirdPartyLicensesView(session: session)
            }
        } header: {
            Text(NSLocalizedString("关于", comment: ""))
        } footer: {
            VStack(spacing: 4) {
                Text(!session.hasNetworkConsent ? NSLocalizedString("完成隐私授权后登记本机身份", comment: "") : session.localIdentity.isEmpty
                     ? NSLocalizedString("正在获取本机 ID…", comment: "")
                     : String(format: NSLocalizedString("本机 ID  %1$@", comment: ""), String(describing: session.localIdentity)))
                    .monospacedDigit()
                    .textSelection(.enabled)
                Text(NSLocalizedString("本设备仅作为控制端使用，无访问密码", comment: ""))
            }
            .font(.caption2)
            .foregroundStyle(.secondary)
            .multilineTextAlignment(.center)
            .frame(maxWidth: .infinity)
            .padding(.top, 16)
        }
    }

    var body: some View {
        Form {
            if !session.recentConnections.isEmpty {
                Section {
                    Picker(NSLocalizedString("会话设置", comment: ""), selection: $profileDeviceID) {
                        Text(NSLocalizedString("全局默认设置", comment: "")).tag("")
                        ForEach(session.recentConnections) { device in
                            let label: String = (device.displayName == device.id)
                                ? device.id
                                : (device.displayName + " · " + device.id)
                            Text(label).tag(device.id)
                        }
                    }
                    if let key = profileKey {
                        Toggle(NSLocalizedString("使用设备专属设置", comment: ""), isOn: Binding(
                            get: { session.devicePreferences(for: key) != nil },
                            set: { enabled in
                                if enabled { session.savePreferences(.global, for: key) }
                                else { session.removeDevicePreferences(for: key) }
                            }))
                    }
                }
            }
            if profileKey == nil || session.devicePreferences(for: profileKey) != nil { sessionSettings }
            if profileKey == nil { applicationSettings }
        }
        .alert(NSLocalizedString("设置", comment: ""), isPresented: Binding(
            get: { toggleHelp != nil }, set: { if !$0 { toggleHelp = nil } })) {
            Button(NSLocalizedString("知道了", comment: "")) { toggleHelp = nil }
        } message: { Text(toggleHelp ?? "") }
        .alert(NSLocalizedString("确认注销并删除账号？", comment: ""), isPresented: $confirmDeleteAccount) {
            Button(NSLocalizedString("永久删除", comment: ""), role: .destructive) {
                Task {
                    let ok = await publicAccount.deleteAccount()
                    if !ok { deleteAccountFailed = true }
                }
            }
            Button(NSLocalizedString("取消", comment: ""), role: .cancel) {}
        } message: {
            Text(NSLocalizedString("删除后，您在官方公共服务登记的邮箱账号与所有登录会话将被立即永久清除，不可恢复。", comment: ""))
        }
        .alert(NSLocalizedString("注销失败，请检查网络后重试", comment: ""), isPresented: $deleteAccountFailed) {
            Button(NSLocalizedString("确定", comment: ""), role: .cancel) {}
        }
        .readableContentWidth()
        .background(Color(.systemGroupedBackground).ignoresSafeArea())
        .navigationTitle(NSLocalizedString("设置", comment: ""))
        .navigationBarTitleDisplayMode(.inline)
        .scrollDismissesKeyboard(.interactively)
        .background {
            KeyboardDismissTapView {
                proxyFieldFocused = false
            }
            .allowsHitTesting(false)
        }
        .onValueChange(of: proxyExpanded) { expanded in
            if !expanded {
                proxyFieldFocused = false
                validateAndApplyProxyConfiguration()
            }
        }
        .onValueChange(of: proxyFieldFocused) { focused in
            if !focused { validateAndApplyProxyConfiguration() }
        }
        .onDisappear {
            proxyFieldFocused = false
            validateAndApplyProxyConfiguration()
        }
        .toolbar {
            ToolbarItemGroup(placement: .keyboard) {
                Spacer()
                Button(NSLocalizedString("完成", comment: "")) {
                    proxyFieldFocused = false
                }
            }
        }
    }

    private func validateAndApplyProxyConfiguration() {
        guard let proxy = CrossDeskRTCBridge.normalizedProxy(proxyAddress) else {
            serverConfigurationError = NSLocalizedString("代理地址无效。请输入网络管理员提供的 HTTP 代理，例如 proxy.example:8080。", comment: "")
            return
        }
        serverConfigurationError = nil
        session.setNetworkSettings(server: session.customServer, proxy: proxy)
    }
}

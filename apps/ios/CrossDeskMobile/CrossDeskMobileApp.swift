import Security
import SwiftUI
import UIKit

final class CrossDeskAppDelegate: NSObject, UIApplicationDelegate {
    static var supportedOrientations: UIInterfaceOrientationMask =
        UIDevice.current.userInterfaceIdiom == .pad ? .all : .portrait

    static func isTabletOrFoldableUnfolded(_ window: UIWindow?) -> Bool {
        if UIDevice.current.userInterfaceIdiom == .pad { return true }
        guard let scene = window?.windowScene else { return false }
        let screenBounds = scene.screen.bounds
        if min(screenBounds.width, screenBounds.height) >= 540 { return true }
        if let window, !window.bounds.isEmpty, window.bounds.size != screenBounds.size {
            return true
        }
        return false
    }

    func application(_ application: UIApplication,
                     supportedInterfaceOrientationsFor window: UIWindow?)
        -> UIInterfaceOrientationMask {
        if Self.isTabletOrFoldableUnfolded(window) {
            return .all
        }
        return Self.supportedOrientations
    }
}

@MainActor
enum AppOrientation {
    private static var sessionOrientations: UIInterfaceOrientationMask?

    nonisolated static func setSessionOrientation(_ mode: SessionOrientationMode) {
        DispatchQueue.main.async {
            let orientations: UIInterfaceOrientationMask
            switch mode {
            case .auto: orientations = .allButUpsideDown
            case .landscape: orientations = .landscape
            case .portrait: orientations = .portrait
            }
            guard sessionOrientations != orientations else { return }
            sessionOrientations = orientations
            apply(to: orientations)
        }
    }

    nonisolated static func endSession() {
        DispatchQueue.main.async {
            sessionOrientations = nil
            apply(to: .portrait)
        }
    }

    nonisolated static func resume() {
        DispatchQueue.main.async {
            apply(to: sessionOrientations ?? .portrait)
        }
    }

    private static func apply(to orientations: UIInterfaceOrientationMask) {
        // iPad and unfolded foldable displays (e.g. iPhone Duo) keep every orientation available.
        guard UIDevice.current.userInterfaceIdiom != .pad else { return }
        CrossDeskAppDelegate.supportedOrientations = orientations
        guard UIApplication.shared.applicationState == .active else { return }
        for case let scene as UIWindowScene in UIApplication.shared.connectedScenes {
            let screenBounds = scene.screen.bounds
            if min(screenBounds.width, screenBounds.height) >= 540 {
                continue
            }
            scene.windows.forEach {
                $0.rootViewController?.setNeedsUpdateOfSupportedInterfaceOrientations()
            }
            scene.requestGeometryUpdate(.iOS(interfaceOrientations: orientations)) { error in
                NSLog("YunDesk orientation update failed: %@", error.localizedDescription)
            }
        }
    }
}

enum AppLanguage: String, CaseIterable, Identifiable {
    case system = "system"
    case zhHans = "zh-Hans"
    case zhHant = "zh-Hant"
    case en = "en"
    case ja = "ja"
    case ko = "ko"
    case es = "es"

    static let supportedCodes = ["en", "zh-Hans", "zh-Hant", "ja", "ko", "es"]

    var id: String { rawValue }

    var displayName: String {
        switch self {
        case .system: return NSLocalizedString("跟随系统语言", comment: "")
        case .zhHans: return "简体中文"
        case .zhHant: return "繁體中文"
        case .en: return "English"
        case .ja: return "日本語"
        case .ko: return "한국어"
        case .es: return "Español"
        }
    }
}

final class AppLanguageManager: ObservableObject {
    static let shared = AppLanguageManager()
    private static let storageKey = "CrossDeskAppLanguage"

    @Published var selectedLanguage: AppLanguage {
        didSet {
            guard oldValue != selectedLanguage else { return }
            UserDefaults.standard.set(selectedLanguage.rawValue, forKey: Self.storageKey)
            updateBundle()
        }
    }

    @Published private(set) var resolvedLanguageCode: String = "en"
    @Published private(set) var refreshID = UUID()
    private var activeBundle: Bundle = .main

    private init() {
        let saved = UserDefaults.standard.string(forKey: Self.storageKey)
            .flatMap(AppLanguage.init(rawValue:)) ?? .system
        self.selectedLanguage = saved
        updateBundle(notify: false)
    }

    static func resolveSystemLanguageCode() -> String {
        Bundle.preferredLocalizations(
            from: AppLanguage.supportedCodes,
            forPreferences: Locale.preferredLanguages
        ).first ?? "en"
    }

    func updateBundle(notify: Bool = true) {
        let code = selectedLanguage == .system
            ? Self.resolveSystemLanguageCode()
            : selectedLanguage.rawValue
        resolvedLanguageCode = code
        if let path = Bundle.main.path(forResource: code, ofType: "lproj"),
           let bundle = Bundle(path: path) {
            activeBundle = bundle
        } else {
            activeBundle = .main
        }
        if notify {
            refreshID = UUID()
        }
    }

    func localizedString(forKey key: String, value: String?, table: String?) -> String {
        activeBundle.localizedString(forKey: key, value: value, table: table)
    }
}

func NSLocalizedString(_ key: String,
                       tableName: String? = nil,
                       bundle: Bundle = .main,
                       value: String = "",
                       comment: String) -> String {
    if bundle !== Bundle.main {
        return bundle.localizedString(forKey: key, value: value.isEmpty ? nil : value, table: tableName)
    }
    return AppLanguageManager.shared.localizedString(
        forKey: key,
        value: value.isEmpty ? nil : value,
        table: tableName
    )
}

final class PublicAccountManager: ObservableObject {
    static let shared = PublicAccountManager()

    private static let publicNodeURL = URL(string: "https://yundesk-pub.iyunci.cn")!
    private static let iyunciIssuerURL = URL(string: "https://id.iyunci.cn")!
    private static let iyunciAppID = "yundesk"
    private static let sharedKeychainGroup = "8639VLTT9H.cn.iyunci.shared"
    private static let sharedSsoService = "cn.iyunci.account.sso"

    private static let emailDefaultsKey = "CrossDeskPublicAuthEmail"
    private static let uidDefaultsKey = "CrossDeskPublicAuthUID"
    private static let expiresAtDefaultsKey = "CrossDeskPublicAuthExpiresAt"
    private static let deviceIdDefaultsKey = "CrossDeskPublicAuthDeviceID"
    private static let keychainService = "cn.iyunci.yundesk.public-auth"
    private static let keychainAccount = "session-token"
    private static let keychainRefreshAccount = "refresh-token"

    @Published private(set) var signedInUID: String?
    @Published private(set) var signedInEmail: String?
    @Published private(set) var token: String?
    @Published private(set) var ssoCandidateLabel: String?
    @Published private(set) var lastSendWasPhone = false
    @Published private(set) var isSendingCode = false
    @Published private(set) var isVerifyingCode = false
    @Published private(set) var isDeletingAccount = false
    @Published private(set) var cooldownSeconds = 0

    private var refreshToken: String?
    private var expiresAtEpoch: Int64 = 0
    private var ssoCandidateToken: String?

    var isSignedIn: Bool {
        guard let signedInEmail, !signedInEmail.isEmpty else { return false }
        let hasTok = !(token ?? "").isEmpty || !(refreshToken ?? "").isEmpty
        return hasTok
    }

    var manageAccountURL: URL {
        if let token, token.hasPrefix("eyJ"),
           let encoded = token.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed),
           let u = URL(string: "https://id.iyunci.cn/account?token=\(encoded)&app_id=\(Self.iyunciAppID)") {
            return u
        }
        return URL(string: "https://id.iyunci.cn/account")!
    }

    private var cooldownTimer: Timer?
    var onAuthStateChanged: (() -> Void)?

    private init() {
        let savedToken = Self.loadKeychainValue(service: Self.keychainService, account: Self.keychainAccount, accessGroup: nil)
        let savedRefresh = Self.loadKeychainValue(service: Self.keychainService, account: Self.keychainRefreshAccount, accessGroup: nil)
        let savedEmail = UserDefaults.standard.string(forKey: Self.emailDefaultsKey)
        let savedUID = UserDefaults.standard.string(forKey: Self.uidDefaultsKey)
        let savedExp = UserDefaults.standard.object(forKey: Self.expiresAtDefaultsKey) as? Int64 ?? 0
        if let savedEmail, !savedEmail.isEmpty,
           (!(savedToken ?? "").isEmpty || !(savedRefresh ?? "").isEmpty) {
            self.token = savedToken
            self.refreshToken = savedRefresh
            self.signedInEmail = savedEmail
            self.signedInUID = savedUID
            self.expiresAtEpoch = savedExp
        } else {
            Task { await probeSharedSso() }
        }
    }

    enum ClassifiedInput {
        case email(String)
        case phone(String)
        case invalid
    }

    static func classifyInput(_ raw: String) -> ClassifiedInput {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return .invalid }
        if trimmed.contains("@") {
            let lower = trimmed.lowercased()
            let parts = lower.split(separator: "@", omittingEmptySubsequences: false)
            if parts.count == 2, !parts[0].isEmpty, parts[1].contains("."), !parts[1].hasSuffix(".") {
                return .email(lower)
            }
            return .invalid
        }
        let hasPlus = trimmed.hasPrefix("+")
        let body = hasPlus ? String(trimmed.dropFirst()) : trimmed
        var digits = ""
        for ch in body {
            if ch.isNumber {
                digits.append(ch)
            } else if ch == " " || ch == "-" {
                continue
            } else {
                return .invalid
            }
        }
        if hasPlus {
            guard (7...15).contains(digits.count) else { return .invalid }
            if digits.count == 13, digits.hasPrefix("861") {
                return .phone(String(digits.dropFirst(2)))
            }
            return .phone("+" + digits)
        }
        if digits.count == 11, digits.hasPrefix("1") {
            return .phone(digits)
        }
        return .invalid
    }

    static func isValidAccountInput(_ raw: String) -> Bool {
        switch classifyInput(raw) {
        case .email, .phone: return true
        case .invalid: return false
        }
    }

    private static func currentDevicePayload() -> [String: String] {
        let vendorId = UIDevice.current.identifierForVendor?.uuidString
        let persisted: String = {
            if let existing = UserDefaults.standard.string(forKey: deviceIdDefaultsKey), existing.count >= 12 {
                return existing
            }
            let generated = UUID().uuidString
            UserDefaults.standard.set(generated, forKey: deviceIdDefaultsKey)
            return generated
        }()
        return [
            "device_id": vendorId ?? persisted,
            "device_name": String(UIDevice.current.name.prefix(64)),
            "platform": "ios",
        ]
    }

    private static func loadKeychainValue(service: String, account: String?, accessGroup: String?) -> String? {
        var query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne,
        ]
        if let account { query[kSecAttrAccount as String] = account }
        if let accessGroup { query[kSecAttrAccessGroup as String] = accessGroup }
        var item: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &item) == errSecSuccess,
              let data = item as? Data,
              let str = String(data: data, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines),
              !str.isEmpty else {
            return nil
        }
        return str
    }

    @discardableResult
    private static func saveKeychainValue(_ value: String?, service: String, account: String?, accessGroup: String?) -> Bool {
        var baseQuery: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
        ]
        if let account { baseQuery[kSecAttrAccount as String] = account }
        if let accessGroup { baseQuery[kSecAttrAccessGroup as String] = accessGroup }
        SecItemDelete(baseQuery as CFDictionary)
        guard let value, !value.isEmpty, let data = value.data(using: .utf8) else { return true }
        var attrs = baseQuery
        attrs[kSecValueData as String] = data
        attrs[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        return SecItemAdd(attrs as CFDictionary, nil) == errSecSuccess
    }

    private static func readSharedSsoCandidates() -> [String] {
        var out: [String] = []
        if let shared = loadKeychainValue(service: sharedSsoService, account: nil, accessGroup: sharedKeychainGroup),
           shared.count >= 20 {
            out.append(shared)
        }
        if let local = loadKeychainValue(service: sharedSsoService, account: nil, accessGroup: nil),
           local.count >= 20, !out.contains(local) {
            out.append(local)
        }
        return out
    }

    private static func publishSharedSso(_ token: String?) {
        guard let token, token.count >= 20 else { return }
        if !saveKeychainValue(token, service: sharedSsoService, account: nil, accessGroup: sharedKeychainGroup) {
            _ = saveKeychainValue(token, service: sharedSsoService, account: nil, accessGroup: nil)
        }
    }

    private func persistSession(uid: String?, label: String, accessToken: String, refreshToken: String?, expiresAt: Int64) {
        self.signedInUID = uid
        self.signedInEmail = label
        self.token = accessToken
        self.refreshToken = refreshToken
        self.expiresAtEpoch = expiresAt
        self.ssoCandidateLabel = nil
        self.ssoCandidateToken = nil
        Self.saveKeychainValue(accessToken, service: Self.keychainService, account: Self.keychainAccount, accessGroup: nil)
        Self.saveKeychainValue(refreshToken, service: Self.keychainService, account: Self.keychainRefreshAccount, accessGroup: nil)
        UserDefaults.standard.set(label, forKey: Self.emailDefaultsKey)
        if let uid, !uid.isEmpty {
            UserDefaults.standard.set(uid, forKey: Self.uidDefaultsKey)
        }
        UserDefaults.standard.set(expiresAt, forKey: Self.expiresAtDefaultsKey)
        onAuthStateChanged?()
    }

    private func clearLocalSession() {
        token = nil
        refreshToken = nil
        signedInUID = nil
        signedInEmail = nil
        expiresAtEpoch = 0
        cloudDevices = []
        // The account's devices stop syncing at once.
        Task { @MainActor in ClipSyncController.shared.setAccount(nil) }
        Self.saveKeychainValue(nil, service: Self.keychainService, account: Self.keychainAccount, accessGroup: nil)
        Self.saveKeychainValue(nil, service: Self.keychainService, account: Self.keychainRefreshAccount, accessGroup: nil)
        UserDefaults.standard.removeObject(forKey: Self.emailDefaultsKey)
        UserDefaults.standard.removeObject(forKey: Self.uidDefaultsKey)
        UserDefaults.standard.removeObject(forKey: Self.expiresAtDefaultsKey)
        onAuthStateChanged?()
    }

    private func startCooldown(_ seconds: Int) {
        cooldownTimer?.invalidate()
        cooldownSeconds = max(0, seconds)
        guard cooldownSeconds > 0 else { return }
        cooldownTimer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] timer in
            Task { @MainActor in
                guard let self else { timer.invalidate(); return }
                if self.cooldownSeconds > 1 {
                    self.cooldownSeconds -= 1
                } else {
                    self.cooldownSeconds = 0
                    timer.invalidate()
                }
            }
        }
    }

    private static var langHeader: String {
        AppLanguageManager.shared.resolvedLanguageCode.lowercased().hasPrefix("zh") ? "zh" : "en"
    }

    private static func extractUserLabel(user: [String: Any]?, fallback: String) -> String {
        if let user {
            let preferEmail = fallback.contains("@")
            let pm = (user["phone_masked"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            if !pm.isEmpty && !preferEmail { return pm }
            if let ids = user["identities"] as? [[String: Any]] {
                var phoneDisp = ""
                var emailDisp = ""
                var anyDisp = ""
                for item in ids {
                    let prov = (item["provider"] as? String) ?? ""
                    let disp = (item["display"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                    guard !disp.isEmpty else { continue }
                    if anyDisp.isEmpty { anyDisp = disp }
                    if prov == "phone" && phoneDisp.isEmpty { phoneDisp = disp }
                    if prov == "email" && emailDisp.isEmpty { emailDisp = disp }
                }
                if preferEmail && !emailDisp.isEmpty { return emailDisp }
                if !phoneDisp.isEmpty { return phoneDisp }
                if !emailDisp.isEmpty { return emailDisp }
                if !anyDisp.isEmpty && fallback.isEmpty { return anyDisp }
            }
            if !fallback.isEmpty { return fallback }
            if let nick = (user["nickname"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines), !nick.isEmpty {
                return nick
            }
            if !pm.isEmpty { return pm }
            if let uid = user["uid"] as? String, uid.count >= 8 {
                return "UID:" + String(uid.prefix(8))
            }
        }
        return fallback.isEmpty ? NSLocalizedString("云磁统一账户", comment: "") : fallback
    }

    private static func localizedError(for reason: String?, message: String?, fallback: String) -> String {
        if let message = message?.trimmingCharacters(in: .whitespacesAndNewlines), !message.isEmpty {
            return message
        }
        switch reason {
        case "INVALID_EMAIL", "INVALID_ACCOUNT":
            return NSLocalizedString("请输入有效的邮箱地址", comment: "")
        case "DISPOSABLE_EMAIL":
            return NSLocalizedString("不支持临时邮箱，请使用常用邮箱登录", comment: "")
        case "COOLDOWN":
            return NSLocalizedString("发送过于频繁，请稍后再试", comment: "")
        case "RATE_LIMITED", "TOO_MANY_ATTEMPTS":
            return NSLocalizedString("尝试次数过多，请稍后再试", comment: "")
        case "CODE_EXPIRED":
            return NSLocalizedString("验证码已过期，请重新获取", comment: "")
        case "INVALID_CODE":
            return NSLocalizedString("验证码不正确，请核对后重试", comment: "")
        default:
            return fallback
        }
    }

    private static func authorizePublicNode(accessToken: String, label: String) async {
        var hb = URLRequest(url: publicNodeURL.appendingPathComponent("/api/auth/heartbeat"))
        hb.httpMethod = "POST"
        hb.timeoutInterval = 10
        hb.setValue("Bearer \(accessToken)", forHTTPHeaderField: "Authorization")
        hb.setValue(label, forHTTPHeaderField: "X-Account-Label")
        hb.setValue("application/json", forHTTPHeaderField: "Content-Type")
        hb.httpBody = try? JSONSerialization.data(withJSONObject: ["account": label])
        _ = try? await URLSession.shared.data(for: hb)
    }

    @MainActor
    private func ensureFreshAccessToken(force: Bool = false) async -> String? {
        guard let rt = refreshToken, !rt.isEmpty else {
            return token
        }
        let now = Int64(Date().timeIntervalSince1970)
        if !force, let cur = token, !cur.isEmpty, expiresAtEpoch > now + 300 {
            return cur
        }
        var req = URLRequest(url: Self.iyunciIssuerURL.appendingPathComponent("/v1/auth/refresh"))
        req.httpMethod = "POST"
        req.timeoutInterval = 12
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.setValue(Self.langHeader, forHTTPHeaderField: "X-Lang")
        req.httpBody = try? JSONSerialization.data(withJSONObject: ["refresh_token": rt])
        do {
            let (data, resp) = try await URLSession.shared.data(for: req)
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            if status == 401 || status == 403 {
                clearLocalSession()
                return nil
            }
            if status == 200,
               let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
               let d = json["data"] as? [String: Any],
               let newAt = d["access_token"] as? String, !newAt.isEmpty {
                let newRt = (d["refresh_token"] as? String) ?? rt
                let ttl = Int64(max(60, (d["expires_in"] as? Int) ?? 7200))
                let exp = Int64(Date().timeIntervalSince1970) + ttl
                self.token = newAt
                self.refreshToken = newRt
                self.expiresAtEpoch = exp
                Self.saveKeychainValue(newAt, service: Self.keychainService, account: Self.keychainAccount, accessGroup: nil)
                Self.saveKeychainValue(newRt, service: Self.keychainService, account: Self.keychainRefreshAccount, accessGroup: nil)
                UserDefaults.standard.set(exp, forKey: Self.expiresAtDefaultsKey)
                return newAt
            }
        } catch {
        }
        return token
    }

    @MainActor
    func probeSharedSso() async {
        guard !isSignedIn else { return }
        let candidates = Self.readSharedSsoCandidates()
        guard !candidates.isEmpty else {
            ssoCandidateToken = nil
            ssoCandidateLabel = nil
            return
        }
        for cand in candidates {
            guard let enc = cand.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed),
                  let url = URL(string: "https://id.iyunci.cn/v1/auth/sso/peek?token=\(enc)") else { continue }
            var req = URLRequest(url: url)
            req.timeoutInterval = 8
            req.setValue(Self.langHeader, forHTTPHeaderField: "X-Lang")
            if let (data, resp) = try? await URLSession.shared.data(for: req),
               (resp as? HTTPURLResponse)?.statusCode == 200,
               let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
               let d = json["data"] as? [String: Any],
               (d["valid"] as? Bool) == true {
                let pm = (d["phone_masked"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                let nick = (d["nickname"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                let label = !pm.isEmpty ? pm : (!nick.isEmpty ? nick : NSLocalizedString("云磁已登录账号", comment: ""))
                ssoCandidateToken = cand
                ssoCandidateLabel = label
                return
            }
        }
        ssoCandidateToken = nil
        ssoCandidateLabel = nil
    }

    @MainActor
    func loginWithSso() async -> String? {
        guard let cand = ssoCandidateToken, !cand.isEmpty else {
            return NSLocalizedString("本机免登凭证已失效，请使用验证码登录", comment: "")
        }
        let fallbackLabel = ssoCandidateLabel ?? ""
        isVerifyingCode = true
        defer { isVerifyingCode = false }

        var req = URLRequest(url: Self.iyunciIssuerURL.appendingPathComponent("/v1/auth/sso/exchange"))
        req.httpMethod = "POST"
        req.timeoutInterval = 15
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.setValue(Self.langHeader, forHTTPHeaderField: "X-Lang")
        req.httpBody = try? JSONSerialization.data(withJSONObject: [
            "device_sso_token": cand,
            "app_id": Self.iyunciAppID,
            "device": Self.currentDevicePayload(),
        ])
        do {
            let (data, resp) = try await URLSession.shared.data(for: req)
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
            if status == 200,
               let d = json?["data"] as? [String: Any],
               let newAt = d["access_token"] as? String, !newAt.isEmpty {
                let newRt = d["refresh_token"] as? String
                let ttl = Int64(max(60, (d["expires_in"] as? Int) ?? 7200))
                let userObj = d["user"] as? [String: Any]
                let uid = userObj?["uid"] as? String
                let label = Self.extractUserLabel(user: userObj, fallback: fallbackLabel)
                Self.publishSharedSso(cand)
                await Self.authorizePublicNode(accessToken: newAt, label: label)
                persistSession(uid: uid, label: label, accessToken: newAt, refreshToken: newRt, expiresAt: Int64(Date().timeIntervalSince1970) + ttl)
                return nil
            }
            ssoCandidateToken = nil
            ssoCandidateLabel = nil
            return Self.localizedError(
                for: json?["reason"] as? String,
                message: json?["message"] as? String,
                fallback: NSLocalizedString("免登凭证已过期，请使用验证码登录", comment: "")
            )
        } catch {
            return NSLocalizedString("网络请求失败，请检查网络连接", comment: "")
        }
    }

    @MainActor
    func sendCode(to rawInput: String) async -> String? {
        let classified = Self.classifyInput(rawInput)
        let path: String
        let body: [String: Any]
        switch classified {
        case .email(let email):
            lastSendWasPhone = false
            path = "/v1/auth/email/send"
            body = ["email": email, "app_id": Self.iyunciAppID]
        case .phone, .invalid:
            return NSLocalizedString("请输入有效的邮箱地址", comment: "")
        }
        isSendingCode = true
        defer { isSendingCode = false }
        var req = URLRequest(url: Self.iyunciIssuerURL.appendingPathComponent(path))
        req.httpMethod = "POST"
        req.timeoutInterval = 15
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.setValue(Self.langHeader, forHTTPHeaderField: "X-Lang")
        req.httpBody = try? JSONSerialization.data(withJSONObject: body)
        do {
            let (data, resp) = try await URLSession.shared.data(for: req)
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
            if status == 200, (json?["code"] as? Int) == 200 {
                startCooldown(60)
                return nil
            }
            return Self.localizedError(
                for: json?["reason"] as? String,
                message: json?["message"] as? String,
                fallback: NSLocalizedString("验证码发送失败，请稍后重试", comment: "")
            )
        } catch {
            return NSLocalizedString("网络请求失败，请检查网络连接", comment: "")
        }
    }

    @MainActor
    func verifyCode(email rawInput: String, code rawCode: String) async -> String? {
        let classified = Self.classifyInput(rawInput)
        let code = rawCode.filter(\.isNumber)
        guard code.count == 6 else {
            return NSLocalizedString("请输入邮箱地址和 6 位数字验证码", comment: "")
        }
        let path: String
        let normalized: String
        var body: [String: Any] = [
            "app_id": Self.iyunciAppID,
            "code": code,
            "device": Self.currentDevicePayload(),
        ]
        switch classified {
        case .email(let email):
            path = "/v1/auth/login/email"
            normalized = email
            body["email"] = email
        case .phone, .invalid:
            return NSLocalizedString("请输入有效的邮箱地址", comment: "")
        }

        isVerifyingCode = true
        defer { isVerifyingCode = false }
        var req = URLRequest(url: Self.iyunciIssuerURL.appendingPathComponent(path))
        req.httpMethod = "POST"
        req.timeoutInterval = 15
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.setValue(Self.langHeader, forHTTPHeaderField: "X-Lang")
        req.httpBody = try? JSONSerialization.data(withJSONObject: body)
        do {
            let (data, resp) = try await URLSession.shared.data(for: req)
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
            if status == 200,
               let d = json?["data"] as? [String: Any],
               let newAt = d["access_token"] as? String,
               !newAt.isEmpty {
                let newRt = d["refresh_token"] as? String
                if let sso = d["device_sso_token"] as? String, !sso.isEmpty {
                    Self.publishSharedSso(sso)
                }
                let ttl = Int64(max(60, (d["expires_in"] as? Int) ?? 7200))
                let userObj = d["user"] as? [String: Any]
                let uid = userObj?["uid"] as? String
                let label = Self.extractUserLabel(user: userObj, fallback: normalized)
                await Self.authorizePublicNode(accessToken: newAt, label: label)
                persistSession(uid: uid, label: label, accessToken: newAt, refreshToken: newRt, expiresAt: Int64(Date().timeIntervalSince1970) + ttl)
                return nil
            }
            return Self.localizedError(
                for: json?["reason"] as? String,
                message: json?["message"] as? String,
                fallback: NSLocalizedString("验证码不正确，请核对后重试", comment: "")
            )
        } catch {
            return NSLocalizedString("网络请求失败，请检查网络连接", comment: "")
        }
    }

    @MainActor
    @discardableResult
    func heartbeat() async -> Bool {
        guard isSignedIn else { return false }
        guard var activeToken = await ensureFreshAccessToken(force: false), !activeToken.isEmpty else {
            return false
        }
        let label = signedInEmail ?? ""
        func sendHeartbeat(tok: String) async throws -> Int {
            var req = URLRequest(url: Self.publicNodeURL.appendingPathComponent("/api/auth/heartbeat"))
            req.httpMethod = "POST"
            req.timeoutInterval = 10
            req.setValue("Bearer \(tok)", forHTTPHeaderField: "Authorization")
            req.setValue(label, forHTTPHeaderField: "X-Account-Label")
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
            req.httpBody = try? JSONSerialization.data(withJSONObject: ["account": label])
            let (_, resp) = try await URLSession.shared.data(for: req)
            return (resp as? HTTPURLResponse)?.statusCode ?? 0
        }
        do {
            var status = try await sendHeartbeat(tok: activeToken)
            if status == 401, !(refreshToken ?? "").isEmpty {
                if let refreshed = await ensureFreshAccessToken(force: true), !refreshed.isEmpty, refreshed != activeToken {
                    activeToken = refreshed
                    status = try await sendHeartbeat(tok: activeToken)
                }
            }
            if status == 401 && (refreshToken ?? "").isEmpty {
                clearLocalSession()
                return false
            }
            return status == 200
        } catch {
            return true
        }
    }

    @MainActor
    func signOut() async {
        let curToken = token
        let curRefresh = refreshToken
        clearLocalSession()
        if let curToken, !curToken.isEmpty {
            if let identity = clipKeeper.identity {
                await Self.postDevice("remove", ["device_key": identity.entryKey], bearer: curToken)
                clipKeeper = ClipEntryKeeper()
            }
            var req = URLRequest(url: Self.publicNodeURL.appendingPathComponent("/api/auth/logout"))
            req.httpMethod = "POST"
            req.timeoutInterval = 8
            req.setValue("Bearer \(curToken)", forHTTPHeaderField: "Authorization")
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
            req.httpBody = Data("{}".utf8)
            _ = try? await URLSession.shared.data(for: req)

            if let curRefresh, !curRefresh.isEmpty {
                var acReq = URLRequest(url: Self.iyunciIssuerURL.appendingPathComponent("/v1/auth/logout"))
                acReq.httpMethod = "POST"
                acReq.timeoutInterval = 8
                acReq.setValue("Bearer \(curToken)", forHTTPHeaderField: "Authorization")
                acReq.setValue("application/json", forHTTPHeaderField: "Content-Type")
                acReq.httpBody = try? JSONSerialization.data(withJSONObject: ["refresh_token": curRefresh])
                _ = try? await URLSession.shared.data(for: acReq)
            }
        }
        await probeSharedSso()
    }

    @MainActor
    func deleteAccount() async -> Bool {
        guard isSignedIn else {
            clearLocalSession()
            return true
        }
        isDeletingAccount = true
        defer { isDeletingAccount = false }
        let activeToken = await ensureFreshAccessToken(force: false) ?? token ?? ""
        do {
            if activeToken.hasPrefix("eyJ") {
                var acReq = URLRequest(url: Self.iyunciIssuerURL.appendingPathComponent("/v1/me/apps/\(Self.iyunciAppID)"))
                acReq.httpMethod = "DELETE"
                acReq.timeoutInterval = 12
                acReq.setValue("Bearer \(activeToken)", forHTTPHeaderField: "Authorization")
                let (_, acResp) = try await URLSession.shared.data(for: acReq)
                let acStatus = (acResp as? HTTPURLResponse)?.statusCode ?? 0
                if acStatus != 200 && acStatus != 401 && acStatus != 404 {
                    return false
                }
            }
            if !activeToken.isEmpty {
                var req = URLRequest(url: Self.publicNodeURL.appendingPathComponent("/api/auth/delete-account"))
                req.httpMethod = "POST"
                req.timeoutInterval = 10
                req.setValue("Bearer \(activeToken)", forHTTPHeaderField: "Authorization")
                req.setValue("application/json", forHTTPHeaderField: "Content-Type")
                req.httpBody = Data("{}".utf8)
                _ = try? await URLSession.shared.data(for: req)
            }
            clearLocalSession()
            await probeSharedSso()
            return true
        } catch {
            return false
        }
    }

    static let officialHost = "yundesk-pub.iyunci.cn"
    static let officialPort = 443

    struct CloudDevice: Identifiable, Equatable {
        let deviceKey: String
        let peerId: String
        let signalHost: String
        let signalPort: Int
        let deviceName: String
        let platform: String
        let online: Bool
        var mutualToken: String = ""
        var id: String { deviceKey }
    }

    struct ParsedConnectTarget {
        let peerId: String
        let host: String?
        let port: Int?
    }

    @Published private(set) var cloudDevices: [CloudDevice] = []
    @Published private(set) var isFetchingDevices = false
    @Published private(set) var lastDevicesError: String = ""
    @Published private(set) var lastDevicesAuthExpired = false

    static func isCrossServerPassCode(_ raw: String) -> Bool {
        var s = raw.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        if s.hasPrefix("YUNDESK://PASS/") {
            s = String(s.dropFirst("YUNDESK://PASS/".count))
        }
        if s.hasPrefix("YD-") {
            s = String(s.dropFirst(3))
        } else if s.hasPrefix("YD") && s.count == 10 {
            s = String(s.dropFirst(2))
        } else {
            return false
        }
        let norm = s.filter { $0.isLetter || $0.isNumber }
        return norm.count == 8
    }

    func resolveCrossServerPass(_ rawCode: String) async -> ParsedConnectTarget? {
        var req = URLRequest(url: Self.publicNodeURL.appendingPathComponent("/api/auth/pass/resolve"))
        req.httpMethod = "POST"
        req.timeoutInterval = 10
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try? JSONSerialization.data(withJSONObject: ["code": rawCode.trimmingCharacters(in: .whitespacesAndNewlines)])
        guard let (data, resp) = try? await URLSession.shared.data(for: req),
              (resp as? HTTPURLResponse)?.statusCode == 200,
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              (json["ok"] as? Bool) == true,
              let pid = (json["peer_id"] as? String)?.filter(\.isNumber), pid.count == 9,
              let host = (json["signal_host"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines), !host.isEmpty,
              let port = json["signal_port"] as? Int, (1...65535).contains(port) else {
            return nil
        }
        return ParsedConnectTarget(peerId: pid, host: host, port: port)
    }

    static func parseConnectTarget(_ raw: String) -> ParsedConnectTarget? {
        let s = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !s.isEmpty else { return nil }
        var idPart = s
        var hostPart: String?
        var portPart: Int?

        if s.lowercased().hasPrefix("yundesk://"),
           let comps = URLComponents(string: s),
           let items = comps.queryItems {
            idPart = ""
            for item in items {
                let k = item.name.lowercased()
                let v = item.value?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                if k == "id" || k == "peer" || k == "peer_id" {
                    idPart = v
                } else if k == "host" || k == "server" {
                    if !v.isEmpty { hostPart = v }
                } else if k == "port", let p = Int(v), (1...65535).contains(p) {
                    portPart = p
                }
            }
        } else if let at = s.firstIndex(of: "@") {
            idPart = String(s[..<at]).trimmingCharacters(in: .whitespacesAndNewlines)
            var endpoint = String(s[s.index(after: at)...]).trimmingCharacters(in: .whitespacesAndNewlines)
            if let slash = endpoint.firstIndex(of: "/") {
                endpoint = String(endpoint[..<slash])
            }
            if endpoint.hasPrefix("["), let rb = endpoint.firstIndex(of: "]") {
                hostPart = String(endpoint[endpoint.index(after: endpoint.startIndex)..<rb])
                let after = endpoint[endpoint.index(after: rb)...]
                if after.hasPrefix(":"), let p = Int(after.dropFirst()), (1...65535).contains(p) {
                    portPart = p
                }
            } else if let colon = endpoint.lastIndex(of: ":") {
                let h = String(endpoint[..<colon]).trimmingCharacters(in: .whitespacesAndNewlines)
                let pStr = String(endpoint[endpoint.index(after: colon)...]).trimmingCharacters(in: .whitespacesAndNewlines)
                if !h.isEmpty { hostPart = h }
                if let p = Int(pStr), (1...65535).contains(p) { portPart = p }
            } else if !endpoint.isEmpty {
                hostPart = endpoint
            }
        }

        let digits = String(idPart.filter(\.isNumber))
        guard digits.count == 9 else { return nil }
        if let h = hostPart, !h.isEmpty {
            if let dec = CrossDeskRTCBridge.decryptServerEndpoint(h),
               let dh = dec["host"] as? String,
               let dp = (dec["port"] as? NSNumber)?.intValue,
               !dh.isEmpty, (1...65535).contains(dp) {
                return ParsedConnectTarget(peerId: digits, host: dh, port: dp)
            }
            let p = portPart ?? (h.lowercased() == Self.officialHost ? Self.officialPort : 9099)
            return ParsedConnectTarget(peerId: digits, host: h, port: p)
        }
        return ParsedConnectTarget(peerId: digits, host: nil, port: nil)
    }

    func fetchDevices() async {
        guard isSignedIn else {
            cloudDevices = []
            lastDevicesError = ""
            lastDevicesAuthExpired = false
            return
        }
        isFetchingDevices = true
        defer { isFetchingDevices = false }
        guard var activeToken = await ensureFreshAccessToken(), !activeToken.isEmpty else {
            lastDevicesAuthExpired = true
            lastDevicesError = NSLocalizedString("云端账号登录已过期，请点击重新登录", comment: "")
            return
        }
        func performDevicesFetch(_ bearer: String) async -> (Data, Int)? {
            var req = URLRequest(url: Self.publicNodeURL.appendingPathComponent("/api/auth/devices"))
            req.httpMethod = "GET"
            req.timeoutInterval = 10
            req.cachePolicy = .reloadIgnoringLocalCacheData
            req.setValue("Bearer \(bearer)", forHTTPHeaderField: "Authorization")
            req.setValue(Self.langHeader, forHTTPHeaderField: "X-Lang")
            if let email = signedInEmail, !email.isEmpty {
                req.setValue(email, forHTTPHeaderField: "X-Account-Label")
            }
            guard let (data, resp) = try? await URLSession.shared.data(for: req),
                  let http = resp as? HTTPURLResponse else {
                return nil
            }
            return (data, http.statusCode)
        }
        var result = await performDevicesFetch(activeToken)
        if result?.1 == 401 {
            if let refreshed = await ensureFreshAccessToken(force: true), !refreshed.isEmpty {
                activeToken = refreshed
                result = await performDevicesFetch(activeToken)
            }
        }
        guard let (data, statusCode) = result else {
            lastDevicesAuthExpired = false
            lastDevicesError = NSLocalizedString("网络异常，已保留当前设备列表", comment: "")
            return
        }
        if statusCode == 401 {
            clearLocalSession()
            lastDevicesAuthExpired = true
            lastDevicesError = NSLocalizedString("云端账号登录已过期，请点击重新登录", comment: "")
            return
        }
        guard statusCode == 200,
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let arr = json["devices"] as? [[String: Any]] else {
            lastDevicesAuthExpired = false
            lastDevicesError = NSLocalizedString("云端设备同步失败，请稍后重试", comment: "")
            return
        }
        await takeClipDevices(arr, bearer: activeToken)
        lastDevicesError = ""
        lastDevicesAuthExpired = false
        var dedupOrder: [String] = []
        var dedupMap: [String: CloudDevice] = [:]
        let nowSec = Int64(Date().timeIntervalSince1970)
        for item in arr {
            // Only there to carry a key, even if the service forgot `can_host`.
            if ClipEntryKeeper.isPlaceholder(item["device_key"] as? String ?? "") { continue }
            let pid = ((item["peer_id"] as? String) ?? "").filter(\.isNumber)
            guard pid.count == 9 else { continue }
            let canHost = (item["can_host"] as? Bool) ?? true
            guard canHost else { continue }
            let host = ((item["signal_host"] as? String) ?? Self.officialHost).trimmingCharacters(in: .whitespacesAndNewlines)
            let port = (item["signal_port"] as? Int) ?? Self.officialPort
            let devKey = (item["device_key"] as? String) ?? pid
            let isSaved = devKey.hasPrefix("saved-")
            let rawSeen = (item["last_seen_at"] as? NSNumber)?.int64Value ?? 0
            let seenSec = rawSeen > 1_000_000_000_000 ? (rawSeen / 1000) : rawSeen
            let freshOnline = !isSaved
                && ((item["online"] as? Bool) ?? false)
                && (seenSec <= 0 || (nowSec - seenSec <= 95))
            let cand = CloudDevice(
                deviceKey: devKey,
                peerId: pid,
                signalHost: host.isEmpty ? Self.officialHost : host,
                signalPort: (1...65535).contains(port) ? port : Self.officialPort,
                deviceName: (item["device_name"] as? String) ?? "",
                platform: (item["platform"] as? String) ?? "",
                online: freshOnline,
                mutualToken: (item["mutual_token"] as? String) ?? ""
            )
            let epKey = "\(pid)@\(host.lowercased()):\(port)"
            if let prev = dedupMap[epKey] {
                let prevSaved = prev.deviceKey.hasPrefix("saved-")
                if (prevSaved && !isSaved) || (prevSaved == isSaved && cand.online && !prev.online) {
                    dedupMap[epKey] = cand
                }
            } else {
                dedupOrder.append(epKey)
                dedupMap[epKey] = cand
            }
        }
        let all = dedupOrder.compactMap { dedupMap[$0] }
        let realNames = Set(all.filter { !$0.deviceKey.hasPrefix("saved-") && !$0.deviceName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }
            .map { $0.deviceName.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() })
        cloudDevices = all.filter { d in
            let isSaved = d.deviceKey.hasPrefix("saved-")
            let nm = d.deviceName.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            return !(isSaved && !nm.isEmpty && realNames.contains(nm))
        }
    }

    // MARK: Clipboard sync

    // The user's other devices recognize this phone by the key in the account's
    // list. A phone was never listed before, because it cannot be controlled.
    @MainActor private var clipKeeper = ClipEntryKeeper()

    // The list without anything that is shown on the home page.
    @MainActor
    func refreshClipDevices() async {
        guard isSignedIn, let bearer = await ensureFreshAccessToken(), !bearer.isEmpty else { return }
        var req = URLRequest(url: Self.publicNodeURL.appendingPathComponent("/api/auth/devices"))
        req.timeoutInterval = 10
        req.cachePolicy = .reloadIgnoringLocalCacheData
        req.setValue("Bearer \(bearer)", forHTTPHeaderField: "Authorization")
        if let label = signedInEmail, !label.isEmpty { req.setValue(label, forHTTPHeaderField: "X-Account-Label") }
        guard let (data, resp) = try? await URLSession.shared.data(for: req),
              (resp as? HTTPURLResponse)?.statusCode == 200,
              let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              let list = json["devices"] as? [[String: Any]] else { return }
        await takeClipDevices(list, bearer: bearer)
    }

    @MainActor
    private func takeClipDevices(_ list: [[String: Any]], bearer: String) async {
        guard isSignedIn else { return }  // Signed out while the request was running.
        func text(_ item: [String: Any], _ key: String) -> String { (item[key] as? String) ?? "" }
        let controller = ClipSyncController.shared
        controller.setAccount(list.map {
            ClipAccountEntry(deviceKey: text($0, "device_key"), identityKey: text($0, "identity_key"),
                             name: text($0, "device_name"), platform: text($0, "platform"))
        })
        if controller.options.enabled, let key = ClipSyncBridge.publicKey(creating: true) {
            clipKeeper.use(.init(publicKey: key, entryKey: ClipSyncBridge.entryKey(forPublicKey: key),
                                 entryHost: ClipSyncBridge.entryHost(forPublicKey: key),
                                 name: String(UIDevice.current.name.prefix(64))))
        } else {
            clipKeeper.use(nil)
        }
        let plan = clipKeeper.plan(for: list.map {
            .init(deviceKey: text($0, "device_key"), identityKey: text($0, "identity_key"))
        })
        if let old = plan.remove { await Self.postDevice("remove", ["device_key": old], bearer: bearer) }
        if plan.register, let identity = clipKeeper.identity {
            await Self.postDevice("register", ClipEntryKeeper.registration(of: identity), bearer: bearer)
        }
    }

    private static func postDevice(_ action: String, _ body: [String: Any], bearer: String) async {
        var req = URLRequest(url: publicNodeURL.appendingPathComponent("/api/auth/devices/" + action))
        req.httpMethod = "POST"
        req.timeoutInterval = 10
        req.setValue("Bearer \(bearer)", forHTTPHeaderField: "Authorization")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try? JSONSerialization.data(withJSONObject: body)
        let response = try? await URLSession.shared.data(for: req).1
        // Only the status: the answer may repeat what belongs to the account.
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        if status / 100 != 2 { NSLog("The account service did not take the clipboard entry: %d", status) }
    }
    // The list may change, or have to be looked at again, right after this one.
    @MainActor var clipListIsDue: Bool { clipKeeper.lookAgain }

    private var syncedSavedDeviceKeys: Set<String> = []

    func registerSavedDevice(peerID: String, signalHost: String, signalPort: Int,
                             deviceName: String, platform: String, refreshAfter: Bool = false) async {
        guard isSignedIn else { return }
        let digits = peerID.filter(\.isNumber)
        let host = signalHost.trimmingCharacters(in: .whitespacesAndNewlines)
        let port = (1...65535).contains(signalPort) ? signalPort
            : (host.lowercased() == Self.officialHost ? Self.officialPort : 9099)
        guard digits.count == 9, !host.isEmpty else { return }
        let devKey = "saved-\(digits)@\(host):\(port)"
        if cloudDevices.contains(where: { $0.peerId == digits && $0.signalHost.caseInsensitiveCompare(host) == .orderedSame && $0.signalPort == port }) {
            return
        }
        if syncedSavedDeviceKeys.contains(devKey) { return }
        syncedSavedDeviceKeys.insert(devKey)
        guard let activeToken = await ensureFreshAccessToken(), !activeToken.isEmpty else {
            syncedSavedDeviceKeys.remove(devKey)
            return
        }
        let body: [String: Any] = [
            "device_key": devKey,
            "peer_id": digits,
            "signal_host": host,
            "signal_port": port,
            "device_name": deviceName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? digits : deviceName,
            "platform": platform.isEmpty ? "desktop" : platform,
            "can_host": true,
        ]
        var req = URLRequest(url: Self.publicNodeURL.appendingPathComponent("/api/auth/devices/register"))
        req.httpMethod = "POST"
        req.timeoutInterval = 10
        req.setValue("Bearer \(activeToken)", forHTTPHeaderField: "Authorization")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try? JSONSerialization.data(withJSONObject: body)
        _ = try? await URLSession.shared.data(for: req)
        if refreshAfter {
            await fetchDevices()
        }
    }

    func removeDevice(_ deviceKey: String) async {
        guard isSignedIn, !deviceKey.isEmpty,
              let activeToken = await ensureFreshAccessToken(), !activeToken.isEmpty else {
            return
        }
        var req = URLRequest(url: Self.publicNodeURL.appendingPathComponent("/api/auth/devices/remove"))
        req.httpMethod = "POST"
        req.timeoutInterval = 10
        req.setValue("Bearer \(activeToken)", forHTTPHeaderField: "Authorization")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try? JSONSerialization.data(withJSONObject: ["device_key": deviceKey])
        _ = try? await URLSession.shared.data(for: req)
        await fetchDevices()
    }
}

@main
struct CrossDeskMobileApp: App {
    @UIApplicationDelegateAdaptor(CrossDeskAppDelegate.self) private var appDelegate
    @StateObject private var session = RemoteSessionModel()
    @ObservedObject private var languageManager = AppLanguageManager.shared
    @ObservedObject private var publicAccount = PublicAccountManager.shared

    var body: some Scene {
        WindowGroup {
            ContentView(session: session)
                .environmentObject(languageManager)
                .environmentObject(publicAccount)
                .environment(\.locale, Locale(identifier: languageManager.resolvedLanguageCode))
        }
    }
}

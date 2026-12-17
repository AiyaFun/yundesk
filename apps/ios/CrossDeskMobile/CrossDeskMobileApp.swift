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

    private static let baseURL = URL(string: "https://yundesk-pub.iyunci.cn")!
    private static let emailDefaultsKey = "CrossDeskPublicAuthEmail"
    private static let keychainService = "cn.iyunci.yundesk.public-auth"
    private static let keychainAccount = "session-token"

    @Published private(set) var signedInEmail: String?
    @Published private(set) var token: String?
    @Published private(set) var isSendingCode = false
    @Published private(set) var isVerifyingCode = false
    @Published private(set) var isDeletingAccount = false
    @Published private(set) var cooldownSeconds = 0

    var isSignedIn: Bool {
        guard let token, !token.isEmpty, let signedInEmail, !signedInEmail.isEmpty else { return false }
        return true
    }

    private var cooldownTimer: Timer?
    var onAuthStateChanged: (() -> Void)?

    private init() {
        let savedToken = Self.loadTokenFromKeychain()
        let savedEmail = UserDefaults.standard.string(forKey: Self.emailDefaultsKey)
        if let savedToken, !savedToken.isEmpty, let savedEmail, !savedEmail.isEmpty {
            self.token = savedToken
            self.signedInEmail = savedEmail
        }
    }

    private static func loadTokenFromKeychain() -> String? {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: keychainService,
            kSecAttrAccount as String: keychainAccount,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne,
        ]
        var item: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &item) == errSecSuccess,
              let data = item as? Data,
              let str = String(data: data, encoding: .utf8) else {
            return nil
        }
        return str
    }

    private static func saveTokenToKeychain(_ token: String?) {
        let baseQuery: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: keychainService,
            kSecAttrAccount as String: keychainAccount,
        ]
        SecItemDelete(baseQuery as CFDictionary)
        guard let token, !token.isEmpty, let data = token.data(using: .utf8) else { return }
        var attrs = baseQuery
        attrs[kSecValueData as String] = data
        attrs[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        SecItemAdd(attrs as CFDictionary, nil)
    }

    private func clearLocalSession() {
        token = nil
        signedInEmail = nil
        Self.saveTokenToKeychain(nil)
        UserDefaults.standard.removeObject(forKey: Self.emailDefaultsKey)
        onAuthStateChanged?()
    }

    func setSessionForTesting(email: String, token: String) {
        self.token = token
        self.signedInEmail = email
        Self.saveTokenToKeychain(token)
        UserDefaults.standard.set(email, forKey: Self.emailDefaultsKey)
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

    private static func localizedError(for reason: String?, fallback: String) -> String {
        switch reason {
        case "INVALID_EMAIL":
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
        case "EMAIL_SEND_FAILED":
            return NSLocalizedString("验证码邮件发送失败，请稍后重试", comment: "")
        default:
            return fallback
        }
    }

    @MainActor
    func sendCode(to rawEmail: String) async -> String? {
        let email = rawEmail.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard email.contains("@"), email.contains(".") else {
            return NSLocalizedString("请输入有效的邮箱地址", comment: "")
        }
        isSendingCode = true
        defer { isSendingCode = false }
        var req = URLRequest(url: Self.baseURL.appendingPathComponent("/api/auth/send-code"))
        req.httpMethod = "POST"
        req.timeoutInterval = 15
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try? JSONSerialization.data(withJSONObject: [
            "email": email,
            "lang": AppLanguageManager.shared.resolvedLanguageCode,
        ])
        do {
            let (data, resp) = try await URLSession.shared.data(for: req)
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
            if status == 200, (json?["ok"] as? Bool) == true {
                let cd = (json?["cooldown"] as? Int) ?? 60
                startCooldown(cd)
                return nil
            }
            return Self.localizedError(
                for: json?["reason"] as? String,
                fallback: NSLocalizedString("验证码邮件发送失败，请稍后重试", comment: "")
            )
        } catch {
            return NSLocalizedString("网络请求失败，请检查网络连接", comment: "")
        }
    }

    @MainActor
    func verifyCode(email rawEmail: String, code rawCode: String) async -> String? {
        let email = rawEmail.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        let code = rawCode.filter(\.isNumber)
        guard email.contains("@"), code.count == 6 else {
            return NSLocalizedString("请输入邮箱和 6 位数字验证码", comment: "")
        }
        isVerifyingCode = true
        defer { isVerifyingCode = false }
        var req = URLRequest(url: Self.baseURL.appendingPathComponent("/api/auth/verify-code"))
        req.httpMethod = "POST"
        req.timeoutInterval = 15
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try? JSONSerialization.data(withJSONObject: [
            "email": email,
            "code": code,
            "device_name": UIDevice.current.name,
        ])
        do {
            let (data, resp) = try await URLSession.shared.data(for: req)
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
            if status == 200,
               (json?["ok"] as? Bool) == true,
               let newToken = json?["token"] as? String,
               !newToken.isEmpty {
                let verifiedEmail = (json?["email"] as? String) ?? email
                self.token = newToken
                self.signedInEmail = verifiedEmail
                Self.saveTokenToKeychain(newToken)
                UserDefaults.standard.set(verifiedEmail, forKey: Self.emailDefaultsKey)
                onAuthStateChanged?()
                return nil
            }
            return Self.localizedError(
                for: json?["reason"] as? String,
                fallback: NSLocalizedString("验证码不正确，请核对后重试", comment: "")
            )
        } catch {
            return NSLocalizedString("网络请求失败，请检查网络连接", comment: "")
        }
    }

    @MainActor
    @discardableResult
    func heartbeat() async -> Bool {
        guard let currentToken = token, !currentToken.isEmpty else { return false }
        var req = URLRequest(url: Self.baseURL.appendingPathComponent("/api/auth/heartbeat"))
        req.httpMethod = "POST"
        req.timeoutInterval = 10
        req.setValue("Bearer \(currentToken)", forHTTPHeaderField: "Authorization")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = Data("{}".utf8)
        do {
            let (_, resp) = try await URLSession.shared.data(for: req)
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            if status == 401 {
                clearLocalSession()
                return false
            }
            return status == 200
        } catch {
            // Keep existing local session across transient offline moments.
            return true
        }
    }

    @MainActor
    func signOut() async {
        if let currentToken = token, !currentToken.isEmpty {
            var req = URLRequest(url: Self.baseURL.appendingPathComponent("/api/auth/logout"))
            req.httpMethod = "POST"
            req.timeoutInterval = 8
            req.setValue("Bearer \(currentToken)", forHTTPHeaderField: "Authorization")
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
            req.httpBody = Data("{}".utf8)
            _ = try? await URLSession.shared.data(for: req)
        }
        clearLocalSession()
    }

    @MainActor
    func deleteAccount() async -> Bool {
        guard let currentToken = token, !currentToken.isEmpty else {
            clearLocalSession()
            return true
        }
        isDeletingAccount = true
        defer { isDeletingAccount = false }
        var req = URLRequest(url: Self.baseURL.appendingPathComponent("/api/auth/delete-account"))
        req.httpMethod = "POST"
        req.timeoutInterval = 12
        req.setValue("Bearer \(currentToken)", forHTTPHeaderField: "Authorization")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = Data("{}".utf8)
        do {
            let (_, resp) = try await URLSession.shared.data(for: req)
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            if status == 200 || status == 401 {
                clearLocalSession()
                return true
            }
            return false
        } catch {
            return false
        }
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

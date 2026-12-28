import SwiftUI
import ImageIO

func phoneError(_ reason: String) -> String {
    switch reason {
    case "ACCESSIBILITY_PERMISSION_REQUIRED":
        return NSLocalizedString("请在 Mac 的系统设置里给 YunDesk 打开辅助功能权限", comment: "")
    case "privacy": return NSLocalizedString("请先关闭隐私屏，再开启手机屏", comment: "")
    case "other_controller": return NSLocalizedString("请先断开其他电脑端的控制，再开启手机屏", comment: "")
    case "unavailable": return NSLocalizedString("无法创建手机屏，请检查 Mac 系统版本后重试", comment: "")
    case "PHONE_SCREEN_OFF": return NSLocalizedString("请重新开启手机屏", comment: "")
    case "NOT_FOUND": return NSLocalizedString("找不到这个 App 或窗口，请刷新后重试", comment: "")
    case "TIMEOUT": return NSLocalizedString("操作超时，请检查连接后重试", comment: "")
    case "UNSUPPORTED": return NSLocalizedString("不支持此操作，请尝试更新 Mac 上的 YunDesk", comment: "")
    case "invalid", "INVALID_ARGUMENT": return NSLocalizedString("参数无效，请重新连接后重试", comment: "")
    case "BUSY": return NSLocalizedString("Mac 正忙，请稍后重试", comment: "")
    default: return NSLocalizedString("操作失败，请检查 Mac 上的提示后重试", comment: "")
    }
}

final class PhoneAppsModel: ObservableObject {
    typealias Op = AppsStatus.Op
    var send: ((Op, PhoneJSON) -> UInt32?)?
    @Published private(set) var running: [PhoneApp] = []
    @Published private(set) var installed: [PhoneApp] = []
    @Published private(set) var busy = false
    @Published private(set) var finished = false
    @Published private(set) var error = ""
    @Published private(set) var forceable = Set<String>()
    @Published private(set) var truncated = Set<Op>()
    @Published private(set) var icons: [String: UIImage] = [:]
    private struct Request {
        let op: Op
        let app: String
        let deadline: TimeInterval
    }
    private var pending = [UInt32: Request]()
    private var quitting = [String: TimeInterval]()
    private var queue = [String]()
    private var attempted = Set<String>()
    private var errorSource: Op?
    private var active = false
    private var nextList: TimeInterval = 0
    private var now: TimeInterval { ProcessInfo.processInfo.systemUptime }

    func start() {
        active = true
        finished = false
        error = ""
        nextList = 0
        tick()
    }

    func stop() {
        guard active else { return }
        active = false
        pending = pending.filter { $0.value.op == .icon }
        queue.removeAll()
        attempted.removeAll()
        busy = false
    }

    func reset() {
        stop()
        pending.removeAll()
        quitting.removeAll()
        forceable.removeAll()
        truncated.removeAll()
        running = []
        installed = []
        icons = [:]
    }

    func tick() {
        guard active else { return }
        for (id, request) in pending where now >= request.deadline {
            pending[id] = nil
            fail(request, "TIMEOUT")
        }
        let ready = Set(quitting.filter { $0.value <= now }.keys).intersection(running.map(\.id))
        if ready != forceable { forceable = ready }
        if now >= nextList {
            load(.list)
            nextList = now + 3
        }
        pump()
    }

    func load(_ op: Op) {
        if let old = pending.first(where: { $0.value.op == op }) {
            guard op == .list else { return }
            pending[old.key] = nil
        }
        request(op, [:])
    }

    private func request(_ op: Op, _ fields: PhoneJSON) {
        guard active, let id = send?(op, fields) else { return }
        let wait: TimeInterval = op == .quit && fields["force"] == nil ? 10 : 15
        pending[id] = Request(op: op, app: fields["app_id"] as? String ?? "", deadline: now + wait)
    }

    func perform(_ op: Op, app: String? = nil, window: String? = nil, force: Bool = false, steps: Int? = nil) {
        guard active, !busy else { return }
        var fields = PhoneJSON()
        fields["app_id"] = app
        fields["window_id"] = window
        fields["steps"] = steps
        if force { fields["force"] = true }
        if op == .quit, let app, !force { quitting[app] = now + 10 }
        error = ""
        busy = true
        request(op, fields)
    }

    func wantIcon(_ id: String) {
        guard icons[id] == nil, attempted.insert(id).inserted,
              !pending.values.contains(where: { $0.op == .icon && $0.app == id }) else { return }
        queue.append(id)
        pump()
    }

    private func pump() {
        while active && !queue.isEmpty && pending.values.filter({ $0.op == .icon }).count < 4 {
            request(.icon, ["app_id": queue.removeFirst()])
        }
    }

    private func fail(_ request: Request, _ reason: String) {
        if request.op == .icon { return }
        if request.op != .list && request.op != .installed { busy = false }
        if request.op != .list || error.isEmpty {
            errorSource = request.op
            error = phoneError(reason)
        }
    }

    func receive(_ status: AppsStatus) {
        guard let request = pending[status.id], request.op == status.op else { return }
        if status.op == .icon && (status.ok || !status.appID.isEmpty) && request.app != status.appID { return }
        pending[status.id] = nil
        guard status.ok else {
            fail(request, status.error)
            pump()
            return
        }
        if status.op == errorSource { error = ""; errorSource = nil }
        if status.op == .list || status.op == .installed {
            if status.truncated { truncated.insert(status.op) } else { truncated.remove(status.op) }
        }
        switch status.op {
        case .list:
            running = status.apps
            let ids = Set(running.map(\.id))
            if !status.truncated { quitting = quitting.filter { ids.contains($0.key) } }
            forceable = Set(quitting.filter { $0.value <= now }.keys).intersection(ids)
        case .installed:
            installed = status.apps
        case .icon:
            if let data = status.icon, let source = CGImageSourceCreateWithData(data as CFData, nil),
               CGImageSourceGetCount(source) == 1,
               let image = CGImageSourceCreateImageAtIndex(source, 0, nil), image.width == 64, image.height == 64 {
                if icons.count >= 512, let first = icons.keys.first { icons[first] = nil }
                icons[request.app] = UIImage(cgImage: image)
            }
            pump()
        case .open, .new_window, .restore:
            busy = false
            finished = true
        case .zoom, .close, .quit:
            busy = false
            load(.list)
        }
    }
}

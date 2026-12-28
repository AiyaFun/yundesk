import Foundation
import CoreGraphics

/// 单指滚动：内容和手指移动同样的距离，方向由起手时的主轴决定。
struct PhoneScroll {
    private var horizontal = false
    private var rest: CGFloat = 0

    mutating func begin(_ movement: CGPoint) {
        horizontal = abs(movement.x) > abs(movement.y)
        rest = 0
    }

    func locked(_ movement: CGPoint) -> CGPoint {
        horizontal ? CGPoint(x: movement.x, y: 0) : CGPoint(x: 0, y: movement.y)
    }

    /// `scale` 是一个手机点对应多少 Mac 逻辑像素。返回精细滚轮单位，正数让内容向下、向右移。
    mutating func move(_ movement: CGPoint, scale: CGFloat) -> (x: Int, y: Int) {
        guard movement.x.isFinite, movement.y.isFinite, scale.isFinite, scale > 0 else { return (0, 0) }
        rest += (horizontal ? movement.x : movement.y) * scale
        let whole = rest.rounded(.towardZero)
        rest -= whole
        // 协议限制单条滚轮消息的大小；远超一屏的位移没有意义，直接丢掉。
        let pixels = min(1800, max(-1800, whole))
        // Mac 端两个精细单位等于一个逻辑像素，只发偶数，避免它取整多滚。
        let units = Int(pixels) * 2
        return horizontal ? (units, 0) : (0, units)
    }
}

final class PhoneScreenState {
    private(set) var version = 0
    private(set) var on = false
    private(set) var enabled = false
    private(set) var failure = ""
    private var connected = false
    private var viewOnly = false
    private var size: CGSize?
    private var sent: CGSize?
    private var pending: UInt32?
    private var timeout: TimeInterval?
    private var resize: TimeInterval?
    private var serial: UInt32 = 0

    var available: Bool { connected && version > 0 && !viewOnly }
    var deadline: TimeInterval? { [resize, timeout].compactMap { $0 }.min() }

    func nextID() -> UInt32 {
        serial = serial == .max ? 1 : serial + 1
        return serial
    }

    func reset() {
        version = 0
        connected = false
        size = nil
        clear()
    }

    private func clear() {
        on = false
        enabled = false
        failure = ""
        sent = nil
        pending = nil
        timeout = nil
        resize = nil
    }

    func configure(version: Int, connected: Bool, viewOnly: Bool, preference: Bool, now: TimeInterval) -> PhoneJSON? {
        let wasAvailable = available
        self.version = version
        self.connected = connected
        self.viewOnly = viewOnly
        guard version > 0, connected else { clear(); return nil }
        guard available else { resize = nil; size = nil; return nil }
        guard !wasAvailable else { return nil }
        enabled = preference
        return update(now)
    }

    func toggle(_ value: Bool, now: TimeInterval) -> PhoneJSON? {
        guard available else { return nil }
        enabled = value
        sent = nil
        resize = nil
        failure = ""
        return request(now)
    }

    func measure(_ value: CGSize, now: TimeInterval) -> PhoneJSON? {
        guard value.width.isFinite, value.height.isFinite, value.width > 0, value.height > 0 else { return nil }
        let bounded = CGSize(width: min(4000, max(200, value.width)), height: min(4000, max(200, value.height)))
        guard size != bounded else { return nil }
        size = bounded
        return update(now)
    }

    private func update(_ now: TimeInterval) -> PhoneJSON? {
        guard available, enabled, let size else { return nil }
        guard let sent else { return request(now) }
        resize = abs(size.width - sent.width) >= 2 || abs(size.height - sent.height) >= 2 ? now + 0.3 : nil
        return nil
    }

    private func request(_ now: TimeInterval) -> PhoneJSON? {
        guard !enabled || size != nil else { return nil }
        let id = nextID()
        pending = id
        timeout = now + 15
        var message: PhoneJSON = ["type": "yundesk_phone_screen", "request_id": id, "enabled": enabled]
        if enabled, let size {
            sent = size
            message["width"] = Int(size.width.rounded())
            message["height"] = Int(size.height.rounded())
            message["tablet"] = min(size.width, size.height) >= 600
        }
        return message
    }

    func advance(_ now: TimeInterval) -> PhoneJSON? {
        if let timeout, now >= timeout {
            clear()
            failure = "TIMEOUT"
            // Mac 可能晚一步才建好屏，告诉它撤掉，免得两边状态不一致。
            return available ? ["type": "yundesk_phone_screen", "request_id": nextID(), "enabled": false] : nil
        }
        if let resize, now >= resize {
            self.resize = nil
            if available && enabled { return request(now) }
        }
        return nil
    }

    func receive(_ status: PhoneStatus, now: TimeInterval) {
        guard connected, version > 0, status.id == 0 || pending == status.id else { return }
        switch status.state {
        case .starting:
            if timeout == nil { timeout = now + 15 }
        case .on:
            on = true
            enabled = true
            pending = nil
            timeout = nil
            failure = ""
        case .off where status.id == 0 && pending != nil:
            // 这条通知说的是上一次的屏，新请求的结果还在路上。
            on = false
        case .off:
            clear()
            failure = status.reason
        }
    }
}

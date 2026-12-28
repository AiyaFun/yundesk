import SwiftUI

final class PhoneSession {
    private weak var session: RemoteSessionModel?
    let screen = PhoneScreenState()
    let panel = PhoneAppsModel()
    private var timer: Task<Void, Never>?
    private var key = ""
    private var now: TimeInterval { ProcessInfo.processInfo.systemUptime }

    init(_ session: RemoteSessionModel) {
        self.session = session
        panel.send = { [weak self] op, parameters in
            guard let self, self.screen.available, self.screen.on else { return nil }
            let id = self.screen.nextID()
            var message = parameters
            message["type"] = "yundesk_apps"
            message["request_id"] = id
            message["op"] = op.rawValue
            self.session?.bridge.sendControlJSON(message)
            return id
        }
    }

    func configure(version: Int? = nil, device: String) {
        guard let session else { return }
        key = "crossdesk.phoneScreen." + device
        let preferred = UserDefaults.standard.object(forKey: key) as? Bool ?? true
        apply(screen.configure(version: version ?? screen.version, connected: session.isConnected,
                               viewOnly: session.viewOnly, preference: preferred, now: now))
    }

    func reset() {
        timer?.cancel()
        screen.reset()
        panel.reset()
        session?.objectWillChange.send()
    }

    func toggle() {
        guard screen.available else { return }
        let value = !screen.enabled
        UserDefaults.standard.set(value, forKey: key)
        apply(screen.toggle(value, now: now))
    }

    func measure(_ size: CGSize) {
        let request = screen.measure(size, now: now)
        if screen.available { apply(request) }
    }

    func receive(_ json: PhoneJSON) {
        if let status = try? PhoneStatus(json) {
            let wasOn = screen.on
            screen.receive(status, now: now)
            if !wasOn && screen.on { session?.selectDisplay(0) }
            apply(nil)
        } else if screen.available && screen.on, let status = try? AppsStatus(json) {
            panel.receive(status)
        }
    }

    private func apply(_ request: PhoneJSON?) {
        timer?.cancel()
        if let request { session?.bridge.sendControlJSON(request) }
        if !screen.available || !screen.on { panel.stop() }
        session?.objectWillChange.send()
        guard let deadline = screen.deadline else { return }
        let delay = UInt64(max(0, deadline - now) * 1_000_000_000)
        timer = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: delay)
            guard !Task.isCancelled, let self else { return }
            self.apply(self.screen.advance(self.now))
        }
    }
}

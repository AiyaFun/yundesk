import Foundation
import CoreFoundation

typealias PhoneJSON = [String: Any]

private enum InvalidReply: Error { case field }

private extension Dictionary where Key == String, Value == Any {
    func integer(_ key: String, default fallback: UInt32? = nil) throws -> UInt32 {
        if self[key] == nil, let fallback { return fallback }
        guard let n = self[key] as? NSNumber, CFGetTypeID(n) == CFNumberGetTypeID(),
              !CFNumberIsFloatType(n), let value = UInt32(exactly: n) else { throw InvalidReply.field }
        return value
    }

    func flag(_ key: String) throws -> Bool {
        guard let raw = self[key] else { return false }
        guard let n = raw as? NSNumber, CFGetTypeID(n) == CFBooleanGetTypeID() else { throw InvalidReply.field }
        return n.boolValue
    }

    func string(_ key: String, required: Bool = false) throws -> String {
        if self[key] == nil && !required { return "" }
        guard let value = self[key] as? String, !required || !value.isEmpty else { throw InvalidReply.field }
        return value
    }

    func rows(_ key: String) throws -> [PhoneJSON] {
        guard let raw = self[key] else { return [] }
        guard let rows = raw as? [PhoneJSON] else { throw InvalidReply.field }
        return rows
    }
}

struct PhoneStatus {
    enum State: String { case starting, on, off }
    let id: UInt32
    let state: State
    let reason: String

    init(_ json: PhoneJSON) throws {
        guard json["type"] as? String == "yundesk_phone_screen_status",
              let state = State(rawValue: try json.string("state")) else { throw InvalidReply.field }
        self.state = state
        id = try json.integer("request_id")
        reason = try json.string("reason")
        guard ["", "unavailable", "privacy", "other_controller", "invalid"].contains(reason),
              state == .off || reason.isEmpty else { throw InvalidReply.field }
        for key in ["width", "height"] where json[key] != nil {
            let value = try json.integer(key)
            guard value <= 65535, state != .on || value > 0 else { throw InvalidReply.field }
        }
    }
}

struct PhoneWindow: Identifiable {
    let id, title: String
    let minimized, placed, zoom: Bool

    init(_ json: PhoneJSON) throws {
        id = try json.string("window_id", required: true)
        title = try json.string("title")
        minimized = try json.flag("minimized")
        placed = try json.flag("placed")
        zoom = try json.flag("zoom")
    }
}

struct PhoneApp: Identifiable {
    let id, name: String
    let windows: [PhoneWindow]

    init(_ json: PhoneJSON) throws {
        id = try json.string("app_id", required: true)
        name = try json.string("name")
        _ = try json.flag("active")
        _ = try json.flag("running")
        windows = try json.rows("windows").map(PhoneWindow.init)
        guard Set(windows.map(\.id)).count == windows.count else { throw InvalidReply.field }
    }
}

struct AppsStatus {
    enum Op: String { case list, installed, icon, open, new_window, restore, close, quit, zoom }
    let id: UInt32
    let op: Op
    let ok, truncated: Bool
    let error, appID: String
    let apps: [PhoneApp]
    let icon: Data?

    init(_ json: PhoneJSON) throws {
        id = try json.integer("request_id")
        guard json["type"] as? String == "yundesk_apps_status", id > 0,
              let op = Op(rawValue: try json.string("op")) else { throw InvalidReply.field }
        self.op = op
        ok = try json.flag("ok")
        truncated = try json.flag("truncated")
        error = try json.string("error")
        appID = try json.string("app_id", required: ok && op == .icon)
        apps = try json.rows("apps").map(PhoneApp.init)
        guard Set(apps.map(\.id)).count == apps.count else { throw InvalidReply.field }
        let encoded = try json.string("icon", required: ok && op == .icon)
        if encoded.isEmpty {
            icon = nil
        } else {
            guard let data = Data(base64Encoded: encoded),
                  data.starts(with: [137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,64,0,0,0,64])
            else { throw InvalidReply.field }
            icon = data
        }
    }
}

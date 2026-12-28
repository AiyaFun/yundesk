"""Exercise the wire decoder and session clock without UIKit or an RTC peer."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


@unittest.skipUnless(sys.platform == "darwin", "requires the Apple Swift runtime")
class PhoneScreenTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="phone-screen-")
        cls.addClassCleanup(cls.temp.cleanup)
        root = Path(cls.temp.name)
        harness = root / "Tests.swift"
        harness.write_text(r'''
import Foundation

func json(_ text: String) throws -> PhoneJSON {
    try JSONSerialization.jsonObject(with: Data(text.utf8)) as! PhoneJSON
}

@main enum Tests {
    static func main() throws {
        let screen = PhoneScreenState()
        let phone = CGSize(width: 393, height: 790)
        func connect(_ version: Int = 1, watch: Bool = false, preferred: Bool = true) -> PhoneJSON? {
            screen.configure(version: version, connected: true, viewOnly: watch, preference: preferred, now: 0)
        }
        func reply(_ id: UInt32, _ state: String, reason: String = "") throws {
            let value = try PhoneStatus(["type": "yundesk_phone_screen_status", "request_id": id,
                                         "state": state, "reason": reason])
            screen.receive(value, now: 1)
        }
        switch CommandLine.arguments[1] {
        case "capability":
            assert(screen.measure(phone, now: 0) == nil)
            assert(connect(0) == nil && !screen.available)
            try reply(0, "on")
            assert(!screen.on)
            assert(connect(2, watch: true) == nil && !screen.available)
            assert(connect(preferred: false) == nil && !screen.enabled)
            assert(screen.measure(phone, now: 0) == nil)
            let start = screen.toggle(true, now: 0)!
            assert(start["enabled"] as? Bool == true && start["tablet"] as? Bool == false)
            assert(start["width"] as? Int == 393 && start["height"] as? Int == 790)
            assert(connect() == nil)
            let stop = screen.toggle(false, now: 2)!
            assert(stop["enabled"] as? Bool == false && stop["width"] == nil && stop["tablet"] == nil)
            try reply(1, "on")
            assert(!screen.on)
            screen.reset()
            assert(!screen.available && screen.deadline == nil && connect() == nil)
            assert(screen.measure(phone, now: 3)?["request_id"] as? UInt32 == 3)
        case "resize":
            assert(connect() == nil)
            assert(screen.measure(phone, now: 0) != nil)
            try reply(1, "on")
            assert(screen.on && screen.deadline == nil)
            _ = screen.measure(CGSize(width: 394.9, height: 790), now: 1)
            assert(screen.deadline == nil)
            _ = screen.measure(CGSize(width: 395, height: 790), now: 2)
            assert(screen.deadline == 2.3)
            _ = screen.measure(CGSize(width: 900, height: 600), now: 2.2)
            assert(screen.advance(2.49) == nil)
            let resize = screen.advance(2.51)!
            assert(resize["tablet"] as? Bool == true && resize["request_id"] as? UInt32 == 2)
            try reply(0, "off", reason: "privacy")
            assert(!screen.on && abs(screen.deadline! - 17.51) < 0.001)
            try reply(2, "on")
            assert(screen.on && screen.deadline == nil)
            try reply(0, "off", reason: "privacy")
            assert(!screen.on && !screen.enabled && screen.failure == "privacy" && screen.deadline == nil)
        case "timeout":
            _ = connect()
            _ = screen.measure(phone, now: 0)
            try reply(1, "starting")
            try reply(2, "on")
            assert(!screen.on && screen.deadline == 15)
            let cancel = screen.advance(15)!
            assert(cancel["enabled"] as? Bool == false && cancel["request_id"] as? UInt32 == 2)
            assert(screen.deadline == nil && screen.advance(40) == nil)
            try reply(1, "on")
            assert(!screen.on && screen.failure == "TIMEOUT")
            try reply(0, "on")
            assert(screen.on)
            screen.reset()
            try reply(0, "on")
            assert(!screen.on)
        case "status":
            let good = try json(#"{"type":"yundesk_phone_screen_status","request_id":4294967295,"state":"on","width":540,"height":1086}"#)
            let status = try PhoneStatus(good)
            assert(status.id == .max)
            for bad in ["true", "-1", "1.5", "4294967296", "null", #""7""#] {
                let value = try json(#"{"type":"yundesk_phone_screen_status","request_id":\#(bad),"state":"on"}"#)
                assert((try? PhoneStatus(value)) == nil)
            }
            for (key, value) in ["state": "invalid", "reason": "privacy", "width": -1, "height": true] as PhoneJSON {
                var bad = good
                bad[key] = value
                assert((try? PhoneStatus(bad)) == nil)
            }
        case "scroll":
            var scroll = PhoneScroll()
            // 手指下移，内容跟着下移；每个手机点对应 1.5 个 Mac 像素，零头留到下一次。
            scroll.begin(CGPoint(x: 3, y: 10))
            assert(scroll.move(CGPoint(x: 9, y: 1), scale: 1.5) == (0, 2))
            assert(scroll.move(CGPoint(x: 0, y: 1), scale: 1.5) == (0, 4))
            assert(scroll.move(CGPoint(x: 0, y: -10), scale: 1.5) == (0, -30))
            assert(scroll.locked(CGPoint(x: 5, y: 7)) == CGPoint(x: 0, y: 7))
            // 慢慢滑也不丢距离。
            var total = 0
            for _ in 0..<100 { total += scroll.move(CGPoint(x: 0, y: 0.25), scale: 1).y }
            assert(total == 50)
            assert(scroll.move(CGPoint(x: 0, y: CGFloat.nan), scale: 1) == (0, 0))
            assert(scroll.move(CGPoint(x: 0, y: 5), scale: .infinity) == (0, 0))
            scroll.begin(CGPoint(x: -10, y: 3))
            assert(scroll.move(CGPoint(x: -4, y: 8), scale: 1) == (-8, 0))
            assert(scroll.move(CGPoint(x: 9000, y: 0), scale: 1).x == 3600)
            assert(scroll.move(CGPoint(x: 1, y: 0), scale: 1).x == 2)
        case "apps":
            let text = #"{"type":"yundesk_apps_status","op":"list","request_id":1,"ok":true,"apps":[{"app_id":"opaque@1","name":"Test","windows":[{"window_id":"a/b","placed":true,"zoom":true}]}]}"#
            let large = try json(text.replacingOccurrences(of: "Test", with: String(repeating: "x", count: 47000)))
            let status = try AppsStatus(large)
            assert(status.apps[0].windows[0].zoom && status.apps[0].windows[0].id == "a/b")
            for (key, value) in ["ok": 1, "truncated": NSNull(), "apps": [true], "op": "other",
                                 "icon": "AA==", "request_id": 0, "error": false] as PhoneJSON {
                var bad = large
                bad[key] = value
                assert((try? AppsStatus(bad)) == nil)
            }
            for (old, new) in [(#""a/b""#, "7"), ("true", "1"), ("opaque@1", ""), (#""zoom":true"#, #""zoom":null"#)] {
                let bad = try json(text.replacingOccurrences(of: old, with: new))
                assert((try? AppsStatus(bad)) == nil)
            }
        default: fatalError()
        }
    }
}
''')
        src = Path(__file__).resolve().parents[1] / "CrossDeskMobile/PhoneScreen"
        cls.binary = root / "phone-tests"
        subprocess.run(["xcrun", "swiftc", "-module-cache-path", str(root / "cache"),
                        str(src / "PhoneMessages.swift"), str(src / "PhoneScreenState.swift"),
                        str(harness), "-o", str(cls.binary)], check=True)

    def run_case(self, case):
        subprocess.run([str(self.binary), case], check=True)

    def test_capability_and_reconnect(self):
        self.run_case("capability")

    def test_resize_and_unsolicited_status(self):
        self.run_case("resize")

    def test_timeout_and_stale_reply(self):
        self.run_case("timeout")

    def test_screen_message(self):
        self.run_case("status")

    def test_scroll_follows_the_finger(self):
        self.run_case("scroll")

    def test_apps_message(self):
        self.run_case("apps")


if __name__ == "__main__":
    unittest.main()

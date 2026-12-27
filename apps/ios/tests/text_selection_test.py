"""Exercise when the copy button is offered for text selected on the remote desktop."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


@unittest.skipUnless(sys.platform == "darwin", "requires the Apple Swift runtime")
class TextSelectionTest(unittest.TestCase):
    def test_selection(self):
        with tempfile.TemporaryDirectory(prefix="crossdesk-text-selection-") as temporary:
            root = Path(temporary)
            harness = root / "TextSelectionTests.swift"
            harness.write_text(r'''
import CoreGraphics
import Foundation

enum Step { case cursor(Int, Double), pointer(Int, CGFloat, Double) }

func selected(_ steps: [Step]) -> Bool {
    var state = RemoteTextSelection()
    for step in steps {
        switch step {
        case .cursor(let shape, let now): state.cursor(shape, now: now)
        case .pointer(let flag, let x, let now): state.pointer(flag, at: CGPoint(x: x, y: 10), now: now)
        }
    }
    return state.selected
}

func click(_ at: Double) -> [Step] { [.pointer(1, 10, at), .pointer(2, 10, at + 0.01)] }

@main
enum TextSelectionTests {
    static func main() {
        let drag: [Step] = [.pointer(1, 10, 1), .pointer(2, 80, 1.5)]
        precondition(selected([.cursor(7, 0)] + drag))
        precondition(!selected([.cursor(0, 0)] + drag))
        precondition(!selected([.cursor(7, 0), .pointer(1, 10, 1), .cursor(0, 1.08), .pointer(2, 80, 1.5)]))
        precondition(selected([.cursor(7, 0), .pointer(1, 10, 1), .cursor(0, 1.4), .pointer(2, 80, 1.5)]))
        precondition(selected(drag + [.cursor(7, 1.7)]))
        precondition(!selected(drag + [.cursor(7, 2)]))
        precondition(!selected([.cursor(7, 0)] + click(1)))
        precondition(selected([.cursor(7, 0)] + click(1) + click(1.25)))
        precondition(!selected([.cursor(7, 0)] + click(1) + click(1.6)))

        // The real input object publishes where the selection ended.
        let input = RemoteMouseInput()
        input.viewportSize = CGSize(width: 400, height: 300)
        input.remoteCursorChanged(7)
        input.position(x: 0.1, y: 0.5)
        input.setGestureLeft(true)
        precondition(input.selectingText && input.textSelectionEnd == nil)
        input.position(x: 0.5, y: 0.5)
        input.setGestureLeft(false)
        precondition(input.textSelectionEnd == CGPoint(x: 0.5, y: 0.5))
        input.releaseAll()
        precondition(input.textSelectionEnd == nil && !input.selectingText)
        // Input cancelled during a press must not offer anything.
        input.setGestureLeft(true)
        input.position(x: 0.9, y: 0.5)
        input.releaseAll()
        precondition(input.textSelectionEnd == nil)
        // Neither does a connected mouse.
        input.position(x: 0.1, y: 0.5)
        input.setHardwareButtons(1)
        input.position(x: 0.5, y: 0.5)
        input.setHardwareButtons(0)
        precondition(input.textSelectionEnd == nil)
    }
}
''')
            source = Path(__file__).resolve().parents[1] / "CrossDeskMobile/Input/RemoteMouseInput.swift"
            binary = root / "text-selection-tests"
            subprocess.run(["xcrun", "swiftc", "-disable-sandbox", str(source), str(harness), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()

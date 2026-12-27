import Foundation
import CoreGraphics
import Combine

extension CGPoint {
    func clamped(to bounds: CGRect) -> CGPoint {
        CGPoint(x: min(max(x, bounds.minX), bounds.maxX),
                y: min(max(y, bounds.minY), bounds.maxY))
    }
}

/// Decides from the mouse packets of a session when text has just been selected
/// on the remote desktop, by a drag or by a double click. The only hint the host
/// gives is its cursor shape, so moving a window or a slider does not count.
/// Distances are in points and times in seconds.
struct RemoteTextSelection: Equatable {
    static let textCursor = 7
    private static let dragDistance: CGFloat = 12
    private(set) var selected = false
    private var pressed = false
    private var repeated = false
    private var sawText = false
    private var down = CGPoint.zero
    private var click = CGPoint.zero
    private var downTime: TimeInterval = 0
    private var clickTime: TimeInterval?
    private var pendingUntil: TimeInterval?
    private var shape = 0

    /// True while a press may still turn into a selection, and as long as one is offered.
    var active: Bool { pressed || selected }

    mutating func reset() {
        pressed = false
        selected = false
        clickTime = nil
        pendingUntil = nil
    }

    mutating func pointer(_ flag: Int, at point: CGPoint, now: TimeInterval) {
        func isDrag(from start: CGPoint) -> Bool {
            hypot(point.x - start.x, point.y - start.y) >= Self.dragDistance
        }
        switch flag {
        case 0:
            break
        case 1:
            repeated = clickTime.map { now - $0 <= 0.45 && !isDrag(from: click) } ?? false
            pressed = true
            selected = false
            sawText = false
            pendingUntil = nil
            down = point
            downTime = now
        case 2:
            guard pressed else { return }
            pressed = false
            let dragged = isDrag(from: down)
            clickTime = dragged ? nil : now
            click = point
            guard dragged || repeated else { return }
            if sawText || shape == Self.textCursor { selected = true } else { pendingUntil = now + 0.4 }
        default:
            reset()
        }
    }

    mutating func cursor(_ value: Int, now: TimeInterval) {
        // Just after a press the shape can still belong to the previous position.
        if pressed, value == Self.textCursor || (shape == Self.textCursor && now - downTime >= 0.3) { sawText = true }
        shape = value
        if value == Self.textCursor, let pendingUntil, now <= pendingUntil {
            self.pendingUntil = nil
            selected = true
        }
    }
}

/// Shared by the video surface and the virtual buttons. Coordinates always
/// use normalized desktop coordinates.
final class RemoteMouseInput: ObservableObject {
    static let desktopBounds = CGRect(x: 0, y: 0, width: 1, height: 1)
    private var virtualPointerBounds = desktopBounds
    @Published var virtualPointer: CGPoint?
    @Published var showsHardwareCursor = false
    /// Where text has just been selected on the remote desktop, while it can be copied.
    @Published private(set) var textSelectionEnd: CGPoint?
    private var textSelection = RemoteTextSelection()
    /// The keyboard must not open by itself while text is being selected.
    var selectingText: Bool { textSelection.active }
    var send: ((Float, Float, Int, Int) -> Void)?
    var cancelSurfaceInput: (() -> Void)?
    var didCancel: (() -> Void)?
    var viewportSize = CGSize(width: 0, height: 0)
    var lastPrimaryInput: CGPoint?
    private(set) var x: Float = 0.5
    private(set) var y: Float = 0.5
    private(set) var revision: UInt64 = 0
    var trackingPointerMotion = false
    var acceptsRemotePosition: Bool {
        !trackingPointerMotion && buttons == 0
    }
    private var gestureLeft = false
    private var virtualLeft = false
    private var virtualRight = false
    private(set) var hardwareButtons: Int = 0
    private var buttons: Int {
        hardwareButtons | (gestureLeft || virtualLeft ? 1 : 0) | (virtualRight ? 2 : 0)
    }

    private func sendChanges(from previous: Int) {
        let changed = previous ^ buttons
        if changed & buttons & 1 != 0 {
            lastPrimaryInput = CGPoint(x: CGFloat(x), y: CGFloat(y))
        }
        for index in 0..<3 {
            let bit = 1 << index
            if changed & bit != 0 { emit(index * 2 + (buttons & bit != 0 ? 1 : 2)) }
        }
    }

    func setHardwareButtons(_ mask: Int) {
        let previous = buttons
        hardwareButtons = mask & 7
        sendChanges(from: previous)
    }

    var hasVirtualButton: Bool { virtualLeft || virtualRight }

    func position(x: Float, y: Float) {
        self.x = min(max(x, 0), 1)
        self.y = min(max(y, 0), 1)
    }

    func aimVirtualPointer() {
        guard let point = virtualPointer else { return }
        if showsHardwareCursor { showsHardwareCursor = false }
        position(x: Float(point.x), y: Float(point.y))
    }

    func setVirtualPointerBounds(_ bounds: CGRect, initial: CGPoint) {
        virtualPointerBounds = bounds
        let point = (virtualPointer ?? initial).clamped(to: bounds)
        if virtualPointer != point { virtualPointer = point }
    }

    func moveVirtualPointer(by delta: CGSize, sendMove: Bool = true) {
        guard let point = virtualPointer, viewportSize.width > 0, viewportSize.height > 0 else { return }
        virtualPointer = CGPoint(x: point.x + delta.width / viewportSize.width,
                                 y: point.y + delta.height / viewportSize.height).clamped(to: virtualPointerBounds)
        aimVirtualPointer()
        if sendMove { emit(0) }
    }

    func setGestureLeft(_ down: Bool) {
        guard !(down && hasVirtualButton), gestureLeft != down else { return }
        let previous = buttons
        gestureLeft = down
        sendChanges(from: previous)
    }

    func setVirtualButton(left: Bool, down: Bool) {
        guard (left ? virtualLeft : virtualRight) != down else { return }
        if down {
            setGestureLeft(false)
            revision &+= 1
        }
        aimVirtualPointer()
        let previous = buttons
        if left { virtualLeft = down } else { virtualRight = down }
        sendChanges(from: previous)
    }

    func clickRight() {
        guard buttons & 2 == 0 else { return }
        emit(3)
        emit(4)
    }

    func scroll(_ direction: Int) {
        guard direction != 0 else { return }
        aimVirtualPointer()
        emit(0)
        emit(7, wheel: direction > 0 ? 1 : -1)
    }

    func clearTextSelection() {
        textSelection.reset()
        publishTextSelection()
    }

    func remoteCursorChanged(_ shape: Int) {
        textSelection.cursor(shape, now: ProcessInfo.processInfo.systemUptime)
        publishTextSelection()
    }

    private func publishTextSelection() {
        guard (textSelectionEnd != nil) != textSelection.selected else { return }
        textSelectionEnd = textSelection.selected ? CGPoint(x: CGFloat(x), y: CGFloat(y)) : nil
    }

    func releaseAll() {
        clearTextSelection()
        trackingPointerMotion = false
        setHardwareButtons(0)
        setGestureLeft(false)
        setVirtualButton(left: true, down: false)
        setVirtualButton(left: false, down: false)
        revision &+= 1
        cancelSurfaceInput?()
        didCancel?()
    }

    private func emit(_ flag: Int, wheel: Int = 0) {
        if flag == 1 && hardwareButtons != 0 {
            // A connected mouse has its own ways to copy.
            textSelection.reset()
        } else {
            textSelection.pointer(flag, at: CGPoint(x: CGFloat(x) * viewportSize.width,
                                                    y: CGFloat(y) * viewportSize.height),
                                  now: ProcessInfo.processInfo.systemUptime)
        }
        publishTextSelection()
        send?(x, y, flag, wheel)
    }
}

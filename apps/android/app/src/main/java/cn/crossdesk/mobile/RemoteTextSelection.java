package cn.crossdesk.mobile;

/**
 * Decides from the mouse packets of a session when text has just been selected
 * on the remote desktop, by a drag or by a double click. The only hint the host
 * gives is its cursor shape, so moving a window or a slider does not count.
 * Distances are in dp and times in milliseconds.
 */
final class RemoteTextSelection {
    static final int TEXT_CURSOR = 7;
    private static final float DRAG = 12;
    private static final long REPEAT_MS = 450, CURSOR_DELAY_MS = 400, STALE_MS = 300;
    private boolean pressed, repeated, sawText, selected;
    private float downX, downY, clickX, clickY;
    private long downAt, clickAt = -1, pendingUntil = -1;
    private int shape;

    boolean selected() { return selected; }
    /** True while a press may still turn into a selection, and as long as one is offered. */
    boolean active() { return pressed || selected; }

    void reset() {
        pressed = selected = false;
        clickAt = pendingUntil = -1;
    }

    /** @param selecting the user chose the select mode, so a drag needs no text cursor */
    void pointer(int flag, float x, float y, boolean selecting, long now) {
        if (flag == 0) return;
        if (flag == 1) {
            repeated = clickAt >= 0 && now - clickAt <= REPEAT_MS && Math.hypot(x - clickX, y - clickY) <= DRAG;
            pressed = true;
            selected = sawText = false;
            pendingUntil = -1;
            downX = x; downY = y; downAt = now;
        } else if (flag == 2) {
            if (!pressed) return;
            pressed = false;
            boolean dragged = Math.hypot(x - downX, y - downY) >= DRAG;
            clickAt = dragged ? -1 : now;
            clickX = x; clickY = y;
            if (!dragged && !repeated) return;
            if (sawText || shape == TEXT_CURSOR || (dragged && selecting)) selected = true;
            else pendingUntil = now + CURSOR_DELAY_MS;
        } else {
            reset();
        }
    }

    void cursor(int value, long now) {
        // Just after a press the shape can still belong to the previous position.
        if (pressed && (value == TEXT_CURSOR || (shape == TEXT_CURSOR && now - downAt >= STALE_MS))) sawText = true;
        shape = value;
        if (value == TEXT_CURSOR && now <= pendingUntil) {
            pendingUntil = -1;
            selected = true;
        }
    }
}

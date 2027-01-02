package cn.crossdesk.mobile;

import android.accessibilityservice.AccessibilityService;
import android.accessibilityservice.GestureDescription;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.graphics.Path;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/**
 * Enables low-latency Desktop -> Android remote control via Android's official
 * AccessibilityService with real-time follow-finger continuous strokes (API 26+
 * StrokeDescription willContinue) and inertial fling scrolling (no root required).
 */
public final class AndroidRemoteAccessibilityService extends AccessibilityService {
    private static volatile AndroidRemoteAccessibilityService instance;
    private final Handler main = new Handler(Looper.getMainLooper());

    // Live pointer state & continuous follow-finger stroke state machine
    private boolean pointerDown = false;
    private long downTimeMs = 0L;
    private float downX = 0f, downY = 0f;
    private float targetX = 0f, targetY = 0f;
    private float prevMoveX = 0f, prevMoveY = 0f;
    private long prevMoveMs = 0L;
    private float velX = 0f, velY = 0f; // px/ms

    private boolean liveStreamStarted = false;
    private boolean strokeInFlight = false;
    private boolean continuousSupported = true;
    private float lastSentX = 0f, lastSentY = 0f;
    private float microHoldJitter = 0.4f;
    private GestureDescription.StrokeDescription activeContinueStroke = null;
    private final List<float[]> fallbackPoints = new ArrayList<>();

    private static final float MOVE_SLOP_PX = 10f;
    private static final long LONG_PRESS_START_MS = 165L;
    private static final long LIVE_CHUNK_MS = 34L;

    // Coalesced wheel/trackpad scroll state
    private long lastWheelDispatchMs = 0L;
    private float pendingWheelDx = 0f;
    private float pendingWheelDy = 0f;
    private float wheelAnchorX = 0f, wheelAnchorY = 0f;
    private boolean wheelFlushScheduled = false;

    // Physical keyboard modifier tracking for Desktop -> Android typing
    private boolean shiftDown = false;
    private boolean capsLockOn = false;
    private boolean ctrlOrMetaDown = false;

    private final Runnable longPressHoldStarter = () -> {
        if (pointerDown && !liveStreamStarted && continuousSupported) {
            beginLiveContinuousStream();
        }
    };

    private final Runnable flushWheelRunnable = new Runnable() {
        @Override
        public void run() {
            wheelFlushScheduled = false;
            dispatchCoalescedWheel();
        }
    };

    public static boolean isRunning() {
        return instance != null;
    }

    public static AndroidRemoteAccessibilityService current() {
        return instance;
    }

    @Override
    protected void onServiceConnected() {
        super.onServiceConnected();
        instance = this;
    }

    @Override
    public void onAccessibilityEvent(AccessibilityEvent event) {
        // Passive observer; actions are dispatched on demand from Desktop remote control.
    }

    @Override
    public void onInterrupt() {
        resetContinuousState();
    }

    @Override
    public boolean onUnbind(android.content.Intent intent) {
        resetContinuousState();
        instance = null;
        return super.onUnbind(intent);
    }

    @Override
    public void onDestroy() {
        resetContinuousState();
        instance = null;
        super.onDestroy();
    }

    private void resetContinuousState() {
        main.removeCallbacks(longPressHoldStarter);
        pointerDown = false;
        liveStreamStarted = false;
        strokeInFlight = false;
        activeContinueStroke = null;
        fallbackPoints.clear();
    }

    private int[] screenDimensions() {
        WindowManager wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        if (wm != null) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                android.graphics.Rect b = wm.getCurrentWindowMetrics().getBounds();
                return new int[]{Math.max(1, b.width()), Math.max(1, b.height())};
            }
            DisplayMetrics dm = new DisplayMetrics();
            wm.getDefaultDisplay().getRealMetrics(dm);
            return new int[]{Math.max(1, dm.widthPixels), Math.max(1, dm.heightPixels)};
        }
        DisplayMetrics dm = getResources().getDisplayMetrics();
        return new int[]{Math.max(1, dm.widthPixels), Math.max(1, dm.heightPixels)};
    }

    private float clampCoord(float px, int maxPx) {
        return Math.max(2f, Math.min(maxPx - 3f, px));
    }

    private float normToPx(float norm, int maxPx) {
        float c = Math.max(0f, Math.min(1f, norm));
        return clampCoord(c * maxPx, maxPx);
    }

    public void handleMouseAction(JSONObject action) {
        if (action == null) return;
        JSONObject m = action.optJSONObject("mouse");
        if (m == null) return;
        int flag = m.optInt("flag", 0);
        float nx = (float) m.optDouble("x", 0.5);
        float ny = (float) m.optDouble("y", 0.5);
        int wheel = m.optInt("s", 0);
        int wheelDelta = m.optInt("wheel_delta", 0);

        main.post(() -> {
            int[] dim = screenDimensions();
            float px = normToPx(nx, dim[0]);
            float py = normToPx(ny, dim[1]);
            long now = SystemClock.uptimeMillis();

            switch (flag) {
                case 1: { // left_down
                    main.removeCallbacks(longPressHoldStarter);
                    // If a previous continuous stroke is still winding down, let it finish cleanly
                    if (strokeInFlight) {
                        pointerDown = false;
                    }
                    pointerDown = true;
                    downTimeMs = now;
                    downX = targetX = prevMoveX = px;
                    downY = targetY = prevMoveY = py;
                    prevMoveMs = now;
                    velX = 0f;
                    velY = 0f;
                    liveStreamStarted = false;
                    fallbackPoints.clear();
                    fallbackPoints.add(new float[]{px, py});
                    if (continuousSupported && !strokeInFlight) {
                        main.postDelayed(longPressHoldStarter, LONG_PRESS_START_MS);
                    }
                    break;
                }
                case 0: { // move
                    if (!pointerDown) return;
                    long dt = Math.max(1L, now - prevMoveMs);
                    float instVx = (px - prevMoveX) / dt;
                    float instVy = (py - prevMoveY) / dt;
                    velX = velX * 0.45f + instVx * 0.55f;
                    velY = velY * 0.45f + instVy * 0.55f;
                    prevMoveX = targetX = px;
                    prevMoveY = targetY = py;
                    prevMoveMs = now;

                    if (fallbackPoints.size() < 48) {
                        float[] last = fallbackPoints.get(fallbackPoints.size() - 1);
                        if (Math.hypot(px - last[0], py - last[1]) >= 10f) {
                            fallbackPoints.add(new float[]{px, py});
                        }
                    }

                    if (!liveStreamStarted && continuousSupported && !strokeInFlight) {
                        if (Math.hypot(px - downX, py - downY) >= MOVE_SLOP_PX) {
                            main.removeCallbacks(longPressHoldStarter);
                            beginLiveContinuousStream();
                        }
                    }
                    break;
                }
                case 2: { // left_up
                    if (!pointerDown) return;
                    main.removeCallbacks(longPressHoldStarter);
                    long dt = Math.max(1L, now - prevMoveMs);
                    if (dt <= 45L) {
                        float instVx = (px - prevMoveX) / dt;
                        float instVy = (py - prevMoveY) / dt;
                        velX = velX * 0.5f + instVx * 0.5f;
                        velY = velY * 0.5f + instVy * 0.5f;
                    } else if (dt > 120L) {
                        // Finger paused before lifting: stop cleanly instead of flinging
                        velX = 0f;
                        velY = 0f;
                    }
                    targetX = px;
                    targetY = py;
                    pointerDown = false;

                    if (liveStreamStarted) {
                        // If no segment is currently in-flight, pump the final release segment now;
                        // otherwise onCompleted of the in-flight segment will dispatch it in <=34ms.
                        if (!strokeInFlight) {
                            pumpLiveContinuousSegment(dim);
                        }
                    } else {
                        fallbackPoints.add(new float[]{px, py});
                        long heldMs = Math.max(30L, now - downTimeMs);
                        dispatchOneShotGesture(fallbackPoints, heldMs, velX, velY, dim);
                        fallbackPoints.clear();
                    }
                    break;
                }
                case 3: // right_down -> Back
                    performGlobalAction(GLOBAL_ACTION_BACK);
                    break;
                case 5: // middle_down -> Home
                    performGlobalAction(GLOBAL_ACTION_HOME);
                    break;
                case 7: // wheel_vertical
                case 8: { // wheel_horizontal
                    int rawDelta = wheelDelta != 0 ? wheelDelta : wheel;
                    if (rawDelta == 0) return;
                    wheelAnchorX = px;
                    wheelAnchorY = py;
                    float step = Math.max(-420f, Math.min(420f,
                            (Math.abs(rawDelta) <= 5 ? rawDelta * 135f : rawDelta * 2.4f)));
                    if (Math.abs(step) < 75f) {
                        step = rawDelta > 0 ? 140f : -140f;
                    }
                    if (flag == 7) {
                        pendingWheelDy += step;
                    } else {
                        pendingWheelDx += step;
                    }
                    long sinceLast = now - lastWheelDispatchMs;
                    if (sinceLast >= 75L && !strokeInFlight) {
                        main.removeCallbacks(flushWheelRunnable);
                        wheelFlushScheduled = false;
                        dispatchCoalescedWheel();
                    } else if (!wheelFlushScheduled) {
                        wheelFlushScheduled = true;
                        main.postDelayed(flushWheelRunnable, Math.max(16L, 75L - sinceLast));
                    }
                    break;
                }
                default:
                    break;
            }
        });
    }

    private void beginLiveContinuousStream() {
        if (strokeInFlight || liveStreamStarted) return;
        liveStreamStarted = true;
        activeContinueStroke = null;
        lastSentX = downX;
        lastSentY = downY;
        pumpLiveContinuousSegment(screenDimensions());
    }

    private void pumpLiveContinuousSegment(int[] dim) {
        if (strokeInFlight || !liveStreamStarted) return;

        boolean keepContinuing = pointerDown;
        float endX, endY;
        long segDuration;

        if (keepContinuing) {
            endX = clampCoord(targetX, dim[0]);
            endY = clampCoord(targetY, dim[1]);
            if (Math.hypot(endX - lastSentX, endY - lastSentY) < 0.5f) {
                // Micro-nudge prevents zero-length PathMeasure cancellation on OEM ROMs while holding
                microHoldJitter = -microHoldJitter;
                endX = clampCoord(lastSentX + microHoldJitter, dim[0]);
                endY = clampCoord(lastSentY, dim[1]);
            }
            segDuration = LIVE_CHUNK_MS;
        } else {
            // Final release stroke: project a short terminal velocity tail so Android's
            // native VelocityTracker triggers smooth inertial OverScroller fling!
            float speed = (float) Math.hypot(velX, velY);
            float tailMs = speed > 0.35f ? 26f : 0f;
            endX = clampCoord(targetX + velX * tailMs, dim[0]);
            endY = clampCoord(targetY + velY * tailMs, dim[1]);
            if (Math.hypot(endX - lastSentX, endY - lastSentY) < 0.5f) {
                endX = clampCoord(lastSentX + 0.5f, dim[0]);
                endY = clampCoord(lastSentY, dim[1]);
            }
            segDuration = 28L;
        }

        Path seg = new Path();
        seg.moveTo(lastSentX, lastSentY);
        seg.lineTo(endX, endY);

        final GestureDescription.StrokeDescription nextStroke;
        try {
            if (activeContinueStroke == null) {
                nextStroke = new GestureDescription.StrokeDescription(seg, 0L, segDuration, keepContinuing);
            } else {
                nextStroke = activeContinueStroke.continueStroke(seg, 0L, segDuration, keepContinuing);
            }
        } catch (Throwable t) {
            continuousSupported = false;
            liveStreamStarted = false;
            activeContinueStroke = null;
            return;
        }

        GestureDescription gd = new GestureDescription.Builder().addStroke(nextStroke).build();
        final float committedX = endX;
        final float committedY = endY;
        final boolean wasContinuing = keepContinuing;
        strokeInFlight = true;

        boolean ok = dispatchGesture(gd, new GestureResultCallback() {
            @Override
            public void onCompleted(GestureDescription gestureDescription) {
                strokeInFlight = false;
                lastSentX = committedX;
                lastSentY = committedY;
                if (wasContinuing) {
                    activeContinueStroke = nextStroke;
                    pumpLiveContinuousSegment(screenDimensions());
                } else {
                    activeContinueStroke = null;
                    liveStreamStarted = false;
                }
            }

            @Override
            public void onCancelled(GestureDescription gestureDescription) {
                strokeInFlight = false;
                activeContinueStroke = null;
                liveStreamStarted = false;
            }
        }, main);

        if (!ok) {
            strokeInFlight = false;
            activeContinueStroke = null;
            liveStreamStarted = false;
            // Fallback immediately if continuous stroke was rejected
            if (!wasContinuing && !fallbackPoints.isEmpty()) {
                dispatchOneShotGesture(fallbackPoints, 95L, velX, velY, dim);
                fallbackPoints.clear();
            }
        }
    }

    private void dispatchOneShotGesture(List<float[]> pts, long heldMs,
                                        float vx, float vy, int[] dim) {
        if (pts.isEmpty()) return;
        float[] start = pts.get(0);
        float[] end = pts.get(pts.size() - 1);
        double dist = Math.hypot(end[0] - start[0], end[1] - start[1]);
        Path path = new Path();
        path.moveTo(start[0], start[1]);
        long duration;
        if (dist < 16.0) {
            path.lineTo(start[0] + 0.5f, start[1] + 0.5f);
            duration = heldMs >= 420L ? Math.min(heldMs, 800L) : 36L;
        } else {
            // Decimate to a clean smooth trajectory with crisp flick duration so fling works
            int step = Math.max(1, pts.size() / 6);
            for (int i = step; i < pts.size() - 1; i += step) {
                float[] pt = pts.get(i);
                path.lineTo(pt[0], pt[1]);
            }
            float tailX = clampCoord(end[0] + vx * 24f, dim[0]);
            float tailY = clampCoord(end[1] + vy * 24f, dim[1]);
            path.lineTo(tailX, tailY);
            duration = Math.max(75L, Math.min(heldMs, 180L));
        }
        GestureDescription gd = new GestureDescription.Builder()
                .addStroke(new GestureDescription.StrokeDescription(path, 0L, duration))
                .build();
        dispatchGesture(gd, null, null);
    }

    private void dispatchCoalescedWheel() {
        float dx = pendingWheelDx;
        float dy = pendingWheelDy;
        pendingWheelDx = 0f;
        pendingWheelDy = 0f;
        if (Math.abs(dx) < 8f && Math.abs(dy) < 8f) return;

        int[] dim = screenDimensions();
        dx = Math.max(-dim[0] * 0.45f, Math.min(dim[0] * 0.45f, dx));
        dy = Math.max(-dim[1] * 0.42f, Math.min(dim[1] * 0.42f, dy));
        float sx = clampCoord(wheelAnchorX, dim[0]);
        float sy = clampCoord(wheelAnchorY, dim[1]);
        float ex = clampCoord(sx + dx, dim[0]);
        float ey = clampCoord(sy + dy, dim[1]);
        if (Math.hypot(ex - sx, ey - sy) < 12f) return;

        lastWheelDispatchMs = SystemClock.uptimeMillis();
        Path p = new Path();
        p.moveTo(sx, sy);
        p.lineTo(ex, ey);
        GestureDescription gd = new GestureDescription.Builder()
                .addStroke(new GestureDescription.StrokeDescription(p, 0L, 85L))
                .build();
        dispatchGesture(gd, null, null);
    }

    public void handleControlAction(JSONObject action) {
        if (action == null) return;
        String type = action.optString("type", "");
        if ("yundesk_android_nav".equals(type)) {
            String nav = action.optString("action", "");
            main.post(() -> performNavAction(nav));
            return;
        }
        if ("yundesk_switch_ime".equals(type)) {
            main.post(this::switchAndroidInputMethod);
            return;
        }
        String wireText = action.optString("text", "");
        if (!wireText.isEmpty()) {
            main.post(() -> injectText(wireText));
            return;
        }
        JSONObject textObj = action.optJSONObject("text_input");
        if (textObj != null) {
            String text = textObj.optString("text", "");
            if (!text.isEmpty()) {
                main.post(() -> injectText(text));
            }
        }
    }

    public void handleKeyAction(JSONObject action) {
        if (action == null) return;
        if (action.has("mouse")) {
            handleMouseAction(action);
            return;
        }
        String wireText = action.optString("text", "");
        if (!wireText.isEmpty()) {
            main.post(() -> injectText(wireText));
            return;
        }
        JSONObject k = action.optJSONObject("keyboard");
        if (k == null) return;
        int flag = k.optInt("flag", 0);
        int keyVal = k.optInt("key_value", 0);
        boolean down = (flag == 0);
        if (keyVal == 0x10 || keyVal == 0xA0 || keyVal == 0xA1) {
            shiftDown = down;
            return;
        }
        if (keyVal == 0x14) {
            if (down) capsLockOn = !capsLockOn;
            return;
        }
        if (keyVal == 0x11 || keyVal == 0x12 || keyVal == 0x5B || keyVal == 0x5C ||
                keyVal == 0xA2 || keyVal == 0xA3 || keyVal == 0xA4 || keyVal == 0xA5) {
            ctrlOrMetaDown = down;
            return;
        }
        if (!down) return; // only act on key_down
        if (keyVal == 27) {
            main.post(() -> performGlobalAction(GLOBAL_ACTION_BACK));
            return;
        }
        if (keyVal == 8 || keyVal == 0x2E) {
            main.post(this::deleteLastCharInFocusedField);
            return;
        }
        if (keyVal == 0x0D) {
            main.post(this::submitOrNewlineFocusedField);
            return;
        }
        if (ctrlOrMetaDown) return;
        String ch = mapVkToPrintable(keyVal, shiftDown, capsLockOn);
        if (ch != null && !ch.isEmpty()) {
            main.post(() -> injectText(ch));
        }
    }

    private static String mapVkToPrintable(int vk, boolean shift, boolean capsLock) {
        if (vk >= 'A' && vk <= 'Z') {
            char c = (char) ((shift ^ capsLock) ? vk : (vk + 32));
            return String.valueOf(c);
        }
        if (vk >= '0' && vk <= '9') {
            if (!shift) return String.valueOf((char) vk);
            final char[] shifted = {')', '!', '@', '#', '$', '%', '^', '&', '*', '('};
            return String.valueOf(shifted[vk - '0']);
        }
        if (vk >= 0x60 && vk <= 0x69) {
            return String.valueOf((char) ('0' + (vk - 0x60)));
        }
        switch (vk) {
            case 0x20: return " ";
            case 0x6A: return "*";
            case 0x6B: return "+";
            case 0x6D: return "-";
            case 0x6E: return ".";
            case 0x6F: return "/";
            case 0xBA: return shift ? ":" : ";";
            case 0xBB: return shift ? "+" : "=";
            case 0xBC: return shift ? "<" : ",";
            case 0xBD: return shift ? "_" : "-";
            case 0xBE: return shift ? ">" : ".";
            case 0xBF: return shift ? "?" : "/";
            case 0xC0: return shift ? "~" : "`";
            case 0xDB: return shift ? "{" : "[";
            case 0xDC: return shift ? "|" : "\\";
            case 0xDD: return shift ? "}" : "]";
            case 0xDE: return shift ? "\"" : "'";
            default: return null;
        }
    }

    private void submitOrNewlineFocusedField() {
        AccessibilityNodeInfo root = getRootInActiveWindow();
        if (root == null) return;
        AccessibilityNodeInfo focused = root.findFocus(AccessibilityNodeInfo.FOCUS_INPUT);
        if (focused != null) {
            boolean handled = false;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                handled = focused.performAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_IME_ENTER.getId());
            }
            if (!handled && focused.isMultiLine()) {
                injectText("\n");
            }
            focused.recycle();
        }
        root.recycle();
    }

    private void deleteLastCharInFocusedField() {
        AccessibilityNodeInfo root = getRootInActiveWindow();
        if (root == null) return;
        AccessibilityNodeInfo focused = root.findFocus(AccessibilityNodeInfo.FOCUS_INPUT);
        if (focused != null) {
            boolean isHint = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && focused.isShowingHintText();
            CharSequence existing = isHint ? "" : focused.getText();
            if (existing != null && existing.length() > 0 && !focused.isPassword()) {
                Bundle args = new Bundle();
                args.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE,
                        existing.subSequence(0, existing.length() - 1));
                focused.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, args);
            }
            focused.recycle();
        }
        root.recycle();
    }

    public void handleClipboardText(String text) {
        if (text == null || text.isEmpty()) return;
        main.post(() -> {
            ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null) {
                cm.setPrimaryClip(ClipSync.fromSession(ClipData.newPlainText("YunDesk", text)));
            }
        });
    }

    public void performNavAction(String nav) {
        if (nav == null) return;
        switch (nav) {
            case "back":
                performGlobalAction(GLOBAL_ACTION_BACK);
                break;
            case "home":
                performGlobalAction(GLOBAL_ACTION_HOME);
                break;
            case "recents":
                performGlobalAction(GLOBAL_ACTION_RECENTS);
                break;
            case "notifications":
                performGlobalAction(GLOBAL_ACTION_NOTIFICATIONS);
                break;
            case "ime":
                switchAndroidInputMethod();
                break;
            case "lock":
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                    performGlobalAction(GLOBAL_ACTION_LOCK_SCREEN);
                }
                break;
            default:
                break;
        }
    }

    private void switchAndroidInputMethod() {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                getSoftKeyboardController().setShowMode(SHOW_MODE_AUTO);
            }
            android.view.inputmethod.InputMethodManager imm =
                    (android.view.inputmethod.InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) {
                imm.showInputMethodPicker();
            }
        } catch (Exception ignored) {
        }
    }

    private void injectText(String text) {
        AccessibilityNodeInfo root = getRootInActiveWindow();
        if (root == null) return;
        AccessibilityNodeInfo focused = root.findFocus(AccessibilityNodeInfo.FOCUS_INPUT);
        if (focused != null) {
            boolean isHint = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && focused.isShowingHintText();
            CharSequence existing = isHint ? "" : focused.getText();
            String merged = (existing != null ? existing.toString() : "") + text;
            Bundle args = new Bundle();
            args.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, merged);
            if (!focused.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, args)) {
                ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                if (cm != null) {
                    cm.setPrimaryClip(ClipSync.fromSession(ClipData.newPlainText("YunDesk", text)));
                    focused.performAction(AccessibilityNodeInfo.ACTION_PASTE);
                }
            }
            focused.recycle();
        }
        root.recycle();
    }
}

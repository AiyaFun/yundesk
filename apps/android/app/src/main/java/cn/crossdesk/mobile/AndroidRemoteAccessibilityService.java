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
import android.util.DisplayMetrics;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/**
 * Enables Desktop -> Android remote control via Android's official AccessibilityService
 * gesture & global action APIs (no root required).
 */
public final class AndroidRemoteAccessibilityService extends AccessibilityService {
    private static volatile AndroidRemoteAccessibilityService instance;
    private final Handler main = new Handler(Looper.getMainLooper());

    private boolean dragging = false;
    private long dragStartMs = 0L;
    private final List<float[]> dragPoints = new ArrayList<>();
    private long lastWheelMs = 0L;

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
    }

    @Override
    public boolean onUnbind(android.content.Intent intent) {
        instance = null;
        return super.onUnbind(intent);
    }

    @Override
    public void onDestroy() {
        instance = null;
        super.onDestroy();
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

    private float clampCoord(float norm, int maxPx) {
        float c = Math.max(0f, Math.min(1f, norm));
        return Math.max(1f, Math.min(maxPx - 2f, c * maxPx));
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
            float px = clampCoord(nx, dim[0]);
            float py = clampCoord(ny, dim[1]);

            switch (flag) {
                case 1: // left_down
                    dragging = true;
                    dragStartMs = System.currentTimeMillis();
                    dragPoints.clear();
                    dragPoints.add(new float[]{px, py});
                    break;
                case 0: // move
                    if (dragging && dragPoints.size() < 64) {
                        float[] last = dragPoints.get(dragPoints.size() - 1);
                        if (Math.hypot(px - last[0], py - last[1]) >= 8f) {
                            dragPoints.add(new float[]{px, py});
                        }
                    }
                    break;
                case 2: // left_up
                    if (!dragging) return;
                    dragging = false;
                    dragPoints.add(new float[]{px, py});
                    long elapsed = Math.max(40L, Math.min(1200L, System.currentTimeMillis() - dragStartMs));
                    dispatchPointsGesture(dragPoints, elapsed);
                    dragPoints.clear();
                    break;
                case 3: // right_down -> Back
                    performGlobalAction(GLOBAL_ACTION_BACK);
                    break;
                case 5: // middle_down -> Home
                    performGlobalAction(GLOBAL_ACTION_HOME);
                    break;
                case 7: // wheel_vertical
                case 8: { // wheel_horizontal
                    long now = System.currentTimeMillis();
                    if (now - lastWheelMs < 110L) return;
                    lastWheelMs = now;
                    int delta = wheelDelta != 0 ? wheelDelta : wheel;
                    if (delta == 0) return;
                    float dist = Math.min(dim[1] * 0.28f, 360f);
                    Path p = new Path();
                    if (flag == 7) {
                        float dy = delta > 0 ? dist : -dist;
                        float endY = Math.max(20f, Math.min(dim[1] - 20f, py + dy));
                        p.moveTo(px, py);
                        p.lineTo(px, endY);
                    } else {
                        float dx = delta > 0 ? dist : -dist;
                        float endX = Math.max(20f, Math.min(dim[0] - 20f, px + dx));
                        p.moveTo(px, py);
                        p.lineTo(endX, py);
                    }
                    GestureDescription gd = new GestureDescription.Builder()
                            .addStroke(new GestureDescription.StrokeDescription(p, 0, 160))
                            .build();
                    dispatchGesture(gd, null, null);
                    break;
                }
                default:
                    break;
            }
        });
    }

    private void dispatchPointsGesture(List<float[]> pts, long elapsedMs) {
        if (pts.isEmpty()) return;
        float[] start = pts.get(0);
        float[] end = pts.get(pts.size() - 1);
        double dist = Math.hypot(end[0] - start[0], end[1] - start[1]);
        Path path = new Path();
        path.moveTo(start[0], start[1]);
        long duration;
        if (dist < 18.0) {
            // Tap or long-press
            path.lineTo(start[0] + 0.5f, start[1] + 0.5f);
            duration = elapsedMs >= 420L ? Math.min(elapsedMs, 900L) : 55L;
        } else {
            for (int i = 1; i < pts.size(); i++) {
                float[] pt = pts.get(i);
                path.lineTo(pt[0], pt[1]);
            }
            duration = Math.max(120L, Math.min(elapsedMs, 650L));
        }
        GestureDescription gd = new GestureDescription.Builder()
                .addStroke(new GestureDescription.StrokeDescription(path, 0, duration))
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
        JSONObject k = action.optJSONObject("keyboard");
        if (k == null) return;
        int flag = k.optInt("flag", 0);
        if (flag != 0) return; // only on key_down
        int keyVal = k.optInt("key_value", 0);
        // Escape (27) -> Back; Backspace (8) -> delete char in focused field
        if (keyVal == 27 || keyVal == 41) {
            main.post(() -> performGlobalAction(GLOBAL_ACTION_BACK));
        }
    }

    public void handleClipboardText(String text) {
        if (text == null || text.isEmpty()) return;
        main.post(() -> {
            ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null) {
                cm.setPrimaryClip(ClipData.newPlainText("YunDesk", text));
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
            case "lock":
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                    performGlobalAction(GLOBAL_ACTION_LOCK_SCREEN);
                }
                break;
            default:
                break;
        }
    }

    private void injectText(String text) {
        AccessibilityNodeInfo root = getRootInActiveWindow();
        if (root == null) return;
        AccessibilityNodeInfo focused = root.findFocus(AccessibilityNodeInfo.FOCUS_INPUT);
        if (focused != null) {
            CharSequence existing = focused.getText();
            String merged = (existing != null ? existing.toString() : "") + text;
            Bundle args = new Bundle();
            args.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, merged);
            if (!focused.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, args)) {
                ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                if (cm != null) {
                    cm.setPrimaryClip(ClipData.newPlainText("YunDesk", text));
                    focused.performAction(AccessibilityNodeInfo.ACTION_PASTE);
                }
            }
            focused.recycle();
        }
        root.recycle();
    }
}

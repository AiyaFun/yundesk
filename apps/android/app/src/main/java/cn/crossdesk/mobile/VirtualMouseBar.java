package cn.crossdesk.mobile;

import android.annotation.SuppressLint;
import android.graphics.Color;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.view.MotionEvent;
import android.view.View;
import android.view.Gravity;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Touch ownership continues outside the original key bounds. */
@SuppressLint("ViewConstructor")
final class VirtualMouseBar extends LinearLayout {
    static final int WIDTH_DP = 178, HEIGHT_DP = 46;
    final FrameLayout dragHandle;
    final int pointerLift;
    private final RemoteMouseInput input;
    private final MobileUi ui;
    private final TextView[] keys = new TextView[3];
    private int generation;

    VirtualMouseBar(MobileUi ui, RemoteMouseInput input) {
        super(ui.context); this.ui = ui; this.input = input;
        pointerLift = ui.dp(24);
        setOrientation(HORIZONTAL);
        setGravity(Gravity.CENTER_VERTICAL);
        setElevation(ui.dp(6));
        setPadding(ui.dp(4), ui.dp(4), ui.dp(5), ui.dp(4));
        GradientDrawable shell = ui.background(0xEEFFFFFF, 23);
        shell.setStroke(Math.max(1, ui.dp(0.75f)), 0x280F172A);
        setBackground(shell);
        setMotionEventSplittingEnabled(true);

        dragHandle = new FrameLayout(ui.context);
        dragHandle.setContentDescription(L10n.tr("拖动虚拟鼠标"));
        TextView grip = ui.text("⠿", 16, true);
        grip.setTextColor(0xFF94A3B8);
        grip.setGravity(Gravity.CENTER);
        dragHandle.addView(grip, new FrameLayout.LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
        addView(dragHandle, new LayoutParams(ui.dp(26), LayoutParams.MATCH_PARENT));

        keys[0] = key(L10n.tr("左键"), L10n.tr("鼠标左键，点击或按住拖动"), 0);
        keys[1] = key("⇅", L10n.tr("鼠标滚轮，上下滑动滚动页面"), 1);
        keys[2] = key(L10n.tr("右键"), L10n.tr("鼠标右键，点击打开菜单"), 2);
        addView(keys[0], new LayoutParams(0, LayoutParams.MATCH_PARENT, 1.15f));
        addView(spacer(4));
        addView(keys[1], new LayoutParams(0, LayoutParams.MATCH_PARENT, 0.85f));
        addView(spacer(4));
        addView(keys[2], new LayoutParams(0, LayoutParams.MATCH_PARENT, 1.15f));
        input.didCancel = this::resetTouches;
        setContentDescription(L10n.tr("虚拟鼠标"));
    }

    void setDocked(boolean docked) {
        dragHandle.setVisibility(VISIBLE);
        if (docked) {
            setBackground(null);
            setElevation(0);
            setPadding(0, ui.dp(4), 0, 0);
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        if (ev.getActionMasked() == MotionEvent.ACTION_DOWN) {
            android.view.ViewParent parent = getParent();
            if (parent != null) parent.requestDisallowInterceptTouchEvent(true);
        }
        return super.dispatchTouchEvent(ev);
    }

    private View spacer(int dp) {
        View v = new View(ui.context);
        v.setLayoutParams(new LayoutParams(ui.dp(dp), 1));
        return v;
    }

    @SuppressLint("ClickableViewAccessibility") // Touch sends real down/up; performClick serves accessibility only.
    private TextView key(String label, String description, int index) {
        TextView key = index == 1 ? new WheelKey(ui) : new TextView(ui.context);
        key.setText(label);
        key.setTextSize(index == 1 ? 14 : 12);
        key.setTypeface(null, android.graphics.Typeface.BOLD);
        key.setSingleLine(true);
        key.setGravity(android.view.Gravity.CENTER);
        key.setContentDescription(description);
        key.setClickable(true); key.setFocusable(true);
        highlight(key, index, false);
        key.setOnClickListener(v -> {
            if (index == 1) { ((WheelKey)key).advance(ui.dp(10)); input.scroll(-1); }
            else { input.virtualButton(index == 0, true); input.virtualButton(index == 0, false); }
        });
        if (index == 1) {
            key.setAccessibilityDelegate(new View.AccessibilityDelegate() {
                @Override public void onInitializeAccessibilityNodeInfo(View host, android.view.accessibility.AccessibilityNodeInfo info) {
                    super.onInitializeAccessibilityNodeInfo(host, info);
                    info.setScrollable(true);
                    info.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_FORWARD);
                    info.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_BACKWARD);
                }
                @Override public boolean performAccessibilityAction(View host, int action, android.os.Bundle args) {
                    if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_FORWARD || action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD) {
                        int direction = action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_FORWARD ? -1 : 1;
                        ((WheelKey)key).advance(-direction * ui.dp(10));
                        input.scroll(direction); return true;
                    }
                    return super.performAccessibilityAction(host, action, args);
                }
            });
        }
        key.setOnTouchListener(new View.OnTouchListener() {
            int pointer = -1, startedGeneration;
            float lastX, lastY, remainder;
            @Override public boolean onTouch(View v, MotionEvent event) {
                int action = event.getActionMasked();
                if (action == MotionEvent.ACTION_DOWN) {
                    pointer = event.getPointerId(0); startedGeneration = generation;
                    lastX = event.getRawX(); lastY = event.getRawY(); remainder = 0;
                    highlight(key, index, true);
                    if (index != 1) input.virtualButton(index == 0, true);
                    return true;
                }
                if (startedGeneration != generation || pointer == -1) return true;
                if (action == MotionEvent.ACTION_MOVE) {
                    int p = event.findPointerIndex(pointer);
                    if (p < 0) return true;
                    // Use screen coordinates even if another finger moves the bar.
                    float x = event.getRawX() + (event.getX(p) - event.getX());
                    float y = event.getRawY() + (event.getY(p) - event.getY());
                    float dx = x - lastX, dy = y - lastY;
                    lastX = x; lastY = y;
                    if (index != 1) { input.drag(dx, dy); return true; }
                    ((WheelKey)key).advance(dy);
                    remainder += dy;
                    float step = ui.dp(10);
                    int ticks = (int)(remainder / step);
                    // Positive protocol wheel values scroll up; finger-down scrolls down.
                    for (int i = 0; i < Math.min(Math.abs(ticks), 32); i++) input.scroll(ticks > 0 ? -1 : 1);
                    remainder -= ticks * step;
                }
                if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL ||
                    (action == MotionEvent.ACTION_POINTER_UP && event.getPointerId(event.getActionIndex()) == pointer)) {
                    if (index != 1) input.virtualButton(index == 0, false);
                    pointer = -1; remainder = 0; highlight(key, index, false);
                }
                return true;
            }
        });
        return key;
    }
    private void highlight(TextView key, int index, boolean pressed) {
        key.setPressed(pressed);
        key.setTextColor(pressed ? Color.WHITE : (index == 1 ? MobileUi.BLUE : MobileUi.INK));
        GradientDrawable face = ui.background(pressed ? MobileUi.BLUE : (index == 1 ? MobileUi.BLUE_SOFT : MobileUi.SURFACE_SUBTLE), 16);
        face.setStroke(Math.max(1, ui.dp(0.5f)), pressed ? MobileUi.BLUE : (index == 1 ? MobileUi.BLUE_BORDER : MobileUi.LINE));
        key.setBackground(face);
    }
    void cancelInput() {
        input.releaseAll();
    }
    private void resetTouches() {
        generation++;
        for (int i=0;i<keys.length;i++) if (keys[i] != null) highlight(keys[i], i, false);
    }
    /** Flat, uniformly colored treads follow the finger, wrapping every 5 dp. */
    private static final class WheelKey extends TextView {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path clip = new Path();
        private final float density;
        private float phase = 2;
        WheelKey(MobileUi ui) {
            super(ui.context); density = getResources().getDisplayMetrics().density;
            clip.addRoundRect(new RectF(0,0,12,24),2,2,Path.Direction.CW);
        }
        void advance(float distance) {
            phase = (phase + distance / density * .65f) % 5;
            invalidate();
        }
        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
        }
    }
    @Override protected void onDetachedFromWindow() { cancelInput(); super.onDetachedFromWindow(); }
    @Override public void onWindowFocusChanged(boolean focused) { super.onWindowFocusChanged(focused); if (!focused) cancelInput(); }
}

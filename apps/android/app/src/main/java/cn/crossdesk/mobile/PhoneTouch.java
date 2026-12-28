package cn.crossdesk.mobile;

import android.os.Handler;
import android.view.MotionEvent;

/**
 * 手机屏开着时的单指手势：轻点、滑动滚动、长按后拖动或右键。
 *
 * <p>系统的 GestureDetector 触发长按后就不再报告移动，也不能单独改等待时间，所以自己判断。
 */
final class PhoneTouch {
    interface Target {
        /** 参数是手指按下时的事件。 */
        void tap(MotionEvent down);
        void scrollStarted(float x, float y);
        /** 手指在锁定方向上的位移，单位像素。 */
        void scrolled(float dx, float dy);
        /** 已经按住够久。返回 false 表示此刻不能操作，放弃这次触摸。 */
        boolean held();
        void dragStarted(float x, float y);
        void dragged(float x, float y);
        void rightClick(float x, float y);
    }
    static final long HOLD_MS = 350;
    private enum State { IDLE, PENDING, SCROLLING, HELD, DRAGGING }
    private final Handler handler;
    private final Target target;
    private final float slop, dragStart;
    private State state = State.IDLE;
    private MotionEvent down;
    private float x, y;
    private boolean horizontal;
    private final Runnable hold = this::hold;

    PhoneTouch(Handler handler, float slop, float dragStart, Target target) {
        this.handler = handler;
        this.slop = slop;
        this.dragStart = dragStart;
        this.target = target;
    }
    boolean scrolling() { return state == State.SCROLLING; }

    void begin(MotionEvent event) {
        cancel();
        down = MotionEvent.obtain(event);
        x = event.getX();
        y = event.getY();
        state = State.PENDING;
        handler.postDelayed(hold, HOLD_MS);
    }
    void cancel() {
        handler.removeCallbacks(hold);
        if (down != null) down.recycle();
        down = null;
        state = State.IDLE;
    }
    private void hold() {
        if (state == State.PENDING) {
            if (target.held()) state = State.HELD; else cancel();
        }
    }
    void move(float nextX, float nextY) {
        float dx = nextX - x, dy = nextY - y;
        switch (state) {
            case PENDING -> {
                if (Math.hypot(dx, dy) <= slop) return;
                handler.removeCallbacks(hold);
                state = State.SCROLLING;
                horizontal = Math.abs(dx) > Math.abs(dy);
                target.scrollStarted(x, y);
                // 从越过门槛的位置开始算，内容不会先跳一下。
                x = nextX;
                y = nextY;
            }
            case SCROLLING -> {
                x = nextX;
                y = nextY;
                target.scrolled(horizontal ? dx : 0, horizontal ? 0 : dy);
            }
            case HELD -> {
                if (Math.hypot(dx, dy) < dragStart) return;
                state = State.DRAGGING;
                target.dragStarted(x, y);
                target.dragged(nextX, nextY);
            }
            case DRAGGING -> target.dragged(nextX, nextY);
            default -> { }
        }
    }
    /** 手指抬起。左键由调用方放开，和别的拖动走同一处。 */
    void end() {
        if (state == State.PENDING) target.tap(down);
        else if (state == State.HELD) target.rightClick(x, y);
        cancel();
    }
}

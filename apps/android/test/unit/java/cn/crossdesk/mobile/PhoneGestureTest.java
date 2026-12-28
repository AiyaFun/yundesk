package cn.crossdesk.mobile;

import android.app.Activity;
import android.os.Looper;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.Surface;
import android.widget.FrameLayout;

import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

import java.time.Duration;
import java.util.ArrayList;
import java.util.List;

import static android.view.MotionEvent.*;
import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;

/** 手机屏开着时单指直接操作手指下面的内容；关掉后和原来一样。 */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, qualifiers = "w400dp-h800dp-port", application = android.app.Application.class)
public class PhoneGestureTest {
    /** x、y、动作、滚轮精细单位。 */
    private final List<float[]> packets = new ArrayList<>();
    private RemoteVideoView video;
    private MobileUi ui;
    private long downTime;
    private boolean viewOnly, mac = true;

    @Before public void setUp() {
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        ui = new MobileUi(activity);
        video = new RemoteVideoView(activity, new RemoteVideoView.Session() {
            @Override public boolean supportsNativeTouch() { return false; }
            @Override public boolean supportsRelativeMouse() { return true; }
            @Override public boolean supportsPreciseWheel() { return true; }
            @Override public boolean horizontalWheelReversed() { return mac; }
            @Override public boolean isViewOnly() { return viewOnly; }
            @Override public void pointer(float x, float y, int flag, int wheel) { packets.add(new float[]{x, y, flag, 0}); }
            @Override public void pointerWheelDelta(float x, float y, int flag, int delta) { packets.add(new float[]{x, y, flag, delta}); }
            @Override public void surface(Surface surface) {}
            @Override public void touch(float[] points) {}
        });
        activity.setContentView(video, new FrameLayout.LayoutParams(ui.dp(400), ui.dp(800)));
        video.videoSize(800, 1600);
        video.setCursorDesktopSize(500, 1000); // 1 dp 对应 1.25 个 Mac 逻辑像素。
        video.setRelative(true); // 默认设置；手机屏开着时不起作用。
        shadowOf(Looper.getMainLooper()).idle();
        video.setPhoneScreen(true);
        packets.clear();
    }
    private void touch(int action, float... points) {
        long time = SystemClock.uptimeMillis();
        if (action == ACTION_DOWN) downTime = time;
        int count = points.length / 2;
        PointerProperties[] ids = new PointerProperties[count];
        PointerCoords[] coords = new PointerCoords[count];
        for (int i = 0; i < count; i++) {
            ids[i] = new PointerProperties();
            ids[i].id = i;
            ids[i].toolType = TOOL_TYPE_FINGER;
            coords[i] = new PointerCoords();
            coords[i].x = ui.dp(points[2 * i]);
            coords[i].y = ui.dp(points[2 * i + 1]);
            coords[i].pressure = coords[i].size = 1;
        }
        MotionEvent event = MotionEvent.obtain(downTime, time, action, count, ids, coords, 0, 0, 1, 1, 0, 0,
                android.view.InputDevice.SOURCE_TOUCHSCREEN, 0);
        video.dispatchTouchEvent(event);
        event.recycle();
    }
    private void wait(int ms) { shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(ms)); }
    private String flags() {
        StringBuilder result = new StringBuilder();
        for (float[] packet : packets) result.append((int) packet[2]);
        return result.toString();
    }
    private void at(float[] packet, float x, float y) {
        assertEquals(x / 400, packet[0], .003f);
        assertEquals(y / 800, packet[1], .003f);
    }

    @Test public void tapClicksUnderTheFingerAndTheSecondTapStaysPut() {
        touch(ACTION_DOWN, 100, 200);
        touch(ACTION_UP, 101, 201);
        assertEquals("012", flags());
        for (float[] packet : packets) at(packet, 100, 200);
        wait(100);
        packets.clear();
        touch(ACTION_DOWN, 103, 201);
        touch(ACTION_UP, 103, 201);
        assertEquals("012", flags());
        for (float[] packet : packets) at(packet, 100, 200); // Mac 要两次在同一处才算双击。
    }
    @Test public void contentFollowsTheFingerFromWhereItLanded() {
        touch(ACTION_DOWN, 100, 600);
        touch(ACTION_MOVE, 100, 580);
        for (int y = 570; y >= 480; y -= 10) touch(ACTION_MOVE, 105, y);
        assertEquals(0, packets.get(0)[2], 0);
        float units = 0;
        for (float[] packet : packets) {
            at(packet, 100, 600);
            if (packet[2] != 0) assertEquals(7, packet[2], 0);
            units += packet[3];
        }
        // 100 dp 对应 125 个 Mac 逻辑像素，一个像素两个单位；向上滑为负。
        assertEquals(-250, units, 2);
        touch(ACTION_CANCEL, 105, 480);
        int count = packets.size();
        wait(500);
        assertEquals(count, packets.size());
    }
    @Test public void sidewaysContentFollowsTheFingerAndTheFlickGoesOn() {
        touch(ACTION_DOWN, 300, 300);
        for (int x = 280; x >= 100; x -= 20) { wait(10); touch(ACTION_MOVE, x, 300); }
        float units = 0;
        for (float[] packet : packets) {
            if (packet[2] != 0) assertEquals(8, packet[2], 0);
            units += packet[3];
        }
        // Mac 的横向滚动以内容右移为正，向左滑为负。180 dp 对应 225 个逻辑像素。
        assertEquals(-450, units, 2);
        touch(ACTION_UP, 100, 300);
        packets.clear();
        wait(100);
        assertTrue(packets.size() > 3);
        for (float[] packet : packets) assertTrue(packet[2] == 8 && packet[3] < 0);
    }
    @Test public void aFlickKeepsScrollingThereUntilTheNextTouch() {
        touch(ACTION_DOWN, 100, 600);
        for (int y = 580; y >= 400; y -= 20) { wait(10); touch(ACTION_MOVE, 100, y); }
        touch(ACTION_UP, 100, 400);
        int count = packets.size();
        wait(100);
        assertTrue(packets.size() > count + 3);
        for (float[] packet : packets) at(packet, 100, 600);
        assertTrue(packets.get(packets.size() - 1)[3] < 0);
        touch(ACTION_DOWN, 300, 300);
        count = packets.size();
        wait(100);
        assertEquals(count, packets.size());
        touch(ACTION_CANCEL, 300, 300);
    }
    @Test public void holdingDragsAndHoldingStillRightClicks() {
        touch(ACTION_DOWN, 100, 200);
        wait(360);
        assertEquals("", flags());
        touch(ACTION_MOVE, 150, 200);
        touch(ACTION_MOVE, 200, 200);
        touch(ACTION_UP, 200, 200);
        assertEquals("01002", flags());
        at(packets.get(1), 100, 200);
        at(packets.get(4), 200, 200);
        wait(1000);
        packets.clear();
        touch(ACTION_DOWN, 100, 200);
        wait(360);
        touch(ACTION_MOVE, 102, 200);
        touch(ACTION_UP, 102, 200);
        assertEquals("034", flags());
    }
    @Test public void aSecondFingerTakesOverWithoutClicking() {
        touch(ACTION_DOWN, 100, 200);
        touch(ACTION_POINTER_DOWN | (1 << ACTION_POINTER_INDEX_SHIFT), 100, 200, 300, 200);
        wait(400);
        touch(ACTION_MOVE, 50, 200, 350, 200);
        touch(ACTION_POINTER_UP | (1 << ACTION_POINTER_INDEX_SHIFT), 50, 200, 350, 200);
        touch(ACTION_UP, 50, 200);
        assertEquals("", flags());
    }
    @Test public void twoFingersMoveTheContentsTheSameWay() {
        video.setPhoneScreen(false);
        for (boolean host : new boolean[]{true, false}) {
            mac = host;
            packets.clear();
            // Mac 以内容右移为正，Windows 相反。
            assertEquals(7, twoFingers(0, -10, -1), 0);
            assertEquals(8, twoFingers(-10, 0, host ? -1 : 1), 0);
        }
    }
    /** 双指同向滑动后松手，滚动和惯性都要是这个符号。返回滚动的轴。 */
    private float twoFingers(int dx, int dy, int sign) {
        packets.clear();
        touch(ACTION_DOWN, 200, 400);
        touch(ACTION_POINTER_DOWN | (1 << ACTION_POINTER_INDEX_SHIFT), 200, 400, 280, 400);
        for (int i = 1; i <= 12; i++) { wait(10); touch(ACTION_MOVE, 200 + dx * i, 400 + dy * i, 280 + dx * i, 400 + dy * i); }
        touch(ACTION_POINTER_UP | (1 << ACTION_POINTER_INDEX_SHIFT), 200 + dx * 12, 400 + dy * 12, 280 + dx * 12, 400 + dy * 12);
        touch(ACTION_UP, 200 + dx * 12, 400 + dy * 12);
        wait(100);
        float axis = 0;
        for (float[] packet : packets) if (packet[3] != 0) { axis = packet[2]; assertTrue(packet[3] * sign > 0); }
        touch(ACTION_DOWN, 200, 400);
        touch(ACTION_CANCEL, 200, 400);
        return axis;
    }
    @Test public void switchingOffReleasesTheButtonAndRestoresTheOldGestures() {
        touch(ACTION_DOWN, 100, 200);
        wait(360);
        touch(ACTION_MOVE, 150, 200);
        assertEquals("010", flags());
        video.setPhoneScreen(false);
        assertEquals("0102", flags());
        touch(ACTION_MOVE, 180, 200);
        touch(ACTION_UP, 180, 200);
        assertEquals("0102", flags());
        packets.clear();
        touch(ACTION_DOWN, 300, 600); // 相对鼠标：点在哪里都点当前光标处。
        touch(ACTION_UP, 300, 600);
        assertTrue(flags().endsWith("12"));
        at(packets.get(packets.size() - 1), 150, 200);
    }
    @Test public void aVirtualButtonKeepsItsDragAndViewOnlySendsNothing() {
        video.mouseInput.virtualButton(true, true);
        packets.clear();
        touch(ACTION_DOWN, 100, 200);
        touch(ACTION_MOVE, 150, 200);
        touch(ACTION_MOVE, 160, 200);
        touch(ACTION_UP, 160, 200);
        assertFalse(packets.isEmpty());
        for (float[] packet : packets) assertEquals(0, packet[2], 0); // 只移动，不滚动。
        video.mouseInput.virtualButton(true, false);
        packets.clear();
        viewOnly = true;
        touch(ACTION_DOWN, 100, 200);
        touch(ACTION_UP, 100, 200);
        assertEquals("", flags());
    }
}

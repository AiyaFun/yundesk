package cn.crossdesk.mobile;

import android.app.Activity;
import android.os.Looper;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.TextView;

import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

import java.lang.reflect.Proxy;
import java.time.Duration;
import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;

/** Select text on the remote desktop with a finger, then copy it with the button next to it. */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, qualifiers = "w640dp-h480dp-land", application = android.app.Application.class)
public class TextCopyButtonTest {
    private final List<Integer> shortcuts = new ArrayList<>(), flags = new ArrayList<>();
    private RemoteVideoView video;
    private SessionControls controls;
    private FrameLayout screen;
    private MobileUi ui;
    private long downTime;

    @Before public void setUp() {
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        ui = new MobileUi(activity);
        SessionControls.Actions actions = (SessionControls.Actions) Proxy.newProxyInstance(
                SessionControls.Actions.class.getClassLoader(), new Class<?>[]{SessionControls.Actions.class},
                (proxy, method, args) -> {
                    if (method.getName().equals("shortcut")) shortcuts.add((Integer) args[0]);
                    Class<?> type = method.getReturnType();
                    return type == boolean.class ? (Object) false : type == int.class ? (Object) 0 : null;
                });
        controls = new SessionControls(activity, ui, ignored -> {}, actions);
        video = new RemoteVideoView(activity, new RemoteVideoView.Session() {
            @Override public boolean supportsNativeTouch() { return false; }
            @Override public boolean supportsRelativeMouse() { return false; }
            @Override public RemoteMouseInput.WheelBackend wheelBackend() { return RemoteMouseInput.WheelBackend.DEFAULT; }
            @Override public void pointer(float x, float y, int flag, int wheel) { flags.add(flag); }
            @Override public void surface(Surface surface) {}
            @Override public void touch(float[] points) {}
        });
        controls.attachTextSelection(video);
        screen = new FrameLayout(activity);
        screen.addView(video, new FrameLayout.LayoutParams(-1, -1));
        screen.addView(controls, new FrameLayout.LayoutParams(-1, -1));
        // The connection overlay leaves with the first frame.
        for (int i = 0; i < controls.getChildCount(); i++)
            if (controls.getChildAt(i) instanceof ConnectOverlay overlay) overlay.setVisibility(View.GONE);
        activity.setContentView(screen);
        video.videoSize(1280, 720);
        layout();
    }

    private void layout() {
        shadowOf(Looper.getMainLooper()).idle();
        assertTrue(screen.getWidth() > 0 && !screen.isLayoutRequested());
    }
    private void touch(int action, float x, float y) {
        if (action == MotionEvent.ACTION_DOWN) downTime = SystemClock.uptimeMillis();
        MotionEvent event = MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), action, ui.dp(x), ui.dp(y), 0);
        screen.dispatchTouchEvent(event);
        event.recycle();
    }
    private void drag(int end) {
        touch(MotionEvent.ACTION_DOWN, 200, 200);
        touch(MotionEvent.ACTION_MOVE, 260, 200);
        touch(MotionEvent.ACTION_MOVE, 330, 200);
        assertTrue(video.selectingText()); // The keyboard has to wait.
        assertNull(button(controls));
        touch(end, 330, 200);
        layout();
    }
    private static TextView button(View view) {
        if (view instanceof TextView text && view.getParent() instanceof SessionControls
                && view.getVisibility() == View.VISIBLE && text.getText().toString().equals(L10n.tr("复制"))) return text;
        if (view instanceof ViewGroup group) {
            for (int i = 0; i < group.getChildCount(); i++) {
                TextView found = button(group.getChildAt(i));
                if (found != null) return found;
            }
        }
        return null;
    }

    @Test public void selectedTextIsCopiedWithOneTapNextToIt() {
        video.setCursor(RemoteTextSelection.TEXT_CURSOR, null);
        drag(MotionEvent.ACTION_UP);
        TextView copy = button(controls);
        assertNotNull(copy);
        assertEquals(ui.dp(330), copy.getX() + copy.getWidth() / 2f, ui.dp(2));
        float bottom = copy.getY() + copy.getHeight();
        assertTrue(bottom <= ui.dp(180) && bottom >= ui.dp(150));
        int sent = flags.size();
        float x = (copy.getX() + copy.getWidth() / 2f) / ui.dp(1), y = (copy.getY() + copy.getHeight() / 2f) / ui.dp(1);
        touch(MotionEvent.ACTION_DOWN, x, y);
        touch(MotionEvent.ACTION_UP, x, y);
        layout();
        assertEquals(List.of((int) 'C'), shortcuts);
        assertEquals(sent, flags.size()); // The tap must not reach the desktop and drop the selection.
        assertNull(button(controls));
    }
    @Test public void otherDragsAndCancelledDragsOfferNothing() {
        drag(MotionEvent.ACTION_UP);
        assertNull(button(controls));
        video.setCursor(RemoteTextSelection.TEXT_CURSOR, null);
        drag(MotionEvent.ACTION_CANCEL);
        assertNull(button(controls));
        assertFalse(video.selectingText());
    }
    @Test public void selectModeWorksInTouchpadMode() {
        video.setRelative(true);
        video.setSelectDragMode(true);
        drag(MotionEvent.ACTION_UP);
        assertNotNull(button(controls));
        assertFalse(video.selectDragMode());
    }
    @Test public void buttonLeavesByItselfAndWithTheNextTap() {
        video.setCursor(RemoteTextSelection.TEXT_CURSOR, null);
        drag(MotionEvent.ACTION_UP);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(9));
        assertNull(button(controls));
        drag(MotionEvent.ACTION_UP);
        assertNotNull(button(controls));
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(1));
        touch(MotionEvent.ACTION_DOWN, 100, 300);
        touch(MotionEvent.ACTION_UP, 100, 300);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(1));
        assertNull(button(controls));
    }
}

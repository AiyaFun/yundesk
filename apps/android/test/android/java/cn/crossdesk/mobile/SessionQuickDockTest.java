package cn.crossdesk.mobile;

import android.content.Context;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.concurrent.atomic.AtomicInteger;

import static org.junit.Assert.*;

@RunWith(AndroidJUnit4.class)
public class SessionQuickDockTest {
    @Test public void dragStaysInBoundsAndRetainsPositionThroughCollapseAndRotation() {
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
            MobileUi ui = new MobileUi(context);
            SessionControls.Actions actions = (SessionControls.Actions) Proxy.newProxyInstance(
                    SessionControls.Actions.class.getClassLoader(), new Class<?>[]{SessionControls.Actions.class},
                    (proxy, method, args) -> switch (method.getName()) {
                        case "orientationAvailable" -> true;
                        case "orientationMode" -> 0;
                        case "remotePortrait" -> false;
                        default -> throw new AssertionError(method.getName());
                    });
            SessionControls controls = new SessionControls(context, ui, ignored -> {}, actions);
            AtomicInteger desktopTouches = new AtomicInteger();
            View desktop = new View(context);
            desktop.setOnTouchListener((view, event) -> {
                desktopTouches.incrementAndGet();
                return true;
            });
            FrameLayout screen = new FrameLayout(context);
            screen.addView(desktop, new FrameLayout.LayoutParams(-1, -1));
            screen.addView(controls, new FrameLayout.LayoutParams(-1, -1));
            layout(screen, ui.dp(320), ui.dp(640));

            View handle = findHandle(controls, context);
            assertNotNull(handle);
            LinearLayout dock = (LinearLayout) handle.getParent();
            HorizontalScrollView buttons = (HorizontalScrollView) dock.getChildAt(1);
            assertTrue(buttons.canScrollHorizontally(1));
            assertEquals(ui.dp(630), dock.getY() + dock.getHeight(), 1);

            float downX = dock.getX() + handle.getLeft() + handle.getWidth() / 2f;
            float downY = dock.getY() + handle.getTop() + handle.getHeight() / 2f;
            long time = SystemClock.uptimeMillis();
            dispatch(screen, time, MotionEvent.ACTION_DOWN, downX, downY);
            dispatch(screen, time, MotionEvent.ACTION_MOVE, downX - ui.dp(100), downY - ui.dp(900));
            dispatch(screen, time, MotionEvent.ACTION_UP, downX - ui.dp(100), downY - ui.dp(900));
            assertEquals(ui.dp(8), dock.getX(), 1);
            assertEquals(ui.dp(10), dock.getY(), 1);
            assertEquals(0, desktopTouches.get());

            layout(screen, ui.dp(640), ui.dp(320));
            assertEquals(ui.dp(8), dock.getX(), 1);
            assertEquals(ui.dp(10), dock.getY(), 1);

            TextView collapse = (TextView) dock.getChildAt(dock.getChildCount() - 1);
            assertTrue(collapse.performClick());
            layout(screen, ui.dp(320), ui.dp(640));
            View collapsedHandle = findHandle(controls, context);
            assertNotSame(handle, collapsedHandle);
            LinearLayout collapsedDock = (LinearLayout) collapsedHandle.getParent();
            assertEquals(ui.dp(8), collapsedDock.getX(), 1);
            assertEquals(ui.dp(10), collapsedDock.getY(), 1);

            long desktopTime = SystemClock.uptimeMillis();
            dispatch(screen, desktopTime, MotionEvent.ACTION_DOWN, ui.dp(160), ui.dp(180));
            dispatch(screen, desktopTime, MotionEvent.ACTION_UP, ui.dp(160), ui.dp(180));
            assertEquals(2, desktopTouches.get());
        });
    }

    private static View findHandle(SessionControls controls, Context context) {
        ArrayList<View> matches = new ArrayList<>();
        controls.findViewsWithText(matches, context.getString(R.string.move_quick_dock),
                View.FIND_VIEWS_WITH_CONTENT_DESCRIPTION);
        assertEquals(1, matches.size());
        return matches.get(0);
    }

    private static void layout(View view, int width, int height) {
        view.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.EXACTLY));
        view.layout(0, 0, width, height);
    }

    private static void dispatch(View view, long time, int action, float x, float y) {
        MotionEvent event = MotionEvent.obtain(time, SystemClock.uptimeMillis(), action, x, y, 0);
        try {
            assertTrue(view.dispatchTouchEvent(event));
        } finally {
            event.recycle();
        }
    }
}

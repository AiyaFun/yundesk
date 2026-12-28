package cn.crossdesk.mobile;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.Switch;
import android.widget.TextView;

import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;

import java.io.File;
import java.lang.reflect.Proxy;
import java.time.Duration;
import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;
import static org.robolectric.Shadows.shadowOf;

/** 手机屏接到连接和会话界面之后的样子。 */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, qualifiers = "w400dp-h800dp-port", application = android.app.Application.class)
public class PhoneSessionTest {
    private final List<JSONObject> sent = new ArrayList<>();
    private final List<Boolean> changes = new ArrayList<>();

    private PhoneSession create() {
        SharedPreferences preferences = RuntimeEnvironment.getApplication().getSharedPreferences("phone", Context.MODE_PRIVATE);
        PhoneSession phone = new PhoneSession(new Handler(Looper.getMainLooper()), preferences, "mac", sent::add);
        phone.changed = changes::add;
        return phone;
    }
    private static void idle(int ms) { shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(ms)); }
    private static JSONObject status(long id, String state) throws Exception {
        return new JSONObject().put("type", "yundesk_phone_screen_status").put("request_id", id).put("state", state);
    }

    @Test public void anUnsupportedHostChangesNothing() throws Exception {
        PhoneSession phone = create();
        phone.configure(0, true, false);
        phone.measure(400, 800);
        phone.receive(new JSONObject().put("type", "yundesk_phone_screen_status"));
        phone.toggle();
        idle(60000);
        assertTrue(sent.isEmpty());
        assertFalse(phone.available() || changes.contains(true));
    }
    @Test public void timersDebounceTimeOutAndEndWithTheConnection() throws Exception {
        PhoneSession phone = create();
        phone.configure(1, true, false);
        phone.measure(400, 800);
        assertEquals(1, sent.size());
        phone.receive(status(1, "on"));
        assertTrue(phone.usable());
        assertEquals(1, changes.stream().filter(value -> value).count());
        phone.measure(800, 400);
        idle(200);
        phone.measure(790, 400);
        idle(200);
        assertEquals(1, sent.size());
        idle(150);
        assertEquals(790, sent.get(1).getInt("width"));
        idle(15000);
        assertEquals("TIMEOUT", phone.failure());
        assertFalse(sent.get(2).getBoolean("enabled"));
        phone.toggle();
        assertTrue(sent.get(3).getBoolean("enabled"));
        phone.close();
        idle(20000);
        assertEquals(4, sent.size());
    }
    @Test public void theChoiceIsRememberedForTheDevice() {
        PhoneSession phone = create();
        phone.configure(1, true, false);
        phone.measure(400, 800);
        phone.toggle();
        phone.close();
        sent.clear();
        PhoneSession next = create();
        next.configure(1, true, false);
        next.measure(400, 800);
        assertTrue(sent.isEmpty());
        assertTrue(next.available() && !next.enabled());
    }

    private static View find(View view, String text) {
        if (view.getVisibility() != View.VISIBLE) return null;
        if (view instanceof TextView label && text.contentEquals(label.getText())) return view;
        if (text.contentEquals(view.getContentDescription() == null ? "" : view.getContentDescription())) return view;
        if (view instanceof ViewGroup group) for (int i = 0; i < group.getChildCount(); i++) {
            View found = find(group.getChildAt(i), text);
            if (found != null) return found;
        }
        return null;
    }
    @Test public void sessionControlsFollowThePhoneScreen() throws Exception {
        String host = System.getProperty("yundesk.host");
        // NativeSession 加载原生库，本机版由 test/build_host.py 编译。
        assumeTrue(host != null && new File(host, System.mapLibraryName("crossdesk_android")).isFile());
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        MobileUi ui = new MobileUi(activity);
        NativeSession.Listener listener = (NativeSession.Listener) Proxy.newProxyInstance(getClass().getClassLoader(),
                new Class<?>[]{NativeSession.Listener.class}, (proxy, method, args) -> null);
        NativeSession session = new NativeSession(activity, "host", 1, "mac", "", listener);
        RemoteVideoView video = new RemoteVideoView(activity, session);
        var connected = NativeSession.class.getDeclaredField("connected");
        connected.setAccessible(true);
        connected.set(session, true);
        SessionControls.Actions actions = (SessionControls.Actions) Proxy.newProxyInstance(getClass().getClassLoader(),
                new Class<?>[]{SessionControls.Actions.class}, (proxy, method, args) -> {
                    Class<?> type = method.getReturnType();
                    return type == boolean.class ? (Object) false : type == int.class ? (Object) 0 : null;
                });
        SessionControls controls = new SessionControls(activity, ui, ignored -> {}, actions);
        controls.attachGamePad(session, video, activity.getSharedPreferences("s", Context.MODE_PRIVATE));
        controls.setVirtualMouseVisible(false);
        session.phone.changed = turnedOn -> controls.phoneChanged();
        activity.setContentView(controls, new FrameLayout.LayoutParams(-1, -1));
        idle(100);
        assertNull(find(controls, "App"));
        assertNotNull(find(controls, "竖屏"));

        session.phone.configure(1, true, false);
        session.phone.measure(400, 800);
        find(controls, "更多").performClick();
        idle(500);
        Switch toggle = (Switch) find(controls, "手机屏");
        assertTrue(toggle.isChecked());
        session.phone.receive(status(1, "on"));
        idle(500);
        assertNull(find(controls, "竖屏")); // 菜单里也没有。
        find(controls, "关闭控制栏").performClick(); // 菜单开着时快捷栏本来就不显示。
        idle(500);
        View apps = find(controls, "App");
        assertNotNull(apps);
        assertTrue(apps.getHeight() >= ui.dp(48));
        assertNull(find(controls, "竖屏"));

        apps.performClick();
        idle(50);
        assertTrue(session.phone.apps.active());
        session.setViewOnly(true); // 只看模式没有入口，面板也要收起。
        idle(50);
        assertFalse(session.phone.apps.active());
        assertNull(find(controls, "App"));
        session.setViewOnly(false);
        idle(50);
        assertNotNull(find(controls, "App"));

        session.phone.receive(status(0, "off").put("reason", "privacy"));
        idle(50);
        assertNull(find(controls, "App"));
        assertNotNull(find(controls, "竖屏"));
        find(controls, "更多").performClick();
        idle(500);
        assertFalse(((Switch) find(controls, "手机屏")).isChecked());
        assertNotNull(find(controls, "请先关闭隐私屏，再开启手机屏"));
        ((Switch) find(controls, "手机屏")).setChecked(true);
        idle(500);
        assertTrue(session.phone.enabled());
        assertNull(find(controls, "请先关闭隐私屏，再开启手机屏"));
        session.close();
    }
}

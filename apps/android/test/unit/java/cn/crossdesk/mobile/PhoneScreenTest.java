package cn.crossdesk.mobile;

import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

import java.util.ArrayList;
import java.util.Base64;
import java.util.List;
import java.util.Map;

import static org.junit.Assert.*;

/** 手机屏的消息校验、开关和尺寸、App 列表。前五个用例和 apps/ios/tests/phone_screen_test.py 对应。 */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, application = android.app.Application.class)
public class PhoneScreenTest {
    private final PhoneScreenState screen = new PhoneScreenState();

    private JSONObject connect(int version, boolean viewOnly, boolean preferred) {
        return screen.configure(version, true, viewOnly, preferred, 0);
    }
    private void reply(long id, String state, String reason) throws Exception {
        PhoneMessages.Status status = PhoneMessages.status(new JSONObject()
                .put("type", "yundesk_phone_screen_status").put("request_id", id).put("state", state).put("reason", reason));
        assertNotNull(status);
        screen.receive(status, 1000);
    }

    @Test public void capabilityAndReconnect() throws Exception {
        assertNull(screen.measure(393, 790, 0));
        assertNull(connect(0, false, true));
        assertFalse(screen.available());
        reply(0, "on", "");
        assertFalse(screen.on());
        assertNull(connect(2, true, true));
        assertFalse(screen.available());
        assertNull(connect(1, false, false));
        assertFalse(screen.enabled());
        assertNull(screen.measure(393, 790, 0));
        JSONObject start = screen.toggle(true, 0);
        assertEquals("{\"type\":\"yundesk_phone_screen\",\"request_id\":1,\"enabled\":true,\"width\":393,\"height\":790,\"tablet\":false}",
                start.toString());
        assertNull(connect(1, false, true));
        JSONObject stop = screen.toggle(false, 2000);
        assertEquals("{\"type\":\"yundesk_phone_screen\",\"request_id\":2,\"enabled\":false}", stop.toString());
        reply(1, "on", "");
        assertFalse(screen.on());
        screen.reset();
        assertFalse(screen.available());
        assertEquals(PhoneScreenState.NONE, screen.deadline());
        assertNull(connect(1, false, true));
        assertEquals(3, screen.measure(393, 790, 3000).getLong("request_id"));
    }

    @Test public void resizeAndUnsolicitedStatus() throws Exception {
        assertNull(connect(1, false, true));
        assertNotNull(screen.measure(393, 790, 0));
        reply(1, "on", "");
        assertTrue(screen.on());
        assertEquals(PhoneScreenState.NONE, screen.deadline());
        assertNull(screen.measure(394.9f, 790, 1000));
        assertEquals(PhoneScreenState.NONE, screen.deadline());
        assertNull(screen.measure(395, 790, 2000));
        assertEquals(2300, screen.deadline());
        assertNull(screen.measure(900, 600, 2200));
        assertNull(screen.advance(2490));
        JSONObject resize = screen.advance(2510);
        assertTrue(resize.getBoolean("tablet"));
        assertEquals(2, resize.getLong("request_id"));
        reply(0, "off", "privacy"); // 上一次的屏没了，新请求还在路上。
        assertFalse(screen.on());
        assertEquals(17510, screen.deadline());
        reply(2, "on", "");
        assertTrue(screen.on());
        assertEquals(PhoneScreenState.NONE, screen.deadline());
        reply(0, "off", "privacy");
        assertFalse(screen.on() || screen.enabled());
        assertEquals("privacy", screen.failure());
        assertEquals(PhoneScreenState.NONE, screen.deadline());
    }

    @Test public void timeoutAndStaleReply() throws Exception {
        connect(1, false, true);
        screen.measure(393, 790, 0);
        reply(1, "starting", "");
        reply(2, "on", "");
        assertFalse(screen.on());
        assertEquals(15000, screen.deadline());
        JSONObject cancel = screen.advance(15000);
        assertFalse(cancel.getBoolean("enabled"));
        assertEquals(2, cancel.getLong("request_id"));
        assertEquals(PhoneScreenState.NONE, screen.deadline());
        assertNull(screen.advance(40000));
        reply(1, "on", "");
        assertFalse(screen.on());
        assertEquals("TIMEOUT", screen.failure());
        reply(0, "on", "");
        assertTrue(screen.on());
        screen.reset();
        reply(0, "on", "");
        assertFalse(screen.on());
    }

    @Test public void screenMessage() throws Exception {
        String good = "{\"type\":\"yundesk_phone_screen_status\",\"request_id\":4294967295,\"state\":\"on\",\"width\":540,\"height\":1086}";
        assertEquals(4294967295L, PhoneMessages.status(new JSONObject(good)).id);
        for (String bad : new String[]{"true", "-1", "1.5", "4294967296", "null", "\"7\""})
            assertNull(bad, PhoneMessages.status(new JSONObject(good.replace("4294967295", bad))));
        for (Map.Entry<String, Object> bad : Map.<String, Object>of("state", "invalid", "reason", "privacy",
                "width", -1, "height", true).entrySet())
            assertNull(bad.getKey(), PhoneMessages.status(new JSONObject(good).put(bad.getKey(), bad.getValue())));
        assertNull(PhoneMessages.status(new JSONObject()));
    }

    @Test public void appsMessage() throws Exception {
        String text = "{\"type\":\"yundesk_apps_status\",\"op\":\"list\",\"request_id\":1,\"ok\":true,\"apps\":[{\"app_id\":\"opaque@1\","
                + "\"name\":\"Test\",\"windows\":[{\"window_id\":\"a/b\",\"placed\":true,\"zoom\":true}]}]}";
        String large = text.replace("Test", "x".repeat(47000));
        PhoneMessages.Window window = PhoneMessages.apps(new JSONObject(large)).apps.get(0).windows().get(0);
        assertTrue(window.zoom() && window.placed() && !window.minimized());
        assertEquals("a/b", window.id());
        for (Map.Entry<String, Object> bad : Map.of("ok", 1, "truncated", JSONObject.NULL, "apps", new JSONArray("[true]"),
                "op", "other", "icon", "AA==", "request_id", 0, "error", false).entrySet())
            assertNull(bad.getKey(), PhoneMessages.apps(new JSONObject(large).put(bad.getKey(), bad.getValue())));
        for (String[] bad : new String[][]{{"\"a/b\"", "7"}, {"true", "1"}, {"opaque@1", ""}, {"\"zoom\":true", "\"zoom\":null"}})
            assertNull(bad[1], PhoneMessages.apps(new JSONObject(text.replace(bad[0], bad[1]))));
        assertNull(PhoneMessages.apps(new JSONObject(text.replace("\"list\"", "\"icon\"")).put("app_id", "a"))); // 图标回复必须带图标。
    }

    // ---- App 列表 ----
    private long now = 1000, lastId;
    private final List<JSONObject> sent = new ArrayList<>();
    private final RemoteApps apps = new RemoteApps((op, fields) -> {
        try { sent.add(new JSONObject(fields.toString()).put("op", op.name()).put("id", ++lastId)); }
        catch (Exception impossible) { throw new AssertionError(impossible); }
        return lastId;
    }, () -> now);

    private JSONObject last(String op) {
        for (int i = sent.size() - 1; i >= 0; i--) if (op.equals(sent.get(i).optString("op"))) return sent.get(i);
        throw new AssertionError(op);
    }
    private void answer(String op, String extra) throws Exception {
        PhoneMessages.Apps reply = PhoneMessages.apps(new JSONObject("{\"type\":\"yundesk_apps_status\",\"op\":\"" + op
                + "\",\"request_id\":" + last(op).getLong("id") + "," + extra + "}"));
        assertNotNull(reply);
        apps.receive(reply);
    }
    private static final String TWO = "\"ok\":true,\"apps\":[{\"app_id\":\"a\",\"name\":\"A\"},{\"app_id\":\"b\",\"name\":\"B\"}]";

    @Test public void listRefreshesEveryThreeSecondsWhileThePanelIsOpen() throws Exception {
        apps.start();
        assertEquals(1, sent.size());
        answer("list", TWO);
        assertEquals(2, apps.running().size());
        now += 2900;
        apps.tick();
        assertEquals(1, sent.size());
        now += 100;
        apps.tick();
        assertEquals(2, sent.size());
        apps.stop();
        answer("list", "\"ok\":true"); // 关掉以后到的回复不算。
        assertEquals(2, apps.running().size());
        now += 60000;
        apps.tick();
        assertEquals(2, sent.size());
    }

    @Test public void openingWaitsForTheWindowAndReportsWhyItFailed() throws Exception {
        apps.start();
        apps.open("a", "7");
        assertEquals("7", last("open").getString("window_id"));
        assertTrue(apps.busy());
        int count = sent.size();
        apps.open("b", null); // 一次只做一件事。
        assertEquals(count, sent.size());
        answer("open", "\"ok\":false,\"error\":\"ACCESSIBILITY_PERMISSION_REQUIRED\"");
        assertFalse(apps.busy() || apps.finished());
        assertEquals("请在 Mac 的系统设置里给 YunDesk 打开辅助功能权限", apps.error());
        answer("list", TWO); // 定时刷新成功不能把原因冲掉。
        assertFalse(apps.error().isEmpty());
        apps.open("a", null);
        assertFalse(last("open").has("window_id"));
        now += 15000;
        apps.tick();
        assertFalse(apps.busy());
        assertEquals("操作超时，请检查连接后重试", apps.error());
        apps.newWindow("a");
        assertEquals("", apps.error());
        answer("new_window", "\"ok\":true");
        assertTrue(apps.finished());
    }

    @Test public void forceQuitIsOfferedOnlyWhenTheAppStaysOpen() throws Exception {
        apps.start();
        answer("list", TWO);
        apps.quit("a", false);
        assertFalse(last("quit").has("force"));
        answer("quit", "\"ok\":true");
        now += 9000;
        apps.tick();
        assertFalse(apps.forceable("a"));
        now += 1000;
        apps.tick();
        assertTrue(apps.forceable("a"));
        assertFalse(apps.forceable("b"));
        apps.quit("a", true);
        assertTrue(last("quit").getBoolean("force"));
        answer("quit", "\"ok\":true");
        answer("list", "\"ok\":true,\"apps\":[{\"app_id\":\"b\"}]");
        assertFalse(apps.forceable("a"));
    }

    @Test public void iconsLoadFourAtATimeAndStayCached() throws Exception {
        apps.start();
        for (int i = 0; i < 6; i++) { apps.wantIcon("app" + i); apps.wantIcon("app" + i); }
        assertEquals(4, sent.stream().filter(m -> m.optString("op").equals("icon")).count());
        android.graphics.Bitmap image = android.graphics.Bitmap.createBitmap(64, 64, android.graphics.Bitmap.Config.ARGB_8888);
        java.io.ByteArrayOutputStream png = new java.io.ByteArrayOutputStream();
        image.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, png);
        String data = Base64.getEncoder().encodeToString(png.toByteArray());
        answer("icon", "\"ok\":true,\"app_id\":\"other\",\"icon\":\"" + data + "\""); // 不是要的那个。
        assertNull(apps.icon("app3"));
        answer("icon", "\"ok\":true,\"app_id\":\"app3\",\"icon\":\"" + data + "\"");
        assertNotNull(apps.icon("app3"));
        assertEquals(5, sent.stream().filter(m -> m.optString("op").equals("icon")).count());
        apps.stop();
        apps.start();
        int count = sent.size();
        apps.wantIcon("app3");
        assertEquals(count, sent.size());
        apps.reset();
        assertNull(apps.icon("app3"));
    }
}

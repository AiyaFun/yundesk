package cn.crossdesk.mobile;

import android.content.SharedPreferences;
import android.os.Handler;
import android.os.SystemClock;
import org.json.JSONException;
import org.json.JSONObject;
import java.util.function.Consumer;

/** 把手机屏的状态接到一次连接上。只在主线程用；跟着 NativeSession 走，界面重建时不丢。 */
final class PhoneSession {
    final RemoteApps apps = new RemoteApps(this::sendApps, SystemClock::elapsedRealtime);
    /** 参数为 true 表示手机屏刚打开。 */
    Consumer<Boolean> changed = turnedOn -> {};
    private final PhoneScreenState screen = new PhoneScreenState();
    private final Handler handler;
    private final SharedPreferences preferences;
    private final String key;
    private final Consumer<JSONObject> send;
    private final Runnable deadline = () -> apply(screen.advance(SystemClock.elapsedRealtime()), true);

    PhoneSession(Handler handler, SharedPreferences preferences, String key, Consumer<JSONObject> send) {
        this.handler = handler;
        this.preferences = preferences;
        this.key = key;
        this.send = send;
    }
    boolean available() { return screen.available(); }
    boolean on() { return screen.on(); }
    boolean usable() { return screen.available() && screen.on(); }
    boolean enabled() { return screen.enabled(); }
    String failure() { return screen.failure(); }

    void configure(int version, boolean connected, boolean viewOnly) {
        if (version <= 0 && screen.version() <= 0) return; // 对方不支持，什么都不变。
        apply(screen.configure(version, connected, viewOnly, preferences.getBoolean(key, true),
                SystemClock.elapsedRealtime()), true);
    }
    void configure(boolean connected, boolean viewOnly) { configure(screen.version(), connected, viewOnly); }

    void toggle() {
        if (!screen.available()) return;
        boolean value = !screen.enabled();
        preferences.edit().putBoolean(key, value).apply();
        apply(screen.toggle(value, SystemClock.elapsedRealtime()), true);
    }
    /** 单位 dp。尺寸本身不影响界面，所以不通知，也就不会和 changed 互相调用。 */
    void measure(float width, float height) {
        if (screen.available()) apply(screen.measure(width, height, SystemClock.elapsedRealtime()), false);
    }
    static boolean handles(JSONObject message) {
        Object type = message.opt("type");
        return "yundesk_phone_screen_status".equals(type) || "yundesk_apps_status".equals(type);
    }
    void receive(JSONObject message) {
        PhoneMessages.Status status = PhoneMessages.status(message);
        if (status != null) {
            boolean wasOn = screen.on();
            screen.receive(status, SystemClock.elapsedRealtime());
            schedule();
            stopUnusableApps();
            changed.accept(!wasOn && screen.on());
        } else if (usable()) {
            PhoneMessages.Apps reply = PhoneMessages.apps(message);
            if (reply != null) apps.receive(reply);
        }
    }
    void close() {
        handler.removeCallbacks(deadline);
        screen.reset();
        apps.reset();
    }

    private long sendApps(PhoneMessages.Op op, JSONObject message) {
        if (!usable()) return 0;
        long id = screen.nextId();
        try { message.put("type", "yundesk_apps").put("request_id", id).put("op", op.name()); }
        catch (JSONException impossible) { return 0; }
        send.accept(message);
        return id;
    }
    private void apply(JSONObject request, boolean notify) {
        if (request != null) send.accept(request);
        schedule();
        stopUnusableApps();
        if (notify) changed.accept(false);
    }
    private void stopUnusableApps() { if (!usable()) apps.stop(); }
    private void schedule() {
        handler.removeCallbacks(deadline);
        long at = screen.deadline();
        if (at != PhoneScreenState.NONE) handler.postDelayed(deadline, Math.max(0, at - SystemClock.elapsedRealtime()));
    }
}

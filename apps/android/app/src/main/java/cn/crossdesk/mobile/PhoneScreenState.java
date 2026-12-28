package cn.crossdesk.mobile;

import org.json.JSONException;
import org.json.JSONObject;

/** 一次连接里手机屏的开关、尺寸和请求。纯逻辑：时间由外面传入，要发的消息作为返回值交出去。 */
final class PhoneScreenState {
    static final long NONE = Long.MAX_VALUE;
    private static final long TIMEOUT_MS = 15000, RESIZE_MS = 300;
    private int version;
    private boolean connected, viewOnly, on, enabled;
    private String failure = "";
    private float width, height, sentWidth, sentHeight; // 宽为 0 表示还没有。
    private long pending; // 0 表示没有在等的请求。
    private long timeout = NONE, resize = NONE, serial;

    int version() { return version; }
    boolean on() { return on; }
    boolean enabled() { return enabled; }
    String failure() { return failure; }
    boolean available() { return connected && version > 0 && !viewOnly; }
    long deadline() { return Math.min(resize, timeout); }

    long nextId() {
        serial = serial == PhoneMessages.MAX_ID ? 1 : serial + 1;
        return serial;
    }

    void reset() {
        version = 0;
        connected = false;
        width = height = 0;
        clear();
    }
    private void clear() {
        on = enabled = false;
        failure = "";
        sentWidth = sentHeight = 0;
        pending = 0;
        timeout = resize = NONE;
    }

    JSONObject configure(int version, boolean connected, boolean viewOnly, boolean preference, long now) {
        boolean wasAvailable = available();
        this.version = version;
        this.connected = connected;
        this.viewOnly = viewOnly;
        if (version <= 0 || !connected) { clear(); return null; }
        if (!available()) { resize = NONE; width = height = 0; return null; }
        if (wasAvailable) return null;
        enabled = preference;
        return update(now);
    }

    JSONObject toggle(boolean value, long now) {
        if (!available()) return null;
        enabled = value;
        sentWidth = sentHeight = 0;
        resize = NONE;
        failure = "";
        return request(now);
    }

    /** 画面区的尺寸，单位 dp。 */
    JSONObject measure(float newWidth, float newHeight, long now) {
        if (!Float.isFinite(newWidth) || !Float.isFinite(newHeight) || newWidth <= 0 || newHeight <= 0) return null;
        newWidth = Math.min(4000, Math.max(200, newWidth));
        newHeight = Math.min(4000, Math.max(200, newHeight));
        if (newWidth == width && newHeight == height) return null;
        width = newWidth;
        height = newHeight;
        return update(now);
    }

    private JSONObject update(long now) {
        if (!available() || !enabled || width == 0) return null;
        if (sentWidth == 0) return request(now);
        resize = Math.abs(width - sentWidth) >= 2 || Math.abs(height - sentHeight) >= 2 ? now + RESIZE_MS : NONE;
        return null;
    }

    private JSONObject request(long now) {
        if (enabled && width == 0) return null;
        pending = nextId();
        timeout = now + TIMEOUT_MS;
        JSONObject message = message(pending, enabled);
        if (enabled) {
            sentWidth = width;
            sentHeight = height;
            try {
                message.put("width", Math.round(width)).put("height", Math.round(height))
                        .put("tablet", Math.min(width, height) >= 600);
            } catch (JSONException impossible) { throw new IllegalStateException(impossible); }
        }
        return message;
    }
    private static JSONObject message(long id, boolean enabled) {
        try {
            return new JSONObject().put("type", "yundesk_phone_screen").put("request_id", id).put("enabled", enabled);
        } catch (JSONException impossible) { throw new IllegalStateException(impossible); }
    }

    JSONObject advance(long now) {
        if (now >= timeout) {
            clear();
            failure = "TIMEOUT";
            // Mac 可能晚一步才建好屏，告诉它撤掉，免得两边状态不一致。
            return available() ? message(nextId(), false) : null;
        }
        if (now >= resize) {
            resize = NONE;
            if (available() && enabled) return request(now);
        }
        return null;
    }

    void receive(PhoneMessages.Status status, long now) {
        if (!connected || version <= 0 || (status.id != 0 && status.id != pending)) return;
        switch (status.state) {
            case starting -> { if (timeout == NONE) timeout = now + TIMEOUT_MS; }
            case on -> {
                on = enabled = true;
                pending = 0;
                timeout = NONE;
                failure = "";
            }
            case off -> {
                // 对方主动发的 off 说的是上一次的屏；自己的请求还在路上就继续等。
                if (status.id == 0 && pending != 0) { on = false; return; }
                clear();
                failure = status.reason;
            }
        }
    }
}

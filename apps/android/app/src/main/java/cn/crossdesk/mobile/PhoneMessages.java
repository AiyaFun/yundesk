package cn.crossdesk.mobile;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/** 手机屏和 App 列表的回复，字段定义见 docs/phone-screen.md。类型或范围不对的整条丢弃。 */
final class PhoneMessages {
    static final long MAX_ID = 0xffffffffL;
    enum State { starting, on, off }
    enum Op { list, installed, icon, open, new_window, restore, close, quit, zoom }

    static final class Status {
        final long id;
        final State state;
        final String reason;
        private Status(long id, State state, String reason) { this.id = id; this.state = state; this.reason = reason; }
    }
    record Window(String id, String title, boolean minimized, boolean placed, boolean zoom) {}
    record App(String id, String name, List<Window> windows) {
        String label() { return name.isEmpty() ? id : name; }
    }
    static final class Apps {
        long id;
        Op op;
        boolean ok, truncated;
        String error, appId;
        List<App> apps;
        byte[] icon;
    }

    private static final Set<String> REASONS =
            new HashSet<>(Arrays.asList("", "unavailable", "privacy", "other_controller", "invalid"));
    // PNG 签名、IHDR 头和 64×64 的宽高。
    private static final byte[] ICON_HEADER = {(byte) 137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13,
            73, 72, 68, 82, 0, 0, 0, 64, 0, 0, 0, 64};

    /** 返回 null 表示不是合法的回复。 */
    static Status status(JSONObject json) {
        try {
            if (!"yundesk_phone_screen_status".equals(json.opt("type"))) return null;
            State state = State.valueOf(string(json, "state", true));
            long id = integer(json, "request_id");
            String reason = string(json, "reason", false);
            if (!REASONS.contains(reason) || (state != State.off && !reason.isEmpty())) return null;
            for (String key : new String[]{"width", "height"}) {
                if (json.opt(key) == null) continue;
                long value = integer(json, key);
                if (value > 65535 || (state == State.on && value == 0)) return null;
            }
            return new Status(id, state, reason);
        } catch (JSONException | IllegalArgumentException invalid) { return null; }
    }

    /** 返回 null 表示不是合法的回复。 */
    static Apps apps(JSONObject json) {
        try {
            if (!"yundesk_apps_status".equals(json.opt("type"))) return null;
            Apps result = new Apps();
            result.id = integer(json, "request_id");
            if (result.id == 0) return null;
            result.op = Op.valueOf(string(json, "op", true));
            result.ok = flag(json, "ok");
            result.truncated = flag(json, "truncated");
            result.error = string(json, "error", false);
            boolean iconReply = result.ok && result.op == Op.icon;
            result.appId = string(json, "app_id", iconReply);
            result.apps = new ArrayList<>();
            Set<String> ids = new HashSet<>();
            for (JSONObject row : rows(json, "apps")) {
                App app = app(row);
                if (!ids.add(app.id)) return null;
                result.apps.add(app);
            }
            String encoded = string(json, "icon", iconReply);
            if (!encoded.isEmpty()) {
                byte[] data = Base64.getDecoder().decode(encoded);
                if (data.length < ICON_HEADER.length ||
                        !Arrays.equals(ICON_HEADER, Arrays.copyOf(data, ICON_HEADER.length))) return null;
                result.icon = data;
            }
            return result;
        } catch (JSONException | IllegalArgumentException invalid) { return null; }
    }

    private static App app(JSONObject json) throws JSONException {
        String id = string(json, "app_id", true), name = string(json, "name", false);
        flag(json, "active");
        flag(json, "running");
        List<Window> windows = new ArrayList<>();
        Set<String> ids = new HashSet<>();
        for (JSONObject row : rows(json, "windows")) {
            Window window = new Window(string(row, "window_id", true), string(row, "title", false),
                    flag(row, "minimized"), flag(row, "placed"), flag(row, "zoom"));
            if (!ids.add(window.id)) throw new JSONException("window_id");
            windows.add(window);
        }
        return new App(id, name, windows);
    }

    // org.json 的 optInt、optString 会把别的类型悄悄转过来，这里只认原本的类型。
    private static long integer(JSONObject json, String key) throws JSONException {
        Object value = json.opt(key);
        if (!(value instanceof Integer) && !(value instanceof Long)) throw new JSONException(key);
        long number = ((Number) value).longValue();
        if (number < 0 || number > MAX_ID) throw new JSONException(key);
        return number;
    }
    private static boolean flag(JSONObject json, String key) throws JSONException {
        Object value = json.opt(key);
        if (value == null) return false;
        if (!(value instanceof Boolean)) throw new JSONException(key);
        return (Boolean) value;
    }
    private static String string(JSONObject json, String key, boolean required) throws JSONException {
        Object value = json.opt(key);
        if (value == null && !required) return "";
        if (!(value instanceof String) || (required && ((String) value).isEmpty())) throw new JSONException(key);
        return (String) value;
    }
    private static List<JSONObject> rows(JSONObject json, String key) throws JSONException {
        List<JSONObject> result = new ArrayList<>();
        Object value = json.opt(key);
        if (value == null) return result;
        if (!(value instanceof JSONArray)) throw new JSONException(key);
        JSONArray array = (JSONArray) value;
        for (int i = 0; i < array.length(); i++) {
            Object row = array.opt(i);
            if (!(row instanceof JSONObject)) throw new JSONException(key);
            result.add((JSONObject) row);
        }
        return result;
    }

    /** 说清楚怎么办，不认识的原因按 FAILED 处理。 */
    static String error(String reason) {
        return L10n.tr(switch (reason) {
            case "ACCESSIBILITY_PERMISSION_REQUIRED" -> "请在 Mac 的系统设置里给 YunDesk 打开辅助功能权限";
            case "privacy" -> "请先关闭隐私屏，再开启手机屏";
            case "other_controller" -> "请先断开其他电脑端的控制，再开启手机屏";
            case "unavailable" -> "无法创建手机屏，请检查 Mac 系统版本后重试";
            case "PHONE_SCREEN_OFF" -> "请重新开启手机屏";
            case "NOT_FOUND" -> "找不到这个 App 或窗口，请刷新后重试";
            case "TIMEOUT" -> "操作超时，请检查连接后重试";
            case "UNSUPPORTED" -> "不支持此操作，请尝试更新 Mac 上的 YunDesk";
            case "invalid", "INVALID_ARGUMENT" -> "参数无效，请重新连接后重试";
            case "BUSY" -> "Mac 正忙，请稍后重试";
            default -> "操作失败，请检查 Mac 上的提示后重试";
        });
    }
    private PhoneMessages() {}
}

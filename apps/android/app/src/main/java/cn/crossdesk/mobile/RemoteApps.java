package cn.crossdesk.mobile;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import org.json.JSONException;
import org.json.JSONObject;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.EnumSet;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.function.LongSupplier;
import cn.crossdesk.mobile.PhoneMessages.App;
import cn.crossdesk.mobile.PhoneMessages.Op;

/** App 面板背后的数据：发请求、等回复、缓存图标。只在主线程用。 */
final class RemoteApps {
    /** 发出请求并返回编号；现在不能发时返回 0。 */
    interface Sender { long send(Op op, JSONObject fields); }
    private record Request(Op op, String app, long deadline) {}
    private static final int MAX_ICONS = 512, ICON_REQUESTS = 4;

    Runnable changed = () -> {};
    private final Sender sender;
    private final LongSupplier clock;
    private List<App> running = new ArrayList<>(), installed = new ArrayList<>();
    private boolean active, busy, finished;
    private String error = "";
    private Op errorSource;
    private long nextList;
    private final Set<Op> truncated = EnumSet.noneOf(Op.class);
    private final Map<Long, Request> pending = new HashMap<>();
    private final Map<String, Long> quitting = new HashMap<>();
    private Set<String> forceable = new HashSet<>();
    private final Map<String, Bitmap> icons = new LinkedHashMap<>();
    private final ArrayDeque<String> iconQueue = new ArrayDeque<>();
    private final Set<String> iconsAttempted = new HashSet<>();

    RemoteApps(Sender sender, LongSupplier clock) { this.sender = sender; this.clock = clock; }

    List<App> running() { return running; }
    List<App> installed() { return installed; }
    boolean active() { return active; }
    boolean busy() { return busy; }
    /** 窗口已经铺好，面板可以收起。 */
    boolean finished() { return finished; }
    String error() { return error; }
    boolean truncated(Op op) { return truncated.contains(op); }
    boolean forceable(String app) { return forceable.contains(app); }
    Bitmap icon(String app) { return icons.get(app); }

    void start() {
        active = true;
        finished = false;
        error = "";
        nextList = 0;
        tick();
    }
    void stop() {
        if (!active) return;
        active = busy = false;
        // 图标的回复还在路上，留着登记，下次打开就能直接用。
        pending.values().removeIf(request -> request.op != Op.icon);
        iconQueue.clear();
        iconsAttempted.clear();
        changed.run();
    }
    void reset() {
        stop();
        pending.clear();
        quitting.clear();
        forceable.clear();
        truncated.clear();
        running = new ArrayList<>();
        installed = new ArrayList<>();
        icons.clear();
    }

    /** 面板打开期间定时调用。 */
    void tick() {
        if (!active) return;
        long now = clock.getAsLong();
        for (Long id : new ArrayList<>(pending.keySet())) {
            Request request = pending.get(id);
            if (now < request.deadline) continue;
            pending.remove(id);
            fail(request, "TIMEOUT");
        }
        updateForceable();
        if (now >= nextList) {
            load(Op.list);
            nextList = now + 3000;
        }
        pumpIcons();
        changed.run();
    }
    /** 刷新列表，op 是 list 或 installed。 */
    void load(Op op) {
        for (Map.Entry<Long, Request> old : pending.entrySet()) {
            if (old.getValue().op != op) continue;
            if (op != Op.list) return;
            pending.remove(old.getKey());
            break;
        }
        request(op, new JSONObject());
    }
    void open(String app, String window) { perform(Op.open, app, fields(app, window)); }
    void newWindow(String app) { perform(Op.new_window, app, fields(app, null)); }
    void closeWindow(String app, String window) { perform(Op.close, app, fields(app, window)); }
    void restore() { perform(Op.restore, "", new JSONObject()); }
    void zoom(int steps) { perform(Op.zoom, "", put(new JSONObject(), "steps", steps)); }
    void quit(String app, boolean force) {
        if (!active || busy) return;
        JSONObject fields = fields(app, null);
        if (force) put(fields, "force", true);
        else quitting.put(app, clock.getAsLong() + 10000);
        perform(Op.quit, app, fields);
    }
    void wantIcon(String app) {
        if (!active || icons.containsKey(app) || !iconsAttempted.add(app)) return;
        for (Request request : pending.values()) if (request.op == Op.icon && request.app.equals(app)) return;
        iconQueue.add(app);
        pumpIcons();
    }

    void receive(PhoneMessages.Apps reply) {
        Request request = pending.get(reply.id);
        if (request == null || request.op != reply.op) return;
        if (reply.op == Op.icon && (reply.ok || !reply.appId.isEmpty()) && !request.app.equals(reply.appId)) return;
        pending.remove(reply.id);
        if (!reply.ok) {
            fail(request, reply.error);
            pumpIcons();
            changed.run();
            return;
        }
        if (reply.op == errorSource) { error = ""; errorSource = null; }
        switch (reply.op) {
            case list -> {
                running = reply.apps;
                markTruncated(reply);
                if (!reply.truncated) quitting.keySet().retainAll(runningIds());
                updateForceable();
            }
            case installed -> { installed = reply.apps; markTruncated(reply); }
            case icon -> {
                Bitmap image = BitmapFactory.decodeByteArray(reply.icon, 0, reply.icon.length);
                if (image != null && image.getWidth() == 64 && image.getHeight() == 64) {
                    if (icons.size() >= MAX_ICONS) icons.remove(icons.keySet().iterator().next());
                    icons.put(request.app, image);
                }
                pumpIcons();
            }
            case open, new_window, restore -> { busy = false; finished = true; }
            case zoom, close, quit -> { busy = false; load(Op.list); }
        }
        changed.run();
    }

    private void perform(Op op, String app, JSONObject fields) {
        if (!active || busy) return;
        error = "";
        busy = request(op, fields, app);
        changed.run();
    }
    private void request(Op op, JSONObject fields) { request(op, fields, ""); }
    private boolean request(Op op, JSONObject fields, String app) {
        if (!active) return false;
        long id = sender.send(op, fields);
        if (id == 0) return false;
        long wait = op == Op.quit && !fields.has("force") ? 10000 : 15000;
        pending.put(id, new Request(op, app, clock.getAsLong() + wait));
        return true;
    }
    private void pumpIcons() {
        int loading = 0;
        for (Request request : pending.values()) if (request.op == Op.icon) loading++;
        while (active && !iconQueue.isEmpty() && loading < ICON_REQUESTS) {
            String app = iconQueue.remove();
            if (!request(Op.icon, fields(app, null), app)) return;
            loading++;
        }
    }
    private void fail(Request request, String reason) {
        if (request.op == Op.icon) return;
        if (request.op != Op.list && request.op != Op.installed) busy = false;
        // 定时刷新失败不盖掉用户自己操作的失败原因。
        if (request.op == Op.list && !error.isEmpty()) return;
        errorSource = request.op;
        error = PhoneMessages.error(reason);
    }
    private void markTruncated(PhoneMessages.Apps reply) {
        if (reply.truncated) truncated.add(reply.op); else truncated.remove(reply.op);
    }
    private Set<String> runningIds() {
        Set<String> ids = new HashSet<>();
        for (App app : running) ids.add(app.id());
        return ids;
    }
    private void updateForceable() {
        Set<String> ready = runningIds();
        long now = clock.getAsLong();
        ready.removeIf(app -> !quitting.containsKey(app) || quitting.get(app) > now);
        forceable = ready;
    }
    private static JSONObject fields(String app, String window) {
        JSONObject fields = put(new JSONObject(), "app_id", app);
        return window == null ? fields : put(fields, "window_id", window);
    }
    private static JSONObject put(JSONObject json, String key, Object value) {
        try { return json.put(key, value); }
        catch (JSONException impossible) { throw new IllegalStateException(impossible); }
    }
}

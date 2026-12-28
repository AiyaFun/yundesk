package cn.crossdesk.mobile;

import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.PersistableBundle;
import android.os.PowerManager;
import android.os.SystemClock;
import android.provider.Settings;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import android.os.Parcel;
import android.os.Parcelable;
import java.util.LinkedHashSet;
import java.util.function.IntFunction;

/**
 * Keeps the clipboard of this phone the same as those of the user's other devices while YunDesk
 * runs, with or without a remote control session. Off until the user turns it on.
 *
 * Belongs to the process: ClipSyncService keeps that alive, pages only look at it. Main thread.
 */
final class ClipSync implements ClipEngine.Listener, ClipReader.Sink {
    static final long HOUR = 3600_000L;
    // Pictures up to 64 MB auto-fetch for IME quick-send; files/videos up to 25 MB auto-cache only on Wi-Fi when enabled.
    private static final long MEMORY = 64L << 20, AUTO_FETCH_FILES_WIFI = 25L << 20, RESERVE = 512L << 20;
    private static final long PING_LIT = 15_000, PING_DARK = 60_000;
    // The account's list. Often enough to notice a new device, rarely enough for the battery.
    private static final long LIST_MS = 5 * 60_000, LIST_SOON_MS = 25_000;
    private static final long DARK_MS = 2 * 60_000;
    private static final long ADMIT_MS = 4 * 60_000;
    private static final long KEEP_MS = 10 * 60_000, STALE_MS = 24 * HOUR;
    private static final int CARDS = 20;
    // What Android carries at once: 1 MB for the clipboard, and half of it for a window that
    // opens in another app. Something else may be on its way at the same time.
    static final int CLIP_BYTES = 700_000, SHARE_BYTES = 400_000;
    /** In the description of every clip that YunDesk writes for another device: what it is. */
    private static final String MARK = "cn.iyunci.yundesk.clip", SESSION = "session";
    private static final String SENSITIVE = "android.content.extra.IS_SENSITIVE"; // ClipDescription, API 33.

    static final class Device {
        final String key, name, platform, state;
        final boolean own, enabled, across; // The last: linked, but not over the local network.
        Device(JSONObject value) {
            key = value.optString("key");
            name = value.optString("name").isEmpty() ? "YunDesk" : value.optString("name");
            platform = value.optString("platform");
            state = value.optString("state");
            own = value.optBoolean("own");
            enabled = value.optBoolean("enabled");
            across = value.optBoolean("across");
        }
        boolean linked() { return "linked".equals(state); }
    }
    static final class Pairing {
        boolean open, confirmed;
        String peer = "", digits = "";
        final List<String[]> nearby = new ArrayList<>(); // Instance and name.
    }
    /** Something that was copied on another device. */
    static final class Card {
        enum State { OFFERED, RECEIVING, READY, FAILED }
        final String id, kind, device, preview;
        final List<String> names = new ArrayList<>();
        final long size, duration;
        final int count;
        final byte[] thumbnail;
        State state;
        boolean written; // Given to this phone's clipboard, which may have dropped it.
        boolean confirmed; // It has been seen there.
        boolean opened; // A window of YunDesk was opened to put it there.
        int copies; // How often something had been copied here by then.
        long at; // When that was.
        String error = "", text;
        long done;
        List<File> files = new ArrayList<>();
        Uri mediaUri;
        int total, pasted, shared; // Single files: all, and those that Android hands over at once.
        Card(JSONObject item, byte[] thumbnail) {
            id = item.optString("id");
            kind = item.optString("kind");
            device = item.optString("device");
            preview = item.optString("text");
            size = item.optLong("size");
            duration = item.optLong("duration");
            count = item.optInt("count");
            JSONArray list = item.optJSONArray("names");
            for (int i = 0; list != null && i < list.length(); i++) names.add(list.optString(i));
            this.thumbnail = thumbnail;
            state = item.optBoolean("fetching") ? State.RECEIVING : State.OFFERED;
        }
        boolean isText() { return "text".equals(kind); }
        boolean isImage() { return "image".equals(kind); }
        /** Also one that was copied as a file: it is put on the clipboard as a picture. */
        boolean isPicture() {
            return isImage() || files.size() == 1 && files.get(0).isFile()
                    && UpdateApkProvider.mimeForName(files.get(0).getName()).startsWith("image/");
        }
        /** The files are deleted some time after something else was copied. */
        boolean available() {
            if (state != State.READY) return false;
            if (text != null) return true;
            for (File file : files) if (!file.exists()) return false;
            return !files.isEmpty();
        }
        String title() {
            if (isText()) return preview.isEmpty() ? L10n.tr("文字") : preview;
            if (isImage()) return L10n.tr("图片");
            return names.size() == 1 ? names.get(0) : L10n.format("{0} 个文件", count);
        }
    }

    private static ClipSync instance;
    static synchronized ClipSync get(Context context) {
        if (instance == null) instance = new ClipSync(context.getApplicationContext());
        return instance;
    }

    private final Context context;
    private final SharedPreferences options, settings;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ClipReader reader;
    private final ClipNotices notices;
    private final ClipFront front;
    private final PublicAccountManager account;
    private final PowerManager.WakeLock wake;
    // Other apps' documents may take their time to open.
    private final ExecutorService files = Executors.newSingleThreadExecutor(r -> new Thread(r, "YunDesk Clip Files"));
    private final ClipPictures pictures;
    private final List<Runnable> observers = new ArrayList<>();
    private final Runnable resumeLater = this::resume, stayAwake = this::stayAwake, lookAtList = this::lookAtList,
            reachOut = this::reachOut, stayAdmitted = this::stayAdmitted, catchUp = this::catchUp;

    private ClipEngine engine;
    private List<Device> devices = new ArrayList<>();
    private Pairing pairing = new Pairing();
    private final List<Card> cards = new ArrayList<>(); // Newest first, in memory only.
    private boolean screenOn = true, focused, busy, told, blocked;
    private int copies, listRevision = -1;
    private String signIn = "off"; // How it goes with the server between networks.
    private long admittedAt;
    private long listedAt, openingAt; // The latter while a copy's documents are being opened.
    private String ownId = "", lastText;

    private ClipSync(Context context) {
        this.context = context;
        options = context.getSharedPreferences("clip_sync", Context.MODE_PRIVATE);
        settings = context.getSharedPreferences("settings", Context.MODE_PRIVATE);
        reader = new ClipReader(context, this);
        notices = new ClipNotices(context, this);
        front = new ClipFront(context);
        pictures = new ClipPictures(context, files);
        account = PublicAccountManager.get(context);
        account.addOnChange(this::accountChanged);
        wake = context.getSystemService(PowerManager.class)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "YunDesk:ClipSync");
        wake.setReferenceCounted(false);
    }

    // --- What the user chose ------------------------------------------------------

    boolean enabled() { return options.getBoolean("enabled", false) && settings.getBoolean("networkConsent", false); }
    boolean running() { return engine != null; }
    boolean option(String name) { return options.getBoolean(name, true); }
    void setOption(String name, boolean on) {
        options.edit().putBoolean(name, on).apply();
        if (engine != null) engine.configure(engineSettings());
        reachOut();
        changed();
    }
    /** The offer to turn it on is made once. */
    boolean asked() { return options.getBoolean("asked", false); }
    void setAsked() { options.edit().putBoolean("asked", true).apply(); }
    void setEnabled(boolean on) {
        SharedPreferences.Editor edit = options.edit().putBoolean("enabled", on).putBoolean("asked", true).remove("paused");
        // What was copied before stays on this phone.
        if (on) edit.putLong("last", System.currentTimeMillis());
        edit.apply();
        apply();
    }

    /** Starts or stops everything according to the settings. */
    void apply() {
        if (enabled()) {
            start();
            ClipSyncService.start(context);
        } else {
            stop();
            ClipSyncService.stop(context);
        }
        changed();
    }
    List<String> addresses() {
        List<String> result = new ArrayList<>();
        try {
            JSONArray saved = new JSONArray(options.getString("addresses", "[]"));
            for (int i = 0; i < saved.length(); i++) result.add(saved.getString(i));
        } catch (JSONException ignored) { }
        return result;
    }
    boolean addAddress(String address) {
        String value = address.trim();
        List<String> list = addresses();
        if (!ClipEngine.validAddress(value) || list.size() >= 32) return false;
        if (!list.contains(value)) list.add(value);
        options.edit().putString("addresses", new JSONArray(list).toString()).apply();
        if (engine != null) engine.addAddress(value);
        changed();
        return true;
    }
    /** Links that exist stay. It is not dialled again after the next start. */
    void removeAddress(String address) {
        List<String> list = addresses();
        list.remove(address);
        options.edit().putString("addresses", new JSONArray(list).toString()).apply();
        changed();
    }

    private long pausedUntil() { return options.getLong("paused", 0); }
    boolean paused() { return pausedUntil() > System.currentTimeMillis(); }
    /** Zero: until it is resumed. */
    void pause(long duration) {
        options.edit().putLong("paused", duration == 0 ? Long.MAX_VALUE : System.currentTimeMillis() + duration).apply();
        if (engine != null) engine.setPaused(true);
        planResume();
        changed();
    }
    void resume() {
        // Nothing from the pause goes out.
        options.edit().remove("paused").putLong("last", System.currentTimeMillis()).apply();
        main.removeCallbacks(resumeLater);
        if (engine != null) {
            engine.copiedPrivately();
            engine.setPaused(false);
        }
        changed();
    }
    private void planResume() {
        main.removeCallbacks(resumeLater);
        long left = pausedUntil() - System.currentTimeMillis();
        if (left > 0 && left < 30 * 24 * HOUR) main.postDelayed(resumeLater, left);
    }

    // --- Running ------------------------------------------------------------------

    void start() {
        if (engine != null || !enabled()) return;
        String roster = roster();
        try {
            JSONObject start = new JSONObject().put("self", self()).put("settings", engineSettings())
                    .put("roster", roster).put("outbox", ClipFiles.outbox(context).getPath())
                    .put("baseline", options.getLong("last", System.currentTimeMillis()));
            engine = new ClipEngine(() -> NativeSession.trustKey(context), start, this);
        } catch (JSONException impossible) {
            throw new IllegalStateException(impossible);
        }
        files.execute(() -> {
            ClipFiles.clean(ClipFiles.outbox(context), "", STALE_MS);
            ClipFiles.delete(new File(ClipFiles.root(context), "sending"));
        });
        if (paused()) { engine.setPaused(true); planResume(); }
        for (String address : addresses()) engine.addAddress(address);
        reachOut();
        reader.start();
        told = false;
        listRevision = -1;
        listedAt = 0;
        account.setClipIdentity(true, deviceName());
        accountChanged();
        lookAtList();
    }
    void stop() {
        if (engine == null) return;
        engine.close();
        engine = null;
        front.close();
        reader.stop();
        account.setClipIdentity(enabled(), deviceName());
        main.removeCallbacks(resumeLater);
        main.removeCallbacks(lookAtList);
        main.removeCallbacks(reachOut);
        main.removeCallbacks(stayAdmitted);
        signIn = "off";
        setBusy(false);
        blocked = false;
        devices = new ArrayList<>();
        pairing = new Pairing();
        cards.clear();
        notices.clear();
        changed();
    }
    private String roster() { return new File(context.getNoBackupFilesDir(), "clip-sync/devices.json").getPath(); }
    private String deviceName() {
        String name = Settings.Global.getString(context.getContentResolver(), Settings.Global.DEVICE_NAME);
        if (name == null || name.trim().isEmpty()) name = (Build.MANUFACTURER + " " + Build.MODEL).trim();
        return name.isEmpty() ? "Android" : name;
    }
    private JSONObject self() throws JSONException {
        String version = "";
        try { version = context.getPackageManager().getPackageInfo(context.getPackageName(), 0).versionName; }
        catch (Exception ignored) { }
        return new JSONObject().put("name", deviceName()).put("version", version == null ? "" : version)
                .put("ids", ownId.isEmpty() ? new JSONArray() : new JSONArray().put(ownId));
    }
    private boolean onWifi() {
        android.net.ConnectivityManager cm = context.getSystemService(android.net.ConnectivityManager.class);
        if (cm == null) return false;
        android.net.Network active = cm.getActiveNetwork();
        android.net.NetworkCapabilities caps = active == null ? null : cm.getNetworkCapabilities(active);
        return caps != null && !caps.hasTransport(android.net.NetworkCapabilities.TRANSPORT_CELLULAR)
                && (caps.hasTransport(android.net.NetworkCapabilities.TRANSPORT_WIFI)
                || caps.hasTransport(android.net.NetworkCapabilities.TRANSPORT_ETHERNET));
    }
    private long autoFetchFilesLimit() {
        return option("files") && option("auto_fetch_files_wifi") && onWifi() ? AUTO_FETCH_FILES_WIFI : 0L;
    }
    private JSONObject engineSettings() {
        try {
            return new JSONObject().put("text", option("text")).put("images", option("images")).put("files", option("files"))
                    .put("fetch_images", Long.MAX_VALUE).put("fetch_files", autoFetchFilesLimit()).put("memory", MEMORY).put("reserve", RESERVE)
                    .put("ping", screenOn ? PING_LIT : PING_DARK).put("inbox", ClipFiles.inbox(context).getPath());
        } catch (JSONException impossible) {
            throw new IllegalStateException(impossible);
        }
    }

    /** The phone's own number for remote control, by which a computer recognizes a session with it. */
    void setOwnId(String id) {
        if (id.isEmpty() || id.equals(ownId)) return;
        ownId = id;
        try { if (engine != null) engine.setSelf(self()); } catch (JSONException ignored) { }
    }
    void setScreenOn(boolean on) {
        if (screenOn == on) return;
        screenOn = on;
        if (engine == null) return;
        engine.configure(engineSettings());
        main.removeCallbacks(lookAtList);
        main.removeCallbacks(reachOut);
        if (on) reachOut();
        else main.postDelayed(reachOut, DARK_MS);
        if (on) { engine.retry(); lookAtList(); }
    }
    /** Off until the user wants it: it goes over the internet. */
    boolean otherNetworks() { return options.getBoolean("other_networks", false); }
    void setOtherNetworks(boolean on) {
        options.edit().putBoolean("other_networks", on).apply();
        reachOut();
        changed();
    }
    /**
     * The way over the internet keeps the radio awake, so it is given up while the phone is not in
     * use. What is copied meanwhile comes when the screen is lit again.
     */
    private void reachOut() {
        main.removeCallbacks(reachOut);
        if (engine == null) return;
        if (!screenOn && busy) { main.postDelayed(reachOut, DARK_MS); return; }
        JSONObject how = null;
        if (otherNetworks()) try {
            how = new JSONObject().put("account", account.verifiedEmail())
                    .put("uid", account.signedInUid())
                    .put("proxy", settings.getString(NativeSession.PROXY_PREFERENCE, ""));
        } catch (JSONException impossible) {
            throw new IllegalStateException(impossible);
        }
        engine.setOtherNetworks(how, () -> NativeSession.trustFile(context).getPath());
        engine.restOtherNetworks(!screenOn);
        stayAdmitted();
    }
    /**
     * The official service lets in only addresses from which a signed-in device has reported lately.
     * The page for remote control does that while it is open; clipboards also travel without it.
     */
    private void stayAdmitted() {
        main.removeCallbacks(stayAdmitted);
        if (engine == null || !screenOn || paused() || !otherNetworks()
                || !(ClipEngine.officialAllowed(account.verifiedEmail())
                        || ClipEngine.officialAllowed(account.signedInUid()))) return;
        long now = SystemClock.elapsedRealtime(), left = admittedAt == 0 ? 0 : admittedAt + ADMIT_MS - now;
        if (left <= 0) {
            admittedAt = now;
            account.heartbeat(null);
            left = ADMIT_MS;
        }
        main.postDelayed(stayAdmitted, left);
    }
    /** What keeps devices on other networks from being found, or empty. */
    String otherNetworksTrouble() {
        if (!otherNetworks() || paused()) return "";
        return switch (signIn) {
            case "unreachable" -> L10n.tr("暂时连不上服务器，稍后会自动重试");
            case "refused" -> L10n.tr("服务器没有接受剪贴板同步的登录，稍后会自动重试");
            case "closed" -> L10n.tr("官方服务暂不支持不同网络之间同步。使用自己部署的服务器时可以开启。");
            default -> "";
        };
    }
    void setForeground(boolean visible) {
        if (enabled()) {
            if (visible) apply();
            else if (!paused()) ClipSyncService.start(context);
        }
        if (visible && engine != null) engine.retry();
    }
    void setFocused(boolean value) {
        focused = value;
        reader.setFocused(value);
        main.removeCallbacks(catchUp);
        if (value) main.postDelayed(catchUp, 300); // After the reader.
    }
    /**
     * Some systems drop without a word what an app in the background puts on the clipboard. Now that
     * YunDesk is in front the newest item can be put there, unless something was copied here since.
     */
    private void catchUp() {
        if (!focused || engine == null || cards.isEmpty()) return;
        Card card = cards.get(0);
        if (!card.written || card.confirmed || card.copies != copies || onClipboard(card.id)) return;
        if (put(card.text, card.files, card.isText(), card.id, card)) onClipboard(card.id);
        changed();
    }
    /**
     * The same while another app is in use, if the user has allowed it: then nobody has to tap on
     * the notice. Also after the phone was unlocked.
     */
    void putFromFront() {
        if (focused || !screenOn || engine == null || paused() || cards.isEmpty()) return;
        Card card = cards.get(0);
        if (!card.written || card.confirmed || card.copies != copies) return;
        front.run(() -> {
            if (engine == null || cards.isEmpty() || cards.get(0) != card || onClipboard(card.id) || copiedSince(card)) return true;
            return put(card.text, card.files, card.isText(), card.id, card) && onClipboard(card.id);
        }, () -> {
            // Some systems look at which app is open and not at which window has the focus. Whoever
            // may be shown over other apps may also open a page, which is as invisible. Once each.
            if (!wanted(card.id) || card.opened || !screenOn || focused) return;
            card.opened = true;
            android.util.Log.i("YunDeskClip", "The clipboard did not take it from a window. Trying a page.");
            try { context.startActivity(ClipCopyActivity.intent(context, card.id).putExtra(ClipCopyActivity.BY_ITSELF, true)); }
            catch (RuntimeException error) { android.util.Log.w("YunDeskClip", "The page was refused", error); }
        });
    }
    /** It is still the newest and not on the clipboard, and nobody has copied anything here since. */
    boolean wanted(String id) {
        return engine != null && !paused() && !cards.isEmpty() && cards.get(0).id.equals(id) && !cards.get(0).confirmed
                && cards.get(0).copies == copies && !copiedSince(cards.get(0));
    }
    /** Something else has come to the clipboard since. Only its time is looked at, not what it is. */
    private boolean copiedSince(Card card) {
        try {
            ClipDescription about = context.getSystemService(ClipboardManager.class).getPrimaryClipDescription();
            return about != null && about.getTimestamp() > card.at;
        } catch (RuntimeException error) { return false; }
    }
    /** Whether the clipboard has this item. Android answers only the app in front. */
    boolean onClipboard(String id) {
        Card card = card(id);
        if (card == null) return false;
        boolean there = false;
        try {
            ClipDescription about = context.getSystemService(ClipboardManager.class).getPrimaryClipDescription();
            PersistableBundle extras = about == null ? null : about.getExtras();
            there = extras != null && id.equals(extras.getString(MARK));
        } catch (RuntimeException error) {
            android.util.Log.w("YunDeskClip", "The clipboard could not be read", error);
        }
        if (there && !card.confirmed) { card.confirmed = true; notices.taken(card); }
        return there;
    }
    void networkChanged() {
        if (engine == null) return;
        engine.configure(engineSettings());
        engine.networkChanged();
        admittedAt = 0; // The phone has another address now.
        stayAdmitted();
        main.removeCallbacks(lookAtList);
        main.postDelayed(lookAtList, 3000);
    }

    // The screen may go dark while something is being sent or received.
    private void setBusy(boolean value) {
        busy = value;
        main.removeCallbacks(stayAwake);
        if (busy) stayAwake();
        else if (wake.isHeld()) wake.acquire(2000);
    }
    private void stayAwake() {
        wake.acquire(10 * 60_000);
        main.postDelayed(stayAwake, 5 * 60_000);
    }
    private void awakeFor(long ms) { if (!busy) wake.acquire(ms); }

    // --- The account's list ---------------------------------------------------------

    private void accountChanged() {
        if (screenOn || !account.isSignedIn()) reachOut(); // Some servers are open to some accounts only.
        if (!account.isSignedIn()) {
            if (told) return;
            told = true;
            listRevision = -1;
            if (engine != null) engine.setAccount(null);
            else ClipEngine.forgetOwn(roster());
            return;
        }
        told = false;
        int revision = account.clipRevision();
        JSONArray entries = account.clipEntries();
        if (engine == null || entries == null || revision == listRevision) return;
        listRevision = revision;
        engine.setAccount(entries);
    }
    private void lookAtList() {
        main.removeCallbacks(lookAtList);
        if (engine == null) return;
        long now = SystemClock.elapsedRealtime();
        long pause = account.clipEntryMissing() ? LIST_SOON_MS : LIST_MS;
        if (account.isSignedIn() && !paused() && (listedAt == 0 || now - listedAt >= pause)) {
            listedAt = now;
            account.fetchDevices(null);
        }
        if (screenOn) main.postDelayed(lookAtList, LIST_SOON_MS);
    }

    // --- Copied on this phone ----------------------------------------------------------

    private String seen(ClipData clip) {
        long time = clip.getDescription() == null ? 0 : clip.getDescription().getTimestamp();
        CharSequence text = textOf(clip);
        return time != 0 ? Long.toString(time) : "content " + clip.getItemCount() + " " + (text == null
                ? String.valueOf(clip.getItemCount() == 0 ? null : clip.getItemAt(0).getUri()) : text.toString().hashCode());
    }
    /** The user asks for it, so it goes out even if it did before. Returns why it cannot, or null. */
    String send(ClipData clip, Runnable opened) {
        String nothing = L10n.tr("没有可以发送的内容");
        if (clip == null || engine == null) return nothing;
        ClipDescription about = clip.getDescription();
        PersistableBundle extras = about == null ? null : about.getExtras();
        if (extras != null && extras.getBoolean(SENSITIVE)) return L10n.tr("密码等敏感内容不会发送");
        if (extras != null && extras.getString(MARK) != null) return L10n.tr("这条内容来自你的其他设备，不用再发");
        List<Uri> documents = new ArrayList<>();
        List<String> types = new ArrayList<>();
        for (int i = 0; i < clip.getItemCount(); i++) {
            Uri uri = clip.getItemAt(i).getUri();
            if (!ClipFiles.isForeign(context, uri)) continue;
            documents.add(uri);
            types.add(ClipFiles.type(context, uri, about == null || about.getMimeTypeCount() == 0 ? null
                    : about.getMimeType(Math.min(i, about.getMimeTypeCount() - 1))));
        }
        CharSequence text = textOf(clip);
        ClipRules.Kind kind = ClipRules.kind(text, types, about != null && about.hasMimeType("text/*"), about != null && about.hasMimeType("image/*"));
        if (kind == ClipRules.Kind.NOTHING) return nothing;
        options.edit().putString("seen", seen(clip)).apply(); // Not a second time by itself.
        if (kind == ClipRules.Kind.TEXT) share(new ArrayList<>(), null, text.toString(), opened);
        else share(documents, types.get(0), "", opened);
        return null;
    }
    /** What to tell the user after something was sent. */
    String sent() {
        int linked = linked();
        return linked > 0 ? L10n.format("已发给 {0} 台设备", linked) : L10n.tr("现在没有已连接的设备，10 分钟内连上就会收到");
    }
    @Override public void clip(ClipData clip) {
        if (engine == null || paused()) return;
        ClipDescription about = clip.getDescription();
        long time = about == null ? 0 : about.getTimestamp();
        CharSequence text = textOf(clip);
        String seen = seen(clip);
        if (seen.equals(options.getString("seen", ""))) return;
        long at = time != 0 ? time : System.currentTimeMillis();
        if (at < options.getLong("last", 0)) {
            // From before sync was on, or older than what came from another device since.
            options.edit().putString("seen", seen).apply();
            return;
        }
        options.edit().putString("seen", seen).putLong("last", at).apply();

        PersistableBundle extras = about == null ? null : about.getExtras();
        String mark = extras == null ? null : extras.getString(MARK);
        if (mark != null) {
            // Written by YunDesk. What came with a remote control session may be somebody else's.
            if (SESSION.equals(mark)) engine.copiedPrivately();
            return;
        }
        ++copies;
        pictures.replaced();
        if (extras != null && extras.getBoolean(SENSITIVE)) { engine.copiedPrivately(); return; }

        List<Uri> documents = new ArrayList<>();
        List<String> types = new ArrayList<>();
        boolean own = false;
        for (int i = 0; i < clip.getItemCount(); i++) {
            Uri uri = clip.getItemAt(i).getUri();
            if (uri == null || !"content".equals(uri.getScheme())) continue;
            if (!ClipFiles.isForeign(context, uri)) { own = true; continue; }
            String declared = about == null || about.getMimeTypeCount() == 0 ? null
                    : about.getMimeType(Math.min(i, about.getMimeTypeCount() - 1));
            documents.add(uri);
            types.add(ClipFiles.type(context, uri, declared));
        }
        if (own && documents.isEmpty()) { engine.copiedPrivately(); return; }
        switch (ClipRules.kind(text, types, about != null && about.hasMimeType("text/*"), about != null && about.hasMimeType("image/*"))) {
            case NOTHING -> engine.copiedPrivately();
            case TEXT -> {
                // Some keyboards put the same text back a moment later.
                if (text.toString().equals(lastText)) return;
                lastText = text.toString();
                awakeFor(5000);
                engine.copiedText(lastText, at);
            }
            case IMAGE -> send(documents, types, at, true, null);
            case FILES -> send(documents, types, at, false, null);
        }
    }
    private CharSequence textOf(ClipData clip) {
        StringBuilder all = null;
        CharSequence first = null;
        for (int i = 0; i < clip.getItemCount(); i++) {
            ClipData.Item item = clip.getItemAt(i);
            CharSequence text = item.getText();
            if (text == null && item.getUri() != null && !"content".equals(item.getUri().getScheme())) text = item.getUri().toString();
            if (text == null || text.length() == 0) continue;
            if (first == null) { first = text; continue; }
            if (all == null) all = new StringBuilder(first);
            all.append('\n').append(text);
        }
        return all != null ? all : first;
    }

    /** Opens the documents now, while this app may, and sends them when another device asks. */
    private void send(List<Uri> documents, List<String> types, long at, boolean picture, Runnable opened) {
        ClipEngine target = engine;
        awakeFor(30_000);
        lastText = null;
        openingAt = at;
        files.execute(() -> {
            List<ClipFiles.Document> open = new ArrayList<>();
            int failed = 0;
            for (int i = 0; i < documents.size(); i++) {
                try { open.add(ClipFiles.open(context, documents.get(i), types.get(i))); }
                catch (Exception | OutOfMemoryError error) {
                    ++failed;
                    android.util.Log.w("YunDeskClip", "A document could not be opened", error);
                }
            }
            int skipped = failed;
            main.post(() -> {
                if (openingAt == at) openingAt = 0;
                if (opened != null) opened.run();
                if (skipped > 0) notices.skipped(skipped);
            });
            if (open.isEmpty()) { target.copiedPrivately(); return; }
            ClipFiles.Document first = open.get(0);
            ClipPreview preview = open.size() == 1 ? ClipPreview.of(first.file, first.mime) : new ClipPreview();
            try {
                JSONObject info = new JSONObject().put("mime", first.mime).put("width", preview.width)
                        .put("height", preview.height).put("duration", preview.duration);
                if (picture && open.size() == 1 && first.size > 0 && first.size <= MEMORY) {
                    target.copiedImage(first.file.detachFd(), info, preview.thumbnail, at, () -> notices.skipped(1));
                    return;
                }
                JSONArray names = new JSONArray();
                int[] descriptors = new int[open.size()];
                for (int i = 0; i < descriptors.length; i++) {
                    names.put(open.get(i).name);
                    descriptors[i] = open.get(i).file.detachFd();
                }
                target.copiedFiles(descriptors, info.put("names", names), preview.thumbnail, at);
            } catch (JSONException impossible) {
                throw new IllegalStateException(impossible);
            }
        });
    }
    /**
     * "Share to YunDesk". Like a copy, except that this phone's clipboard stays as it is. The
     * documents are open when `opened` runs, and the permission for them is no longer needed.
     */
    void share(List<Uri> documents, String type, String text, Runnable opened) {
        long now = System.currentTimeMillis();
        ++copies;
        options.edit().putLong("last", now).apply();
        if (documents.isEmpty()) {
            engine.copiedText(text, now);
            lastText = null;
            opened.run();
            return;
        }
        List<String> types = new ArrayList<>();
        for (Uri uri : documents) types.add(documents.size() == 1 ? type : null);
        boolean picture = documents.size() == 1 && ClipFiles.type(context, documents.get(0), type).startsWith("image/");
        send(documents, types, now, picture, opened);
    }

    // --- Copied elsewhere -------------------------------------------------------------

    @Override public void clipEvent(int event, JSONObject message, byte[] contents) {
        switch (event) {
            case ClipEngine.APPLY -> write(message, contents);
            case ClipEngine.ARRIVED -> arrived(new Card(message, contents), message.optString("replaces"));
            case ClipEngine.TRANSFER -> transfer(message);
            case ClipEngine.DEVICES -> {
                List<Device> list = new ArrayList<>();
                JSONArray rows = message.optJSONArray("devices");
                for (int i = 0; rows != null && i < rows.length(); i++) list.add(new Device(rows.optJSONObject(i)));
                devices = list;
            }
            case ClipEngine.PAIRING -> {
                Pairing next = new Pairing();
                next.open = message.optBoolean("open");
                next.confirmed = message.optBoolean("confirmed");
                next.peer = message.optString("peer");
                next.digits = message.optString("digits");
                JSONArray rows = message.optJSONArray("nearby");
                for (int i = 0; rows != null && i < rows.length(); i++)
                    next.nearby.add(new String[]{rows.optJSONObject(i).optString("instance"), rows.optJSONObject(i).optString("name")});
                pairing = next;
            }
            case ClipEngine.JOINED -> notices.joined(new Device(message));
            case ClipEngine.KEY_CHANGED -> notices.keyChanged(new Device(message));
            case ClipEngine.SKIPPED -> notices.skipped(message.optInt("count"));
            case ClipEngine.BUSY -> setBusy(message.optBoolean("busy"));
            case ClipEngine.SIGN_IN -> signIn = message.optString("state");
            case ClipEngine.BLOCKED -> blocked = message.optBoolean("blocked");
            default -> { return; }
        }
        changed();
    }
    private void arrived(Card card, String replaces) {
        cards.removeIf(old -> old.id.equals(replaces));
        cards.add(0, card);
        while (cards.size() > CARDS) cards.remove(cards.size() - 1);
        awakeFor(5000);
        // Single image files copied in Finder/Explorer arrive as kind="files"; auto-fetch them
        // unrestricted like screenshots so WeChat IME can send them, while keeping non-image files restricted.
        if (card.state == Card.State.OFFERED && card.count == 1 && card.names.size() == 1
                && card.size > 0 && option("images")
                && UpdateApkProvider.mimeForName(card.names.get(0)).startsWith("image/")) {
            fetch(card.id);
            return;
        }
        notices.show(card);
    }
    Card card(String id) {
        for (Card card : cards) if (card.id.equals(id)) return card;
        return null;
    }
    private void transfer(JSONObject message) {
        Card card = card(message.optString("id"));
        if (card == null) return;
        card.done = message.optLong("done");
        card.error = message.optString("error");
        switch (message.optString("state")) {
            case "completed" -> {
                card.state = Card.State.READY;
                // Empty for what was kept in memory. That comes with the event to write it.
                card.files = files(message);
            }
            case "failed" -> card.state = Card.State.FAILED;
            case "cancelled" -> card.state = Card.State.OFFERED;
            default -> card.state = Card.State.RECEIVING;
        }
        notices.show(card);
    }

    private static List<File> files(JSONObject message) {
        List<File> result = new ArrayList<>();
        JSONArray paths = message.optJSONArray("files");
        for (int i = 0; paths != null && i < paths.length(); i++) result.add(new File(paths.optString(i)));
        return result;
    }

    private void write(JSONObject item, byte[] contents) {
        ClipEngine target = engine;
        String id = item.optString("id"), kind = item.optString("kind");
        int before = copies;
        reader.readNow();
        if (copies != before || item.optLong("stamp") < openingAt) {
            // The user has just copied something here. That is newer.
            target.applied(id, false);
            return;
        }
        List<File> received = files(item);
        String text = contents == null ? null : new String(contents, java.nio.charset.StandardCharsets.UTF_8);
        Card card = card(id);
        boolean ok = put(text, received, "text".equals(kind), id, card);
        lastText = ok ? text : null;
        options.edit().putLong("last", item.optLong("stamp")).apply();
        target.applied(id, ok);
        if (card != null) {
            card.state = Card.State.READY;
            card.text = text;
            card.files = received;
            card.written = ok;
            card.copies = copies;
            card.at = System.currentTimeMillis();
            if (ok) onClipboard(id);
            if (text == null) shareIntent(id); // Counts what fits, so that the card can tell.
            notices.show(card);
        }
        putFromFront();
        files.execute(() -> ClipFiles.clean(ClipFiles.outbox(context), id, KEEP_MS));
    }
    /** Files are handed over as addresses that only the pasting app may open. */
    private boolean put(String text, List<File> received, boolean isText, String mark, Card card) {
        try {
            pictures.replaced();
            ClipData clip;
            if (text != null) {
                clip = ClipData.newPlainText("YunDesk", text);
            } else {
                List<File> all = ClipFiles.flatten(received, Integer.MAX_VALUE);
                if (all.isEmpty()) return false;
                int count = fitting(all.size(), CLIP_BYTES, some -> clip(all.subList(0, some), isText, card));
                if (card != null) { card.total = all.size(); card.pasted = count; }
                clip = clip(all.subList(0, count), isText, card);
            }
            mark(clip, mark);
            context.getSystemService(ClipboardManager.class).setPrimaryClip(clip);
            return true;
        } catch (RuntimeException error) {
            android.util.Log.w("YunDeskClip", "The clipboard did not take it", error);
            return false;
        }
    }
    private Uri imageMediaUri(File file, Card card) {
        if (Build.VERSION.SDK_INT < 29 || file == null) return null;
        String mime = UpdateApkProvider.mimeForName(file.getName());
        if (mime == null || !mime.startsWith("image/")) return null;
        Uri published = pictures.put(file, card == null ? null : card.mediaUri);
        if (card != null && published != null) card.mediaUri = published;
        return published;
    }
    private ClipData clip(List<File> list, boolean isText, Card card) {
        if (!isText && list.size() == 1) {
            Uri media = imageMediaUri(list.get(0), card);
            if (media != null) return ClipData.newUri(context.getContentResolver(), "YunDesk", media);
        }
        LinkedHashSet<String> types = new LinkedHashSet<>();
        List<ClipData.Item> items = new ArrayList<>();
        for (File file : list) {
            Uri uri = ClipProvider.uri(context, file);
            String type = isText ? ClipDescription.MIMETYPE_TEXT_PLAIN : context.getContentResolver().getType(uri);
            if (type != null) types.add(type);
            items.add(new ClipData.Item(uri));
        }
        ClipData clip = new ClipData("YunDesk", types.toArray(new String[0]), items.get(0));
        for (ClipData.Item item : items.subList(1, items.size())) clip.addItem(item);
        return clip;
    }
    /** How many of `total` things Android can pass on at once, at least one. */
    private static int fitting(int total, int bytes, IntFunction<Parcelable> some) {
        int fits = 1, most = Math.min(total, bytes / 64); // An address is longer than that.
        if (most > 1 && size(some.apply(most)) <= bytes) return most;
        while (most - fits > 1) {
            int middle = (fits + most) / 2;
            if (size(some.apply(middle)) <= bytes) fits = middle; else most = middle;
        }
        return fits;
    }
    static int size(Parcelable value) {
        Parcel parcel = Parcel.obtain();
        try {
            value.writeToParcel(parcel, 0);
            return parcel.dataSize();
        } finally {
            parcel.recycle();
        }
    }
    private static ClipData mark(ClipData clip, String value) {
        PersistableBundle extras = new PersistableBundle();
        extras.putString(MARK, value);
        clip.getDescription().setExtras(extras);
        return clip;
    }
    /** For what a remote control session puts on the clipboard: it must not reach the user's other devices. */
    static ClipData fromSession(ClipData clip) { return mark(clip, SESSION); }

    // --- For the pages and the notifications --------------------------------------------

    void observe(Runnable observer) { observers.add(observer); }
    void forget(Runnable observer) { observers.remove(observer); }
    private void changed() {
        notices.showService();
        for (Runnable observer : new ArrayList<>(observers)) observer.run();
    }

    List<Device> devices() { return devices; }
    Pairing pairing() { return pairing; }
    List<Card> cards() { return cards; }
    ClipReader reader() { return reader; }
    ClipNotices notices() { return notices; }
    int linked() {
        int count = 0;
        for (Device device : devices) if (device.linked()) ++count;
        return count;
    }
    String status() {
        if (!enabled()) return L10n.tr("未开启");
        if (paused()) return L10n.tr("已暂停");
        int linked = linked();
        if (linked > 0) return L10n.format("已连接 {0} 台设备", linked);
        if (blocked) return L10n.tr("系统没有允许 YunDesk 访问局域网，请检查应用权限和 VPN");
        return account.isSignedIn() && account.clipUnlisted() ? L10n.tr("账号服务暂不支持自动识别，请先配对") : L10n.tr("没有已连接的设备");
    }

    void fetch(String id) {
        Card card = card(id);
        if (engine == null || card == null) return;
        card.state = Card.State.RECEIVING;
        card.error = "";
        engine.fetch(id);
        notices.show(card);
        changed();
    }
    void cancel(String id) { if (engine != null) engine.cancel(id); }
    /** The user wants an earlier item back. Other devices keep what they have. */
    boolean copyAgain(String id) {
        Card card = card(id);
        if (card == null || !card.available() || !put(card.text, card.files, card.isText(), id, card)) return false;
        lastText = card.text;
        if (engine != null) engine.copiedPrivately();
        return true;
    }
    /**
     * Nobody asked for this one, so for the other devices nothing has happened. Otherwise it would
     * count as newer than what they have copied meanwhile, and that would not arrive.
     */
    boolean putByItself(String id) {
        Card card = card(id);
        return card != null && card.available() && put(card.text, card.files, card.isText(), id, card);
    }
    /** Null when there is nothing to pass on any more. */
    Intent shareIntent(String id) {
        Card card = card(id);
        if (card == null || !card.available()) return null;
        if (card.text != null) return Intent.createChooser(new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, card.text), null);
        List<File> all = ClipFiles.flatten(card.files, Integer.MAX_VALUE);
        if (all.isEmpty()) return null;
        card.total = all.size();
        card.shared = fitting(all.size(), SHARE_BYTES, some -> chooser(all.subList(0, some)));
        return chooser(all.subList(0, card.shared));
    }
    private Intent chooser(List<File> list) {
        ArrayList<Uri> uris = new ArrayList<>();
        String type = null;
        for (File file : list) {
            // Not the one in the gallery: the notification outlives that.
            Uri uri = ClipProvider.uri(context, file);
            String one = context.getContentResolver().getType(uri);
            if (one == null) one = "application/octet-stream";
            type = type == null || type.equals(one) ? one : type.split("/")[0].equals(one.split("/")[0]) ? one.split("/")[0] + "/*" : "*/*";
            uris.add(uri);
        }
        Intent send = new Intent(uris.size() == 1 ? Intent.ACTION_SEND : Intent.ACTION_SEND_MULTIPLE).setType(type)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        if (uris.size() == 1) send.putExtra(Intent.EXTRA_STREAM, uris.get(0));
        else send.putParcelableArrayListExtra(Intent.EXTRA_STREAM, uris);
        ClipData grants = new ClipData("YunDesk", new String[]{type}, new ClipData.Item(uris.get(0)));
        for (int i = 1; i < uris.size(); i++) grants.addItem(new ClipData.Item(uris.get(i)));
        send.setClipData(grants);
        return Intent.createChooser(send, null).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
    }
    /** Android 10 and later. Reports how many files were saved. */
    void clearGalleryPictures(java.util.function.IntConsumer done) { pictures.clearNow(done); }
    void save(String id, java.util.function.IntConsumer done) {
        Card card = card(id);
        if (card == null || !card.available()) return;
        List<File> list = card.files;
        files.execute(() -> {
            int saved = ClipFiles.save(context, list);
            main.post(() -> done.accept(saved));
        });
    }

    void enableDevice(String key, boolean on) { if (engine != null) engine.enableDevice(key, on); }
    void confirmDevice(String key) { if (engine != null) engine.confirmDevice(key); }
    void unpair(String key) { if (engine != null) engine.unpair(key); }
    void openPairing(boolean open) { if (engine != null) engine.openPairing(open); }
    void pairWith(String instance) { if (engine != null) engine.pairWith(instance); }
    void confirmPairing(boolean same) { if (engine != null) engine.confirmPairing(same); }
    void retry() { if (engine != null) engine.retry(); }
}

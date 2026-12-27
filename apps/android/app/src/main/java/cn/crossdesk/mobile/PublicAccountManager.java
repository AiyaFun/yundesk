package cn.crossdesk.mobile;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;
import javax.net.ssl.HttpsURLConnection;
import org.json.JSONArray;
import org.json.JSONObject;

final class PublicAccountManager {
    static final String OFFICIAL_HOST = "yundesk-pub.iyunci.cn";
    static final int OFFICIAL_PORT = 443;
    static final String IYUNCI_ISSUER = "https://id.iyunci.cn";
    static final String IYUNCI_APP_ID = "yundesk";

    private static final String PUBLIC_NODE_URL = "https://yundesk-pub.iyunci.cn";
    private static final String PREFS_NAME = "public_account";
    private static final String KEY_UID = "uid";
    private static final String KEY_EMAIL = "email", KEY_VERIFIED = "verified_email";
    private static final String KEY_EXPIRES_AT = "expires_at";
    private static final String KEY_DEVICE_ID = "device_id";
    private static final String KEY_FALLBACK_TOKEN = "token_fallback";
    private static final String KEY_FALLBACK_REFRESH = "refresh_fallback";
    private static final String SECRET_SCOPE = "public_auth.session_token";
    private static final String SECRET_REFRESH_SCOPE = "public_auth.refresh_token";

    private final Context appContext;
    private final SharedPreferences prefs;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService executor = Executors.newSingleThreadExecutor();

    private String signedInUid = "";
    private String signedInEmail = ""; // For display. May be a nickname or a number.
    private volatile String verifiedEmail = "";
    private volatile boolean verifiedKnown; // Sessions from older versions only have the label.
    private long verifiedAt; // When it was asked for, on the executor only.
    private String token = "";
    private String refreshToken = "";
    private long expiresAtSec = 0L;
    private String deviceId = "";

    private String ssoCandidateToken = "";
    private String ssoCandidateLabel = "";
    private boolean lastSendWasPhone = false;

    private int cooldownSeconds = 0;
    private boolean busy = false;
    private final List<Runnable> onChange = new java.util.concurrent.CopyOnWriteArrayList<>();
    private final List<CloudDevice> cachedDevices = new ArrayList<>();
    private volatile String lastDevicesError = "";
    private volatile boolean lastDevicesAuthExpired = false;

    static final class CloudDevice {
        final String deviceKey;
        final String peerId;
        final String signalHost;
        final int signalPort;
        final String deviceName;
        final String platform;
        final boolean canHost;
        final boolean online;
        final long lastSeenAt;
        final String mutualToken;

        CloudDevice(String deviceKey, String peerId, String signalHost, int signalPort,
                    String deviceName, String platform, boolean canHost, boolean online,
                    long lastSeenAt) {
            this(deviceKey, peerId, signalHost, signalPort, deviceName, platform, canHost, online, lastSeenAt, "");
        }

        CloudDevice(String deviceKey, String peerId, String signalHost, int signalPort,
                    String deviceName, String platform, boolean canHost, boolean online,
                    long lastSeenAt, String mutualToken) {
            this.deviceKey = deviceKey;
            this.peerId = peerId;
            this.signalHost = signalHost;
            this.signalPort = signalPort;
            this.deviceName = deviceName;
            this.platform = platform;
            this.canHost = canHost;
            this.online = online;
            this.lastSeenAt = lastSeenAt;
            this.mutualToken = mutualToken == null ? "" : mutualToken;
        }
    }

    static final class ParsedTarget {
        final String peerId;
        final String signalHost;
        final int signalPort;
        final boolean hasOverride;
        final boolean valid;

        ParsedTarget(String peerId, String signalHost, int signalPort, boolean hasOverride, boolean valid) {
            this.peerId = peerId;
            this.signalHost = signalHost;
            this.signalPort = signalPort;
            this.hasOverride = hasOverride;
            this.valid = valid;
        }
    }

    static boolean isCrossServerPassCode(String raw) {
        if (raw == null) return false;
        String s = raw.trim().toUpperCase(Locale.ROOT);
        if (s.startsWith("YUNDESK://PASS/")) {
            s = s.substring("YUNDESK://PASS/".length());
        }
        if (s.startsWith("YD-")) {
            s = s.substring(3);
        } else if (s.startsWith("YD") && s.length() == 10) {
            s = s.substring(2);
        } else {
            return false;
        }
        String norm = s.replaceAll("[^A-Z0-9]", "");
        return norm.length() == 8;
    }

    void resolveCrossServerPass(String rawCode, Consumer<ParsedTarget> onResult) {
        executor.execute(() -> {
            ParsedTarget out = new ParsedTarget("", "", 0, false, false);
            try {
                JSONObject req = new JSONObject().put("code", rawCode == null ? "" : rawCode.trim());
                HttpResult res = requestJson("POST", PUBLIC_NODE_URL + "/api/auth/pass/resolve",
                        req, null, langHeader(), null, 10000);
                if (res.status == 200 && res.json != null && res.json.optBoolean("ok", false)) {
                    String pid = res.json.optString("peer_id", "").replaceAll("[^0-9]", "");
                    String host = res.json.optString("signal_host", "").trim();
                    int port = res.json.optInt("signal_port", 0);
                    if (pid.length() == 9 && !host.isEmpty() && port > 0 && port <= 65535) {
                        out = new ParsedTarget(pid, host, port, true, true);
                    }
                }
            } catch (Exception ignored) {
            }
            final ParsedTarget finalOut = out;
            if (onResult != null) mainHandler.post(() -> onResult.accept(finalOut));
        });
    }

    void createCrossServerPass(String peerId, String signalHost, int signalPort, Consumer<String> onCode) {
        executor.execute(() -> {
            String codeOut = "";
            try {
                String digits = peerId == null ? "" : peerId.replaceAll("[^0-9]", "");
                String h = (signalHost == null || signalHost.trim().isEmpty()) ? OFFICIAL_HOST : signalHost.trim();
                int p = (signalPort > 0 && signalPort <= 65535) ? signalPort
                        : (OFFICIAL_HOST.equalsIgnoreCase(h) ? OFFICIAL_PORT : 9099);
                if (digits.length() == 9) {
                    JSONObject req = new JSONObject()
                            .put("peer_id", digits)
                            .put("signal_host", h)
                            .put("signal_port", p)
                            .put("ttl_sec", 600);
                    HttpResult res = requestJson("POST", PUBLIC_NODE_URL + "/api/auth/pass/create",
                            req, null, langHeader(), null, 10000);
                    if (res.status == 200 && res.json != null && res.json.optBoolean("ok", false)) {
                        codeOut = res.json.optString("code", "").trim();
                    }
                }
            } catch (Exception ignored) {
            }
            final String finalCode = codeOut;
            if (onCode != null) mainHandler.post(() -> onCode.accept(finalCode));
        });
    }

    static ParsedTarget parseConnectTarget(String raw) {
        if (raw == null) return new ParsedTarget("", "", 0, false, false);
        String s = raw.trim();
        if (s.isEmpty()) return new ParsedTarget("", "", 0, false, false);

        String idPart = s;
        String hostPart = "";
        int port = 0;

        if (s.startsWith("yundesk://") || s.startsWith("YUNDESK://")) {
            int q = s.indexOf('?');
            if (q >= 0) {
                String[] pairs = s.substring(q + 1).split("&");
                idPart = "";
                for (String kv : pairs) {
                    int eq = kv.indexOf('=');
                    if (eq <= 0) continue;
                    String k = kv.substring(0, eq).trim().toLowerCase(Locale.ROOT);
                    String v = kv.substring(eq + 1).trim();
                    try {
                        v = java.net.URLDecoder.decode(v, "UTF-8");
                    } catch (Exception ignored) {
                    }
                    if ("id".equals(k) || "peer".equals(k) || "peer_id".equals(k)) {
                        idPart = v;
                    } else if ("host".equals(k) || "server".equals(k)) {
                        hostPart = v;
                    } else if ("port".equals(k)) {
                        try {
                            port = Integer.parseInt(v);
                        } catch (Exception ignored) {
                        }
                    }
                }
            }
        } else {
            int at = s.indexOf('@');
            if (at > 0 && at + 1 < s.length()) {
                idPart = s.substring(0, at).trim();
                String endpoint = s.substring(at + 1).trim();
                int slash = endpoint.indexOf('/');
                if (slash >= 0) endpoint = endpoint.substring(0, slash);
                if (endpoint.startsWith("[")) {
                    int rb = endpoint.indexOf(']');
                    if (rb > 1) {
                        hostPart = endpoint.substring(1, rb).trim();
                        if (rb + 1 < endpoint.length() && endpoint.charAt(rb + 1) == ':') {
                            try {
                                port = Integer.parseInt(endpoint.substring(rb + 2).trim());
                            } catch (Exception ignored) {
                            }
                        }
                    }
                } else {
                    int colon = endpoint.lastIndexOf(':');
                    if (colon > 0 && colon + 1 < endpoint.length()) {
                        hostPart = endpoint.substring(0, colon).trim();
                        try {
                            port = Integer.parseInt(endpoint.substring(colon + 1).trim());
                        } catch (Exception ignored) {
                        }
                    } else {
                        hostPart = endpoint;
                    }
                }
            }
        }

        StringBuilder digits = new StringBuilder();
        for (int i = 0; i < idPart.length(); i++) {
            char c = idPart.charAt(i);
            if (c >= '0' && c <= '9') digits.append(c);
        }
        String peerId = digits.toString();
        if (peerId.length() != 9) {
            return new ParsedTarget("", "", 0, false, false);
        }
        if (!hostPart.isEmpty()) {
            if (port <= 0 || port > 65535) {
                port = OFFICIAL_HOST.equalsIgnoreCase(hostPart) ? OFFICIAL_PORT : 9099;
            }
            return new ParsedTarget(peerId, hostPart, port, true, true);
        }
        return new ParsedTarget(peerId, "", 0, false, true);
    }

    synchronized List<CloudDevice> cloudDevices() {
        return new ArrayList<>(cachedDevices);
    }

    String lastDevicesError() {
        return lastDevicesError != null ? lastDevicesError : "";
    }

    boolean isLastDevicesAuthExpired() {
        return lastDevicesAuthExpired;
    }

    synchronized void clearCloudDevices() {
        cachedDevices.clear();
        lastDevicesError = "";
        lastDevicesAuthExpired = false;
    }

    private final Runnable cooldownTick = new Runnable() {
        @Override public void run() {
            if (cooldownSeconds > 0) {
                cooldownSeconds--;
                notifyChanged();
                if (cooldownSeconds > 0) {
                    mainHandler.postDelayed(this, 1000L);
                }
            }
        }
    };

    private static PublicAccountManager instance;
    /**
     * One for the whole process. The page and the clipboard service both use the account, and two
     * managers would each renew the token and make the other's worthless.
     */
    static synchronized PublicAccountManager get(Context context) {
        if (instance == null) instance = new PublicAccountManager(context);
        return instance;
    }
    private PublicAccountManager(Context context) {
        this.appContext = context.getApplicationContext();
        this.prefs = appContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        this.signedInUid = prefs.getString(KEY_UID, "");
        String savedEmail = prefs.getString(KEY_EMAIL, "");
        this.expiresAtSec = prefs.getLong(KEY_EXPIRES_AT, 0L);
        String devId = prefs.getString(KEY_DEVICE_ID, "");
        if (devId == null || devId.length() < 12) {
            devId = "yd-" + UUID.randomUUID().toString();
            prefs.edit().putString(KEY_DEVICE_ID, devId).apply();
        }
        this.deviceId = devId;

        String savedToken = sanitizeToken(readSecret(SECRET_SCOPE, KEY_FALLBACK_TOKEN));
        String savedRefresh = sanitizeToken(readSecret(SECRET_REFRESH_SCOPE, KEY_FALLBACK_REFRESH));
        loadCachedDevicesFromPrefs();
        if (!savedEmail.isEmpty() && (!savedToken.isEmpty() || !savedRefresh.isEmpty())) {
            this.signedInEmail = savedEmail;
            this.verifiedKnown = prefs.contains(KEY_VERIFIED);
            this.verifiedEmail = prefs.getString(KEY_VERIFIED, "");
            this.token = savedToken;
            this.refreshToken = savedRefresh;
        }
    }

    private static String sanitizeToken(String raw) {
        if (raw == null) return "";
        String s = raw.trim();
        if (s.isEmpty() || "null".equalsIgnoreCase(s)) return "";
        return s;
    }

    private static String cleanJsonStr(JSONObject obj, String key) {
        if (obj == null || key == null || obj.isNull(key)) return "";
        return sanitizeToken(obj.optString(key, ""));
    }

    synchronized void expireSessionForRelogin() {
        clearSession();
        lastDevicesError = "";
        lastDevicesAuthExpired = false;
        notifyChanged();
    }

    String lastEmail() {
        String last = prefs.getString("last_email", "");
        return last != null ? last : "";
    }

    private void loadCachedDevicesFromPrefs() {
        String raw = prefs.getString("cached_devices_json", "");
        if (raw == null || raw.isEmpty()) return;
        try {
            JSONArray arr = new JSONArray(raw);
            List<CloudDevice> restored = new ArrayList<>();
            for (int i = 0; i < arr.length(); i++) {
                JSONObject o = arr.optJSONObject(i);
                if (o == null) continue;
                String pid = o.optString("peer_id", "").replaceAll("[^0-9]", "");
                if (pid.length() != 9) continue;
                long seenAt = o.optLong("last_seen_at", 0L);
                long seenSec = seenAt > 1_000_000_000_000L ? seenAt / 1000L : seenAt;
                long nowSec = System.currentTimeMillis() / 1000L;
                String devKey = o.optString("device_key", "");
                boolean freshOnline = !devKey.startsWith("saved-")
                        && o.optBoolean("online", false)
                        && (seenSec <= 0L || (nowSec - seenSec <= 95L));
                restored.add(new CloudDevice(
                        devKey,
                        pid,
                        o.optString("signal_host", OFFICIAL_HOST),
                        o.optInt("signal_port", OFFICIAL_PORT),
                        o.optString("device_name", ""),
                        o.optString("platform", ""),
                        true,
                        freshOnline,
                        seenAt,
                        cleanJsonStr(o, "mutual_token")
                ));
            }
            synchronized (this) {
                cachedDevices.clear();
                cachedDevices.addAll(restored);
            }
        } catch (Exception ignored) {
        }
    }

    private void saveCachedDevicesToPrefs(List<CloudDevice> list) {
        try {
            JSONArray arr = new JSONArray();
            for (CloudDevice d : list) {
                arr.put(new JSONObject()
                        .put("device_key", d.deviceKey)
                        .put("peer_id", d.peerId)
                        .put("signal_host", d.signalHost)
                        .put("signal_port", d.signalPort)
                        .put("device_name", d.deviceName)
                        .put("platform", d.platform)
                        .put("online", d.online)
                        .put("last_seen_at", d.lastSeenAt)
                        .put("mutual_token", d.mutualToken));
            }
            prefs.edit().putString("cached_devices_json", arr.toString()).apply();
        } catch (Exception ignored) {
        }
    }

    private String readSecret(String secretKey, String fallbackKey) {
        String v = "";
        try {
            String s = new SecretStore(appContext).get(secretKey);
            if (s != null) v = s;
        } catch (Exception ignored) {
        }
        if (v.isEmpty()) {
            v = prefs.getString(fallbackKey, "");
        }
        return v != null ? v : "";
    }

    private void writeSecret(SharedPreferences.Editor editor, String secretKey, String fallbackKey, String value) {
        if (value == null || value.isEmpty()) {
            try {
                new SecretStore(appContext).remove(secretKey);
            } catch (Exception ignored) {
            }
            editor.remove(fallbackKey);
            return;
        }
        try {
            new SecretStore(appContext).put(secretKey, value);
            editor.remove(fallbackKey);
        } catch (Exception e) {
            editor.putString(fallbackKey, value);
        }
    }

    void addOnChange(Runnable listener) { onChange.add(listener); }
    void removeOnChange(Runnable listener) { onChange.remove(listener); }

    private void notifyChanged() {
        if (Looper.myLooper() != Looper.getMainLooper()) { mainHandler.post(this::notifyChanged); return; }
        for (Runnable listener : onChange) listener.run();
    }

    // ===== Clipboard sync =====
    // The other devices of the account recognize this one by its public key. It goes along when
    // the phone reports itself as a host. A phone that is never controlled, or whose service does
    // not keep the field, gets an entry of its own, which older clients ignore.
    private final ClipRules.Registration clipRegistration = new ClipRules.Registration();
    private volatile ClipEngine.Identity clipIdentity;
    private volatile String clipName = "", oldClipEntry = "";
    private volatile JSONArray clipEntries;
    private volatile int clipRevision;
    private volatile long clipUnlistedSince;

    /** Off takes this phone out of the list again. */
    void setClipIdentity(boolean on, String name) {
        clipName = name;
        ClipEngine.WORK.execute(() -> {
            ClipEngine.Identity before = clipIdentity, now = on ? ClipEngine.identity(appContext) : null;
            if (before == now) return;
            clipIdentity = now;
            oldClipEntry = now == null && before != null ? before.entryKey : "";
            synchronized (clipRegistration) { clipRegistration.reset(); }
            clipUnlistedSince = 0;
            fetchDevices(null);
        });
    }
    /** Every entry of the last list, unlike cloudDevices(). Null before the first one has arrived. */
    JSONArray clipEntries() { return clipEntries; }
    /** Changes with every list. */
    int clipRevision() { return clipRevision; }
    boolean clipEntryMissing() { return clipUnlistedSince != 0; }
    /** The service lists this phone in neither way, so other devices cannot know it is the user's. */
    boolean clipUnlisted() {
        long since = clipUnlistedSince;
        return since != 0 && android.os.SystemClock.elapsedRealtime() - since > 120_000;
    }
    private void takeClipEntries(JSONArray devices, String accessToken) {
        JSONArray entries = new JSONArray();
        ClipEngine.Identity identity = clipIdentity;
        String remove = oldClipEntry;
        oldClipEntry = "";
        boolean listed = false, removable = false;
        for (int i = 0; i < devices.length(); i++) {
            JSONObject device = devices.optJSONObject(i);
            if (device == null) continue;
            String entryKey = cleanJsonStr(device, "device_key"), key = cleanJsonStr(device, "identity_key");
            String mutual = cleanJsonStr(device, "mutual_token"), meeting = "";
            if (mutual.startsWith("YDC-") && mutual.length() > 4) {
                try {
                    byte[] raw = android.util.Base64.decode(mutual.substring(4), android.util.Base64.DEFAULT);
                    if (raw.length <= 512) meeting = new String(raw, java.nio.charset.StandardCharsets.UTF_8);
                } catch (IllegalArgumentException ignored) { }
            }
            listed |= identity != null && (key.equals(identity.publicKey) || entryKey.equals(identity.entryKey));
            removable |= !remove.isEmpty() && entryKey.equals(remove);
            try {
                entries.put(new JSONObject().put("device_key", entryKey).put("identity_key", key)
                        .put("device_name", cleanJsonStr(device, "device_name")).put("platform", cleanJsonStr(device, "platform"))
                        .put("meeting", meeting));
            } catch (org.json.JSONException impossible) {
                throw new IllegalStateException(impossible);
            }
        }
        long now = android.os.SystemClock.elapsedRealtime();
        if (identity == null || listed) clipUnlistedSince = 0;
        else if (clipUnlistedSince == 0) clipUnlistedSince = now;
        boolean due;
        synchronized (clipRegistration) { due = clipRegistration.due(identity != null, listed, now); }
        try {
            if (removable)
                requestJson("POST", PUBLIC_NODE_URL + "/api/auth/devices/remove",
                        new JSONObject().put("device_key", remove), accessToken, langHeader(), signedInEmail, 8000);
            if (due) {
                HttpResult answer = requestJson("POST", PUBLIC_NODE_URL + "/api/auth/devices/register",
                        new JSONObject().put("device_key", identity.entryKey).put("identity_key", identity.publicKey)
                                .put("peer_id", "000000000").put("signal_host", identity.entryHost).put("signal_port", 9099)
                                .put("device_name", clipName).put("platform", "clip").put("can_host", false),
                        accessToken, langHeader(), signedInEmail, 10000);
                // Only the status: the answer may repeat what belongs to the account.
                if (answer.status / 100 != 2)
                    android.util.Log.w("YunDeskClip", "The account service did not take the clipboard entry: " + answer.status);
            }
        } catch (Exception ignored) {
            // The next list shows that it is still missing.
        }
        if (!isSignedIn()) return; // Signed out while the request was running.
        clipEntries = entries;
        ++clipRevision;
    }

    boolean isSignedIn() {
        return !signedInEmail.isEmpty() && (!token.isEmpty() || !refreshToken.isEmpty());
    }

    String signedInEmail() {
        return signedInEmail;
    }

    /** The address that the service has checked, or empty. Rights depend on this one, not on the label. */
    String verifiedEmail() { return isSignedIn() ? verifiedEmail : ""; }
    String signedInUid() { return isSignedIn() ? signedInUid : ""; }
    static String verifiedEmail(JSONObject user) {
        JSONArray identities = user == null ? null : user.optJSONArray("identities");
        for (int i = 0; identities != null && i < identities.length(); i++) {
            JSONObject item = identities.optJSONObject(i);
            if (item == null || !"email".equals(item.optString("provider"))) continue;
            String address = item.optString("display").trim();
            if (address.contains("@") && !address.contains("*")) return address;
        }
        return "";
    }

    /** Asks for the address if this session does not have it yet. */
    private void learnVerifiedEmail(String accessToken) {
        long now = android.os.SystemClock.elapsedRealtime();
        String uid = signedInUid;
        if (verifiedKnown || !isSignedIn() || uid.isEmpty() || (verifiedAt != 0 && now - verifiedAt < 600_000)) return;
        verifiedAt = now;
        try {
            HttpResult answer = requestJson("GET", IYUNCI_ISSUER + "/v1/me", null, accessToken, langHeader(), null, 8000);
            if (answer.status == 200 && answer.json != null) takeVerifiedEmail(uid, answer.json.optJSONObject("data"));
        } catch (Exception ignored) {
            // The next list asks again.
        }
    }
    synchronized void takeVerifiedEmail(String uid, JSONObject user) {
        // Somebody else may have signed in meanwhile.
        if (user == null || !isSignedIn() || !uid.equals(signedInUid) || !uid.equals(cleanJsonStr(user, "uid"))) return;
        verifiedEmail = verifiedEmail(user);
        verifiedKnown = true;
        prefs.edit().putString(KEY_VERIFIED, verifiedEmail).apply();
    }

    boolean hasSsoCandidate() {
        return !isSignedIn() && !ssoCandidateToken.isEmpty() && !ssoCandidateLabel.isEmpty();
    }

    String ssoCandidateLabel() {
        return ssoCandidateLabel;
    }

    boolean lastSendWasPhone() {
        return lastSendWasPhone;
    }

    int cooldownSeconds() {
        return cooldownSeconds;
    }

    boolean isBusy() {
        return busy;
    }

    String buildManageAccountUrl() {
        if (token != null && token.startsWith("eyJ")) {
            try {
                return IYUNCI_ISSUER + "/account?token=" + URLEncoder.encode(token, "UTF-8") + "&app_id=" + IYUNCI_APP_ID;
            } catch (Exception ignored) {
            }
        }
        return IYUNCI_ISSUER + "/account";
    }

    private synchronized void saveSession(String uid, String label, String verified, String accessTok, String refreshTok, long expSec) {
        this.signedInUid = uid != null ? uid : "";
        this.signedInEmail = label != null ? label : "";
        // Null: it is still to be learned.
        this.verifiedKnown = verified != null;
        this.verifiedEmail = verified == null ? "" : verified;
        this.token = accessTok != null ? accessTok : "";
        this.refreshToken = refreshTok != null ? refreshTok : "";
        this.expiresAtSec = expSec;
        SharedPreferences.Editor editor = prefs.edit()
                .putString(KEY_UID, this.signedInUid)
                .putString(KEY_EMAIL, this.signedInEmail)
                .putLong(KEY_EXPIRES_AT, this.expiresAtSec);
        if (verifiedKnown) editor.putString(KEY_VERIFIED, verifiedEmail);
        else editor.remove(KEY_VERIFIED);
        if (!this.signedInEmail.isEmpty()) {
            editor.putString("last_email", this.signedInEmail);
        }
        writeSecret(editor, SECRET_SCOPE, KEY_FALLBACK_TOKEN, this.token);
        writeSecret(editor, SECRET_REFRESH_SCOPE, KEY_FALLBACK_REFRESH, this.refreshToken);
        editor.apply();
    }

    private synchronized void clearSession() {
        this.signedInUid = "";
        this.signedInEmail = "";
        this.verifiedEmail = "";
        this.verifiedKnown = false;
        this.token = "";
        this.refreshToken = "";
        this.expiresAtSec = 0L;
        this.clipEntries = null;
        this.clipUnlistedSince = 0;
        SharedPreferences.Editor editor = prefs.edit()
                .remove(KEY_UID)
                .remove(KEY_EMAIL)
                .remove(KEY_VERIFIED)
                .remove(KEY_EXPIRES_AT);
        writeSecret(editor, SECRET_SCOPE, KEY_FALLBACK_TOKEN, "");
        writeSecret(editor, SECRET_REFRESH_SCOPE, KEY_FALLBACK_REFRESH, "");
        editor.apply();
    }

    private void startCooldown(int seconds) {
        mainHandler.removeCallbacks(cooldownTick);
        cooldownSeconds = Math.max(0, seconds);
        notifyChanged();
        if (cooldownSeconds > 0) {
            mainHandler.postDelayed(cooldownTick, 1000L);
        }
    }

    private static final class ClassifiedAccount {
        final boolean valid;
        final boolean isPhone;
        final String normalized;
        ClassifiedAccount(boolean valid, boolean isPhone, String normalized) {
            this.valid = valid;
            this.isPhone = isPhone;
            this.normalized = normalized;
        }
    }

    private static ClassifiedAccount classifyInput(String raw) {
        if (raw == null) return new ClassifiedAccount(false, false, "");
        String trimmed = raw.trim();
        if (trimmed.isEmpty()) return new ClassifiedAccount(false, false, "");
        if (trimmed.contains("@")) {
            String lower = trimmed.toLowerCase(Locale.ROOT);
            int at = lower.indexOf('@');
            int dot = lower.lastIndexOf('.');
            if (at > 0 && dot > at + 1 && dot + 1 < lower.length()) {
                return new ClassifiedAccount(true, false, lower);
            }
            return new ClassifiedAccount(false, false, "");
        }
        boolean hasPlus = trimmed.startsWith("+");
        StringBuilder digits = new StringBuilder();
        for (int i = hasPlus ? 1 : 0; i < trimmed.length(); i++) {
            char c = trimmed.charAt(i);
            if (Character.isDigit(c)) {
                digits.append(c);
            } else if (c == ' ' || c == '-') {
                continue;
            } else {
                return new ClassifiedAccount(false, false, "");
            }
        }
        String d = digits.toString();
        if (hasPlus) {
            if (d.length() >= 7 && d.length() <= 15) {
                if (d.length() == 13 && d.startsWith("861")) {
                    return new ClassifiedAccount(true, true, d.substring(2));
                }
                return new ClassifiedAccount(true, true, "+" + d);
            }
            return new ClassifiedAccount(false, false, "");
        }
        if (d.length() == 11 && d.startsWith("1")) {
            return new ClassifiedAccount(true, true, d);
        }
        return new ClassifiedAccount(false, false, "");
    }

    private static String extractUserLabel(JSONObject userObj, String fallback) {
        if (userObj != null) {
            String pm = userObj.optString("phone_masked", "").trim();
            boolean preferEmail = fallback != null && fallback.contains("@");
            if (!pm.isEmpty() && !preferEmail) return pm;
            JSONArray ids = userObj.optJSONArray("identities");
            if (ids != null) {
                String phoneDisp = "";
                String emailDisp = "";
                String anyDisp = "";
                for (int i = 0; i < ids.length(); i++) {
                    JSONObject item = ids.optJSONObject(i);
                    if (item == null) continue;
                    String prov = item.optString("provider", "");
                    String disp = item.optString("display", "").trim();
                    if (disp.isEmpty()) continue;
                    if (anyDisp.isEmpty()) anyDisp = disp;
                    if ("phone".equals(prov) && phoneDisp.isEmpty()) phoneDisp = disp;
                    if ("email".equals(prov) && emailDisp.isEmpty()) emailDisp = disp;
                }
                if (preferEmail && !emailDisp.isEmpty()) return emailDisp;
                if (!phoneDisp.isEmpty()) return phoneDisp;
                if (!emailDisp.isEmpty()) return emailDisp;
                if (!anyDisp.isEmpty() && (fallback == null || fallback.isEmpty())) return anyDisp;
            }
            if (fallback != null && !fallback.isEmpty()) return fallback;
            String nick = userObj.optString("nickname", "").trim();
            if (!nick.isEmpty()) return nick;
            if (!pm.isEmpty()) return pm;
            String uid = userObj.optString("uid", "").trim();
            if (uid.length() >= 8) return "UID:" + uid.substring(0, 8);
        }
        return (fallback != null && !fallback.isEmpty()) ? fallback : L10n.tr("云磁统一账户");
    }

    private static String localizeReason(String reason, String serverMsg, String fallback) {
        if (serverMsg != null && !serverMsg.trim().isEmpty()) {
            return serverMsg.trim();
        }
        if (reason == null) return fallback;
        switch (reason) {
            case "INVALID_EMAIL":
            case "INVALID_ACCOUNT":
                return L10n.tr("请输入有效的邮箱地址");
            case "DISPOSABLE_EMAIL":
                return L10n.tr("不支持临时邮箱，请使用常用邮箱登录");
            case "COOLDOWN":
                return L10n.tr("发送过于频繁，请稍后再试");
            case "RATE_LIMITED":
            case "TOO_MANY_ATTEMPTS":
                return L10n.tr("尝试次数过多，请稍后再试");
            case "CODE_EXPIRED":
                return L10n.tr("验证码已过期，请重新获取");
            case "INVALID_CODE":
                return L10n.tr("验证码不正确，请核对后重试");
            default:
                return fallback;
        }
    }

    private static final class HttpResult {
        final int status;
        final JSONObject json;
        HttpResult(int status, JSONObject json) {
            this.status = status;
            this.json = json;
        }
    }

    private static HttpResult requestJson(String method, String fullUrl, JSONObject payload,
                                          String bearerToken, String langHdr, String accountLabel,
                                          int timeoutMs) throws Exception {
        HttpsURLConnection conn = (HttpsURLConnection) new URL(fullUrl).openConnection();
        try {
            conn.setRequestMethod(method);
            conn.setConnectTimeout(timeoutMs);
            conn.setReadTimeout(timeoutMs);
            conn.setRequestProperty("Accept", "application/json");
            if (langHdr != null && !langHdr.isEmpty()) {
                conn.setRequestProperty("X-Lang", langHdr);
            }
            if (bearerToken != null && !bearerToken.isEmpty()) {
                conn.setRequestProperty("Authorization", "Bearer " + bearerToken);
            }
            if (accountLabel != null && !accountLabel.isEmpty()) {
                boolean asciiOnly = true;
                for (int i = 0; i < accountLabel.length(); i++) {
                    char ch = accountLabel.charAt(i);
                    if (ch < 0x20 || ch > 0x7e) { asciiOnly = false; break; }
                }
                conn.setRequestProperty("X-Account-Label",
                        asciiOnly ? accountLabel : URLEncoder.encode(accountLabel, "UTF-8"));
            }
            if (payload != null && !"GET".equals(method)) {
                conn.setDoOutput(true);
                conn.setRequestProperty("Content-Type", "application/json; charset=utf-8");
                byte[] bodyBytes = payload.toString().getBytes(StandardCharsets.UTF_8);
                conn.setFixedLengthStreamingMode(bodyBytes.length);
                try (OutputStream os = conn.getOutputStream()) {
                    os.write(bodyBytes);
                }
            }
            int code = conn.getResponseCode();
            InputStream is = (code >= 200 && code < 400) ? conn.getInputStream() : conn.getErrorStream();
            JSONObject parsed = null;
            if (is != null) {
                try (InputStream in = is; ByteArrayOutputStream bos = new ByteArrayOutputStream()) {
                    byte[] buf = new byte[2048];
                    int n;
                    while ((n = in.read(buf)) != -1) bos.write(buf, 0, n);
                    String raw = new String(bos.toByteArray(), StandardCharsets.UTF_8).trim();
                    if (!raw.isEmpty()) parsed = new JSONObject(raw);
                } catch (Exception ignored) {
                }
            }
            return new HttpResult(code, parsed);
        } finally {
            conn.disconnect();
        }
    }

    private String langHeader() {
        return Locale.getDefault().getLanguage().startsWith("zh") ? "zh" : "en";
    }

    private String trySilentSsoRecoverySync(String fallbackUid, String fallbackEmail) {
        LinkedHashSet<String> candidates = new LinkedHashSet<>();
        String local = sanitizeToken(IyunciSsoShare.localToken(appContext));
        if (local.length() >= 20) candidates.add(local);
        for (String other : IyunciSsoShare.readAllFromOtherApps(appContext)) {
            String clean = sanitizeToken(other);
            if (clean.length() >= 20) candidates.add(clean);
        }
        if (candidates.isEmpty()) return null;
        final String devName = (Build.MANUFACTURER + " " + Build.MODEL).trim();
        for (String candTok : candidates) {
            try {
                JSONObject dev = new JSONObject();
                dev.put("device_id", deviceId);
                dev.put("device_group", IyunciSsoShare.deviceGroup(appContext));
                dev.put("device_name", devName.isEmpty() ? "YunDesk Android" : devName);
                dev.put("platform", "android");

                JSONObject req = new JSONObject();
                req.put("device_sso_token", candTok);
                req.put("app_id", IYUNCI_APP_ID);
                req.put("device", dev);

                HttpResult res = requestJson("POST", IYUNCI_ISSUER + "/v1/auth/sso/exchange", req, null, langHeader(), null, 12000);
                if (res.status == 200 && res.json != null && res.json.optJSONObject("data") != null) {
                    JSONObject d = res.json.optJSONObject("data");
                    String newAt = cleanJsonStr(d, "access_token");
                    String newRt = cleanJsonStr(d, "refresh_token");
                    String newSso = cleanJsonStr(d, "device_sso_token");
                    int ttl = Math.max(60, d.optInt("expires_in", 7200));
                    JSONObject userObj = d.optJSONObject("user");
                    String uid = cleanJsonStr(userObj, "uid");
                    if (uid.isEmpty()) uid = fallbackUid != null ? fallbackUid : "";
                    String label = extractUserLabel(userObj, fallbackEmail);
                    // The same account as before. What was proved about it still holds.
                    String verified = verifiedEmail(userObj), before = verifiedEmail;
                    if (!before.isEmpty() && !uid.isEmpty() && uid.equals(fallbackUid)) verified = before;
                    if (!newAt.isEmpty()) {
                        IyunciSsoShare.publish(appContext, !newSso.isEmpty() ? newSso : candTok);
                        saveSession(uid, label, verified, newAt, newRt, (System.currentTimeMillis() / 1000L) + ttl);
                        try {
                            JSONObject hb = new JSONObject().put("account", label);
                            requestJson("POST", PUBLIC_NODE_URL + "/api/auth/heartbeat", hb, newAt, langHeader(), label, 8000);
                        } catch (Exception ignored) {
                        }
                        return newAt;
                    }
                }
            } catch (Exception ignored) {
            }
        }
        return null;
    }

    private String ensureFreshAccessTokenSync(boolean forceRefresh) {
        String curTok;
        String curRefresh;
        long exp;
        String uid;
        String email;
        synchronized (this) {
            curTok = sanitizeToken(this.token);
            curRefresh = sanitizeToken(this.refreshToken);
            exp = this.expiresAtSec;
            uid = this.signedInUid;
            email = this.signedInEmail;
        }
        long now = System.currentTimeMillis() / 1000L;
        if (!forceRefresh && !curTok.isEmpty() && exp > now + 300L) {
            return curTok;
        }
        boolean definitiveAuthFailure = false;
        if (curRefresh.length() >= 20) {
            try {
                JSONObject req = new JSONObject();
                req.put("refresh_token", curRefresh);
                HttpResult res = requestJson("POST", IYUNCI_ISSUER + "/v1/auth/refresh", req, null, langHeader(), null, 12000);
                if (res.status == 400 || res.status == 401 || res.status == 403) {
                    definitiveAuthFailure = true;
                } else if (res.status == 200 && res.json != null) {
                    JSONObject data = res.json.optJSONObject("data");
                    if (data != null) {
                        String newAt = cleanJsonStr(data, "access_token");
                        String rotatedRt = cleanJsonStr(data, "refresh_token");
                        String effectiveRt = rotatedRt.length() >= 20 ? rotatedRt : curRefresh;
                        int ttl = Math.max(60, data.optInt("expires_in", 7200));
                        if (!newAt.isEmpty()) {
                            saveSession(uid, email, verifiedKnown ? verifiedEmail : null, newAt, effectiveRt, (System.currentTimeMillis() / 1000L) + ttl);
                            try {
                                JSONObject hb = new JSONObject().put("account", email);
                                requestJson("POST", PUBLIC_NODE_URL + "/api/auth/heartbeat", hb, newAt, langHeader(), email, 8000);
                            } catch (Exception ignored) {
                            }
                            return newAt;
                        }
                    }
                }
            } catch (Exception ignored) {
                // Transient network error: keep curTok if not forced
                if (!forceRefresh && !curTok.isEmpty()) return curTok;
            }
        } else {
            definitiveAuthFailure = forceRefresh || curTok.isEmpty() || exp <= now;
        }

        if (definitiveAuthFailure || forceRefresh) {
            String recovered = trySilentSsoRecoverySync(uid, email);
            if (recovered != null && !recovered.isEmpty()) {
                return recovered;
            }
            if (definitiveAuthFailure) {
                clearSession();
                mainHandler.post(this::notifyChanged);
                return null;
            }
        }
        return curTok;
    }

    void probeCrossAppSso() {
        if (isSignedIn()) return;
        executor.execute(() -> {
            LinkedHashSet<String> candidates = new LinkedHashSet<>(IyunciSsoShare.readAllFromOtherApps(appContext));
            String local = IyunciSsoShare.localToken(appContext);
            if (local != null && !local.isEmpty()) {
                candidates.add(local);
            }
            String foundTok = "";
            String foundLabel = "";
            for (String cand : candidates) {
                if (cand == null || cand.length() < 20) continue;
                try {
                    String url = IYUNCI_ISSUER + "/v1/auth/sso/peek?token=" + URLEncoder.encode(cand, "UTF-8");
                    HttpResult res = requestJson("GET", url, null, null, langHeader(), null, 8000);
                    if (res.status == 200 && res.json != null) {
                        JSONObject d = res.json.optJSONObject("data");
                        if (d != null && d.optBoolean("valid", false)) {
                            String label = d.optString("phone_masked", "").trim();
                            if (label.isEmpty()) label = d.optString("nickname", "").trim();
                            if (label.isEmpty()) label = L10n.tr("云磁已登录账号");
                            foundTok = cand;
                            foundLabel = label;
                            break;
                        }
                    }
                } catch (Exception ignored) {
                }
            }
            final String fTok = foundTok;
            final String fLabel = foundLabel;
            mainHandler.post(() -> {
                ssoCandidateToken = fTok;
                ssoCandidateLabel = fLabel;
                notifyChanged();
            });
        });
    }

    void loginWithSso(Consumer<String> onResult) {
        final String candTok = this.ssoCandidateToken;
        final String candLbl = this.ssoCandidateLabel;
        if (candTok == null || candTok.isEmpty()) {
            onResult.accept(L10n.tr("本机免登凭证已失效，请使用验证码登录"));
            return;
        }
        if (busy) return;
        busy = true;
        notifyChanged();
        final String devName = (Build.MANUFACTURER + " " + Build.MODEL).trim();
        executor.execute(() -> {
            String err = null;
            String uid = "";
            String label = candLbl;
            String newAt = "", verified = "";
            String newRt = "";
            long expSec = 0L;
            try {
                JSONObject dev = new JSONObject();
                dev.put("device_id", deviceId);
                dev.put("device_group", IyunciSsoShare.deviceGroup(appContext));
                dev.put("device_name", devName.isEmpty() ? "YunDesk Android" : devName);
                dev.put("platform", "android");

                JSONObject req = new JSONObject();
                req.put("device_sso_token", candTok);
                req.put("app_id", IYUNCI_APP_ID);
                req.put("device", dev);

                HttpResult res = requestJson("POST", IYUNCI_ISSUER + "/v1/auth/sso/exchange", req, null, langHeader(), null, 15000);
                if (res.status == 200 && res.json != null && res.json.optJSONObject("data") != null) {
                    JSONObject d = res.json.optJSONObject("data");
                    newAt = cleanJsonStr(d, "access_token");
                    newRt = cleanJsonStr(d, "refresh_token");
                    String rotatedSso = cleanJsonStr(d, "device_sso_token");
                    int ttl = Math.max(60, d.optInt("expires_in", 7200));
                    expSec = (System.currentTimeMillis() / 1000L) + ttl;
                    JSONObject userObj = d.optJSONObject("user");
                    uid = cleanJsonStr(userObj, "uid");
                    label = extractUserLabel(userObj, candLbl);
                    verified = verifiedEmail(userObj);
                    if (!newAt.isEmpty()) {
                        IyunciSsoShare.publish(appContext, !rotatedSso.isEmpty() ? rotatedSso : candTok);
                        try {
                            JSONObject hb = new JSONObject().put("account", label);
                            requestJson("POST", PUBLIC_NODE_URL + "/api/auth/heartbeat", hb, newAt, langHeader(), label, 10000);
                        } catch (Exception ignored) {
                        }
                    } else {
                        err = L10n.tr("免登授权失败，请使用验证码登录");
                    }
                } else {
                    String reason = res.json != null ? res.json.optString("reason", "") : "";
                    String msg = res.json != null ? res.json.optString("message", "") : "";
                    err = localizeReason(reason, msg, L10n.tr("免登凭证已过期，请使用验证码登录"));
                }
            } catch (Exception e) {
                err = L10n.tr("网络请求失败，请检查网络连接");
            }
            final String fErr = err;
            final String fUid = uid;
            final String fLabel = label, fVerified = verified;
            final String fAt = newAt;
            final String fRt = newRt;
            final long fExp = expSec;
            mainHandler.post(() -> {
                busy = false;
                if (fErr == null && !fAt.isEmpty()) {
                    lastDevicesError = "";
                    lastDevicesAuthExpired = false;
                    saveSession(fUid, fLabel, fVerified, fAt, fRt, fExp);
                    fetchDevices(null);
                } else {
                    ssoCandidateToken = "";
                    ssoCandidateLabel = "";
                }
                notifyChanged();
                onResult.accept(fErr);
            });
        });
    }

    void sendCode(String rawInput, Consumer<String> onResult) {
        final ClassifiedAccount acc = classifyInput(rawInput);
        if (!acc.valid || acc.isPhone) {
            onResult.accept(L10n.tr("请输入有效的邮箱地址"));
            return;
        }
        if (busy || cooldownSeconds > 0) return;
        busy = true;
        lastSendWasPhone = acc.isPhone;
        notifyChanged();
        final String lang = langHeader();
        executor.execute(() -> {
            String err = null;
            int cd = 60;
            try {
                JSONObject req = new JSONObject();
                req.put("app_id", IYUNCI_APP_ID);
                if (acc.isPhone) {
                    req.put("phone", acc.normalized);
                } else {
                    req.put("email", acc.normalized);
                }
                String path = acc.isPhone ? "/v1/auth/sms/send" : "/v1/auth/email/send";
                HttpResult res = requestJson("POST", IYUNCI_ISSUER + path, req, null, lang, null, 15000);
                if (res.status == 200 && res.json != null && res.json.optInt("code", 0) == 200) {
                    cd = 60;
                } else {
                    String reason = res.json != null ? res.json.optString("reason", "") : "";
                    String msg = res.json != null ? res.json.optString("message", "") : "";
                    err = localizeReason(reason, msg, L10n.tr("验证码发送失败，请稍后重试"));
                }
            } catch (Exception e) {
                err = L10n.tr("网络请求失败，请检查网络连接");
            }
            final String finalErr = err;
            final int finalCd = cd;
            mainHandler.post(() -> {
                busy = false;
                if (finalErr == null) {
                    startCooldown(finalCd);
                } else {
                    notifyChanged();
                }
                onResult.accept(finalErr);
            });
        });
    }

    void verifyCode(String rawInput, String rawCode, Consumer<String> onResult) {
        final ClassifiedAccount acc = classifyInput(rawInput);
        final String code = rawCode == null ? "" : rawCode.replaceAll("[^0-9]", "");
        if (!acc.valid || acc.isPhone || code.length() != 6) {
            onResult.accept(L10n.tr("请输入邮箱地址和 6 位数字验证码"));
            return;
        }
        if (busy) return;
        busy = true;
        notifyChanged();
        final String devName = (Build.MANUFACTURER + " " + Build.MODEL).trim();
        final String lang = langHeader();
        executor.execute(() -> {
            String err = null;
            String uid = "";
            String newAt = "";
            String newRt = "";
            long expSec = 0L;
            String verifiedLabel = acc.normalized, verified = "";
            try {
                JSONObject dev = new JSONObject();
                dev.put("device_id", deviceId);
                dev.put("device_group", IyunciSsoShare.deviceGroup(appContext));
                dev.put("device_name", devName.isEmpty() ? "YunDesk Android" : devName);
                dev.put("platform", "android");

                JSONObject req = new JSONObject();
                req.put("app_id", IYUNCI_APP_ID);
                req.put("code", code);
                req.put("device", dev);
                if (acc.isPhone) {
                    req.put("phone", acc.normalized);
                } else {
                    req.put("email", acc.normalized);
                }
                String path = acc.isPhone ? "/v1/auth/login/phone" : "/v1/auth/login/email";
                HttpResult res = requestJson("POST", IYUNCI_ISSUER + path, req, null, lang, null, 15000);
                if (res.status == 200 && res.json != null && res.json.optJSONObject("data") != null) {
                    JSONObject d = res.json.optJSONObject("data");
                    newAt = cleanJsonStr(d, "access_token");
                    newRt = cleanJsonStr(d, "refresh_token");
                    String ssoTok = cleanJsonStr(d, "device_sso_token");
                    int ttl = Math.max(60, d.optInt("expires_in", 7200));
                    expSec = (System.currentTimeMillis() / 1000L) + ttl;
                    JSONObject userObj = d.optJSONObject("user");
                    uid = cleanJsonStr(userObj, "uid");
                    verifiedLabel = extractUserLabel(userObj, acc.normalized);
                    // The code that was sent to it proves an address.
                    verified = acc.isPhone ? verifiedEmail(userObj) : acc.normalized;
                    if (!newAt.isEmpty()) {
                        if (!ssoTok.isEmpty()) {
                            IyunciSsoShare.publish(appContext, ssoTok);
                        }
                        try {
                            JSONObject hb = new JSONObject().put("account", verifiedLabel);
                            requestJson("POST", PUBLIC_NODE_URL + "/api/auth/heartbeat", hb, newAt, lang, verifiedLabel, 10000);
                        } catch (Exception ignored) {
                        }
                    } else {
                        err = L10n.tr("验证码不正确，请核对后重试");
                    }
                } else {
                    String reason = res.json != null ? res.json.optString("reason", "") : "";
                    String msg = res.json != null ? res.json.optString("message", "") : "";
                    err = localizeReason(reason, msg, L10n.tr("验证码不正确，请核对后重试"));
                }
            } catch (Exception e) {
                err = L10n.tr("网络请求失败，请检查网络连接");
            }
            final String finalErr = err;
            final String finalUid = uid;
            final String finalAt = newAt;
            final String finalRt = newRt;
            final long finalExp = expSec;
            final String finalLabel = verifiedLabel, finalVerified = verified;
            mainHandler.post(() -> {
                busy = false;
                if (finalErr == null && !finalAt.isEmpty()) {
                    lastDevicesError = "";
                    lastDevicesAuthExpired = false;
                    saveSession(finalUid, finalLabel, finalVerified, finalAt, finalRt, finalExp);
                    fetchDevices(null);
                }
                notifyChanged();
                onResult.accept(finalErr);
            });
        });
    }

    void heartbeat(Consumer<Boolean> onResult) {
        if (!isSignedIn()) {
            if (onResult != null) onResult.accept(false);
            return;
        }
        executor.execute(() -> {
            boolean ok = true;
            boolean unauthorized = false;
            String label = this.signedInEmail;
            String tok = ensureFreshAccessTokenSync(false);
            if (tok == null) {
                unauthorized = true;
                ok = false;
            } else if (!tok.isEmpty()) {
                try {
                    JSONObject hb = new JSONObject().put("account", label);
                    HttpResult res = requestJson("POST", PUBLIC_NODE_URL + "/api/auth/heartbeat", hb, tok, langHeader(), label, 10000);
                    if (res.status == 401) {
                        String retried = ensureFreshAccessTokenSync(true);
                        if (retried != null && !retried.isEmpty() && !retried.equals(tok)) {
                            res = requestJson("POST", PUBLIC_NODE_URL + "/api/auth/heartbeat", hb, retried, langHeader(), label, 10000);
                        }
                        if (res.status == 401 && (this.refreshToken == null || this.refreshToken.isEmpty() || retried == null)) {
                            unauthorized = true;
                            ok = false;
                        }
                    } else {
                        ok = (res.status == 200);
                    }
                } catch (Exception ignored) {
                    ok = true;
                }
            }
            final boolean finalOk = ok;
            final boolean finalUnauthorized = unauthorized;
            mainHandler.post(() -> {
                if (finalUnauthorized) {
                    clearSession();
                    notifyChanged();
                }
                if (onResult != null) onResult.accept(finalOk);
            });
        });
    }

    void signOut(Runnable onDone) {
        final String currentToken = this.token;
        final String currentRefresh = this.refreshToken;
        clearSession();
        clearCloudDevices();
        prefs.edit().remove("cached_devices_json").apply();
        notifyChanged();
        executor.execute(() -> {
            if (!currentToken.isEmpty()) {
                try {
                    requestJson("POST", PUBLIC_NODE_URL + "/api/auth/logout", new JSONObject(), currentToken, langHeader(), null, 8000);
                } catch (Exception ignored) {
                }
            }
            if (!currentToken.isEmpty() && !currentRefresh.isEmpty()) {
                try {
                    JSONObject req = new JSONObject().put("refresh_token", currentRefresh);
                    requestJson("POST", IYUNCI_ISSUER + "/v1/auth/logout", req, currentToken, langHeader(), null, 8000);
                } catch (Exception ignored) {
                }
            }
            probeCrossAppSso();
            if (onDone != null) mainHandler.post(onDone);
        });
    }

    void deleteAccount(Consumer<Boolean> onResult) {
        if (!isSignedIn()) {
            clearSession();
            notifyChanged();
            if (onResult != null) onResult.accept(true);
            return;
        }
        if (busy) return;
        busy = true;
        notifyChanged();
        executor.execute(() -> {
            boolean ok = false;
            String tok = ensureFreshAccessTokenSync(false);
            if (tok == null) tok = this.token;
            try {
                if (tok != null && tok.startsWith("eyJ")) {
                    HttpResult acRes = requestJson("DELETE", IYUNCI_ISSUER + "/v1/me/apps/" + IYUNCI_APP_ID,
                            null, tok, langHeader(), null, 12000);
                    ok = (acRes.status == 200 || acRes.status == 401 || acRes.status == 404);
                } else {
                    ok = true;
                }
                if (ok && tok != null && !tok.isEmpty()) {
                    try {
                        requestJson("POST", PUBLIC_NODE_URL + "/api/auth/delete-account", new JSONObject(), tok, langHeader(), null, 10000);
                    } catch (Exception ignored) {
                    }
                }
            } catch (Exception ignored) {
            }
            final boolean finalOk = ok;
            mainHandler.post(() -> {
                busy = false;
                if (finalOk) {
                    clearSession();
                    clearCloudDevices();
                }
                notifyChanged();
                if (onResult != null) onResult.accept(finalOk);
            });
        });
    }

    void fetchDevices(Consumer<List<CloudDevice>> onResult) {
        if (!isSignedIn()) {
            if (onResult != null) mainHandler.post(() -> onResult.accept(cloudDevices()));
            return;
        }
        executor.execute(() -> {
            List<CloudDevice> list = new ArrayList<>();
            String fetchErr = "";
            boolean authExpired = false;
            try {
                String tok = ensureFreshAccessTokenSync(false);
                if (tok == null || tok.isEmpty()) {
                    authExpired = true;
                    fetchErr = L10n.tr("云端账号登录已过期，请点击重新登录");
                } else {
                    HttpResult res = requestJson("GET", PUBLIC_NODE_URL + "/api/auth/devices",
                            null, tok, langHeader(), signedInEmail, 10000);
                    if (res.status == 401) {
                        tok = ensureFreshAccessTokenSync(true);
                        if (tok != null && !tok.isEmpty()) {
                            res = requestJson("GET", PUBLIC_NODE_URL + "/api/auth/devices",
                                    null, tok, langHeader(), signedInEmail, 10000);
                        }
                    }
                    if (res.status == 401) {
                        clearSession();
                        authExpired = true;
                        fetchErr = L10n.tr("云端账号登录已过期，请点击重新登录");
                    } else if (res.status == 200 && res.json != null) {
                        JSONArray arr = res.json.optJSONArray("devices");
                        if (arr != null) {
                            learnVerifiedEmail(tok);
                            takeClipEntries(arr, tok);
                            java.util.LinkedHashMap<String, CloudDevice> dedup = new java.util.LinkedHashMap<>();
                            for (int i = 0; i < arr.length(); i++) {
                                JSONObject o = arr.optJSONObject(i);
                                if (o == null) continue;
                                String pid = o.optString("peer_id", "").replaceAll("[^0-9]", "");
                                if (pid.length() != 9) continue;
                                boolean canHost = o.optBoolean("can_host", true);
                                // Clipboard sync's own entries only carry a key, even if the service forgot can_host.
                                if (!canHost || o.optString("device_key", "").startsWith("clip1-")) continue;
                                String h = o.optString("signal_host", OFFICIAL_HOST).trim();
                                int p = o.optInt("signal_port", OFFICIAL_PORT);
                                String devKey = o.optString("device_key", "");
                                boolean isSaved = devKey.startsWith("saved-");
                                long seenAt = o.optLong("last_seen_at", 0L);
                                long seenSec = seenAt > 1_000_000_000_000L ? seenAt / 1000L : seenAt;
                                long nowSec = System.currentTimeMillis() / 1000L;
                                boolean freshOnline = !isSaved
                                        && o.optBoolean("online", false)
                                        && (seenSec <= 0L || (nowSec - seenSec <= 95L));
                                CloudDevice cand = new CloudDevice(
                                        devKey,
                                        pid, h, p,
                                        o.optString("device_name", ""),
                                        o.optString("platform", ""),
                                        true,
                                        freshOnline,
                                        seenAt,
                                        cleanJsonStr(o, "mutual_token")
                                );
                                String endpointKey = pid + "@" + h.toLowerCase(java.util.Locale.ROOT) + ":" + p;
                                CloudDevice prev = dedup.get(endpointKey);
                                if (prev == null) {
                                    dedup.put(endpointKey, cand);
                                } else {
                                    boolean prevSaved = prev.deviceKey != null && prev.deviceKey.startsWith("saved-");
                                    if ((prevSaved && !isSaved) || (prevSaved == isSaved && cand.online && !prev.online)) {
                                        dedup.put(endpointKey, cand);
                                    }
                                }
                            }
                            java.util.Set<String> realNames = new java.util.HashSet<>();
                            java.util.Map<String, CloudDevice> bestAndroidByName = new java.util.HashMap<>();
                            for (CloudDevice d : dedup.values()) {
                                if (d.deviceKey != null && !d.deviceKey.startsWith("saved-")
                                        && d.deviceName != null && !d.deviceName.trim().isEmpty()) {
                                    String nl = d.deviceName.trim().toLowerCase(java.util.Locale.ROOT);
                                    realNames.add(nl);
                                    if ("android".equalsIgnoreCase(d.platform)) {
                                        CloudDevice curBest = bestAndroidByName.get(nl);
                                        if (curBest == null
                                                || (d.online && !curBest.online)
                                                || (d.online == curBest.online && d.lastSeenAt > curBest.lastSeenAt)) {
                                            bestAndroidByName.put(nl, d);
                                        }
                                    }
                                }
                            }
                            for (CloudDevice d : dedup.values()) {
                                boolean isSaved = d.deviceKey != null && d.deviceKey.startsWith("saved-");
                                if (d.deviceName != null && !d.deviceName.trim().isEmpty()) {
                                    String nl = d.deviceName.trim().toLowerCase(java.util.Locale.ROOT);
                                    if (isSaved && realNames.contains(nl)) {
                                        continue;
                                    }
                                    if (!isSaved && "android".equalsIgnoreCase(d.platform)) {
                                        CloudDevice best = bestAndroidByName.get(nl);
                                        if (best != null && best != d && !d.online) {
                                            continue;
                                        }
                                    }
                                }
                                list.add(d);
                            }
                        }
                        synchronized (PublicAccountManager.this) {
                            cachedDevices.clear();
                            cachedDevices.addAll(list);
                        }
                        saveCachedDevicesToPrefs(list);
                        java.util.Set<String> prewarmHosts = new java.util.HashSet<>();
                        for (CloudDevice d : list) {
                            if (d.signalHost != null && !d.signalHost.isEmpty()) {
                                prewarmHosts.add(d.signalHost);
                            }
                        }
                        for (String ph : prewarmHosts) {
                            NativeSession.prewarmDns(ph);
                        }
                    } else {
                        fetchErr = L10n.tr("云端设备同步失败，已保留本地缓存");
                    }
                }
            } catch (Exception ignored) {
                fetchErr = L10n.tr("网络异常，已显示本地缓存设备");
            }
            lastDevicesError = fetchErr;
            lastDevicesAuthExpired = authExpired;
            List<CloudDevice> copy = cloudDevices();
            mainHandler.post(() -> {
                notifyChanged();
                if (onResult != null) onResult.accept(copy);
            });
        });
    }

    private final java.util.Set<String> syncedSavedKeys = java.util.Collections.synchronizedSet(new java.util.HashSet<>());

    void registerSavedDevice(String peerId, String signalHost, int signalPort,
                             String deviceName, String platform, Runnable onDone) {
        if (!isSignedIn() || peerId == null || signalHost == null) {
            if (onDone != null) mainHandler.post(onDone);
            return;
        }
        String digits = peerId.replaceAll("[^0-9]", "");
        String h = signalHost.trim();
        int p = (signalPort > 0 && signalPort <= 65535) ? signalPort
                : (OFFICIAL_HOST.equalsIgnoreCase(h) ? OFFICIAL_PORT : 9099);
        if (digits.length() != 9 || h.isEmpty()) {
            if (onDone != null) mainHandler.post(onDone);
            return;
        }
        String devKey = "saved-" + digits + "@" + h + ":" + p;
        synchronized (this) {
            for (CloudDevice existing : cachedDevices) {
                if (digits.equals(existing.peerId)
                        && h.equalsIgnoreCase(existing.signalHost)
                        && p == existing.signalPort) {
                    if (onDone != null) mainHandler.post(onDone);
                    return;
                }
            }
        }
        if (!syncedSavedKeys.add(devKey)) {
            if (onDone != null) mainHandler.post(onDone);
            return;
        }
        String name = (deviceName != null && !deviceName.trim().isEmpty()) ? deviceName.trim() : digits;
        String plat = (platform != null && !platform.trim().isEmpty()) ? platform.trim() : "desktop";
        executor.execute(() -> {
            try {
                String tok = ensureFreshAccessTokenSync(false);
                if (tok != null && !tok.isEmpty()) {
                    JSONObject body = new JSONObject()
                            .put("device_key", devKey)
                            .put("peer_id", digits)
                            .put("signal_host", h)
                            .put("signal_port", p)
                            .put("device_name", name)
                            .put("platform", plat)
                            .put("can_host", true);
                    requestJson("POST", PUBLIC_NODE_URL + "/api/auth/devices/register",
                            body, tok, langHeader(), signedInEmail, 10000);
                }
            } catch (Exception ignored) {
                syncedSavedKeys.remove(devKey);
            }
            if (onDone != null) {
                fetchDevices(ignored -> onDone.run());
            }
        });
    }

    synchronized String localAndroidHostDeviceKey() {
        String key = prefs.getString("android_host_device_key", "");
        if (key == null || !key.startsWith("android-yd-") || key.length() < 20) {
            key = "android-yd-" + UUID.randomUUID().toString().replace("-", "").substring(0, 24);
            prefs.edit().putString("android_host_device_key", key).apply();
        }
        return key;
    }

    void registerLocalHostDevice(String peerId, String signalHost, int signalPort,
                                 String deviceName, String hostPassword, Runnable onDone) {
        if (!isSignedIn() || peerId == null || signalHost == null) {
            if (onDone != null) mainHandler.post(onDone);
            return;
        }
        String digits = peerId.replaceAll("[^0-9]", "");
        String h = signalHost.trim();
        int p = (signalPort > 0 && signalPort <= 65535) ? signalPort
                : (OFFICIAL_HOST.equalsIgnoreCase(h) ? OFFICIAL_PORT : 9099);
        if (digits.length() != 9 || h.isEmpty()) {
            if (onDone != null) mainHandler.post(onDone);
            return;
        }
        final String devKey = localAndroidHostDeviceKey();
        final String legacyKey = "android-" + digits;
        final String name = (deviceName != null && !deviceName.trim().isEmpty()) ? deviceName.trim() : "Android";
        final String mutualTok = (hostPassword != null && !hostPassword.isEmpty())
                ? ServerEndpointShield.sealMutualPass(signedInEmail, digits, hostPassword)
                : "";
        executor.execute(() -> {
            try {
                String tok = ensureFreshAccessTokenSync(false);
                if (tok != null && !tok.isEmpty()) {
                    JSONObject body = new JSONObject()
                            .put("device_key", devKey)
                            .put("peer_id", digits)
                            .put("signal_host", h)
                            .put("signal_port", p)
                            .put("device_name", name)
                            .put("platform", "android")
                            .put("can_host", true)
                            .put("mutual_token", mutualTok);
                    ClipEngine.Identity identity = clipIdentity;
                    if (identity != null) body.put("identity_key", identity.publicKey);
                    requestJson("POST", PUBLIC_NODE_URL + "/api/auth/devices/register",
                            body, tok, langHeader(), signedInEmail, 10000);
                    // Clean up any legacy per-peerId "android-<digits>" card so only one phone card exists.
                    JSONObject rmLegacy = new JSONObject().put("device_key", legacyKey);
                    requestJson("POST", PUBLIC_NODE_URL + "/api/auth/devices/remove",
                            rmLegacy, tok, langHeader(), signedInEmail, 6000);
                }
            } catch (Exception ignored) {
            }
            if (onDone != null) {
                fetchDevices(ignored -> onDone.run());
            }
        });
    }

    void unregisterLocalHostDevice(String peerId) {
        if (!isSignedIn()) return;
        markDeviceOffline(localAndroidHostDeviceKey());
        if (peerId != null) {
            String digits = peerId.replaceAll("[^0-9]", "");
            if (digits.length() == 9) {
                markDeviceOffline("android-" + digits);
            }
        }
    }

    void markDeviceOffline(String deviceKey) {
        if (!isSignedIn() || deviceKey == null || deviceKey.trim().isEmpty()) return;
        final String key = deviceKey.trim();
        executor.execute(() -> {
            try {
                String tok = ensureFreshAccessTokenSync(false);
                if (tok != null && !tok.isEmpty()) {
                    JSONObject body = new JSONObject().put("device_key", key);
                    requestJson("POST", PUBLIC_NODE_URL + "/api/auth/devices/offline",
                            body, tok, langHeader(), signedInEmail, 8000);
                }
            } catch (Exception ignored) {
            }
            fetchDevices(null);
        });
    }

    void removeDevice(String deviceKey, Runnable onDone) {
        if (!isSignedIn() || deviceKey == null || deviceKey.trim().isEmpty()) {
            if (onDone != null) mainHandler.post(onDone);
            return;
        }
        executor.execute(() -> {
            try {
                String tok = ensureFreshAccessTokenSync(false);
                if (tok != null && !tok.isEmpty()) {
                    JSONObject body = new JSONObject().put("device_key", deviceKey.trim());
                    requestJson("POST", PUBLIC_NODE_URL + "/api/auth/devices/remove",
                            body, tok, langHeader(), signedInEmail, 10000);
                }
            } catch (Exception ignored) {
            }
            fetchDevices(ignored -> {
                if (onDone != null) onDone.run();
            });
        });
    }
}

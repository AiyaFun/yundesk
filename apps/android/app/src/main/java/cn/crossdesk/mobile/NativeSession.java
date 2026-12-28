package cn.crossdesk.mobile;

import android.content.Context;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.util.Base64;
import android.view.DragAndDropPermissions;
import android.view.Surface;
import org.json.JSONArray;
import org.json.JSONObject;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.KeyStore;
import java.security.cert.X509Certificate;
import java.util.ArrayDeque;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.TimeUnit;
import javax.net.ssl.TrustManager;
import javax.net.ssl.TrustManagerFactory;
import javax.net.ssl.X509TrustManager;

final class NativeSession implements AutoCloseable {
    static final int MAX_CLIPBOARD_BYTES = 2 * 1024 * 1024;
    static { System.loadLibrary("crossdesk_android"); }
    interface Listener {
        void status(String message);
        void connected();
        void ended(String reason);
        default void connectionLost(int status, String reason) { ended(reason); }
        void data(JSONObject message);
        default void cursorChanged(int shape, RemoteCursorBitmap bitmap) { }
        default void videoSize(int width, int height) { }
        default void videoSize(int width, int height, int displayId) {
            videoSize(width, height);
        }
        default void firstFrame() { }
        void clipboard(String text);
        void statistics(RemoteNetworkStatistics.Snapshot value);
        default void fileTransfer(String name,double progress,boolean sending,File received) { }
        default void remoteFiles(JSONObject message) { }
        default void remoteTerminal(JSONObject message) { }
        default void controlFeedback(String message) { }
        default void phoneChanged(boolean turnedOn) { }
        default void privacyChanged() { }
        default void displayResolutionFailed(long requestId) { }
        default void signaling(int state, String deviceId) { }
        default void signalingEnded(String reason) { ended(reason); }
        default void presence(JSONObject message) { }
        default void announcement(JSONObject message) { }
        default void announcementFailed(String requestId) { }
        default void hostKeyChanged(String expected, String observed) { ended(L10n.tr("直连证书无效")); }
        default void passwordRejected() { ended(L10n.tr("远端密码错误")); }
        default void hostConnectionChanged(boolean connected, String peerId) { }
        default void hostMouseEvent(JSONObject action) { }
        default void hostKeyEvent(JSONObject action) { }
        default void hostControlEvent(JSONObject action) { }
        default void hostClipboardEvent(String text) { }
    }
    // Serializes all peer creation/API calls/destruction, including across activities.
    private static final ExecutorService RTC = Executors.newSingleThreadExecutor(r -> new Thread(r, "CrossDesk RTC"));
    private static final ExecutorService AUX = Executors.newSingleThreadExecutor(r -> new Thread(r, "CrossDesk Aux"));
    private static final ScheduledExecutorService KF_SCHED = Executors.newSingleThreadScheduledExecutor(r -> new Thread(r, "CrossDesk KeyFrame"));
    private static final long[] KF_RETRY_MS = {90L, 260L, 700L, 1600L};
    private static volatile String cachedTrustKey;
    private final java.util.List<ScheduledFuture<?>> kfTasks = new java.util.ArrayList<>();
    private volatile boolean firstFrameReceived;
    private volatile long lastA11yWarnAtMs;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Context context;
    private volatile Listener listener;
    private final SecretStore secrets;
    private final RemoteResolutionStore resolutionStore;
    static final String PROXY_PREFERENCE = "signalingProxy";
    final String signalingProxy;
    private final String host, scope;
    private final boolean direct;
    private final String remote;
    private String password, identity = "";
    String expectedKey = "", verifiedKey = "";
    boolean savedCredential;
    private final int port;
    private long handle;
    private boolean remoteUnresponsive;
    // Main-thread state follows the retained peer across Activity recreation.
    private boolean signalingResumePending;
    void markBackgrounded() { signalingResumePending = true; }
    void verifySignaling(boolean canResume) {
        boolean afterBackground = signalingResumePending && canResume;
        if (afterBackground) signalingResumePending = false;
        execute(() -> { if (handle != 0) nVerifySignaling(handle, afterBackground); });
    }
    private boolean signalReady, joining, started;
    private volatile boolean connected, supportsTextInput, supportsRelativeMouse, supportsNativeTouch, supportsNativePen, supportsPreciseWheel;
    private volatile RemoteMouseInput.WheelBackend wheelBackend = RemoteMouseInput.WheelBackend.DEFAULT;
    private volatile boolean macHost;
    /** macOS 的横向滚动以内容右移为正，和 Windows 相反。 */
    boolean horizontalWheelReversed() { return macHost; }
    RemoteMouseInput.WheelBackend wheelBackend() { return wheelBackend; }
    // Checked on submission so releases queued before switching retain their RTC order.
    private volatile boolean viewOnly;
    boolean isViewOnly() { return viewOnly; }
    void setViewOnly(boolean value) {
        viewOnly = value;
        phone.configure(connected, value);
        if (!value) main.post(this::pumpUploadQueue);
    }
    int cursorShape; // Main-thread state survives Activity recreation.
    RemoteCursorBitmap cursorBitmap;
    private int touchDisplay;
    final RemotePrivacyScreen privacyScreen = new RemotePrivacyScreen();
    // Main-thread state, like privacyScreen: a new connection always starts without a phone screen.
    final PhoneSession phone;
    private final android.content.SharedPreferences displayMergePrefs;
    private final String displayMergeKey;
    private int signalState;
    private volatile long signalGeneration;
    private boolean presenceRequested;
    private volatile boolean closed;
    private Runnable pendingCursor;
    private final Runnable applyCursor = () -> {
        Runnable latest;
        synchronized (this) { latest = pendingCursor; pendingCursor = null; }
        if (!closed && latest != null) latest.run();
    };
    private Surface surface;
    private volatile AudioPlayer audio;
    private final SessionDocuments documents;
    private boolean sendingFile;
    private final java.util.concurrent.atomic.AtomicInteger uploadEpoch =
            new java.util.concurrent.atomic.AtomicInteger(0);
    // Only the last queued file in a drop carries its batch's grant for release after staging.
    private record Upload(Uri uri, DragAndDropPermissions releaseAfterRead) {}
    private final ArrayDeque<Upload> uploadQueue = new ArrayDeque<>();
    private final Set<DragAndDropPermissions> activeDropPermissions = new HashSet<>();
    private final Runnable fileTick=new Runnable(){public void run(){
        execute(()->{boolean sending=connected&&handle!=0&&nPumpFiles(handle);if(!closed)main.postDelayed(this,sending?6:1000);});
    }};
    private final RemoteNetworkStatistics networkStatistics=new RemoteNetworkStatistics();
    private final Runnable statisticsTick=new Runnable(){public void run(){
        if(closed)return;
        privacyScreen.tick(android.os.SystemClock.elapsedRealtime());
        listener.privacyChanged();
        listener.statistics(networkStatistics.snapshot(RemoteNetworkStatistics.now()));
        if(!closed)main.postDelayed(this,1000);
    }};
    private final Runnable timeout;

    NativeSession(Context context, String host, int port, String remote, String password, Listener listener) {
        this.context = context.getApplicationContext(); this.listener = listener;
        this.host = host; this.port = port; this.remote = remote; this.password = password;
        signalingProxy = this.context.getSharedPreferences("settings", Context.MODE_PRIVATE).getString(PROXY_PREFERENCE, "");
        timeout = () -> fail(remote.isEmpty() ? L10n.tr("服务器连接超时，请检查服务器地址和网络")
                : L10n.tr("连接超时，请检查设备 ID、服务器及远端在线状态"));
        direct = remote.contains(":");
        scope = host.toLowerCase(java.util.Locale.ROOT) + ":" + port;
        secrets = new SecretStore(this.context);
        resolutionStore = new RemoteResolutionStore(this.context);
        documents = new SessionDocuments(this.context);
        String devicePrefKey = new JSONArray().put(scope).put(remote).toString();
        displayMergePrefs = this.context.getSharedPreferences("display_merge", Context.MODE_PRIVATE);
        displayMergeKey = devicePrefKey;
        phone = new PhoneSession(main, this.context.getSharedPreferences("phone_screen", Context.MODE_PRIVATE),
                devicePrefKey, this::sendPhoneMessage);
        phone.changed = turnedOn -> { if (!closed) this.listener.phoneChanged(turnedOn); };
    }
    boolean displayMergeEnabled() { return displayMergePrefs.getBoolean(displayMergeKey, true); }
    void setDisplayMerge(boolean merged) {
        displayMergePrefs.edit().putBoolean(displayMergeKey, merged).apply();
        if (connected && !closed && !viewOnly) sendDisplayMerge(merged);
    }
    private void sendDisplayMerge(boolean merged) {
        execute(() -> { if (connected && handle != 0) nDisplayMerge(handle, merged); });
    }
    private void sendPhoneMessage(JSONObject message) {
        byte[] bytes = message.toString().getBytes(StandardCharsets.UTF_8);
        execute(() -> { if (connected && handle != 0) nPhoneMessage(handle, bytes); });
    }
    void start() {
        if (started || closed) return;
        started = true;
        main.postDelayed(timeout, 40000);
        execute(() -> {
            try {
                boolean controllerOnly = !remote.isEmpty();
                identity = controllerOnly ? "" : secrets.get(scope);
                String certificates = trustFile(context).getAbsolutePath();
                File logs = new File(context.getNoBackupFilesDir(), "logs");
                if (!logs.isDirectory() && !logs.mkdirs()) throw new IllegalStateException("Log directory unavailable");
                handle = nCreate(this, host, port, identity, logs.getAbsolutePath(), certificates, trustKey(context), controllerOnly);
                if (handle == 0) { fail(L10n.tr("原生连接初始化失败")); return; }
                nFileDirectory(handle,new File(documents.directory,"received").getAbsolutePath());
                if (direct) join("");
                if (surface != null && surface.isValid()) nSurface(handle, surface);
            } catch (Exception error) { fail(L10n.tr("安全存储或证书初始化失败，请重试或清除应用数据")); }
        });
    }
    void connectAs(String deviceId) {
        if (!direct && !remote.isEmpty() && !deviceId.isEmpty()) execute(() -> join(deviceId));
    }
    String hostPassword() {
        int at = identity.indexOf('@');
        return at >= 0 && at + 1 < identity.length() ? identity.substring(at + 1) : "";
    }
    String currentDeviceId() {
        return identity == null ? "" : identity.split("@", 2)[0];
    }
    int currentSignalState() {
        return signalState;
    }
    void setHostMode(boolean enabled, int width, int height, String deviceName) {
        execute(() -> {
            if (handle != 0) nSetHostMode(handle, enabled, width, height, deviceName == null ? "" : deviceName);
        });
    }
    void sendHostVideoRgba(java.nio.ByteBuffer rgba, int width, int height, int rowStride) {
        if (closed || handle == 0 || rgba == null) return;
        nSendHostVideoRgba(handle, rgba, width, height, rowStride);
    }
    void resendCachedHostFrame() {
        if (closed || handle == 0) return;
        nResendCachedHostFrame(handle);
    }
    void sendHostClipboard(String text) {
        if (closed || handle == 0 || text == null || text.isEmpty()) return;
        byte[] utf8 = text.getBytes(StandardCharsets.UTF_8);
        if (utf8.length > 2 * 1024 * 1024) return;
        execute(() -> {
            if (handle != 0 && !closed) nSendHostClipboard(handle, utf8);
        });
    }
    static void prewarm(Context context) {
        Context app = context.getApplicationContext();
        AUX.execute(() -> {
            try { trustKey(app); } catch (Exception ignored) { }
            try {
                File trustFile = new File(app.getNoBackupFilesDir(), "trusted-roots.pem");
                if (!trustFile.isFile() || trustFile.length() == 0
                        || (System.currentTimeMillis() - trustFile.lastModified()) > 86_400_000L) {
                    exportTrustStatic(app);
                }
            } catch (Exception ignored) { }
            try { java.net.InetAddress.getAllByName(PublicAccountManager.OFFICIAL_HOST); }
            catch (Exception ignored) { }
        });
    }
    static void prewarmDns(String targetHost) {
        if (targetHost == null || targetHost.isEmpty()) return;
        AUX.execute(() -> {
            try { java.net.InetAddress.getAllByName(targetHost); }
            catch (Exception ignored) { }
        });
    }
    // Called only on RTC/AUX, shared by every foreground/background session and UI export.
    // This key belongs to the installation, not to a signaling server or login ID.
    static String trustKey(Context context) throws Exception {
        String cached = cachedTrustKey;
        if (cached != null && !cached.isEmpty()) return cached;
        synchronized (NativeSession.class) {
            if (cachedTrustKey != null && !cachedTrustKey.isEmpty()) return cachedTrustKey;
            SecretStore store = new SecretStore(context);
            var preferences = context.getSharedPreferences("settings", Context.MODE_PRIVATE);
            String seed = store.get("device-trust:v1");
            if (seed.isEmpty()) {
                if (preferences.getBoolean("deviceTrustInitialized", false))
                    throw new IllegalStateException("Device signing identity missing");
                seed = nGenerateTrustKey();
                if (seed == null) throw new IllegalStateException("Device signing identity unavailable");
                store.put("device-trust:v1", seed);
            }
            if (!preferences.edit().putBoolean("deviceTrustInitialized", true).commit())
                throw new IllegalStateException("Device signing identity marker unavailable");
            cachedTrustKey = seed;
            return seed;
        }
    }
    static void pairingInfo(Context context, String deviceId, java.util.function.Consumer<JSONObject> completed) {
        Context app = context.getApplicationContext();
        RTC.execute(() -> {
            JSONObject info = null;
            try { info = new JSONObject(nTrustInfo(trustKey(app), deviceId.split("@", 2)[0])); }
            catch (Exception ignored) { }
            JSONObject result = info;
            new Handler(Looper.getMainLooper()).post(() -> completed.accept(result));
        });
    }
    // UI callbacks run on the main thread. A service-owned state can replace
    // the Activity listener without recreating either native peer.
    void setListener(Listener value) { listener = java.util.Objects.requireNonNull(value); }
    private void publishSignaling() {
        int state = signalState;
        // Only expose the public device ID, never the identity's @password suffix.
        String deviceId = identity.split("@", 2)[0];
        ui(() -> listener.signaling(state, deviceId));
    }
    /** The roots that this phone trusts, for native code. Not on the main thread. */
    static synchronized File trustFile(Context context) throws Exception {
        File file = new File(context.getNoBackupFilesDir(), "trusted-roots.pem");
        return file.isFile() && file.length() > 0 ? file : exportTrustStatic(context);
    }
    private static File exportTrustStatic(Context ctx) throws Exception {
        TrustManagerFactory factory = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());
        factory.init((KeyStore) null);
        StringBuilder pem = new StringBuilder();
        for (TrustManager manager : factory.getTrustManagers()) {
            if (manager instanceof X509TrustManager trust) {
                for (X509Certificate certificate : trust.getAcceptedIssuers()) {
                    pem.append("-----BEGIN CERTIFICATE-----\n")
                            .append(Base64.encodeToString(certificate.getEncoded(), Base64.NO_WRAP))
                            .append("\n-----END CERTIFICATE-----\n");
                }
            }
        }
        try (java.io.InputStream in = ctx.getAssets().open("yundesk_root.crt")) {
            // InputStream.readAllBytes() is API 33+; minSdk is 26.
            java.io.ByteArrayOutputStream bundled = new java.io.ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            for (int n; (n = in.read(buffer)) > 0; ) bundled.write(buffer, 0, n);
            if (bundled.size() > 0) {
                pem.append("\n").append(new String(bundled.toByteArray(), StandardCharsets.US_ASCII)).append("\n");
            }
        } catch (Exception ignored) { }
        if (pem.length() == 0) throw new IllegalStateException("Empty Android trust store");
        File output = new File(ctx.getNoBackupFilesDir(), "trusted-roots.pem");
        Files.write(output.toPath(), pem.toString().getBytes(StandardCharsets.US_ASCII));
        return output;
    }
    private void execute(Runnable task) { RTC.execute(() -> { if (!closed) task.run(); }); }
    private void ui(Runnable task) { main.post(() -> { if (!closed) task.run(); }); }
    private void fail(String reason) {
        ui(() -> {
            if (remote.isEmpty()) listener.signalingEnded(reason);
            else listener.ended(reason);
            close();
        });
    }
    private void join(String deviceId) {
        if (handle == 0 || joining) return;
        joining = true;
        if (!nConnect(handle, deviceId, remote, password, expectedKey, savedCredential)) fail(L10n.tr("无法发起远程连接"));
        password = "";
    }
    // Called on arbitrary native callback threads; borrowed payloads were copied by JNI.
    @SuppressWarnings("unused") private void onNativeEvent(int type, byte[] bytes) {
        execute(() -> {
            String value = new String(bytes, StandardCharsets.UTF_8);
            try {
                if (type == 3) {
                    if (value.contains("@")) {
                        identity = value;
                        secrets.put(scope, identity);
                    } else if (!identity.startsWith(value + "@")) identity = value;
                    publishSignaling(); return;
                }
                if (type == 6) {
                    if (!viewOnly) ui(() -> { if (!viewOnly) listener.clipboard(value); });
                    return;
                }
                if (type == 24) {
                    AndroidScreenHostService.markInboundHostClip(value);
                    AndroidRemoteAccessibilityService svc = AndroidRemoteAccessibilityService.current();
                    if (svc != null) svc.handleClipboardText(value);
                    else ui(() -> listener.hostClipboardEvent(value));
                    return;
                }
                JSONObject event = new JSONObject(value);
                if (type == 25) {
                    String fName = event.optString("name", "");
                    double fProg = event.optDouble("progress", 0.0);
                    String fPath = event.optString("path", "");
                    if (fProg >= 1.0 && !fPath.isEmpty()) {
                        AUX.execute(() -> AndroidScreenHostService.deliverInboundHostFile(context, fName, fPath));
                    }
                    return;
                }
                if (type == 20) {
                    boolean isConn = event.optBoolean("connected", false);
                    String pid = event.optString("peer_id", "");
                    if (isConn && AndroidRemoteAccessibilityService.current() == null) {
                        warnMissingAccessibility();
                    }
                    ui(() -> listener.hostConnectionChanged(isConn, pid));
                    return;
                }
                if (type == 21) {
                    AndroidRemoteAccessibilityService svc = AndroidRemoteAccessibilityService.current();
                    if (svc != null) svc.handleMouseAction(event);
                    else {
                        JSONObject m = event.optJSONObject("mouse");
                        if (m != null && m.optInt("flag", 0) == 1) {
                            warnMissingAccessibility();
                        }
                        ui(() -> listener.hostMouseEvent(event));
                    }
                    return;
                }
                if (type == 22) {
                    AndroidRemoteAccessibilityService svc = AndroidRemoteAccessibilityService.current();
                    if (svc != null) svc.handleKeyAction(event);
                    else ui(() -> listener.hostKeyEvent(event));
                    return;
                }
                if (type == 23) {
                    AndroidRemoteAccessibilityService svc = AndroidRemoteAccessibilityService.current();
                    if (svc != null) svc.handleControlAction(event);
                    else ui(() -> listener.hostControlEvent(event));
                    return;
                }
                if (type == 1) {
                    int status = event.getInt("status");
                    if (!event.getBoolean("controller")) {
                        long generation=event.optLong("generation");
                        if(signalGeneration!=generation){signalGeneration=generation;presenceRequested=false;}
                        signalState = status;
                        signalReady = status == 1;
                        if (signalReady && remote.isEmpty()) main.removeCallbacks(timeout);
                        publishSignaling();
                    }
                    if (connected) return; // ICE and media have an independent lifetime.
                    if (status == 6) fail(L10n.tr("服务器 TLS 证书校验失败"));
                    else if (status == 2) fail(L10n.tr("服务器登录失败，请检查服务器地址和网络"));
                    else if (!remote.isEmpty() && (status == 0 || status == 4)) ui(() -> listener.status(L10n.tr("正在连接信令服务器…")));
                } else if (type == 11 && !connected && remote.equals(event.optString("transmission_id"))) {
                    remoteUnresponsive = "REMOTE_UNRESPONSIVE".equals(event.optString("error_code"));
                    if (!remoteUnresponsive) {
                        String progress = "checking".equals(event.optString("status"))
                            ? L10n.tr("正在确认设备状态…") : L10n.tr("正在建立远程连接");
                        ui(() -> listener.status(progress));
                    }
                } else if (type == 2) {
                    int status = event.getInt("status");
                    String detail = event.optString("detail");
                    if (direct && detail.startsWith("HostKeyChanged:")) {
                        ui(() -> { listener.hostKeyChanged(expectedKey,detail.substring(15)); close(); });
                        return;
                    }
                    if (status == 1) {
                        if (connected) return; // Repeated transport readiness is the same desktop session.
                        verifiedKey = detail;
                        connected = true; main.removeCallbacks(timeout);
                        nReady(handle,resolutionStore.load(host,port,remote).toString().getBytes(StandardCharsets.UTF_8));
                        nControl(handle, 2, 1);
                        armKeyframeWatchdog();
                        AUX.execute(() -> {
                            if (closed) return;
                            AudioPlayer player = new AudioPlayer();
                            if (closed) player.close();
                            else audio = player;
                        });
                        ui(() -> { listener.connected(); if(!closed){phone.configure(true, viewOnly);if(!viewOnly && !displayMergeEnabled()) sendDisplayMerge(false);statisticsTick.run();fileTick.run();} });
                    } else if (status == 0 || status == 2) ui(() -> listener.status(L10n.tr("正在建立安全连接…")));
                    else if (status == 6) ui(() -> { listener.passwordRejected(); close(); });
                    else {
                        String[] reasons = {"", "", "", L10n.tr("连接已断开"), L10n.tr("连接失败"), L10n.tr("远端已关闭连接"),
                                L10n.tr("远端密码错误"), L10n.tr("找不到该设备 ID"), L10n.tr("远端当前不可用")};
                        String reason = status >= 0 && status < reasons.length ? reasons[status] : L10n.tr("连接已结束");
                        if (remoteUnresponsive && status == 8) fail(L10n.tr("对端未响应，请确认设备在线后重试。"));
                        else if (connected && (status == 3 || status == 4)) {
                            ui(() -> { listener.connectionLost(status, reason); close(); });
                        }
                        else if (direct && status == 4) {
                            String[] lines = (detail.isEmpty() ? "IP 直连失败，请检查电脑的直连地址和网络。" : detail).split("\n");
                            for (int i = 0; i < lines.length; i++) lines[i] = L10n.tr(lines[i]);
                            fail(String.join("\n", lines));
                        }
                        else fail(reason);
                    }
                } else if (type == 4) {
                    if(event.optInt("type",-1)==14){
                        networkStatistics.receiveRemoteEncoder(event.getJSONObject("video_codec").getString("encoder"));
                        return;
                    }
                    if (PhoneSession.handles(event)) {
                        ui(() -> phone.receive(event));
                        return;
                    }
                    JSONObject info=event.optJSONObject("host_info");
                    if(info!=null){
                        supportsTextInput=info.optBoolean("supports_text_input",false);
                        supportsNativePen = info.optBoolean("supports_native_pen", false);
                        supportsNativeTouch = info.optBoolean("supports_native_touch", false);
                        supportsRelativeMouse = info.optBoolean("supports_relative_mouse", false);
                        supportsPreciseWheel = info.optBoolean("supports_precise_wheel", false);
                        macHost = "macos".equals(info.optString("platform"));
                        if ("linux".equals(info.optString("platform"))) {
                            // Linux hosts predating the backend hint use the X11 wheel convention here.
                            wheelBackend = info.optBoolean("uses_wayland_pointer")
                                    ? RemoteMouseInput.WheelBackend.WAYLAND : RemoteMouseInput.WheelBackend.X11;
                        } else {
                            wheelBackend = RemoteMouseInput.WheelBackend.DEFAULT;
                        }
                    }
                    ui(() -> {
                        if(event.optInt("type",-1)==10){
                            privacyScreen.receive(event,android.os.SystemClock.elapsedRealtime());
                            listener.privacyChanged();
                        } else if(event.optInt("type",-1)==5){
                            JSONObject service=event.optJSONObject("service_status");
                            privacyScreen.setInteractiveStage(service==null?"":service.optString("interactive_stage",""));
                            listener.privacyChanged();
                        }
                        listener.data(event);
                        if(info!=null&&!closed)
                            phone.configure((int)Math.min(Integer.MAX_VALUE,info.optLong("phone_screen_version",0)),connected,viewOnly);
                    });
                }
                else if (type == 5) {
                    int width = event.getInt("width"), height = event.getInt("height");
                    int displayId = event.getInt("display_id");
                    ui(() -> listener.videoSize(width, height, displayId));
                } else if (type == 7) networkStatistics.receive(new RemoteNetworkStatistics.Report(event),RemoteNetworkStatistics.now());
                else if (type == 8 && signalReady) ui(() -> listener.announcement(event));
                else if (type == 9 && signalReady && presenceRequested) {
                    long generation=event.optLong("generation");
                    if(generation==signalGeneration)ui(()->{if(generation==signalGeneration)listener.presence(event);});
                } else if(type==10){
                    String name=event.getString("name"),path=event.optString("path");
                    double progress=event.getDouble("progress");boolean sending=event.getBoolean("sending");
                    final int eventEpoch = uploadEpoch.get();
                    ui(()->{
                        if (sending) {
                            if (eventEpoch != uploadEpoch.get()) return;
                            if (progress < 0 || progress >= 1) {
                                sendingFile = false;
                                pumpUploadQueue();
                            }
                        }
                        listener.fileTransfer(name,progress,sending,path.isEmpty()?null:new File(path));
                    });
                } else if (type == 12) {
                    ui(() -> listener.remoteFiles(event));
                } else if (type == 14) {
                    ui(() -> listener.remoteTerminal(event));
                }
            } catch (Exception error) {
                if (type == 3) fail(L10n.tr("设备身份保存失败，请检查安全存储"));
            }
        });
    }
    // Native owns the bounded image cache. Keep just the latest appearance
    // between UI turns, including a null bitmap when falling back to a shape.
    @SuppressWarnings("unused") private synchronized void onNativeCursor(
            int shape, int[] colors, int width, int height, int hotX, int hotY, float scale) {
        if (closed) return;
        boolean schedule = pendingCursor == null;
        pendingCursor = () -> {
            cursorShape = shape;
            cursorBitmap = colors == null ? null : new RemoteCursorBitmap(colors, width, height, hotX, hotY, scale);
            listener.cursorChanged(shape, cursorBitmap);
        };
        if (schedule) main.post(applyCursor);
    }
    @SuppressWarnings("unused") private void onNativeAudio(byte[] pcm) {
        AudioPlayer player = audio;
        if (!closed && player != null) player.offer(pcm);
    }
    @SuppressWarnings("unused") private void onNativeVideoFrame(long id,double latency,int width,int height){
        if(!closed){
            networkStatistics.frame(id,latency,width,height,RemoteNetworkStatistics.now());
            if(!firstFrameReceived){
                firstFrameReceived=true;
                cancelKeyframeWatchdog();
                ui(()->listener.firstFrame());
            }
        }
    }
    void requestKeyFrame() {
        execute(() -> { if (connected && handle != 0) nRequestKeyFrame(handle); });
    }
    private synchronized void armKeyframeWatchdog() {
        if (closed || !connected || surface == null || !surface.isValid() || firstFrameReceived || !kfTasks.isEmpty()) return;
        for (long delayMs : KF_RETRY_MS) {
            kfTasks.add(KF_SCHED.schedule(() -> {
                if (!closed && !firstFrameReceived) requestKeyFrame();
            }, delayMs, TimeUnit.MILLISECONDS));
        }
    }
    private synchronized void cancelKeyframeWatchdog() {
        for (ScheduledFuture<?> f : kfTasks) f.cancel(false);
        kfTasks.clear();
    }
    void videoSettings(RemoteVideoSettings.Values settings,long requestId){
        if(!settings.valid()||requestId<0||requestId>0xffffffffL)return;
        execute(()->{if(connected&&!nVideoSettings(handle,settings.quality,settings.frameRate,settings.preference,requestId))ui(()->listener.data(settings.status(requestId,false)));});
    }
    void displayResolution(RemoteDisplayResolutions.Request request){
        execute(()->{if(viewOnly||!connected||!nDisplayResolution(handle,request.displayId,request.displayKey,request.mode.width,request.mode.height,request.id))ui(()->listener.displayResolutionFailed(request.id));});
    }
    void toggleRemoteDisplayOrientation(int displayId) {
        execute(() -> {
            if (!viewOnly && connected && handle != 0 && !nToggleRemoteDisplayOrientation(handle, displayId))
                ui(() -> listener.controlFeedback(L10n.tr("指令发送失败，请重试")));
        });
    }
    void autoUnlock(String password, boolean requireLockVerified){
        if(password==null||password.isEmpty())return;
        final byte[] bytes=password.getBytes(StandardCharsets.UTF_8);
        execute(()->{
            try {
                if(!viewOnly&&connected&&handle!=0)nAutoUnlock(handle,bytes,requireLockVerified);
            } finally {
                java.util.Arrays.fill(bytes, (byte) 0);
            }
        });
    }
    static boolean verifyEd25519(byte[] payload, String signatureHex, String publicKeyHex) {
        if (payload == null || signatureHex == null || publicKeyHex == null) return false;
        return nVerifyEd25519(payload, signatureHex, publicKeyHex);
    }
    void rememberDisplayResolution(RemoteDisplayResolutions.Display display){
        if(!closed&&connected)resolutionStore.remember(host,port,remote,display);
    }
    void announcementRequest(JSONObject request,String requestId){
        byte[] bytes=request.toString().getBytes(StandardCharsets.UTF_8);
        execute(()->{if(!signalReady||identity.isEmpty()||!nAnnouncementRequest(handle,bytes))ui(()->listener.announcementFailed(requestId));});
    }
    void presenceRequest(JSONArray ids){
        // Own the caller's list before crossing to the serialized RTC executor.
        String devices=ids.toString();
        execute(()->{
            if(!signalReady||identity.isEmpty())return;
            try{
                JSONObject request=new JSONObject().put("type","recent_connections_presence")
                    .put("user_id",identity.split("@",2)[0]).put("devices",new JSONArray(devices)).put("subscribe",true);
                if(nPresenceRequest(handle,request.toString().getBytes(StandardCharsets.UTF_8)))presenceRequested=true;
            }catch(org.json.JSONException ignored){ }
        });
    }
    void surface(Surface value) {
        execute(() -> {
            surface = value;
            if (value == null) {
                firstFrameReceived = false;
                cancelKeyframeWatchdog();
            }
            if (handle != 0) nSurface(handle, value);
            if (value != null && value.isValid()) armKeyframeWatchdog();
        });
    }
    void pointer(float x, float y, int flag, int wheel) {
        if (viewOnly) return;
        execute(() -> { if (connected) nPointer(handle, x, y, flag, wheel); });
    }
    void pointerWheelDelta(float x, float y, int flag, int wheelDelta) {
        if (viewOnly || wheelDelta == 0) return;
        execute(() -> { if (connected && supportsPreciseWheel) nPointerWheelDelta(handle, x, y, flag, wheelDelta); });
    }
    boolean supportsPreciseWheel() { return supportsPreciseWheel; }
    void pointerRelative(int flag, float dx, float dy, int wheel) {
        if (viewOnly) return;
        execute(() -> {
            if (connected && supportsRelativeMouse) nPointerRelative(handle, flag, dx, dy, wheel);
        });
    }
    static native String gameLayout(byte[] request);
    boolean supportsNativeTouch() { return supportsNativeTouch; }
    boolean supportsNativePen() { return supportsNativePen; }
    void touch(float[] points, boolean pen) {
        if (viewOnly) return;
        execute(() -> {
            if (connected && (points.length == 0 || (pen ? supportsNativePen : supportsNativeTouch)))
                nTouch(handle, touchDisplay, points, pen);
        });
    }
    boolean supportsRelativeMouse() { return supportsRelativeMouse; }
    void gameInput(int control, float x, float y, int binding) {
        if (viewOnly) return;
        execute(() -> {
            if (connected && (control != 2 || supportsRelativeMouse))
                nGameInput(handle, control, x, y, binding, supportsRelativeMouse);
        });
    }
    void key(int code, boolean down) {
        if (viewOnly) return;
        execute(() -> { if (connected) nKey(handle, code, down); });
    }
    void chord(int code, int[] addedModifiers, boolean releaseKey) {
        if (viewOnly || closed || !connected) return;
        execute(() -> {
            if (!connected) return;
            try {
                for (int modifier : addedModifiers) nKey(handle, modifier, true);
                nKey(handle, code, true);
            } finally {
                if (releaseKey) nKey(handle, code, false);
                for (int i = addedModifiers.length - 1; i >= 0; i--) nKey(handle, addedModifiers[i], false);
            }
        });
    }
    boolean textEdit(int deletions,String text) {
        byte[] bytes=text.getBytes(StandardCharsets.UTF_8);
        boolean unicode=supportsTextInput;
        if(viewOnly||closed||!connected||deletions<0||deletions>4096||bytes.length>16*1024||text.indexOf('\0')>=0)return false;
        if(!unicode)for(char ch:text.toCharArray())if(KeyMap.ascii(ch)==0)return false;
        // Validate the entire edit before deleting anything. One RTC task preserves order.
        execute(()->{
            if(!connected)return;
            for(int i=0;i<deletions;i++){nKey(handle,8,true);nKey(handle,8,false);}
            if(unicode){if(bytes.length>0)nText(handle,bytes);}
            else for(char ch:text.toCharArray()){
                int code=KeyMap.ascii(ch);boolean shift=(code&0x100)!=0;
                if(shift)nKey(handle,16,true);nKey(handle,code&255,true);nKey(handle,code&255,false);if(shift)nKey(handle,16,false);
            }
        });
        return true;
    }
    void control(int type, int value) {
        AudioPlayer player = audio;
        if (type == 2 && player != null) player.setEnabled(value != 0);
        execute(() -> {
            if (!connected) return;
            nControl(handle, type, value);
            if (type == 4) {
                touchDisplay = value;
                networkStatistics.resetVideo();
            }
        });
    }
    void lockPrivacy() { sendPrivacy(true); }
    void togglePrivacy() { sendPrivacy(false); }
    private void sendPrivacy(boolean lock) {
        if (viewOnly || closed || !connected) return;
        boolean enable=!privacyScreen.active();
        long request=privacyScreen.begin(android.os.SystemClock.elapsedRealtime(),lock);
        if(request<0)return;
        listener.privacyChanged();
        execute(()->{if(connected&&!nPrivacy(handle,lock?3:enable?1:2,true))ui(()->{
            privacyScreen.failed(request);listener.privacyChanged();
        });});
    }
    void sendClipboard(byte[] bytes) {
        if (viewOnly) return;
        execute(() -> {
            boolean sent = connected && nClipboard(handle, bytes);
            ui(() -> listener.controlFeedback(sent ? L10n.tr("已发送，请在远端粘贴") : L10n.tr("指令发送失败，请重试")));
        });
    }
    void sendClipboardSilent(byte[] bytes) {
        if (viewOnly || closed) return;
        execute(() -> {
            if (connected && handle != 0) nClipboard(handle, bytes);
        });
    }
    void sendSessionChat(String kind, String text, String fileName, long fileSize, boolean autoPaste) {
        if (viewOnly) return;
        execute(() -> {
            if (!connected || handle == 0) return;
            try {
                JSONObject chat = new JSONObject();
                chat.put("id", String.valueOf(System.currentTimeMillis()));
                chat.put("kind", kind == null ? "text" : kind);
                chat.put("text", text == null ? "" : text);
                chat.put("file_name", fileName == null ? "" : fileName);
                chat.put("file_size", Math.max(0L, fileSize));
                chat.put("mime_type", "");
                chat.put("auto_paste", autoPaste);
                chat.put("has_drop_point", false);
                chat.put("drop_x", 0);
                chat.put("drop_y", 0);
                JSONObject root = new JSONObject();
                root.put("type", 22);
                root.put("session_chat", chat);
                byte[] bytes = root.toString().getBytes(StandardCharsets.UTF_8);
                nSessionChat(handle, bytes);
            } catch (Exception ignored) { }
        });
    }
    void secureAttention() {
        if (viewOnly) return;
        execute(() -> {
            boolean sent = connected && nSecureAttention(handle);
            ui(() -> listener.controlFeedback(sent ? L10n.tr("已发送 Ctrl+Alt+Del") : L10n.tr("指令发送失败，请重试")));
        });
    }
    void sendFile(Uri uri) {
        if (uri != null) sendFiles(java.util.Collections.singletonList(uri));
    }
    void sendFiles(List<Uri> uris) {
        sendFiles(uris, null);
    }
    // Main-thread callers transfer ownership of a drag grant for the entire batch.
    void sendFiles(List<Uri> uris, DragAndDropPermissions permissions) {
        if (closed || viewOnly || uris == null || uris.isEmpty()) {
            if (permissions != null) permissions.release();
            return;
        }
        Uri previous = null;
        for (Uri uri : uris) {
            if (uri == null) continue;
            if (previous != null) uploadQueue.addLast(new Upload(previous, null));
            previous = uri;
        }
        if (previous == null) {
            if (permissions != null) permissions.release();
            return;
        }
        if (permissions != null) activeDropPermissions.add(permissions);
        uploadQueue.addLast(new Upload(previous, permissions));
        if (sendingFile) {
            listener.controlFeedback(L10n.format("已加入传输队列（待发送 {0} 个）", uploadQueue.size()));
            return;
        }
        pumpUploadQueue();
    }
    private void releaseDropPermission(Upload upload) {
        DragAndDropPermissions permissions = upload.releaseAfterRead();
        if (permissions != null && activeDropPermissions.remove(permissions)) permissions.release();
    }
    private void pumpUploadQueue() {
        if (closed || viewOnly || sendingFile || uploadQueue.isEmpty()) return;
        Upload next = uploadQueue.removeFirst();
        final int myEpoch = uploadEpoch.incrementAndGet();
        sendingFile = true;
        listener.fileTransfer(L10n.tr("正在读取所选文件…"), 0, true, null);
        documents.prepare(next.uri(), new SessionDocuments.Prepared() {
            public void ready(File file, String name) {
                if (next.releaseAfterRead() != null) ui(() -> releaseDropPermission(next));
                if (closed || viewOnly || uploadEpoch.get() != myEpoch) {
                    file.delete();
                    return;
                }
                execute(() -> {
                    if (uploadEpoch.get() != myEpoch) {
                        file.delete();
                        return;
                    }
                    if (viewOnly || !connected || !nSendFile(handle, file.getAbsolutePath(), name.getBytes(StandardCharsets.UTF_8))) {
                        file.delete();
                        ui(() -> {
                            if (uploadEpoch.get() != myEpoch) return;
                            sendingFile = false;
                            listener.fileTransfer(name, -1, true, null);
                            pumpUploadQueue();
                        });
                        return;
                    }
                    nPumpFiles(handle);
                    ui(() -> {
                        main.removeCallbacks(fileTick);
                        main.postDelayed(fileTick, 5);
                    });
                });
            }
            public void failed() {
                ui(() -> {
                    releaseDropPermission(next);
                    if (uploadEpoch.get() != myEpoch) return;
                    sendingFile = false;
                    listener.fileTransfer(L10n.tr("所选文件（无法读取或空间不足）"), -1, true, null);
                    pumpUploadQueue();
                });
            }
        });
    }
    void setTransferPaused(boolean paused) {
        if (closed) return;
        execute(() -> { if (handle != 0) nSetTransferPaused(handle, paused); });
    }
    void cancelTransfers() {
        if (closed) return;
        uploadEpoch.incrementAndGet();
        main.post(() -> {
            uploadQueue.clear();
            for (DragAndDropPermissions permissions : activeDropPermissions) permissions.release();
            activeDropPermissions.clear();
            sendingFile = false;
        });
        execute(() -> { if (handle != 0) nCancelTransfers(handle); });
    }
    void fileBrowserList(int reqId, String path){
        if(closed)return;
        execute(()->{if(connected&&handle!=0)nFileBrowserList(handle,reqId,path==null?"":path);});
    }
    void fileBrowserDownload(int reqId, String path){
        if(closed||path==null||path.isEmpty())return;
        execute(()->{if(connected&&handle!=0)nFileBrowserDownload(handle,reqId,path);});
    }
    void terminalSend(String payload){
        if(closed||payload==null||payload.isEmpty())return;
        execute(()->{if(connected&&handle!=0)nTerminalSend(handle,payload);});
    }
    void pauseMediaForHeadless(){
        if(closed)return;
        execute(()->{if(connected&&handle!=0){nControl(handle,2,0);nPauseMediaForHeadless(handle);}});
    }
    void saveFile(File file,android.net.Uri destination){
        if(closed)return;
        documents.save(file,destination,success->ui(()->listener.controlFeedback(success?L10n.tr("文件已保存"):L10n.tr("文件保存失败，请重试"))));
    }
    @Override public void close() {
        if (closed) return;
        closed = true;
        phone.close();
        cancelKeyframeWatchdog();
        main.removeCallbacks(timeout);main.removeCallbacks(statisticsTick);main.removeCallbacks(fileTick);
        uploadQueue.clear();
        for (DragAndDropPermissions permissions : activeDropPermissions) permissions.release();
        activeDropPermissions.clear();
        RTC.execute(() -> {
            main.removeCallbacks(timeout);
            if (audio != null) { audio.close(); audio = null; }
            password = "";
            if (handle != 0) { nDestroy(handle); handle = 0; }
            documents.close();
            surface = null;
        });
    }
    static native boolean nValidAppVersion(String version);
    static native boolean nHasAppUpdate(String version, byte[] releaseJson);
    static native String nCheckMobileUpdate(String version, byte[] releaseJson);
    private static native long nCreate(NativeSession owner, String host, int port, String identity, String logs, String roots, String trustKey, boolean controllerOnly);
    private static native String nGenerateTrustKey();
    private static native String nTrustInfo(String seed, String deviceId);
    static native String normalizeProxy(String input);
    static native String directEndpoint(String input);
    static native boolean isDomainEndpoint(String input);
    private static native boolean nConnect(long handle, String identity, String remote, String password, String expectedKey, boolean saved);
    private static native void nReady(long handle,byte[] displayResolutions);
    private static native void nTouch(long handle, int display, float[] points, boolean pen);
    private static native void nPointer(long handle, float x, float y, int flag, int wheel);
    private static native void nPointerWheelDelta(long handle, float x, float y, int flag, int wheelDelta);
    private static native void nGameInput(long handle, int control, float x, float y, int binding, boolean relative);
    private static native void nPointerRelative(long handle,int flag,float dx,float dy,int wheel);
    private static native void nKey(long handle, int code, boolean down);
    private static native void nText(long handle,byte[] text);
    private static native void nControl(long handle, int type, int value);
    private static native boolean nDisplayResolution(long handle,int displayId,String displayKey,int width,int height,long requestId);
    private static native boolean nToggleRemoteDisplayOrientation(long handle, int displayId);
    private static native boolean nAutoUnlock(long handle,byte[] password,boolean requireLockVerified);
    private static native boolean nVerifyEd25519(byte[] payload, String sigHex, String pubKeyHex);
    private static native boolean nVideoSettings(long handle,int quality,int frameRate,int preference,long requestId);
    private static native boolean nAnnouncementRequest(long handle,byte[] data);
    private static native boolean nPresenceRequest(long handle,byte[] data);
    private static native boolean nClipboard(long handle, byte[] data);
    private static native boolean nSessionChat(long handle, byte[] json);
    private static native boolean nSecureAttention(long handle);
    private static native boolean nPrivacy(long handle,int flag,boolean blockLocalInput);
    private static native void nFileDirectory(long handle,String directory);
    private static native boolean nSendFile(long handle,String path,byte[] name);
    private static native boolean nPumpFiles(long handle);
    private static native void nSetTransferPaused(long handle, boolean paused);
    private static native void nCancelTransfers(long handle);
    private static native boolean nFileBrowserList(long handle,int reqId,String path);
    private static native boolean nFileBrowserDownload(long handle,int reqId,String path);
    private static native boolean nTerminalSend(long handle,String payload);
    private static native boolean nPhoneMessage(long handle,byte[] json);
    private static native boolean nDisplayMerge(long handle,boolean merged);
    private static native boolean nPauseMediaForHeadless(long handle);
    private static native void nSurface(long handle, Surface surface);
    private static native void nRequestKeyFrame(long handle);
    private static native void nVerifySignaling(long handle, boolean afterBackground);
    private void warnMissingAccessibility() {
        long now = android.os.SystemClock.elapsedRealtime();
        if (now - lastA11yWarnAtMs < 6000L) return;
        lastA11yWarnAtMs = now;
        RTC.execute(() -> {
            if (!closed && handle != 0) {
                nNotifyHostHint(handle, "⚠️ 请在手机「设置 -> 无障碍」中开启 YunDesk 触控权限");
            }
        });
        ui(() -> android.widget.Toast.makeText(
                context,
                L10n.tr("请在系统「设置 -> 无障碍」中开启 YunDesk 远程触控服务"),
                android.widget.Toast.LENGTH_SHORT
        ).show());
    }
    boolean isClosed() { return closed; }
    private static native void nSetHostMode(long handle, boolean enabled, int width, int height, String deviceName);
    private static native void nSendHostVideoRgba(long handle, java.nio.ByteBuffer rgba, int width, int height, int rowStride);
    private static native void nResendCachedHostFrame(long handle);
    private static native boolean nSendHostClipboard(long handle, byte[] data);
    private static native void nNotifyHostHint(long handle, String message);
    private static native void nDestroy(long handle);
}

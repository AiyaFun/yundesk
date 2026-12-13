package cn.crossdesk.mobile;

import android.os.Handler;
import android.os.Looper;
import org.json.JSONObject;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.function.Consumer;

/** One check per desktop session. State and completion callbacks run on main. */
final class RemoteVersionCheck {
    static final String NOTICE = "被控端版本过低，请升级到最新版本。";
    static final String RELEASE_URL = "";
    interface Cancellation { void cancel(); }
    interface Fetcher { Cancellation fetch(Consumer<byte[]> completion); }

    private final Fetcher fetcher;
    private final Runnable notify;
    private boolean connected, receivedHostInfo, attempted;
    private String version = "";
    private String platform = "";
    private long generation;
    private Cancellation request;

    RemoteVersionCheck(Runnable notify) { this(ReleaseRequest::start, notify); }
    RemoteVersionCheck(Fetcher fetcher, Runnable notify) {
        this.fetcher = fetcher;
        this.notify = notify;
    }

    void connected() { connected = true; check(); }

    void hostInfo(JSONObject info) {
        receivedHostInfo = true;
        Object value = info.opt("app_version");
        version = value instanceof String && NativeSession.nValidAppVersion((String)value)
                ? (String)value : "";
        platform = info.optString("platform", "");
        check();
    }

    private static boolean hasPlatformUpdate(String currentVersion, String hostPlatform, byte[] data) {
        try {
            JSONObject root = new JSONObject(new String(data, java.nio.charset.StandardCharsets.UTF_8));
            JSONObject downloads = root.optJSONObject("downloads");
            if (downloads != null) {
                String key = "windows".equalsIgnoreCase(hostPlatform) ? "windows-x64"
                        : "macos".equalsIgnoreCase(hostPlatform) ? "macos-arm64"
                        : "linux".equalsIgnoreCase(hostPlatform) ? "linux-amd64" : "";
                if (!key.isEmpty()) {
                    JSONObject entry = downloads.optJSONObject(key);
                    String platVer = entry != null ? entry.optString("version", "") : "";
                    if (!platVer.isEmpty()) {
                        return AppUpdateChecker.isNewer(platVer, currentVersion);
                    }
                }
            }
        } catch (Exception ignored) { }
        return NativeSession.nHasAppUpdate(currentVersion, data);
    }

    private void check() {
        if (!connected || !receivedHostInfo || attempted) return;
        attempted = true;
        // iOS treats missing/invalid peer versions as legacy, without a request.
        if (version.isEmpty()) { notify.run(); return; }
        long currentGeneration = generation;
        String currentVersion = version;
        String currentPlatform = platform;
        request = fetcher.fetch(data -> {
            if (generation != currentGeneration || !connected) return;
            request = null;
            if (data != null && hasPlatformUpdate(currentVersion, currentPlatform, data)) notify.run();
        });
    }

    void reset() {
        ++generation;
        connected = receivedHostInfo = attempted = false;
        version = "";
        platform = "";
        if (request != null) request.cancel();
        request = null;
    }

    static final class ReleaseRequest implements Cancellation, Runnable {
        private static final int MAX_BYTES = 256 * 1024;
        private final Handler main = new Handler(Looper.getMainLooper());
        private final Consumer<byte[]> completion;
        private final Runnable timeout = () -> finish(null);
        private volatile boolean cancelled;
        private HttpURLConnection connection;

        private ReleaseRequest(Consumer<byte[]> completion) { this.completion = completion; }
        static Cancellation start(Consumer<byte[]> completion) {
            ReleaseRequest request = new ReleaseRequest(completion);
            request.main.postDelayed(request.timeout, 15000);
            Thread worker = new Thread(request, "CrossDesk version check");
            worker.setDaemon(true);
            worker.start();
            return request;
        }

        @Override public void run() {
            byte[] result = null;
            HttpURLConnection opened = null;
            try {
                // Fetch public metadata only: no peer identity, version or credentials.
                String sep = RELEASE_URL.contains("?") ? "&" : "?";
                opened = (HttpURLConnection)new URL(RELEASE_URL + sep + "t=" + System.currentTimeMillis()).openConnection();
                opened.setRequestProperty("Cache-Control", "no-cache");
                opened.setRequestProperty("Pragma", "no-cache");
                synchronized (this) {
                    if (cancelled) return;
                    connection = opened;
                }
                opened.setConnectTimeout(5000);
                opened.setReadTimeout(10000);
                opened.setUseCaches(false);
                opened.setInstanceFollowRedirects(false);
                if (opened.getResponseCode() == 200 && opened.getContentLengthLong() <= MAX_BYTES) {
                    try (InputStream input = opened.getInputStream();
                         ByteArrayOutputStream output = new ByteArrayOutputStream()) {
                        byte[] buffer = new byte[4096];
                        int count;
                        while (!cancelled && (count = input.read(buffer)) != -1) {
                            if (output.size() + count > MAX_BYTES) return;
                            output.write(buffer, 0, count);
                        }
                        if (!cancelled) result = output.toByteArray();
                    }
                }
            } catch (Exception ignored) {
                // A failed check is silent, as on iOS; it never interrupts control.
            } finally {
                if (opened != null) opened.disconnect();
                byte[] response = result;
                main.post(() -> finish(response));
            }
        }

        private void finish(byte[] response) {
            if (cancelled) return;
            cancel();
            completion.accept(response);
        }

        @Override public void cancel() {
            HttpURLConnection active;
            synchronized (this) { cancelled = true; active = connection; connection = null; }
            main.removeCallbacks(timeout);
            if (active != null) active.disconnect();
        }
    }
}

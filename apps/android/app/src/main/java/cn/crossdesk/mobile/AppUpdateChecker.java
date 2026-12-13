package cn.crossdesk.mobile;

import org.json.JSONObject;
import java.nio.charset.StandardCharsets;
import java.util.function.BiFunction;

/** Main-thread local-app checks triggered by visits, session endings and manual requests. */
final class AppUpdateChecker {
    enum Status { IDLE, CHECKING, UP_TO_DATE, AVAILABLE, FAILED }
    private final String currentVersion;
    private final RemoteVersionCheck.Fetcher fetcher;
    private final BiFunction<String, byte[], String> compare;
    private final Runnable changed;
    private RemoteVersionCheck.Cancellation request;
    private boolean enabled;
    private long generation;
    private static final String OTA_PUBLIC_KEY = "";
    Status status = Status.IDLE;
    String availableVersion = "";
    String downloadUrl = "https://your-ota-server.example.com/";
    String downloadSha256 = "";
    long downloadSize = 0;
    String deltaFromVersion = "";
    String deltaFromSha256 = "";
    String deltaUrl = "";
    String deltaSha256 = "";
    long deltaSize = 0;
    String releaseNotes = "";

    AppUpdateChecker(String currentVersion, Runnable changed) {
        this(currentVersion, RemoteVersionCheck.ReleaseRequest::start, null, changed);
    }

    AppUpdateChecker(String currentVersion, RemoteVersionCheck.Fetcher fetcher,
                     BiFunction<String, byte[], String> compare, Runnable changed) {
        this.currentVersion = currentVersion; this.fetcher = fetcher;
        this.compare = compare;
        this.changed = changed;
    }

    boolean updateAvailable() { return !availableVersion.isEmpty(); }

    void setEnabled(boolean value) {
        if (enabled == value) return;
        enabled = value;
        if (enabled) { checkNow(); return; }
        ++generation;
        if (request != null) request.cancel();
        request = null;
        if (status == Status.CHECKING) {
            status = updateAvailable() ? Status.AVAILABLE : Status.IDLE;
        }
        changed.run();
    }

    void checkNow() {
        if (!enabled || status == Status.CHECKING) return;
        status = Status.CHECKING;
        changed.run();
        long token = ++generation;
        request = fetcher.fetch(data -> {
            if (!enabled || token != generation) return;
            request = null;
            String result = data == null ? null : parseManifest(data);
            if (result == null) {
                status = Status.FAILED;
            } else {
                availableVersion = result;
                status = updateAvailable() ? Status.AVAILABLE : Status.UP_TO_DATE;
            }
            changed.run();
        });
    }

    private String parseManifest(byte[] data) {
        if (compare != null) return compare.apply(currentVersion, data);
        try {
            JSONObject root = new JSONObject(new String(data, StandardCharsets.UTF_8));
            JSONObject downloads = root.optJSONObject("downloads");
            JSONObject androidPkg = downloads != null ? downloads.optJSONObject("android-arm64") : null;
            JSONObject sourceObj = androidPkg;
            if (!OTA_PUBLIC_KEY.isEmpty()) {
                if (androidPkg == null) return null;
                JSONObject updateEnvelope = androidPkg.optJSONObject("update");
                if (updateEnvelope == null) return null;
                String payloadStr = updateEnvelope.optString("payload", "");
                String sigHex = updateEnvelope.optString("signature", "");
                if (payloadStr.isEmpty() || sigHex.length() != 128) return null;
                if (!NativeSession.verifyEd25519(
                        payloadStr.getBytes(StandardCharsets.UTF_8), sigHex, OTA_PUBLIC_KEY)) {
                    return null;
                }
                JSONObject verified = new JSONObject(payloadStr);
                if (verified.optInt("schema", 0) != 1 ||
                        !"android-arm64".equals(verified.optString("platform", ""))) {
                    return null;
                }
                sourceObj = verified;
            }
            String remoteVer = sourceObj != null ? sourceObj.optString("version", "") : root.optString("version", "");
            if (remoteVer.isEmpty()) return "";
            String url = sourceObj != null ? sourceObj.optString("url", "") : "";
            if (!url.isEmpty()) downloadUrl = url;
            downloadSha256 = sourceObj != null ? sourceObj.optString("sha256", "") : "";
            downloadSize = sourceObj != null ? sourceObj.optLong("size", 0L) : 0L;
            if (!OTA_PUBLIC_KEY.isEmpty() && (downloadSha256.length() != 64 || downloadSize <= 0)) {
                return null;
            }
            JSONObject delta = sourceObj != null ? sourceObj.optJSONObject("delta") : null;
            if (delta != null) {
                deltaFromVersion = delta.optString("from_version", "");
                deltaFromSha256 = delta.optString("from_sha256", "");
                deltaUrl = delta.optString("url", "");
                deltaSha256 = delta.optString("sha256", "");
                deltaSize = delta.optLong("size", 0L);
            } else {
                deltaFromVersion = "";
                deltaFromSha256 = "";
                deltaUrl = "";
                deltaSha256 = "";
                deltaSize = 0L;
            }
            JSONObject notes = root.optJSONObject("releaseNotes");
            if (notes != null) {
                boolean zh = L10n.isChinese();
                String primary = notes.optString(zh ? "zh" : "en", notes.optString(zh ? "zh-CN" : "en-US", ""));
                String fallback = notes.optString(zh ? "en" : "zh", "");
                releaseNotes = !primary.isEmpty() ? primary : fallback;
            } else {
                releaseNotes = root.optString("releaseNotes", "");
            }
            return isNewer(remoteVer, currentVersion) ? remoteVer : "";
        } catch (Exception ignored) {
            return null;
        }
    }

    static boolean isNewer(String remote, String current) {
        String[] r = remote.replaceFirst("^v", "").split("\\.");
        String[] c = current.replaceFirst("^v", "").split("\\.");
        int len = Math.max(r.length, c.length);
        for (int i = 0; i < len; i++) {
            int rv = i < r.length ? parseIntSafe(r[i]) : 0;
            int cv = i < c.length ? parseIntSafe(c[i]) : 0;
            if (rv != cv) return rv > cv;
        }
        return false;
    }

    private static int parseIntSafe(String part) {
        try { return Integer.parseInt(part.replaceAll("[^0-9].*$", "")); } catch (Exception e) { return 0; }
    }
}

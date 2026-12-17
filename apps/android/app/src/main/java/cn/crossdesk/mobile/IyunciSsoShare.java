package cn.crossdesk.mobile;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.Signature;
import android.content.pm.SigningInfo;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.regex.Pattern;
import javax.net.ssl.HttpsURLConnection;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Same-device cross-app 1-tap SSO compatible with Iyunci Unified Account Android SDK (SsoShare).
 */
final class IyunciSsoShare {
    static final String DISCOVERY_ACTION = "cn.iyunci.account.SSO";
    static final String COLUMN_TOKEN = "device_sso_token";
    static final String COLUMN_GROUP = "device_group";
    static final String PATH_GROUP = "device";

    private static final String ISSUER = "https://id.iyunci.cn";
    private static final String PREFS_SHARE = "iyunci_sso_share_fallback";
    private static final String PREFS_TRUST = "iyunci_sso_trust_cache";
    private static final String SECRET_SSO_TOKEN = "iyunci_sso.device_sso_token";
    private static final String SECRET_DEVICE_GROUP = "iyunci_sso.device_group";
    private static final Pattern GROUP_RE = Pattern.compile("^[A-Za-z0-9-]{8,64}$");

    private static final List<String> BUILTIN_PACKAGES = Arrays.asList(
            "cn.iyunci.yueji",
            "cn.iyunci.yueji.gp",
            "cn.iyunci.play",
            "cn.iyunci.echo",
            "cn.iyunci.echo.gp",
            "cn.iyunci.cubelife",
            "cn.iyunci.yundesk"
    );

    private static final Set<String> BUILTIN_CERTS = new HashSet<>(Arrays.asList(
            "d8a650800a0eaf3234056047fc50c9da09762c13ecf9f51681e9305f17a3bfb8",
            "a61ff9f6b911488be5ee4e7f95cdb025771e48560a1f6dbafcd5922c9bb81673",
            "cf0488fe8c7c06a8edf73fe922400e63305240d6ff11ea54f2c05b6e9d380eb2",
            "448742a7ae5644ed99d4ad682b554119d8a2b4f7e8961fa12321ae270855983f",
            "356feb42ea76ef624d29f783085830252408206a362156596a24e72dff9ee5dc",
            "62ffc1d2009e49fc48053f70c826fb376e8308b5fecfe30cf485fae7bc6f9d74",
            "54c9e573c0c3747c3369dd46d4299bc5102b9d6eaa48a0f97d04f43a5df35e85"
    ));

    private static volatile String cachedGroup = null;
    private static volatile long lastTrustRefreshAt = 0L;
    private static final AtomicBoolean trustRefreshing = new AtomicBoolean(false);

    private IyunciSsoShare() {}

    static String authorityOf(String pkg) {
        return pkg + ".iyunci.sso";
    }

    static void publish(Context context, String token) {
        Context app = context.getApplicationContext();
        SharedPreferences prefs = app.getSharedPreferences(PREFS_SHARE, Context.MODE_PRIVATE);
        if (token == null || token.trim().isEmpty()) {
            try {
                new SecretStore(app).remove(SECRET_SSO_TOKEN);
            } catch (Exception ignored) {
            }
            prefs.edit().remove(COLUMN_TOKEN).apply();
            return;
        }
        String trimmed = token.trim();
        try {
            new SecretStore(app).put(SECRET_SSO_TOKEN, trimmed);
            prefs.edit().remove(COLUMN_TOKEN).apply();
        } catch (Exception e) {
            prefs.edit().putString(COLUMN_TOKEN, trimmed).apply();
        }
    }

    static String localToken(Context context) {
        Context app = context.getApplicationContext();
        try {
            String v = new SecretStore(app).get(SECRET_SSO_TOKEN);
            if (v != null && !v.trim().isEmpty()) return v.trim();
        } catch (Exception ignored) {
        }
        String fb = app.getSharedPreferences(PREFS_SHARE, Context.MODE_PRIVATE).getString(COLUMN_TOKEN, null);
        return (fb != null && !fb.trim().isEmpty()) ? fb.trim() : null;
    }

    static String localDeviceGroup(Context context) {
        Context app = context.getApplicationContext();
        try {
            String v = new SecretStore(app).get(SECRET_DEVICE_GROUP);
            if (v != null && GROUP_RE.matcher(v.trim()).matches()) return v.trim();
        } catch (Exception ignored) {
        }
        String fb = app.getSharedPreferences(PREFS_SHARE, Context.MODE_PRIVATE).getString(COLUMN_GROUP, null);
        return (fb != null && GROUP_RE.matcher(fb.trim()).matches()) ? fb.trim() : null;
    }

    private static void saveLocalDeviceGroup(Context context, String group) {
        Context app = context.getApplicationContext();
        SharedPreferences prefs = app.getSharedPreferences(PREFS_SHARE, Context.MODE_PRIVATE);
        try {
            new SecretStore(app).put(SECRET_DEVICE_GROUP, group);
            prefs.edit().remove(COLUMN_GROUP).apply();
        } catch (Exception e) {
            prefs.edit().putString(COLUMN_GROUP, group).apply();
        }
    }

    static String deviceGroup(Context context) {
        String cur = cachedGroup;
        if (cur != null) return cur;
        String mine = localDeviceGroup(context);
        List<String> all = new ArrayList<>();
        if (mine != null && GROUP_RE.matcher(mine).matches()) {
            all.add(mine);
        }
        for (String other : queryOthers(context, PATH_GROUP, COLUMN_GROUP, false)) {
            if (other != null && GROUP_RE.matcher(other).matches()) {
                all.add(other);
            }
        }
        String chosen;
        if (!all.isEmpty()) {
            Collections.sort(all);
            chosen = all.get(0);
        } else {
            chosen = UUID.randomUUID().toString();
        }
        if (!chosen.equals(mine)) {
            saveLocalDeviceGroup(context, chosen);
        }
        cachedGroup = chosen;
        return chosen;
    }

    static List<String> readAllFromOtherApps(Context context) {
        refreshTrustedIfStaleSync(context);
        return queryOthers(context, "token", COLUMN_TOKEN, false);
    }

    private static List<String> queryOthers(Context context, String path, String column, boolean firstOnly) {
        LinkedHashSet<String> out = new LinkedHashSet<>();
        String me = context.getPackageName();
        PackageManager pm = context.getPackageManager();
        for (String pkg : candidates(context)) {
            if (pkg == null || pkg.isEmpty() || pkg.equals(me)) continue;
            if (!isTrusted(context, pkg)) continue;
            String authority = authorityOf(pkg);
            ProviderInfo info = pm.resolveContentProvider(authority, 0);
            if (info == null || !pkg.equals(info.packageName)) continue;
            try (Cursor c = context.getContentResolver().query(
                    Uri.parse("content://" + authority + "/" + path),
                    null, null, null, null)) {
                if (c != null) {
                    int idx = c.getColumnIndex(column);
                    if (idx >= 0 && c.moveToFirst()) {
                        String val = c.getString(idx);
                        if (val != null && !val.trim().isEmpty()) {
                            out.add(val.trim());
                            if (firstOnly) break;
                        }
                    }
                }
            } catch (Exception ignored) {
            }
        }
        return new ArrayList<>(out);
    }

    private static List<String> candidates(Context context) {
        LinkedHashSet<String> ordered = new LinkedHashSet<>(BUILTIN_PACKAGES);
        ordered.addAll(cachedPlatformPackages(context));
        List<String> discovered = discoverMarkerPackages(context);
        Collections.sort(discovered);
        ordered.addAll(discovered);
        return new ArrayList<>(ordered);
    }

    private static List<String> discoverMarkerPackages(Context context) {
        List<String> out = new ArrayList<>();
        try {
            PackageManager pm = context.getPackageManager();
            Intent intent = new Intent(DISCOVERY_ACTION);
            List<ResolveInfo> found;
            if (Build.VERSION.SDK_INT >= 33) {
                found = pm.queryIntentServices(intent, PackageManager.ResolveInfoFlags.of(0));
            } else {
                found = pm.queryIntentServices(intent, 0);
            }
            if (found != null) {
                for (ResolveInfo ri : found) {
                    if (ri != null && ri.serviceInfo != null && ri.serviceInfo.packageName != null) {
                        out.add(ri.serviceInfo.packageName);
                    }
                }
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    static boolean isTrusted(Context context, String pkg) {
        Set<String> theirs = packageCertsSha256(context, pkg);
        if (theirs.isEmpty()) return false;
        for (String c : theirs) {
            if (BUILTIN_CERTS.contains(c)) return true;
        }
        Set<String> platformCerts = cachedPlatformCerts(context);
        for (String c : theirs) {
            if (platformCerts.contains(c)) return true;
        }
        Set<String> mine = packageCertsSha256(context, context.getPackageName());
        for (String c : theirs) {
            if (mine.contains(c)) return true;
        }
        return false;
    }

    private static Set<String> packageCertsSha256(Context context, String pkg) {
        Set<String> out = new HashSet<>();
        try {
            PackageManager pm = context.getPackageManager();
            Signature[] sigs = null;
            if (Build.VERSION.SDK_INT >= 28) {
                PackageInfo pi = pm.getPackageInfo(pkg, PackageManager.GET_SIGNING_CERTIFICATES);
                SigningInfo si = pi != null ? pi.signingInfo : null;
                if (si != null) {
                    sigs = si.hasMultipleSigners() ? si.getApkContentsSigners() : si.getSigningCertificateHistory();
                }
            } else {
                @SuppressWarnings("deprecation")
                PackageInfo pi = pm.getPackageInfo(pkg, PackageManager.GET_SIGNATURES);
                if (pi != null) sigs = pi.signatures;
            }
            if (sigs != null) {
                for (Signature s : sigs) {
                    if (s != null) {
                        out.add(sha256Hex(s.toByteArray()));
                    }
                }
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    private static String sha256Hex(byte[] bytes) throws Exception {
        byte[] digest = MessageDigest.getInstance("SHA-256").digest(bytes);
        StringBuilder sb = new StringBuilder(digest.length * 2);
        for (byte b : digest) {
            sb.append(String.format("%02x", b & 0xff));
        }
        return sb.toString();
    }

    private static Set<String> cachedPlatformPackages(Context context) {
        SharedPreferences prefs = context.getApplicationContext().getSharedPreferences(PREFS_TRUST, Context.MODE_PRIVATE);
        Set<String> s = prefs.getStringSet("packages", null);
        return s != null ? new HashSet<>(s) : Collections.emptySet();
    }

    private static Set<String> cachedPlatformCerts(Context context) {
        SharedPreferences prefs = context.getApplicationContext().getSharedPreferences(PREFS_TRUST, Context.MODE_PRIVATE);
        Set<String> s = prefs.getStringSet("certs", null);
        return s != null ? new HashSet<>(s) : Collections.emptySet();
    }

    static void refreshTrustedInBackground(Context context) {
        long now = System.currentTimeMillis();
        if (now - lastTrustRefreshAt < 10 * 60 * 1000L) return;
        if (!trustRefreshing.compareAndSet(false, true)) return;
        final Context app = context.getApplicationContext();
        new Thread(() -> {
            try {
                fetchAndStoreTrusted(app);
            } finally {
                trustRefreshing.set(false);
            }
        }, "iyunci-sso-trust").start();
    }

    private static void refreshTrustedIfStaleSync(Context context) {
        Context app = context.getApplicationContext();
        SharedPreferences prefs = app.getSharedPreferences(PREFS_TRUST, Context.MODE_PRIVATE);
        long updatedAt = prefs.getLong("updated_at", 0L);
        if (System.currentTimeMillis() - updatedAt < 6 * 3600 * 1000L) return;
        fetchAndStoreTrusted(app);
    }

    private static void fetchAndStoreTrusted(Context app) {
        lastTrustRefreshAt = System.currentTimeMillis();
        HttpsURLConnection conn = null;
        try {
            conn = (HttpsURLConnection) new URL(ISSUER + "/v1/auth/sso/trusted").openConnection();
            conn.setRequestMethod("GET");
            conn.setConnectTimeout(6000);
            conn.setReadTimeout(6000);
            conn.setRequestProperty("Accept", "application/json");
            if (conn.getResponseCode() != 200) return;
            String raw;
            try (InputStream in = conn.getInputStream(); ByteArrayOutputStream bos = new ByteArrayOutputStream()) {
                byte[] buf = new byte[2048];
                int n;
                while ((n = in.read(buf)) != -1) bos.write(buf, 0, n);
                raw = new String(bos.toByteArray(), StandardCharsets.UTF_8);
            }
            JSONObject doc = new JSONObject(raw);
            JSONObject data = doc.optJSONObject("data");
            if (data == null) return;
            Set<String> pkgs = new HashSet<>();
            JSONArray pa = data.optJSONArray("packages");
            if (pa != null) {
                for (int i = 0; i < pa.length(); i++) {
                    String p = pa.optString(i, "").trim();
                    if (!p.isEmpty()) pkgs.add(p);
                }
            }
            Set<String> certs = new HashSet<>();
            JSONArray ca = data.optJSONArray("certs");
            if (ca != null) {
                for (int i = 0; i < ca.length(); i++) {
                    String c = ca.optString(i, "").trim().toLowerCase();
                    if (c.length() == 64) certs.add(c);
                }
            }
            app.getSharedPreferences(PREFS_TRUST, Context.MODE_PRIVATE)
                    .edit()
                    .putStringSet("packages", pkgs)
                    .putStringSet("certs", certs)
                    .putLong("updated_at", System.currentTimeMillis())
                    .apply();
        } catch (Exception ignored) {
        } finally {
            if (conn != null) conn.disconnect();
        }
    }
}

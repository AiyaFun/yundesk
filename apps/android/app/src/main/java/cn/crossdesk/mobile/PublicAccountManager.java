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
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;
import javax.net.ssl.HttpsURLConnection;
import org.json.JSONObject;

final class PublicAccountManager {
    static final String OFFICIAL_HOST = "yundesk-pub.iyunci.cn";
    static final int OFFICIAL_PORT = 443;
    private static final String BASE_URL = "https://yundesk-pub.iyunci.cn";
    private static final String PREFS_NAME = "public_account";
    private static final String KEY_EMAIL = "email";
    private static final String KEY_FALLBACK_TOKEN = "token_fallback";
    private static final String SECRET_SCOPE = "public_auth.session_token";

    private final Context appContext;
    private final SharedPreferences prefs;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService executor = Executors.newSingleThreadExecutor();

    private String signedInEmail = "";
    private String token = "";
    private int cooldownSeconds = 0;
    private boolean busy = false;
    private Runnable onChange;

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

    PublicAccountManager(Context context) {
        this.appContext = context.getApplicationContext();
        this.prefs = appContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        String savedEmail = prefs.getString(KEY_EMAIL, "");
        String savedToken = "";
        try {
            savedToken = new SecretStore(appContext).get(SECRET_SCOPE);
        } catch (Exception ignored) {
        }
        if (savedToken.isEmpty()) {
            savedToken = prefs.getString(KEY_FALLBACK_TOKEN, "");
        }
        if (!savedEmail.isEmpty() && !savedToken.isEmpty()) {
            this.signedInEmail = savedEmail;
            this.token = savedToken;
        }
    }

    void setOnChange(Runnable listener) {
        this.onChange = listener;
    }

    private void notifyChanged() {
        if (onChange != null) onChange.run();
    }

    boolean isSignedIn() {
        return !signedInEmail.isEmpty() && !token.isEmpty();
    }

    String signedInEmail() {
        return signedInEmail;
    }

    int cooldownSeconds() {
        return cooldownSeconds;
    }

    boolean isBusy() {
        return busy;
    }

    private void saveSession(String email, String tok) {
        this.signedInEmail = email;
        this.token = tok;
        SharedPreferences.Editor editor = prefs.edit().putString(KEY_EMAIL, email);
        try {
            new SecretStore(appContext).put(SECRET_SCOPE, tok);
            editor.remove(KEY_FALLBACK_TOKEN);
        } catch (Exception e) {
            editor.putString(KEY_FALLBACK_TOKEN, tok);
        }
        editor.apply();
        notifyChanged();
    }

    private void clearSession() {
        this.signedInEmail = "";
        this.token = "";
        try {
            new SecretStore(appContext).remove(SECRET_SCOPE);
        } catch (Exception ignored) {
        }
        prefs.edit().remove(KEY_EMAIL).remove(KEY_FALLBACK_TOKEN).apply();
        notifyChanged();
    }

    private void startCooldown(int seconds) {
        mainHandler.removeCallbacks(cooldownTick);
        cooldownSeconds = Math.max(0, seconds);
        notifyChanged();
        if (cooldownSeconds > 0) {
            mainHandler.postDelayed(cooldownTick, 1000L);
        }
    }

    private static String localizeReason(String reason, String fallback) {
        if (reason == null) return fallback;
        switch (reason) {
            case "INVALID_EMAIL":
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
            case "EMAIL_SEND_FAILED":
                return L10n.tr("验证码邮件发送失败，请稍后重试");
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

    private static HttpResult postJson(String path, JSONObject payload, String bearerToken, int timeoutMs) throws Exception {
        HttpsURLConnection conn = (HttpsURLConnection) new URL(BASE_URL + path).openConnection();
        try {
            conn.setRequestMethod("POST");
            conn.setConnectTimeout(timeoutMs);
            conn.setReadTimeout(timeoutMs);
            conn.setDoOutput(true);
            conn.setRequestProperty("Content-Type", "application/json; charset=utf-8");
            if (bearerToken != null && !bearerToken.isEmpty()) {
                conn.setRequestProperty("Authorization", "Bearer " + bearerToken);
            }
            byte[] bodyBytes = (payload != null ? payload.toString() : "{}").getBytes(StandardCharsets.UTF_8);
            conn.setFixedLengthStreamingMode(bodyBytes.length);
            try (OutputStream os = conn.getOutputStream()) {
                os.write(bodyBytes);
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

    void sendCode(String rawEmail, Consumer<String> onResult) {
        final String email = rawEmail == null ? "" : rawEmail.trim().toLowerCase(Locale.ROOT);
        if (!email.contains("@") || !email.contains(".")) {
            onResult.accept(L10n.tr("请输入有效的邮箱地址"));
            return;
        }
        if (busy || cooldownSeconds > 0) return;
        busy = true;
        notifyChanged();
        final String lang = Locale.getDefault().getLanguage().startsWith("zh") ? "zh-Hans" : "en-US";
        executor.execute(() -> {
            String err = null;
            int cd = 60;
            try {
                JSONObject req = new JSONObject();
                req.put("email", email);
                req.put("lang", lang);
                HttpResult res = postJson("/api/auth/send-code", req, null, 15000);
                if (res.status == 200 && res.json != null && res.json.optBoolean("ok", false)) {
                    cd = res.json.optInt("cooldown", 60);
                } else {
                    String reason = res.json != null ? res.json.optString("reason", "") : "";
                    err = localizeReason(reason, L10n.tr("验证码邮件发送失败，请稍后重试"));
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

    void verifyCode(String rawEmail, String rawCode, Consumer<String> onResult) {
        final String email = rawEmail == null ? "" : rawEmail.trim().toLowerCase(Locale.ROOT);
        final String code = rawCode == null ? "" : rawCode.replaceAll("[^0-9]", "");
        if (!email.contains("@") || code.length() != 6) {
            onResult.accept(L10n.tr("请输入邮箱和 6 位数字验证码"));
            return;
        }
        if (busy) return;
        busy = true;
        notifyChanged();
        final String devName = (Build.MANUFACTURER + " " + Build.MODEL).trim();
        executor.execute(() -> {
            String err = null;
            String newToken = "";
            String verifiedEmail = email;
            try {
                JSONObject req = new JSONObject();
                req.put("email", email);
                req.put("code", code);
                req.put("device_name", devName.isEmpty() ? "YunDesk Android" : devName);
                HttpResult res = postJson("/api/auth/verify-code", req, null, 15000);
                if (res.status == 200 && res.json != null && res.json.optBoolean("ok", false)) {
                    newToken = res.json.optString("token", "");
                    verifiedEmail = res.json.optString("email", email);
                    if (!newToken.isEmpty()) {
                        try {
                            postJson("/api/auth/heartbeat", new JSONObject(), newToken, 10000);
                        } catch (Exception ignored) {
                        }
                    } else {
                        err = L10n.tr("验证码不正确，请核对后重试");
                    }
                } else {
                    String reason = res.json != null ? res.json.optString("reason", "") : "";
                    err = localizeReason(reason, L10n.tr("验证码不正确，请核对后重试"));
                }
            } catch (Exception e) {
                err = L10n.tr("网络请求失败，请检查网络连接");
            }
            final String finalErr = err;
            final String finalTok = newToken;
            final String finalEmail = verifiedEmail;
            mainHandler.post(() -> {
                busy = false;
                if (finalErr == null && !finalTok.isEmpty()) {
                    saveSession(finalEmail, finalTok);
                } else {
                    notifyChanged();
                }
                onResult.accept(finalErr);
            });
        });
    }

    void heartbeat(Consumer<Boolean> onResult) {
        final String currentToken = this.token;
        if (currentToken.isEmpty()) {
            if (onResult != null) onResult.accept(false);
            return;
        }
        executor.execute(() -> {
            boolean ok = true;
            boolean unauthorized = false;
            try {
                HttpResult res = postJson("/api/auth/heartbeat", new JSONObject(), currentToken, 10000);
                if (res.status == 401) {
                    unauthorized = true;
                    ok = false;
                } else {
                    ok = (res.status == 200);
                }
            } catch (Exception ignored) {
                // Keep session across transient network drops.
                ok = true;
            }
            final boolean finalOk = ok;
            final boolean finalUnauthorized = unauthorized;
            mainHandler.post(() -> {
                if (finalUnauthorized && currentToken.equals(token)) {
                    clearSession();
                }
                if (onResult != null) onResult.accept(finalOk);
            });
        });
    }

    void signOut(Runnable onDone) {
        final String currentToken = this.token;
        clearSession();
        executor.execute(() -> {
            if (!currentToken.isEmpty()) {
                try {
                    postJson("/api/auth/logout", new JSONObject(), currentToken, 8000);
                } catch (Exception ignored) {
                }
            }
            if (onDone != null) mainHandler.post(onDone);
        });
    }

    void deleteAccount(Consumer<Boolean> onResult) {
        final String currentToken = this.token;
        if (currentToken.isEmpty()) {
            clearSession();
            if (onResult != null) onResult.accept(true);
            return;
        }
        if (busy) return;
        busy = true;
        notifyChanged();
        executor.execute(() -> {
            boolean ok = false;
            try {
                HttpResult res = postJson("/api/auth/delete-account", new JSONObject(), currentToken, 12000);
                ok = (res.status == 200 || res.status == 401);
            } catch (Exception ignored) {
            }
            final boolean finalOk = ok;
            mainHandler.post(() -> {
                busy = false;
                if (finalOk) {
                    clearSession();
                } else {
                    notifyChanged();
                }
                if (onResult != null) onResult.accept(finalOk);
            });
        });
    }
}

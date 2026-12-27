package cn.crossdesk.mobile;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The clipboard sync engine that all platforms share (libs/clipsync).
 *
 * One worker thread makes every call, in order, so that an engine is closed
 * before the next one opens its files and its port. Events come on the main
 * thread, and none after close().
 */
final class ClipEngine {
    static final int APPLY = 1, ARRIVED = 2, TRANSFER = 3, DEVICES = 4, PAIRING = 5, JOINED = 6,
            KEY_CHANGED = 7, SKIPPED = 8, BUSY = 9, BLOCKED = 10, SIGN_IN = 11;
    interface Listener { void clipEvent(int event, JSONObject message, byte[] contents); }
    /** What the account's device list needs to know about this phone. */
    static final class Identity {
        final String publicKey, fingerprint, entryKey, entryHost;
        Identity(JSONObject value) throws JSONException {
            publicKey = value.getString("public_key");
            fingerprint = value.getString("fingerprint");
            entryKey = value.getString("entry_key");
            entryHost = value.getString("entry_host");
        }
    }

    static final ExecutorService WORK = Executors.newSingleThreadExecutor(r -> new Thread(r, "YunDesk Clip"));
    static { System.loadLibrary("crossdesk_android"); }

    private static volatile Identity identity;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Listener listener;
    private volatile boolean closed;
    private long handle; // WORK only. Zero when the engine could not start.

    ClipEngine(Callable<String> seed, JSONObject options, Listener listener) {
        this.listener = listener;
        WORK.execute(() -> {
            try {
                handle = nCreate(this, seed.call(), utf8(options));
            } catch (Exception error) {
                Log.e("YunDeskClip", "The device identity is unavailable", error);
            }
            if (handle == 0) Log.e("YunDeskClip", "Clipboard sync could not start");
        });
    }
    void close() {
        closed = true;
        WORK.execute(() -> {
            if (handle != 0) nDestroy(handle);
            handle = 0;
        });
    }

    interface Call { void with(long handle); }
    private void call(Call call) { WORK.execute(() -> { if (handle != 0) call.with(handle); }); }
    static byte[] utf8(Object json) { return json.toString().getBytes(StandardCharsets.UTF_8); }

    void configure(JSONObject settings) { call(h -> nConfigure(h, utf8(settings))); }
    void setSelf(JSONObject self) { call(h -> nSetSelf(h, utf8(self))); }
    void setPaused(boolean paused) { call(h -> nSetPaused(h, paused)); }
    /** Null: signed out. */
    void setAccount(JSONArray entries) { call(h -> nSetAccount(h, entries == null ? null : utf8(entries))); }

    void copiedText(String text, long at) { call(h -> nCopiedText(h, text.getBytes(StandardCharsets.UTF_8), at)); }
    void copiedPrivately() { call(ClipEngine::nCopiedPrivately); }
    void applied(String item, boolean ok) { call(h -> nApplied(h, item, ok)); }
    /** Descriptors belong to the engine afterwards. `failed` runs when nothing could be read. */
    void copiedImage(int descriptor, JSONObject info, byte[] thumbnail, long at, Runnable failed) {
        WORK.execute(() -> {
            if (handle == 0) ClipFiles.close(descriptor);
            else if (!nCopiedImage(handle, descriptor, utf8(info), thumbnail, at)) main.post(failed);
        });
    }
    void copiedFiles(int[] descriptors, JSONObject info, byte[] thumbnail, long at) {
        WORK.execute(() -> {
            if (handle != 0) nCopiedFiles(handle, descriptors, utf8(info), thumbnail, at);
            else for (int descriptor : descriptors) ClipFiles.close(descriptor);
        });
    }

    void fetch(String item) { call(h -> nFetch(h, item)); }
    void cancel(String item) { call(h -> nCancel(h, item)); }
    void enableDevice(String key, boolean on) { call(h -> nEnableDevice(h, key, on)); }
    void confirmDevice(String key) { call(h -> nConfirmDevice(h, key)); }
    void unpair(String key) { call(h -> nUnpair(h, key)); }
    void openPairing(boolean open) { call(h -> nOpenPairing(h, open)); }
    void pairWith(String instance) { call(h -> nPairWith(h, instance)); }
    void confirmPairing(boolean same) { call(h -> nConfirmPairing(h, same)); }
    void addAddress(String address) { call(h -> nAddAddress(h, address)); }
    void networkChanged() { call(ClipEngine::nNetworkChanged); }
    /** Also over the internet. Null: only on the local network. `certificates` is asked for on the worker. */
    void setOtherNetworks(JSONObject options, Callable<String> certificates) {
        call(h -> {
            if (options != null) try {
                options.put("certificates", certificates.call());
            } catch (Exception error) {
                Log.w("YunDeskClip", "No certificates for other networks", error);
            }
            nSetOtherNetworks(h, options == null ? null : utf8(options));
        });
    }
    /** Whether this account may use the relay of the official service. */
    static boolean officialAllowed(String account) {
        return !account.isEmpty() && nOfficialAllowed(account.getBytes(StandardCharsets.UTF_8));
    }
    /** Ends those connections for now, while others still know how to reach this phone. */
    void restOtherNetworks(boolean rest) { call(h -> nRestOtherNetworks(h, rest)); }
    void retry() { call(ClipEngine::nRetry); }

    static boolean validAddress(String address) { return nValidAddress(address); }
    /** For background threads. Makes the key of this phone if there is none yet. */
    static Identity identity(Context context) {
        Identity known = identity;
        if (known != null) return known;
        try {
            byte[] value = nIdentity(NativeSession.trustKey(context));
            if (value == null) return null;
            return identity = new Identity(new JSONObject(new String(value, StandardCharsets.UTF_8)));
        } catch (Exception error) {
            Log.w("YunDeskClip", "The device identity is unavailable", error);
            return null;
        }
    }
    /** Signed out while sync is off: devices of that account must not come back. */
    static void forgetOwn(String roster) { WORK.execute(() -> nForgetOwn(roster)); }

    // Called by native code on a thread of the engine.
    @SuppressWarnings("unused")
    private void onEvent(int event, byte[] message, byte[] contents) {
        if (closed) return;
        try {
            JSONObject value = new JSONObject(new String(message, StandardCharsets.UTF_8));
            main.post(() -> { if (!closed) listener.clipEvent(event, value, contents); });
        } catch (JSONException error) {
            Log.w("YunDeskClip", "Unreadable event " + event);
        }
    }

    static native byte[] nIdentity(String seed);
    private static native boolean nForgetOwn(String roster);
    private static native long nCreate(ClipEngine owner, String seed, byte[] options);
    private static native void nDestroy(long handle);
    private static native void nConfigure(long handle, byte[] settings);
    private static native void nSetSelf(long handle, byte[] self);
    private static native void nSetPaused(long handle, boolean paused);
    private static native void nSetAccount(long handle, byte[] entries);
    private static native void nCopiedText(long handle, byte[] text, long at);
    private static native boolean nCopiedImage(long handle, int descriptor, byte[] info, byte[] thumbnail, long at);
    private static native void nCopiedFiles(long handle, int[] descriptors, byte[] info, byte[] thumbnail, long at);
    private static native void nCopiedPrivately(long handle);
    private static native void nApplied(long handle, String item, boolean ok);
    private static native void nFetch(long handle, String item);
    private static native void nCancel(long handle, String item);
    private static native void nEnableDevice(long handle, String key, boolean on);
    private static native void nConfirmDevice(long handle, String key);
    private static native void nUnpair(long handle, String key);
    private static native void nOpenPairing(long handle, boolean open);
    private static native void nPairWith(long handle, String instance);
    private static native void nConfirmPairing(long handle, boolean same);
    private static native boolean nValidAddress(String address);
    private static native void nAddAddress(long handle, String address);
    private static native void nNetworkChanged(long handle);
    private static native void nSetOtherNetworks(long handle, byte[] options);
    private static native boolean nOfficialAllowed(byte[] account);
    private static native void nRestOtherNetworks(long handle, boolean rest);
    private static native void nRetry(long handle);
}

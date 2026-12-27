package cn.crossdesk.mobile;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;

/**
 * Reads what was copied, when Android lets this app do that: always up to Android 9, and since
 * then only while YunDesk is in front. Main thread.
 */
final class ClipReader {
    interface Sink { void clip(ClipData clip); }
    private static final long SETTLE_MS = 120;
    private final Sink sink;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ClipboardManager clipboard;
    private final ClipboardManager.OnPrimaryClipChangedListener changed = this::readNow;
    private boolean started, focused;

    ClipReader(Context context, Sink sink) {
        this.sink = sink;
        clipboard = context.getSystemService(ClipboardManager.class);
    }
    static boolean always() { return Build.VERSION.SDK_INT < 29; }

    void start() {
        if (started) return;
        started = true;
        clipboard.addPrimaryClipChangedListener(changed);
    }
    void stop() {
        if (!started) return;
        started = false;
        clipboard.removePrimaryClipChangedListener(changed);
        main.removeCallbacksAndMessages(null);
    }
    /** A window of YunDesk has the input focus, so the clipboard is open to it. */
    void setFocused(boolean value) {
        focused = value;
        if (value) main.postDelayed(this::readNow, SETTLE_MS);
    }
    void readNow() {
        if (!started || !(focused || always())) return;
        try {
            ClipData clip = clipboard.getPrimaryClip();
            if (clip != null) sink.clip(clip);
        } catch (RuntimeException error) {
            android.util.Log.w("YunDeskClip", "The clipboard could not be read", error);
        }
    }
}

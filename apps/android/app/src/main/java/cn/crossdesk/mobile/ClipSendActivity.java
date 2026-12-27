package cn.crossdesk.mobile;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

/**
 * "Send clipboard" in the notification. Android shows the clipboard only to the app in front, so
 * this window without anything in it is in front for a moment. Not for other apps.
 */
public final class ClipSendActivity extends Activity {
    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean taken;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        if (state != null || !ClipSync.get(this).enabled()) finish();
    }
    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused && !taken && !isFinishing()) { taken = true; read(0); }
    }
    private void read(int attempt) {
        ClipData clip = null;
        try { clip = getSystemService(ClipboardManager.class).getPrimaryClip(); }
        catch (RuntimeException error) { android.util.Log.w("YunDeskClip", "The clipboard could not be read", error); }
        // The clipboard service may learn of the new focus a moment later.
        if (clip == null && attempt < 6) { main.postDelayed(() -> read(attempt + 1), 30); return; }
        ClipSync sync = ClipSync.get(this);
        sync.apply();
        if (sync.paused()) sync.resume();
        // Stays until the documents are open: the permission to read them ends with it.
        String problem = sync.send(clip, () -> finishWith(sync.sent()));
        if (problem != null) finishWith(problem);
    }
    private void finishWith(String message) {
        Toast.makeText(getApplicationContext(), message, Toast.LENGTH_SHORT).show();
        finish();
    }
    @Override protected void onDestroy() {
        main.removeCallbacksAndMessages(null);
        super.onDestroy();
    }
}

package cn.crossdesk.mobile;

import android.app.KeyguardManager;
import android.content.Context;
import android.graphics.PixelFormat;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import java.util.function.BooleanSupplier;

/**
 * An invisible window over the app in use, for a moment and only if the user has allowed YunDesk to
 * be shown there. While it has the input focus, the clipboard takes what YunDesk writes. Main thread.
 */
final class ClipFront {
    private static final long PAUSE_MS = 60, LONGEST_MS = 1200;
    private final Context context;
    private final WindowManager windows;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable attempt = this::attempt, expired = this::expired;
    private BooleanSupplier task;
    private Runnable otherwise;
    private View window;

    ClipFront(Context context) {
        this.context = context;
        windows = context.getSystemService(WindowManager.class);
    }
    static boolean allowed(Context context) { return Settings.canDrawOverlays(context); }

    /** Runs `next` with the focus until it returns true. If it has not after about a second, `otherwise` runs. */
    void run(BooleanSupplier next, Runnable otherwise) {
        if (context.getSystemService(KeyguardManager.class).isKeyguardLocked()) return;
        if (!allowed(context)) {
            if (otherwise != null) otherwise.run();
            return;
        }
        close();
        task = next;
        this.otherwise = otherwise;
        View view = new View(context) {
            @Override public void onWindowFocusChanged(boolean focused) {
                super.onWindowFocusChanged(focused);
                if (focused && window == this) main.post(attempt);
            }
        };
        WindowManager.LayoutParams how = new WindowManager.LayoutParams(1, 1, WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                // Touches pass through, while allowing real input focus even when an IME is open.
                WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL,
                PixelFormat.TRANSPARENT);
        how.gravity = Gravity.TOP | Gravity.START;
        how.setTitle("YunDesk clipboard");
        try { windows.addView(view, how); }
        catch (RuntimeException error) {
            android.util.Log.w("YunDeskClip", "The window for the clipboard was refused", error);
            expired();
            return;
        }
        window = view;
        main.postDelayed(attempt, 150);
        main.postDelayed(expired, LONGEST_MS);
    }
    private void attempt() {
        main.removeCallbacks(attempt);
        if (window == null) return;
        if (task.getAsBoolean()) close();
        else main.postDelayed(attempt, PAUSE_MS);
    }
    private void expired() {
        Runnable next = otherwise;
        close();
        if (next != null) next.run();
    }
    /** Whatever happens, the focus goes back to the app in use. */
    void close() {
        main.removeCallbacks(attempt);
        main.removeCallbacks(expired);
        task = null;
        otherwise = null;
        View old = window;
        window = null;
        if (old != null) try { windows.removeViewImmediate(old); }
        catch (RuntimeException gone) { android.util.Log.w("YunDeskClip", "The window for the clipboard was gone", gone); }
    }
}

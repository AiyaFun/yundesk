package cn.crossdesk.mobile;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

/**
 * "Copy" in the notification about something received. Some systems (ColorOS, for example) drop
 * without a word what an app in the background puts on the clipboard, so this window without
 * anything in it is in front for a moment. Not for other apps. It is also opened without a tap if
 * the user has allowed that. Then it does not complain, because the notice is still there.
 */
public final class ClipCopyActivity extends Activity {
    static final String BY_ITSELF = "by_itself";
    static Intent intent(Context context, String item) {
        return new Intent(context, ClipCopyActivity.class).setData(Uri.fromParts("clip", item, null))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION);
    }
    private static final int ATTEMPTS = 15;
    private static final long PAUSE_MS = 60;
    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean begun;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        if (state != null) { finish(); return; }
        if (!byItself()) return;
        // The user is typing in another app. If this never gets the focus it must not stay in the way.
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                | android.view.WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
        main.postDelayed(this::finish, 2000);
    }
    private boolean byItself() { return getIntent() != null && getIntent().getBooleanExtra(BY_ITSELF, false); }
    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (!focused || begun || isFinishing()) return;
        begun = true;
        copy(getIntent() == null || getIntent().getData() == null ? "" : getIntent().getData().getSchemeSpecificPart(), 1);
    }
    private void copy(String item, int attempt) {
        ClipSync sync = ClipSync.get(this);
        if (byItself() && attempt == 1 && !sync.wanted(item)) { finish(); return; }
        if (sync.card(item) == null || !sync.card(item).available()) { finishWith(L10n.tr("内容已清理，请重新复制")); return; }
        // The system may learn of the new focus a moment later, so look whether it is there.
        if ((byItself() ? sync.putByItself(item) : sync.copyAgain(item)) && sync.onClipboard(item)) finishWith(ClipSyncPage.copied(sync.card(item)));
        else if (attempt < ATTEMPTS) main.postDelayed(() -> copy(item, attempt + 1), PAUSE_MS);
        else finishWith(L10n.tr("剪贴板写入失败，请重试"));
    }
    private void finishWith(String message) {
        ClipSync.Card card = ClipSync.get(this).cards().isEmpty() ? null : ClipSync.get(this).cards().get(0);
        if (!byItself() || card != null && card.confirmed) Toast.makeText(getApplicationContext(), message, Toast.LENGTH_SHORT).show();
        finish();
    }
    @Override protected void onDestroy() {
        main.removeCallbacksAndMessages(null);
        super.onDestroy();
    }
}

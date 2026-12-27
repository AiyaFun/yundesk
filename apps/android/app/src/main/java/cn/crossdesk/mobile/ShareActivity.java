package cn.crossdesk.mobile;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.LinearLayout;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.List;

/**
 * "Share to YunDesk" in other apps, and "Send to computer" for selected words: pictures, videos, files and texts go to the user's other
 * devices. The files are read from where they are. This window stays until they are open,
 * because the permission to read them ends with it.
 */
public final class ShareActivity extends Activity {
    private final Handler main = new Handler(Looper.getMainLooper());
    private AlertDialog dialog;
    private boolean done;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        List<Uri> documents = documents(getIntent());
        // Selected words come from the menu that also has "Copy".
        CharSequence text = getIntent().getCharSequenceExtra(Intent.ACTION_PROCESS_TEXT.equals(getIntent().getAction())
                ? Intent.EXTRA_PROCESS_TEXT : Intent.EXTRA_TEXT);
        if (documents.isEmpty() && (text == null || text.length() == 0)) {
            finishWith(L10n.tr("没有可以发送的内容"));
            return;
        }
        ClipSync sync = ClipSync.get(this);
        if (!sync.enabled()) {
            MobileUi ui = new MobileUi(this);
            dialog = ui.showConfirmCard(this, "clipboard", false, L10n.tr("先开启跨设备复制粘贴"),
                    L10n.tr("在一台设备上复制，在另一台直接粘贴。只在局域网内直接传输，不经过服务器。"), null, null,
                    L10n.tr("取消"), this::finish, L10n.tr("去开启"), () -> {
                        startActivity(new Intent(this, MainActivity.class).setAction(MainActivity.OPEN_CLIP_SYNC)
                                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP));
                        finish();
                    });
            dialog.setOnDismissListener(closed -> finish());
            return;
        }
        if (state != null) { finish(); return; } // Sent already, before the window was made anew.
        sync.apply();
        if (sync.paused()) sync.resume();
        main.postDelayed(this::showWaiting, 600);
        sync.share(documents, getIntent().getType(), text == null ? "" : text.toString(), () -> finishWith(sync.sent()));
    }
    /** Only documents that another app holds. A path could lead to files of this app. */
    @SuppressWarnings("deprecation")
    private List<Uri> documents(Intent intent) {
        List<Uri> result = new ArrayList<>();
        ArrayList<Uri> many = null;
        try {
            if (Intent.ACTION_SEND_MULTIPLE.equals(intent.getAction()))
                many = Build.VERSION.SDK_INT >= 33 ? intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri.class)
                        : intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
            else {
                Uri one = Build.VERSION.SDK_INT >= 33 ? intent.getParcelableExtra(Intent.EXTRA_STREAM, Uri.class)
                        : intent.getParcelableExtra(Intent.EXTRA_STREAM);
                if (one != null) result.add(one);
            }
        } catch (RuntimeException malformed) {
            android.util.Log.w("YunDeskClip", "Unreadable share", malformed);
        }
        if (many != null) result.addAll(many);
        result.removeIf(uri -> !ClipFiles.isForeign(this, uri));
        return result;
    }
    private void showWaiting() {
        if (done || isFinishing()) return;
        MobileUi ui = new MobileUi(this);
        LinearLayout card = ui.dialogCard();
        card.addView(ui.text(L10n.tr("正在准备发送…"), 16, true));
        ui.gap(card, 12);
        card.addView(ui.loadingDots());
        dialog = ui.showCardDialog(this, card, false);
    }
    private void finishWith(String message) {
        done = true;
        Toast.makeText(getApplicationContext(), message, Toast.LENGTH_SHORT).show();
        finish();
    }
    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        ClipSync.get(this).setFocused(focused);
    }
    @Override protected void onDestroy() {
        main.removeCallbacksAndMessages(null);
        if (dialog != null) { dialog.setOnDismissListener(null); dialog.dismiss(); }
        super.onDestroy();
    }
}

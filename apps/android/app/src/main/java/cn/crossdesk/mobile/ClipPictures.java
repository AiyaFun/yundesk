package cn.crossdesk.mobile;

import android.content.ContentResolver;
import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.io.IOException;
import java.util.HashSet;
import java.util.Map;
import java.util.concurrent.Executor;
import java.util.function.LongSupplier;

/**
 * Some chat apps paste a picture only when its address is one of the phone's gallery, so the one on
 * the clipboard is put there, and taken out again: nobody wants to find all they have copied in it.
 * What is there is remembered on disk, because YunDesk may be ended meanwhile.
 */
final class ClipPictures {
    /** Kept briefly so IMEs (e.g. WeChat IME) can send the picture, then removed from the gallery. */
    static final long CLIPBOARD_MS = 2 * 60_000L;
    /** After something else was copied. The app in which it was pasted may still be sending it. */
    static final long REPLACED_MS = 30_000L;

    static LongSupplier clock = System::currentTimeMillis; // Tests turn it.

    private final ContentResolver resolver;
    private final Context context;
    private final SharedPreferences until; // Addresses, and when each is to be deleted.
    private final Executor files;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable clean = this::clean;

    ClipPictures(Context context, Executor files) {
        this.context = context;
        this.files = files;
        resolver = context.getContentResolver();
        until = context.getSharedPreferences("clip_pictures", Context.MODE_PRIVATE);
        clean();
    }

    /** `earlier` is what this returned for the same picture before, or null. Null if it does not work. */
    @android.annotation.TargetApi(29)
    synchronized Uri put(File file, Uri earlier) {
        Uri uri = earlier != null && until.contains(earlier.toString()) && exists(earlier)
                ? earlier : ClipFiles.publishImage(context, file);
        if (uri != null) until.edit().putLong(uri.toString(), clock.getAsLong() + CLIPBOARD_MS).apply();
        plan();
        return uri;
    }
    /** Something else is on the clipboard now, or is about to be. */
    synchronized void replaced() {
        long soon = clock.getAsLong() + REPLACED_MS;
        SharedPreferences.Editor edit = until.edit();
        for (Map.Entry<String, ?> entry : until.getAll().entrySet())
            if ((Long) entry.getValue() > soon) edit.putLong(entry.getKey(), soon);
        edit.apply();
        plan();
    }
    private boolean exists(Uri uri) {
        try (ParcelFileDescriptor file = resolver.openFileDescriptor(uri, "r")) {
            return file != null;
        } catch (IOException | RuntimeException gone) {
            return false; // The user has deleted it.
        }
    }
    /** Immediately deletes all tracked and leftover Pictures/YunDesk images owned by this app. */
    void clearNow(java.util.function.IntConsumer done) {
        files.execute(() -> {
            int removed = deleteAllNow();
            if (done != null) main.post(() -> done.accept(removed));
        });
    }
    private synchronized int deleteAllNow() {
        int removed = 0;
        SharedPreferences.Editor edit = until.edit();
        for (String address : new HashSet<>(until.getAll().keySet())) {
            try {
                if (resolver.delete(Uri.parse(address), null, null) > 0) ++removed;
            } catch (RuntimeException ignored) { }
            edit.remove(address);
        }
        edit.apply();
        if (android.os.Build.VERSION.SDK_INT >= 29) {
            try {
                int extra = resolver.delete(
                        android.provider.MediaStore.Images.Media.EXTERNAL_CONTENT_URI,
                        android.provider.MediaStore.MediaColumns.RELATIVE_PATH + " LIKE ?",
                        new String[]{android.os.Environment.DIRECTORY_PICTURES + "/YunDesk%"});
                if (extra > 0) removed += extra;
            } catch (RuntimeException ignored) { }
        }
        plan();
        return removed;
    }
    private void clean() { files.execute(this::deleteOld); }
    private synchronized void deleteOld() {
        long now = clock.getAsLong();
        SharedPreferences.Editor edit = until.edit();
        for (String address : new HashSet<>(until.getAll().keySet())) {
            long left = until.getLong(address, 0) - now;
            // Longer than it can be: the clock was set back.
            if (left > 0 && left <= CLIPBOARD_MS) continue;
            try {
                resolver.delete(Uri.parse(address), null, null);
                edit.remove(address);
            } catch (RuntimeException error) {
                android.util.Log.w("YunDeskClip", "A picture could not be removed from the gallery", error);
                edit.putLong(address, now + REPLACED_MS); // Once more later.
            }
        }
        edit.apply();
        plan();
    }
    private void plan() {
        long next = Long.MAX_VALUE;
        for (Object time : until.getAll().values()) next = Math.min(next, (Long) time);
        main.removeCallbacks(clean);
        if (next != Long.MAX_VALUE) main.postDelayed(clean, Math.max(1000, next - clock.getAsLong()));
    }
}

package cn.crossdesk.mobile;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Matrix;
import android.media.ExifInterface;
import android.media.MediaMetadataRetriever;
import android.os.ParcelFileDescriptor;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import java.io.ByteArrayOutputStream;
import java.io.FileDescriptor;

/** What other devices show before the contents have arrived: a small picture and its size. */
final class ClipPreview {
    private static final int SIDE = 320, LIMIT = 32 * 1024;
    byte[] thumbnail;
    int width, height;
    long duration;

    /** An empty preview for anything that is not a picture or a video, or cannot be decoded. */
    static ClipPreview of(ParcelFileDescriptor file, String mime) {
        ClipPreview preview = new ClipPreview();
        try {
            FileDescriptor descriptor = file.getFileDescriptor();
            if (mime.startsWith("image/")) preview.picture(descriptor);
            else if (mime.startsWith("video/")) preview.video(descriptor);
        } catch (Exception | OutOfMemoryError error) {
            android.util.Log.i("YunDeskClip", "No preview for " + mime);
        }
        return preview;
    }

    private static void rewind(FileDescriptor file) throws ErrnoException { Os.lseek(file, 0, OsConstants.SEEK_SET); }
    private void picture(FileDescriptor file) throws Exception {
        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inJustDecodeBounds = true;
        rewind(file);
        BitmapFactory.decodeFileDescriptor(file, null, options);
        if (options.outWidth <= 0 || options.outHeight <= 0) return;
        width = options.outWidth;
        height = options.outHeight;
        options.inJustDecodeBounds = false;
        options.inSampleSize = 1;
        while (Math.max(width, height) / (options.inSampleSize * 2) >= SIDE) options.inSampleSize *= 2;
        rewind(file);
        Bitmap bitmap = BitmapFactory.decodeFileDescriptor(file, null, options);
        rewind(file);
        int turn = turn(file);
        if (turn % 180 != 0) { int side = width; width = height; height = side; }
        thumbnail = encode(bitmap, turn);
    }
    private static int turn(FileDescriptor file) {
        try {
            return switch (new ExifInterface(file).getAttributeInt(ExifInterface.TAG_ORIENTATION, 1)) {
                case ExifInterface.ORIENTATION_ROTATE_90, ExifInterface.ORIENTATION_TRANSPOSE -> 90;
                case ExifInterface.ORIENTATION_ROTATE_180, ExifInterface.ORIENTATION_FLIP_VERTICAL -> 180;
                case ExifInterface.ORIENTATION_ROTATE_270, ExifInterface.ORIENTATION_TRANSVERSE -> 270;
                default -> 0;
            };
        } catch (Exception error) {
            return 0; // Not a JPEG.
        }
    }
    private void video(FileDescriptor file) throws Exception {
        try (Retriever video = new Retriever()) {
            rewind(file);
            video.setDataSource(file);
            width = video.number(MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH);
            height = video.number(MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT);
            duration = video.number(MediaMetadataRetriever.METADATA_KEY_DURATION);
            if (video.number(MediaMetadataRetriever.METADATA_KEY_VIDEO_ROTATION) % 180 != 0) {
                int side = width; width = height; height = side;
            }
            // The frame is turned upright already.
            Bitmap frame = width > 0 && height > 0 && android.os.Build.VERSION.SDK_INT >= 27
                    ? video.getScaledFrameAtTime(0, MediaMetadataRetriever.OPTION_CLOSEST_SYNC, SIDE, SIDE)
                    : video.getFrameAtTime(0);
            thumbnail = encode(frame, 0);
        }
    }
    /** MediaMetadataRetriever can be closed only since Android 10. */
    private static final class Retriever extends MediaMetadataRetriever implements AutoCloseable {
        int number(int key) {
            String value = extractMetadata(key);
            try { return value == null ? 0 : (int) Math.min(Integer.MAX_VALUE, Long.parseLong(value)); }
            catch (NumberFormatException error) { return 0; }
        }
        @Override public void close() { try { release(); } catch (Exception ignored) { } }
    }

    static byte[] encode(Bitmap bitmap, int turn) {
        if (bitmap == null) return null;
        for (int side = SIDE; side >= 80; side -= 80) {
            float scale = Math.min(1f, side / (float) Math.max(bitmap.getWidth(), bitmap.getHeight()));
            Matrix matrix = new Matrix();
            matrix.postScale(scale, scale);
            matrix.postRotate(turn);
            Bitmap small = Bitmap.createBitmap(bitmap, 0, 0, bitmap.getWidth(), bitmap.getHeight(), matrix, true);
            // JPEG knows no transparency and would show it black.
            Bitmap opaque = Bitmap.createBitmap(small.getWidth(), small.getHeight(), Bitmap.Config.ARGB_8888);
            opaque.eraseColor(0xFFFFFFFF);
            new android.graphics.Canvas(opaque).drawBitmap(small, 0, 0, null);
            for (int quality = 80; quality >= 50; quality -= 15) {
                ByteArrayOutputStream output = new ByteArrayOutputStream();
                opaque.compress(Bitmap.CompressFormat.JPEG, quality, output);
                if (output.size() <= LIMIT) return output.toByteArray();
            }
        }
        return null;
    }
}

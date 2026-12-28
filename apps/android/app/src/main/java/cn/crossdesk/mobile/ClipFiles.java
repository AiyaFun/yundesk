package cn.crossdesk.mobile;

import android.content.ContentResolver;
import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;
import android.webkit.MimeTypeMap;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

/** Documents of other apps on their way out, and received files on their way to other apps. */
final class ClipFiles {

    /** Open, so that it stays readable when the app that shared it takes its permission back. */
    static final class Document {
        final ParcelFileDescriptor file;
        final String name, mime;
        final long size;
        Document(ParcelFileDescriptor file, String name, String mime, long size) {
            this.file = file; this.name = name; this.mime = mime; this.size = size;
        }
    }

    /** For background threads: the owner may take its time. Never reads files of this app. */
    static Document open(Context context, Uri uri, String declaredType) throws Exception {
        if (!isForeign(context, uri)) throw new IOException("Not a document of another app");
        String mime = type(context, uri, declaredType);
        String extension = MimeTypeMap.getSingleton().getExtensionFromMimeType(mime);
        String name = ClipRules.fileName(displayName(context, uri), extension);
        AssetFileDescriptor source = context.getContentResolver().openAssetFileDescriptor(uri, "r");
        if (source == null) throw new IOException("The document cannot be opened");
        ParcelFileDescriptor file = source.getParcelFileDescriptor();
        StructStat stat = Os.fstat(file.getFileDescriptor());
        long length = source.getDeclaredLength();
        if (OsConstants.S_ISREG(stat.st_mode) && source.getStartOffset() == 0
                && (length == AssetFileDescriptor.UNKNOWN_LENGTH || length == stat.st_size))
            return new Document(file, name, mime, stat.st_size);
        // A pipe, or a part of a larger file: cloud storage apps do this. Its size is not known and
        // it can be read only once, so it is kept as a file without a name until nobody needs it.
        try (InputStream input = source.createInputStream()) {
            File folder = new File(root(context), "sending");
            folder.mkdirs();
            File copy = File.createTempFile("document", null, folder);
            try (OutputStream output = new FileOutputStream(copy)) {
                copy(input, output);
                ParcelFileDescriptor kept = ParcelFileDescriptor.open(copy, ParcelFileDescriptor.MODE_READ_ONLY);
                return new Document(kept, name, mime, copy.length());
            } finally {
                copy.delete();
            }
        }
    }
    static boolean isForeign(Context context, Uri uri) {
        if (uri == null || !ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())) return false;
        String authority = uri.getAuthority();
        if (authority == null) return false;
        // "10@media" names a provider of another user of this phone.
        authority = authority.substring(authority.lastIndexOf('@') + 1);
        String own = context.getPackageName();
        return !authority.equals(own) && !authority.startsWith(own + ".");
    }
    static String type(Context context, Uri uri, String declared) {
        if (declared != null && !declared.contains("*") && !declared.equals("text/uri-list")) return declared;
        try {
            String type = context.getContentResolver().getType(uri);
            if (type != null && !type.contains("*")) return type;
        } catch (RuntimeException ignored) {
            // Its app is gone or does not answer.
        }
        String extension = MimeTypeMap.getFileExtensionFromUrl(uri.toString());
        String type = extension == null ? null : MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
        return type != null ? type : declared != null && declared.startsWith("image/") ? "image/png" : "application/octet-stream";
    }
    private static String displayName(Context context, Uri uri) {
        try (Cursor cursor = context.getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst() && !cursor.isNull(0)) return cursor.getString(0);
        } catch (RuntimeException ignored) {
            // Not every provider answers, and some insist on permissions for this.
        }
        String last = uri.getLastPathSegment();
        return last == null ? "" : last.substring(last.lastIndexOf('/') + 1);
    }
    static void copy(InputStream input, OutputStream output) throws IOException {
        byte[] buffer = new byte[128 * 1024];
        for (int count; (count = input.read(buffer)) > 0; ) output.write(buffer, 0, count);
    }
    static void close(int descriptor) {
        try { ParcelFileDescriptor.adoptFd(descriptor).close(); } catch (IOException ignored) { }
    }

    // --- Received ----------------------------------------------------------------

    /** Private cache. The engine cleans "inbox"; the rest is cleaned here. */
    static File root(Context context) { return new File(context.getCacheDir(), "clip-sync"); }
    static File inbox(Context context) { return new File(root(context), "inbox"); }
    static File outbox(Context context) { return new File(root(context), "outbox"); }

    /** Every file, also those in received folders, because apps can only be given single files. */
    static List<File> flatten(List<File> files, int limit) {
        List<File> result = new ArrayList<>();
        for (File file : files) {
            if (result.size() >= limit) break;
            File[] inside = file.isDirectory() ? file.listFiles() : null;
            if (inside != null) result.addAll(flatten(List.of(inside), limit - result.size()));
            else if (file.isFile()) result.add(file);
        }
        return result;
    }
    /** Deletes what belongs to other items than `keep` and is older than `age`. */
    static void clean(File folder, String keep, long age) {
        File[] items = folder.listFiles();
        if (items == null) return;
        long limit = System.currentTimeMillis() - age;
        for (File item : items) if (!item.getName().equals(keep) && item.lastModified() < limit) delete(item);
    }
    static void delete(File file) {
        File[] inside = file.isDirectory() ? file.listFiles() : null;
        if (inside != null) for (File item : inside) delete(item);
        file.delete();
    }

    /** Publishes a single received image to MediaStore (Pictures/YunDesk) so Feishu, QQ, WeChat and IMEs can paste it. See ClipPictures. */
    @android.annotation.TargetApi(29)
    static Uri publishImage(Context context, File file) {
        if (file == null || !file.isFile() || file.length() <= 0) return null;
        String mime = UpdateApkProvider.mimeForName(file.getName());
        if (mime == null || !mime.startsWith("image/") || mime.contains("*")) mime = "image/png";
        ContentResolver resolver = context.getContentResolver();
        android.content.ContentValues values = new android.content.ContentValues();
        values.put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME, file.getName());
        values.put(android.provider.MediaStore.MediaColumns.MIME_TYPE, mime);
        values.put(android.provider.MediaStore.MediaColumns.RELATIVE_PATH,
                android.os.Environment.DIRECTORY_PICTURES + "/YunDesk");
        values.put(android.provider.MediaStore.MediaColumns.IS_PENDING, 1);
        Uri uri = null;
        try {
            uri = resolver.insert(android.provider.MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values);
            if (uri == null) return null;
            try (InputStream input = new FileInputStream(file);
                 OutputStream output = resolver.openOutputStream(uri, "w")) {
                if (output == null) throw new IOException("No output stream for MediaStore image");
                copy(input, output);
                output.flush();
            }
            values.clear();
            values.put(android.provider.MediaStore.MediaColumns.IS_PENDING, 0);
            resolver.update(uri, values, null, null);
            return uri;
        } catch (IOException | RuntimeException error) {
            android.util.Log.w("YunDeskClip", "Could not publish image to MediaStore", error);
            if (uri != null) {
                try { resolver.delete(uri, null, null); } catch (RuntimeException ignored) { }
            }
            return null;
        }
    }

    /** Copies files to the Downloads folder that every app sees. Android 10 and later. */
    @android.annotation.TargetApi(29)
    static int save(Context context, List<File> files) {
        ContentResolver resolver = context.getContentResolver();
        int saved = 0;
        for (File file : flatten(files, Integer.MAX_VALUE)) {
            android.content.ContentValues values = new android.content.ContentValues();
            values.put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME, file.getName());
            String mime = UpdateApkProvider.mimeForName(file.getName());
            if (!mime.contains("*")) values.put(android.provider.MediaStore.MediaColumns.MIME_TYPE, mime);
            values.put(android.provider.MediaStore.MediaColumns.RELATIVE_PATH,
                    android.os.Environment.DIRECTORY_DOWNLOADS + "/YunDesk");
            values.put(android.provider.MediaStore.MediaColumns.IS_PENDING, 1);
            Uri uri = null;
            try {
                uri = resolver.insert(android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI, values);
                if (uri == null) continue;
                try (InputStream input = new FileInputStream(file); OutputStream output = resolver.openOutputStream(uri)) {
                    copy(input, output);
                }
                values.clear();
                values.put(android.provider.MediaStore.MediaColumns.IS_PENDING, 0);
                resolver.update(uri, values, null, null);
                ++saved;
            } catch (IOException | RuntimeException error) {
                android.util.Log.w("YunDeskClip", "A file could not be saved", error);
                if (uri != null) resolver.delete(uri, null, null);
            }
        }
        return saved;
    }
    private ClipFiles() {}
}

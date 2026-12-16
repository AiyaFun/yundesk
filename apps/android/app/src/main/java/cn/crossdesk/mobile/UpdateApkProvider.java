package cn.crossdesk.mobile;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.webkit.MimeTypeMap;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/** Zero-dependency read-only ContentProvider serving the OTA APK and received transfer files. */
public final class UpdateApkProvider extends ContentProvider {
    private static final String APK_MIME = "application/vnd.android.package-archive";
    private static final String APK_PREFIX = "/yundesk-update-";
    private static final String RECEIVED_PREFIX = "/received/";

    static File apkFile(Context context, String version) {
        File dir = new File(context.getCacheDir(), "ota");
        if (!dir.exists()) dir.mkdirs();
        String safeVer = (version == null ? "" : version).replaceAll("[^0-9A-Za-z._-]", "");
        if (safeVer.isEmpty()) safeVer = "latest";
        return new File(dir, "yundesk-update-" + safeVer + ".apk");
    }

    static void cleanOldApks(Context context, File keep) {
        File dir = new File(context.getCacheDir(), "ota");
        File[] files = dir.listFiles();
        if (files == null) return;
        for (File f : files) {
            if (f.isFile() && f.getName().endsWith(".apk") && (keep == null || !f.equals(keep))) {
                f.delete();
            }
        }
    }

    static Uri contentUri(Context context, String version) {
        String safeVer = (version == null ? "" : version).replaceAll("[^0-9A-Za-z._-]", "");
        if (safeVer.isEmpty()) safeVer = "latest";
        return new Uri.Builder()
                .scheme("content")
                .authority(context.getPackageName() + ".ota")
                .path("yundesk-update-" + safeVer + ".apk")
                .build();
    }

    static Uri stageReceivedFile(Context context, File source, String displayName) throws IOException {
        File dir = new File(context.getCacheDir(), "received");
        if (!dir.exists()) dir.mkdirs();
        String safe = (displayName == null || displayName.isEmpty()) ? source.getName() : displayName;
        safe = safe.replace('/', '_').replace('\\', '_').replace("..", "_");
        if (safe.isEmpty()) safe = "file.bin";
        File dst = new File(dir, safe);
        byte[] buf = new byte[65536];
        try (InputStream in = new FileInputStream(source);
             OutputStream out = new FileOutputStream(dst)) {
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        pruneOldReceivedFiles(dir, dst);
        return new Uri.Builder()
                .scheme("content")
                .authority(context.getPackageName() + ".ota")
                .appendPath("received")
                .appendPath(safe)
                .build();
    }

    private static void pruneOldReceivedFiles(File dir, File keep) {
        File[] files = dir.listFiles();
        if (files == null || files.length <= 12) return;
        java.util.Arrays.sort(files, (a, b) -> Long.compare(b.lastModified(), a.lastModified()));
        long cutoff = System.currentTimeMillis() - 48L * 3600L * 1000L;
        for (int i = 0; i < files.length; i++) {
            File f = files[i];
            if (!f.isFile() || (keep != null && f.equals(keep))) continue;
            if (i >= 12 || f.lastModified() < cutoff) {
                //noinspection ResultOfMethodCallIgnored
                f.delete();
            }
        }
    }

    private static File verifyInsideDir(File baseDir, File candidate) {
        try {
            String base = baseDir.getCanonicalPath();
            String target = candidate.getCanonicalPath();
            if (target.startsWith(base + File.separator)) return candidate;
        } catch (IOException ignored) {
        }
        return null;
    }

    private static File resolveFile(Context ctx, Uri uri) {
        String path = uri.getPath();
        if (ctx == null || path == null) return null;
        if (path.startsWith(APK_PREFIX) && path.endsWith(".apk")) {
            String name = path.substring(1);
            if (name.contains("/") || name.contains("\\") || name.contains("..")) return null;
            File base = new File(ctx.getCacheDir(), "ota");
            return verifyInsideDir(base, new File(base, name));
        }
        if (path.startsWith(RECEIVED_PREFIX)) {
            String name = path.substring(RECEIVED_PREFIX.length());
            if (name.isEmpty() || name.contains("/") || name.contains("\\") || name.contains("..")) return null;
            File base = new File(ctx.getCacheDir(), "received");
            return verifyInsideDir(base, new File(base, name));
        }
        return null;
    }

    static String mimeForName(String name) {
        if (name == null) return "*/*";
        int dot = name.lastIndexOf('.');
        if (dot >= 0 && dot + 1 < name.length()) {
            String ext = name.substring(dot + 1).toLowerCase(java.util.Locale.ROOT);
            switch (ext) {
                case "jpg":
                case "jpeg": return "image/jpeg";
                case "png": return "image/png";
                case "webp": return "image/webp";
                case "gif": return "image/gif";
                case "bmp": return "image/bmp";
                case "heic": return "image/heic";
                case "heif": return "image/heif";
                case "svg": return "image/svg+xml";
                case "mp4": return "video/mp4";
                case "mov": return "video/quicktime";
                case "mkv": return "video/x-matroska";
                case "webm": return "video/webm";
                case "mp3": return "audio/mpeg";
                case "wav": return "audio/wav";
                case "m4a": return "audio/mp4";
                case "flac": return "audio/flac";
                case "pdf": return "application/pdf";
                case "zip": return "application/zip";
                case "apk": return APK_MIME;
                case "txt":
                case "md":
                case "log": return "text/plain";
                case "json": return "application/json";
                case "csv": return "text/csv";
                default: break;
            }
            String mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(ext);
            if (mime != null && !mime.isEmpty() && !"application/octet-stream".equalsIgnoreCase(mime)) {
                return mime;
            }
        }
        return "*/*";
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public String getType(Uri uri) {
        String path = uri.getPath();
        if (path != null && path.startsWith(APK_PREFIX) && path.endsWith(".apk")) return APK_MIME;
        if (path != null && path.startsWith(RECEIVED_PREFIX)) {
            return mimeForName(path.substring(RECEIVED_PREFIX.length()));
        }
        return null;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        File file = resolveFile(getContext(), uri);
        if (file == null || !file.isFile()) {
            throw new FileNotFoundException("File not found for URI: " + uri);
        }
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection,
                        String[] selectionArgs, String sortOrder) {
        File file = resolveFile(getContext(), uri);
        if (file == null) return null;
        String[] cols = projection != null && projection.length > 0
                ? projection
                : new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        MatrixCursor cursor = new MatrixCursor(cols, 1);
        Object[] row = new Object[cols.length];
        String display = file.getName();
        for (int i = 0; i < cols.length; i++) {
            if (OpenableColumns.DISPLAY_NAME.equals(cols[i])) row[i] = display;
            else if (OpenableColumns.SIZE.equals(cols[i])) row[i] = file.length();
        }
        cursor.addRow(row);
        return cursor;
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) { return null; }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) { return 0; }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) { return 0; }
}

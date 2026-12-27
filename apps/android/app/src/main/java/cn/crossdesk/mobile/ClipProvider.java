package cn.crossdesk.mobile;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;

/**
 * Lets the app in which the user pastes, or to which a received file is shared, read that file.
 * Android grants it for the single address; everything else stays closed.
 */
public final class ClipProvider extends ContentProvider {
    static Uri uri(Context context, File file) {
        String root = ClipFiles.root(context).getPath() + "/";
        if (!file.getPath().startsWith(root)) throw new IllegalArgumentException("Not a received file");
        return new Uri.Builder().scheme("content").authority(context.getPackageName() + ".clips")
                .path(file.getPath().substring(root.length())).build();
    }
    private File file(Uri uri) {
        Context context = getContext();
        String path = uri.getPath();
        if (context == null || path == null) return null;
        try {
            File file = new File(ClipFiles.root(context), path).getCanonicalFile();
            for (File allowed : new File[]{ClipFiles.inbox(context), ClipFiles.outbox(context)})
                if (file.getPath().startsWith(allowed.getCanonicalPath() + File.separator) && file.isFile()) return file;
        } catch (IOException ignored) { }
        return null;
    }

    @Override public boolean onCreate() { return true; }
    @Override public String getType(Uri uri) {
        String name = uri.getLastPathSegment(), type = UpdateApkProvider.mimeForName(name);
        return type.contains("*") ? "application/octet-stream" : type;
    }
    @Override public String[] getStreamTypes(Uri uri, String mimeTypeFilter) {
        if (file(uri) == null) return null;
        String type = getType(uri);
        if (mimeTypeFilter == null || "*/*".equals(mimeTypeFilter) || mimeTypeFilter.equals(type))
            return new String[]{type};
        if (mimeTypeFilter.endsWith("/*")) {
            String prefix = mimeTypeFilter.substring(0, mimeTypeFilter.length() - 1);
            if (type.startsWith(prefix)) return new String[]{type};
        }
        return null;
    }
    @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        File file = file(uri);
        if (file == null || !"r".equals(mode)) throw new FileNotFoundException("No longer here");
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY);
    }
    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] arguments, String order) {
        File file = file(uri);
        String[] columns = projection != null && projection.length > 0
                ? projection : new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        MatrixCursor cursor = new MatrixCursor(columns, 1);
        if (file == null) return cursor;
        Object[] row = new Object[columns.length];
        for (int i = 0; i < columns.length; i++)
            row[i] = OpenableColumns.DISPLAY_NAME.equals(columns[i]) ? file.getName()
                    : OpenableColumns.SIZE.equals(columns[i]) ? file.length()
                    : "mime_type".equals(columns[i]) ? getType(uri) : null;
        cursor.addRow(row);
        return cursor;
    }
    @Override public Uri insert(Uri uri, ContentValues values) { return null; }
    @Override public int delete(Uri uri, String selection, String[] arguments) { return 0; }
    @Override public int update(Uri uri, ContentValues values, String selection, String[] arguments) { return 0; }
}

package cn.crossdesk.mobile;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;

/**
 * Read-only ContentProvider sharing device_sso_token & device_group exclusively with
 * verified Iyunci company apps signed by trusted certificates.
 */
public final class IyunciSsoProvider extends ContentProvider {
    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
        Context ctx = getContext();
        if (ctx == null) return null;
        String caller = getCallingPackage();
        if (caller == null || caller.equals(ctx.getPackageName())) return null;
        if (!IyunciSsoShare.isTrusted(ctx, caller)) {
            IyunciSsoShare.refreshTrustedInBackground(ctx);
            return null;
        }
        if (uri != null && IyunciSsoShare.PATH_GROUP.equals(uri.getLastPathSegment())) {
            String group = IyunciSsoShare.localDeviceGroup(ctx);
            if (group == null) return null;
            MatrixCursor mc = new MatrixCursor(new String[]{ IyunciSsoShare.COLUMN_GROUP });
            mc.addRow(new Object[]{ group });
            return mc;
        }
        String token = IyunciSsoShare.localToken(ctx);
        if (token == null) return null;
        MatrixCursor mc = new MatrixCursor(new String[]{ IyunciSsoShare.COLUMN_TOKEN });
        mc.addRow(new Object[]{ token });
        return mc;
    }

    @Override
    public String getType(Uri uri) {
        return null;
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        return null;
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        return 0;
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        return 0;
    }
}

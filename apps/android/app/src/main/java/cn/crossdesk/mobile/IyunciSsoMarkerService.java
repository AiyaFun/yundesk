package cn.crossdesk.mobile;

import android.app.Service;
import android.content.Intent;
import android.os.IBinder;

/**
 * Discovery marker service (action = cn.iyunci.account.SSO) allowing peer Iyunci apps on Android 11+
 * to discover YunDesk's ContentProvider for certificate-verified 1-tap SSO.
 */
public final class IyunciSsoMarkerService extends Service {
    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}

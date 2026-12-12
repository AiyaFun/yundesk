package cn.crossdesk.mobile;

import android.app.Activity;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;

final class RemoteOrientation {
    static final String MODE = "orientationMode";
    /** Legacy boolean, read only to migrate older settings into {@link #MODE}. */
    static final String AUTO_ROTATE = "autoRotate";
    static final int AUTO = 0, LANDSCAPE = 1, PORTRAIT = 2;

    static int mode(SharedPreferences profile, SharedPreferences global) {
        if (profile.contains(MODE)) {
            int mode = profile.getInt(MODE, AUTO);
            return mode == LANDSCAPE || mode == PORTRAIT ? mode : AUTO;
        }
        // Older versions only stored a global landscape lock, including for device profiles.
        return profile.getBoolean(AUTO_ROTATE, !global.getBoolean("autoLandscape", false)) ? AUTO : LANDSCAPE;
    }

    static int next(int mode) {
        return mode == AUTO ? LANDSCAPE : mode == LANDSCAPE ? PORTRAIT : AUTO;
    }

    static String label(int mode) {
        return L10n.tr(mode == LANDSCAPE ? "横屏" : mode == PORTRAIT ? "竖屏" : "自动");
    }

    @android.annotation.SuppressLint("SourceLockedOrientationActivity")
    static void apply(Activity activity, int mode, boolean controllable) {
        int orientation = !controllable || mode == AUTO ? ActivityInfo.SCREEN_ORIENTATION_FULL_SENSOR
                : mode == LANDSCAPE ? ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
                : ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;
        if (activity.getRequestedOrientation() != orientation) activity.setRequestedOrientation(orientation);
    }
}

package cn.crossdesk.mobile;

import android.app.Activity;
import android.app.Application;
import android.os.Bundle;

/** Initialize localization before any activity, background service or model. */
public final class CrossDeskApplication extends Application {
    @Override public void onCreate() {
        super.onCreate();
        L10n.initialize(this);
        registerActivityLifecycleCallbacks(new ActivityLifecycleCallbacks() {
            private int visible;
            @Override public void onActivityStarted(Activity activity) {
                if (visible++ == 0) ClipSync.get(activity).setForeground(true);
            }
            @Override public void onActivityStopped(Activity activity) {
                if (--visible == 0 && !activity.isChangingConfigurations()) ClipSync.get(activity).setForeground(false);
            }
            @Override public void onActivityCreated(Activity activity, Bundle state) { }
            @Override public void onActivityResumed(Activity activity) { }
            @Override public void onActivityPaused(Activity activity) { }
            @Override public void onActivitySaveInstanceState(Activity activity, Bundle state) { }
            @Override public void onActivityDestroyed(Activity activity) { }
        });
    }
}

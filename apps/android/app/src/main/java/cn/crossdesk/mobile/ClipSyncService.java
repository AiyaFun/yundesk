package cn.crossdesk.mobile;

import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ServiceInfo;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;
import java.util.HashMap;
import java.util.Map;

/**
 * Keeps the process, and with it ClipSync, alive while the app is closed, and tells it about the
 * screen and the network. Holds no wake lock of its own: a phone at rest stays at rest.
 */
public final class ClipSyncService extends Service {
    static final String PAUSE = "cn.crossdesk.mobile.CLIP_PAUSE", RESUME = "cn.crossdesk.mobile.CLIP_RESUME",
            FETCH = "cn.crossdesk.mobile.CLIP_FETCH", CANCEL = "cn.crossdesk.mobile.CLIP_CANCEL",
            COPY = "cn.crossdesk.mobile.CLIP_COPY";
    private static boolean running;

    static void start(Context context) {
        if (running) return;
        try { context.startForegroundService(new Intent(context, ClipSyncService.class)); }
        catch (RuntimeException error) {
            // Android 12 and later: not from the background, unless the battery setting allows it.
            Log.w("YunDeskClip", "The service may not start now", error);
            ClipSync.get(context).notices().stopped();
        }
    }
    static void stop(Context context) {
        if (!running) return;
        running = false; // Its end comes later. A start before that needs a new service.
        context.stopService(new Intent(context, ClipSyncService.class));
    }

    private final Handler main = new Handler(Looper.getMainLooper());
    private ClipSync sync;
    private WifiManager.MulticastLock multicast;
    private WifiManager.WifiLock wifiLock;
    private PowerManager.WakeLock wakeLock;
    private final Runnable networkSettled = () -> sync.networkChanged();
    private final BroadcastReceiver screen = new BroadcastReceiver() {
        @Override public void onReceive(Context context, Intent intent) {
            lookAtScreen();
            if (Intent.ACTION_USER_PRESENT.equals(intent.getAction())) sync.putFromFront();
        }
    };
    private final ConnectivityManager.NetworkCallback network = new ConnectivityManager.NetworkCallback() {
        private final Map<Network, String> known = new HashMap<>();
        private boolean first = true;
        @Override public void onLinkPropertiesChanged(Network network, LinkProperties properties) {
            String now = properties.getInterfaceName() + properties.getLinkAddresses();
            if (!now.equals(known.put(network, now))) changed();
        }
        @Override public void onLost(Network network) { if (known.remove(network) != null) changed(); }
        private void changed() {
            // The networks that exist are reported right after the start.
            main.removeCallbacks(networkSettled);
            main.postDelayed(networkSettled, first ? 1500 : 800);
            first = false;
        }
    };

    @Override public IBinder onBind(Intent intent) { return null; }
    @Override public void onCreate() {
        super.onCreate();
        running = true;
        sync = ClipSync.get(this);
        WifiManager wifi = getApplicationContext().getSystemService(WifiManager.class);
        multicast = wifi.createMulticastLock("YunDesk clip discovery");
        multicast.setReferenceCounted(false);
        int wifiMode = Build.VERSION.SDK_INT >= 29
                ? WifiManager.WIFI_MODE_FULL_LOW_LATENCY
                : WifiManager.WIFI_MODE_FULL_HIGH_PERF;
        wifiLock = wifi.createWifiLock(wifiMode, "YunDesk:ClipSyncWifi");
        wifiLock.setReferenceCounted(false);
        wakeLock = getSystemService(PowerManager.class)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "YunDesk:ClipSyncService");
        wakeLock.setReferenceCounted(false);
        IntentFilter filter = new IntentFilter(Intent.ACTION_SCREEN_ON);
        filter.addAction(Intent.ACTION_SCREEN_OFF);
        filter.addAction(Intent.ACTION_USER_PRESENT);
        registerReceiver(screen, filter);
        getSystemService(ConnectivityManager.class).registerNetworkCallback(new NetworkRequest.Builder()
                .removeCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)
                .removeCapability(NetworkCapabilities.NET_CAPABILITY_TRUSTED).build(), network, main);
        lookAtScreen();
    }
    @android.annotation.SuppressLint("WakelockTimeout") // Released on screen off and service destroy.
    private void lookAtScreen() {
        boolean on = getSystemService(PowerManager.class).isInteractive();
        // Every multicast packet wakes the phone while this is held. In the dark nobody looks for
        // devices; links that exist stay, and others are looked for when the screen is lit.
        if (on && !multicast.isHeld()) multicast.acquire();
        else if (!on && multicast.isHeld()) multicast.release();
        if (on && !wifiLock.isHeld()) wifiLock.acquire();
        else if (!on && wifiLock.isHeld()) wifiLock.release();
        if (on && !wakeLock.isHeld()) wakeLock.acquire();
        else if (!on && wakeLock.isHeld()) wakeLock.release();
        sync.setScreenOn(on);
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        try {
            if (Build.VERSION.SDK_INT >= 34)
                startForeground(ClipNotices.SERVICE, sync.notices().service(), ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
            else startForeground(ClipNotices.SERVICE, sync.notices().service());
        } catch (RuntimeException error) {
            Log.w("YunDeskClip", "The service may not run now", error);
            sync.notices().stopped();
            stopSelf();
            return START_NOT_STICKY;
        }
        if (!sync.enabled()) {
            stopSelf();
            return START_NOT_STICKY;
        }
        sync.notices().started();
        sync.start();
        String action = intent == null || intent.getAction() == null ? "" : intent.getAction();
        String item = intent == null || intent.getData() == null ? "" : intent.getData().getSchemeSpecificPart();
        switch (action) {
            case PAUSE -> sync.pause(ClipSync.HOUR);
            case RESUME -> sync.resume();
            case FETCH -> sync.fetch(item);
            case CANCEL -> sync.cancel(item);
            case COPY -> android.widget.Toast.makeText(this, sync.copyAgain(item) ? ClipSyncPage.copied(sync.card(item))
                    : L10n.tr("内容已清理，请重新复制"), android.widget.Toast.LENGTH_SHORT).show();
            default -> { }
        }
        return START_STICKY;
    }
    // Swiping YunDesk away does not end it. The switch in the settings does.
    @Override public void onTaskRemoved(Intent rootIntent) { }

    @Override public void onDestroy() {
        running = false;
        main.removeCallbacksAndMessages(null);
        unregisterReceiver(screen);
        getSystemService(ConnectivityManager.class).unregisterNetworkCallback(network);
        if (multicast.isHeld()) multicast.release();
        if (wifiLock != null && wifiLock.isHeld()) wifiLock.release();
        if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
        sync.notices().serviceEnded();
        stopForeground(STOP_FOREGROUND_REMOVE);
        sync.stop();
        super.onDestroy();
    }
}

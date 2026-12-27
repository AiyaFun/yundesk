package cn.crossdesk.mobile;

import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.content.res.Configuration;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.MediaStore;
import android.util.DisplayMetrics;
import android.view.WindowManager;
import android.webkit.MimeTypeMap;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.util.Locale;

/**
 * Foreground service capturing the Android screen via MediaProjection + VirtualDisplay
 * and keeping the MiniRTC host session, CPU wake lock, and low-latency Wi-Fi lock alive
 * even when MainActivity moves to the background or is reclaimed by the OS.
 */
public final class AndroidScreenHostService extends Service {
    private static final String CHANNEL_ID = "yundesk_host_capture";
    private static final String ACTION_STOP_HOST = "cn.crossdesk.mobile.STOP_ANDROID_HOST";
    private static final int NOTIFICATION_ID = 4102;
    static final String EXTRA_RESULT_CODE = "result_code";
    static final String EXTRA_RESULT_DATA = "result_data";

    public interface FrameSink {
        void onFrame(ByteBuffer rgba, int width, int height, int rowStride);
        void onKeepalive();
        void onDimensionsChanged(int width, int height);
        void onStopped();
    }

    private static volatile boolean running = false;
    private static volatile FrameSink activeSink = null;
    private static volatile NativeSession retainedHostSession = null;
    private static volatile String retainedHostEndpointHost = "";
    private static volatile int retainedHostEndpointPort = 0;
    private static volatile PublicAccountManager retainedAccount = null;
    private static volatile String retainedDeviceName = "";
    private static volatile String lastInboundHostClip = "";
    private static volatile long lastInboundHostClipMs = 0L;
    private static volatile int activeWidth = 1088;
    private static volatile int activeHeight = 2400;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private ClipboardManager clipboardManager;
    private final ClipboardManager.OnPrimaryClipChangedListener hostClipListener = () -> {
        if (!running) return;
        NativeSession sess = retainedHostSession;
        if (sess == null || sess.isClosed() || clipboardManager == null) return;
        try {
            ClipData clip = clipboardManager.getPrimaryClip();
            if (clip == null || clip.getItemCount() == 0) return;
            CharSequence cs = clip.getItemAt(0).getText();
            if (cs == null || cs.length() == 0) return;
            String text = cs.toString();
            long now = System.currentTimeMillis();
            if (text.equals(lastInboundHostClip) && (now - lastInboundHostClipMs) < 5000L) {
                return;
            }
            lastInboundHostClip = text;
            lastInboundHostClipMs = now;
            sess.sendHostClipboard(text);
        } catch (Exception ignored) {}
    };
    private MediaProjection projection;
    private VirtualDisplay virtualDisplay;
    private ImageReader imageReader;
    private HandlerThread captureThread;
    private Handler captureHandler;
    private PowerManager.WakeLock wakeLock;
    private WifiManager.WifiLock wifiLock;
    private volatile long lastFrameNs = 0L;
    private volatile boolean hasCapturedFirstFrame = false;

    // ~45 fps ceiling during active scrolling/motion; 350ms zero-copy NV12 keepalive when static
    private static final long MIN_FRAME_INTERVAL_NS = 22_000_000L;
    private static final long STATIC_KEEPALIVE_INTERVAL_MS = 350L;
    private static final long SIGNAL_WATCHDOG_INTERVAL_MS = 18_000L;
    private static final long CLOUD_HEARTBEAT_INTERVAL_MS = 35_000L;

    private final Runnable staticKeepaliveTick = new Runnable() {
        @Override
        public void run() {
            if (!running || captureHandler == null) return;
            long now = System.nanoTime();
            if (hasCapturedFirstFrame && (now - lastFrameNs) >= 320_000_000L) {
                NativeSession hostSess = retainedHostSession;
                if (hostSess != null && !hostSess.isClosed()) {
                    hostSess.resendCachedHostFrame();
                } else {
                    FrameSink current = activeSink;
                    if (current != null) current.onKeepalive();
                }
            }
            if (running && captureHandler != null) {
                captureHandler.postDelayed(this, STATIC_KEEPALIVE_INTERVAL_MS);
            }
        }
    };

    private final Runnable backgroundKeepaliveTick = new Runnable() {
        @Override
        public void run() {
            if (!running) return;
            NativeSession hostSess = retainedHostSession;
            if (hostSess != null && !hostSess.isClosed()) {
                hostSess.verifySignaling(true);
            }
            mainHandler.postDelayed(this, SIGNAL_WATCHDOG_INTERVAL_MS);
        }
    };

    private final Runnable backgroundCloudReportTick = new Runnable() {
        @Override
        public void run() {
            if (!running) return;
            NativeSession hostSess = retainedHostSession;
            PublicAccountManager acct = retainedAccount;
            if (hostSess != null && !hostSess.isClosed() && hostSess.currentSignalState() == 1
                    && acct != null && acct.isSignedIn()) {
                String id = hostSess.currentDeviceId();
                String h = retainedHostEndpointHost;
                int p = retainedHostEndpointPort;
                if (id != null && id.length() == 9 && h != null && !h.isEmpty() && p > 0) {
                    acct.registerLocalHostDevice(id, h, p, retainedDeviceName, hostSess.hostPassword(), null);
                }
            }
            mainHandler.postDelayed(this, CLOUD_HEARTBEAT_INTERVAL_MS);
        }
    };

    public static boolean isRunning() { return running; }
    public static int captureWidth() { return activeWidth; }
    public static int captureHeight() { return activeHeight; }
    public static void setFrameSink(FrameSink sink) { activeSink = sink; }

    public static void bindHostSession(NativeSession session, PublicAccountManager account,
                                       String endpointHost, int endpointPort, String deviceName) {
        retainedHostSession = session;
        retainedAccount = account;
        retainedHostEndpointHost = endpointHost == null ? "" : endpointHost;
        retainedHostEndpointPort = endpointPort;
        retainedDeviceName = deviceName == null ? "" : deviceName;
    }

    public static NativeSession getRetainedHostSession() {
        NativeSession s = retainedHostSession;
        return (s != null && !s.isClosed()) ? s : null;
    }

    public static void clearRetainedHostSession() {
        retainedHostSession = null;
        retainedAccount = null;
    }

    public static void markInboundHostClip(String text) {
        lastInboundHostClip = text == null ? "" : text;
        lastInboundHostClipMs = System.currentTimeMillis();
    }

    public static void deliverInboundHostFile(Context context, String rawName, String stagedPath) {
        if (context == null || stagedPath == null || stagedPath.isEmpty()) return;
        File src = new File(stagedPath);
        if (!src.isFile() || src.length() <= 0) return;
        String safeName = (rawName == null || rawName.trim().isEmpty()) ? src.getName() : rawName.trim();
        int slash = Math.max(safeName.lastIndexOf('/'), safeName.lastIndexOf('\\'));
        if (slash >= 0 && slash + 1 < safeName.length()) safeName = safeName.substring(slash + 1);

        String lower = safeName.toLowerCase(Locale.ROOT);
        boolean isImage = lower.endsWith(".png") || lower.endsWith(".jpg") || lower.endsWith(".jpeg")
                || lower.endsWith(".webp") || lower.endsWith(".gif") || lower.endsWith(".bmp");
        String ext = "";
        int dot = lower.lastIndexOf('.');
        if (dot >= 0 && dot + 1 < lower.length()) ext = lower.substring(dot + 1);
        String mime = ext.isEmpty() ? null : MimeTypeMap.getSingleton().getMimeTypeFromExtension(ext);
        if (mime == null || mime.isEmpty()) {
            mime = isImage ? "image/png" : "application/octet-stream";
        }

        Uri savedUri = null;
        ContentResolver cr = context.getContentResolver();
        try {
            ContentValues cv = new ContentValues();
            cv.put(MediaStore.MediaColumns.DISPLAY_NAME, safeName);
            cv.put(MediaStore.MediaColumns.MIME_TYPE, mime);
            Uri collection;
            if (isImage) {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                    cv.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_PICTURES + "/YunDesk");
                    cv.put(MediaStore.MediaColumns.IS_PENDING, 1);
                }
                collection = MediaStore.Images.Media.EXTERNAL_CONTENT_URI;
            } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                cv.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/YunDesk");
                cv.put(MediaStore.MediaColumns.IS_PENDING, 1);
                collection = MediaStore.Downloads.EXTERNAL_CONTENT_URI;
            } else {
                collection = null;
            }

            if (collection != null) {
                savedUri = cr.insert(collection, cv);
                if (savedUri != null) {
                    try (FileInputStream in = new FileInputStream(src);
                         OutputStream out = cr.openOutputStream(savedUri)) {
                        if (out == null) throw new IllegalStateException("OutputStream null");
                        byte[] buf = new byte[65536];
                        int n;
                        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                        out.flush();
                    }
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                        ContentValues done = new ContentValues();
                        done.put(MediaStore.MediaColumns.IS_PENDING, 0);
                        cr.update(savedUri, done, null, null);
                    }
                }
            }
        } catch (Exception e) {
            if (savedUri != null) {
                try { cr.delete(savedUri, null, null); } catch (Exception ignored) {}
                savedUri = null;
            }
        } finally {
            File parent = src.getParentFile();
            try { src.delete(); } catch (Exception ignored) {}
            if (parent != null && parent.getName().matches("[0-9]+-[0-9]+-[0-9]+")) {
                try { parent.delete(); } catch (Exception ignored) {}
            }
        }

        final Uri finalUri = savedUri;
        final String finalName = safeName;
        final boolean finalIsImg = isImage;
        new Handler(Looper.getMainLooper()).post(() -> {
            if (finalUri != null && finalIsImg) {
                try {
                    ClipboardManager cm = (ClipboardManager) context.getSystemService(Context.CLIPBOARD_SERVICE);
                    if (cm != null) {
                        cm.setPrimaryClip(ClipSync.fromSession(ClipData.newUri(cr, "YunDesk Image", finalUri)));
                    }
                } catch (Exception ignored) {}
                Toast.makeText(context, L10n.tr("截图/图片已写入手机剪贴板与相册：") + finalName, Toast.LENGTH_SHORT).show();
            } else if (finalUri != null) {
                Toast.makeText(context, L10n.tr("已接收文件至下载目录 YunDesk：") + finalName, Toast.LENGTH_SHORT).show();
            }
        });
    }

    public static void start(Context context, int resultCode, Intent data) {
        Intent intent = new Intent(context, AndroidScreenHostService.class);
        intent.putExtra(EXTRA_RESULT_CODE, resultCode);
        intent.putExtra(EXTRA_RESULT_DATA, data);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            context.startForegroundService(intent);
        } else {
            context.startService(intent);
        }
    }

    public static void stop(Context context) {
        clearRetainedHostSession();
        context.stopService(new Intent(context, AndroidScreenHostService.class));
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && ACTION_STOP_HOST.equals(intent.getAction())) {
            NativeSession hostSess = retainedHostSession;
            PublicAccountManager acct = retainedAccount;
            if (hostSess != null && !hostSess.isClosed()) {
                String id = hostSess.currentDeviceId();
                hostSess.setHostMode(false, 0, 0, "");
                if (acct != null && acct.isSignedIn() && id != null && !id.isEmpty()) {
                    acct.unregisterLocalHostDevice(id);
                }
            }
            clearRetainedHostSession();
            stopSelf();
            return START_NOT_STICKY;
        }
        if (intent == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        int code = intent.getIntExtra(EXTRA_RESULT_CODE, Activity.RESULT_CANCELED);
        Intent data = intent.getParcelableExtra(EXTRA_RESULT_DATA);
        if (code != Activity.RESULT_OK || data == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        startAsForeground();
        stopCaptureInternal();
        acquirePowerAndWifiLocks();
        try {
            MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(Context.MEDIA_PROJECTION_SERVICE);
            projection = mpm != null ? mpm.getMediaProjection(code, data) : null;
            if (projection == null) {
                stopSelf();
                return START_NOT_STICKY;
            }
            captureThread = new HandlerThread("YunDeskHostCapture", android.os.Process.THREAD_PRIORITY_DISPLAY);
            captureThread.start();
            captureHandler = new Handler(captureThread.getLooper());
            projection.registerCallback(new MediaProjection.Callback() {
                @Override
                public void onStop() {
                    stopSelf();
                }
            }, captureHandler);
            running = true;
            setupVirtualDisplay();
            registerHostClipListener();
            mainHandler.removeCallbacks(backgroundKeepaliveTick);
            mainHandler.postDelayed(backgroundKeepaliveTick, SIGNAL_WATCHDOG_INTERVAL_MS);
            mainHandler.removeCallbacks(backgroundCloudReportTick);
            mainHandler.postDelayed(backgroundCloudReportTick, CLOUD_HEARTBEAT_INTERVAL_MS);
        } catch (Exception e) {
            stopSelf();
        }
        return START_NOT_STICKY;
    }

    private void registerHostClipListener() {
        try {
            if (clipboardManager == null) {
                clipboardManager = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            }
            if (clipboardManager != null) {
                clipboardManager.removePrimaryClipChangedListener(hostClipListener);
                clipboardManager.addPrimaryClipChangedListener(hostClipListener);
            }
        } catch (Exception ignored) {}
    }

    private void unregisterHostClipListener() {
        try {
            if (clipboardManager != null) {
                clipboardManager.removePrimaryClipChangedListener(hostClipListener);
            }
        } catch (Exception ignored) {}
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        if (!running || projection == null || captureHandler == null) return;
        DisplayMetrics dm = new DisplayMetrics();
        WindowManager wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        if (wm != null) wm.getDefaultDisplay().getRealMetrics(dm);
        else dm = getResources().getDisplayMetrics();
        int rawW = Math.max(32, dm.widthPixels);
        int rawH = Math.max(32, dm.heightPixels);
        boolean wasLandscape = activeWidth > activeHeight;
        boolean nowLandscape = rawW > rawH;
        if (wasLandscape != nowLandscape) {
            captureHandler.post(() -> {
                if (!running || projection == null) return;
                if (virtualDisplay != null) {
                    try { virtualDisplay.release(); } catch (Exception ignored) {}
                    virtualDisplay = null;
                }
                if (imageReader != null) {
                    try { imageReader.close(); } catch (Exception ignored) {}
                    imageReader = null;
                }
                setupVirtualDisplay();
            });
        }
    }

    @android.annotation.SuppressLint("WakelockTimeout")
    private void acquirePowerAndWifiLocks() {
        try {
            PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
            if (pm != null) {
                if (wakeLock == null) {
                    wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "YunDesk:AndroidHostWake");
                    wakeLock.setReferenceCounted(false);
                }
                if (!wakeLock.isHeld()) wakeLock.acquire();
            }
        } catch (Exception ignored) {}
        try {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wm != null) {
                if (wifiLock == null) {
                    int mode = Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q
                            ? WifiManager.WIFI_MODE_FULL_LOW_LATENCY
                            : WifiManager.WIFI_MODE_FULL_HIGH_PERF;
                    wifiLock = wm.createWifiLock(mode, "YunDesk:AndroidHostWifi");
                    wifiLock.setReferenceCounted(false);
                }
                if (!wifiLock.isHeld()) wifiLock.acquire();
            }
        } catch (Exception ignored) {}
    }

    private void releasePowerAndWifiLocks() {
        try {
            if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
        } catch (Exception ignored) {}
        try {
            if (wifiLock != null && wifiLock.isHeld()) wifiLock.release();
        } catch (Exception ignored) {}
    }

    private void startAsForeground() {
        NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        if (nm != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel ch = new NotificationChannel(
                    CHANNEL_ID, L10n.tr("YunDesk 远程被控服务"), NotificationManager.IMPORTANCE_LOW);
            nm.createNotificationChannel(ch);
        }
        Intent openIntent = new Intent(this, MainActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        PendingIntent pi = PendingIntent.getActivity(this, 0, openIntent,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Intent stopIntent = new Intent(this, AndroidScreenHostService.class).setAction(ACTION_STOP_HOST);
        PendingIntent stopPi = PendingIntent.getService(this, 2, stopIntent,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder nb = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                ? new Notification.Builder(this, CHANNEL_ID)
                : new Notification.Builder(this);
        Notification notification = nb
                .setContentTitle(L10n.tr("YunDesk 后台常驻被控已开启"))
                .setContentText(L10n.tr("切后台或打开其他应用均可稳定远控，点按停止可关闭"))
                .setSmallIcon(R.mipmap.ic_launcher)
                .setContentIntent(pi)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .addAction(new Notification.Action.Builder(null, L10n.tr("停止被控"), stopPi).build())
                .build();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
        } else {
            startForeground(NOTIFICATION_ID, notification);
        }
    }

    private void setupVirtualDisplay() {
        DisplayMetrics dm = new DisplayMetrics();
        WindowManager wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        if (wm != null) {
            wm.getDefaultDisplay().getRealMetrics(dm);
        } else {
            dm = getResources().getDisplayMetrics();
        }
        int rawW = Math.max(32, dm.widthPixels);
        int rawH = Math.max(32, dm.heightPixels);
        int shortSide = Math.min(rawW, rawH);
        // 1080p HD short-side with strict 16-pixel macroblock alignment ensures razor-sharp
        // fonts/icons on Desktop Retina/2K monitors alongside zero-fallback MediaCodec
        // hardware encoding and NEON zero-copy row-stride conversion.
        float scale = shortSide > 1080 ? (1080f / shortSide) : 1f;
        int w = Math.max(32, (((int) Math.round(rawW * scale) + 8) & ~15));
        int h = Math.max(32, (((int) Math.round(rawH * scale) + 8) & ~15));
        int dpi = Math.max(120, (int) (dm.densityDpi * scale));
        activeWidth = w;
        activeHeight = h;
        hasCapturedFirstFrame = false;

        NativeSession hostSess = retainedHostSession;
        if (hostSess != null && !hostSess.isClosed()) {
            hostSess.setHostMode(true, w, h, retainedDeviceName);
        }
        FrameSink sink = activeSink;
        if (sink != null) sink.onDimensionsChanged(w, h);

        imageReader = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 3);
        imageReader.setOnImageAvailableListener(reader -> {
            Image img = null;
            try {
                img = reader.acquireLatestImage();
                if (img == null) return;
                long now = System.nanoTime();
                if (hasCapturedFirstFrame && (now - lastFrameNs) < MIN_FRAME_INTERVAL_NS) return;
                Image.Plane[] planes = img.getPlanes();
                if (planes == null || planes.length == 0) return;
                ByteBuffer buf = planes[0].getBuffer();
                int rowStride = planes[0].getRowStride();
                if (buf != null && rowStride >= w * 4) {
                    lastFrameNs = now;
                    hasCapturedFirstFrame = true;
                    // Zero-copy direct ByteBuffer -> native libyuv NEON ABGRToNV12 with rowStride
                    NativeSession sess = retainedHostSession;
                    if (sess != null && !sess.isClosed()) {
                        sess.sendHostVideoRgba(buf, w, h, rowStride);
                    } else {
                        FrameSink current = activeSink;
                        if (current != null) {
                            current.onFrame(buf, w, h, rowStride);
                        }
                    }
                }
            } catch (Exception ignored) {
            } finally {
                if (img != null) img.close();
            }
        }, captureHandler);

        virtualDisplay = projection.createVirtualDisplay(
                "YunDeskHost", w, h, dpi,
                DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR,
                imageReader.getSurface(), null, captureHandler);
        if (captureHandler != null) {
            captureHandler.removeCallbacks(staticKeepaliveTick);
            captureHandler.postDelayed(staticKeepaliveTick, STATIC_KEEPALIVE_INTERVAL_MS);
        }
    }

    private void stopCaptureInternal() {
        running = false;
        hasCapturedFirstFrame = false;
        unregisterHostClipListener();
        mainHandler.removeCallbacks(backgroundKeepaliveTick);
        mainHandler.removeCallbacks(backgroundCloudReportTick);
        if (virtualDisplay != null) {
            try { virtualDisplay.release(); } catch (Exception ignored) {}
            virtualDisplay = null;
        }
        if (imageReader != null) {
            try { imageReader.close(); } catch (Exception ignored) {}
            imageReader = null;
        }
        if (projection != null) {
            try { projection.stop(); } catch (Exception ignored) {}
            projection = null;
        }
        if (captureHandler != null) {
            captureHandler.removeCallbacks(staticKeepaliveTick);
        }
        if (captureThread != null) {
            captureThread.quitSafely();
            captureThread = null;
            captureHandler = null;
        }
    }

    @Override
    public void onDestroy() {
        stopCaptureInternal();
        releasePowerAndWifiLocks();
        FrameSink sink = activeSink;
        if (sink != null) sink.onStopped();
        super.onDestroy();
    }
}

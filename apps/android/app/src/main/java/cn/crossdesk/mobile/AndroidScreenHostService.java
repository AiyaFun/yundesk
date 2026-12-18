package cn.crossdesk.mobile;

import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.util.DisplayMetrics;
import android.view.WindowManager;

import java.nio.ByteBuffer;

/**
 * Foreground service capturing the Android screen via MediaProjection + VirtualDisplay
 * and feeding RGBA frames into NativeSession's MiniRTC host pipeline.
 */
public final class AndroidScreenHostService extends Service {
    private static final String CHANNEL_ID = "yundesk_host_capture";
    private static final int NOTIFICATION_ID = 4102;
    static final String EXTRA_RESULT_CODE = "result_code";
    static final String EXTRA_RESULT_DATA = "result_data";

    public interface FrameSink {
        void onFrame(ByteBuffer rgba, int width, int height, int rowStride);
        void onDimensionsChanged(int width, int height);
        void onStopped();
    }

    private static volatile boolean running = false;
    private static volatile FrameSink activeSink = null;
    private static volatile int activeWidth = 720;
    private static volatile int activeHeight = 1280;

    private MediaProjection projection;
    private VirtualDisplay virtualDisplay;
    private ImageReader imageReader;
    private HandlerThread captureThread;
    private Handler captureHandler;
    private long lastFrameNs = 0L;
    private ByteBuffer cachedTightRgba = null;
    private int cachedW = 0;
    private int cachedH = 0;
    private static final long MIN_FRAME_INTERVAL_NS = 33_000_000L; // ~30 fps
    private static final long STATIC_KEEPALIVE_INTERVAL_MS = 250L; // 4 fps keepalive when screen is static

    private final Runnable staticKeepaliveTick = new Runnable() {
        @Override
        public void run() {
            if (!running || captureHandler == null) return;
            long now = System.nanoTime();
            if (cachedTightRgba != null && cachedW > 0 && cachedH > 0
                    && (now - lastFrameNs) >= 220_000_000L) {
                FrameSink current = activeSink;
                if (current != null) {
                    cachedTightRgba.rewind();
                    current.onFrame(cachedTightRgba, cachedW, cachedH, cachedW * 4);
                }
            }
            if (running && captureHandler != null) {
                captureHandler.postDelayed(this, STATIC_KEEPALIVE_INTERVAL_MS);
            }
        }
    };

    public static boolean isRunning() { return running; }
    public static int captureWidth() { return activeWidth; }
    public static int captureHeight() { return activeHeight; }
    public static void setFrameSink(FrameSink sink) { activeSink = sink; }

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
        context.stopService(new Intent(context, AndroidScreenHostService.class));
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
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
        try {
            MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(Context.MEDIA_PROJECTION_SERVICE);
            projection = mpm != null ? mpm.getMediaProjection(code, data) : null;
            if (projection == null) {
                stopSelf();
                return START_NOT_STICKY;
            }
            captureThread = new HandlerThread("YunDeskHostCapture");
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
        } catch (Exception e) {
            stopSelf();
        }
        return START_NOT_STICKY;
    }

    private void startAsForeground() {
        NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        if (nm != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel ch = new NotificationChannel(
                    CHANNEL_ID, L10n.tr("YunDesk 远程被控服务"), NotificationManager.IMPORTANCE_LOW);
            nm.createNotificationChannel(ch);
        }
        Intent openIntent = new Intent(this, MainActivity.class);
        PendingIntent pi = PendingIntent.getActivity(this, 0, openIntent,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder nb = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                ? new Notification.Builder(this, CHANNEL_ID)
                : new Notification.Builder(this);
        Notification notification = nb
                .setContentTitle(L10n.tr("YunDesk 允许远程控制"))
                .setContentText(L10n.tr("桌面端可通过「我的设备」或 ID 控制本机"))
                .setSmallIcon(R.mipmap.ic_launcher)
                .setContentIntent(pi)
                .setOngoing(true)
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
        int rawW = Math.max(2, dm.widthPixels);
        int rawH = Math.max(2, dm.heightPixels);
        int shortSide = Math.min(rawW, rawH);
        float scale = shortSide > 720 ? (720f / shortSide) : 1f;
        int w = Math.max(2, ((int) (rawW * scale)) & ~1);
        int h = Math.max(2, ((int) (rawH * scale)) & ~1);
        int dpi = Math.max(120, (int) (dm.densityDpi * scale));
        activeWidth = w;
        activeHeight = h;

        FrameSink sink = activeSink;
        if (sink != null) sink.onDimensionsChanged(w, h);

        imageReader = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 2);
        imageReader.setOnImageAvailableListener(reader -> {
            Image img = null;
            try {
                img = reader.acquireLatestImage();
                if (img == null) return;
                long now = System.nanoTime();
                if (now - lastFrameNs < MIN_FRAME_INTERVAL_NS) return;
                lastFrameNs = now;
                Image.Plane[] planes = img.getPlanes();
                if (planes == null || planes.length == 0) return;
                ByteBuffer buf = planes[0].getBuffer();
                int rowStride = planes[0].getRowStride();
                if (buf != null) {
                    int tightBytes = w * h * 4;
                    if (cachedTightRgba == null || cachedTightRgba.capacity() != tightBytes) {
                        cachedTightRgba = ByteBuffer.allocateDirect(tightBytes);
                    }
                    cachedTightRgba.clear();
                    ByteBuffer dup = buf.duplicate();
                    if (rowStride == w * 4) {
                        dup.position(0);
                        dup.limit(Math.min(dup.capacity(), tightBytes));
                        cachedTightRgba.put(dup);
                    } else {
                        byte[] rowBuf = new byte[w * 4];
                        for (int y = 0; y < h; y++) {
                            int pos = y * rowStride;
                            if (pos + w * 4 > dup.capacity()) break;
                            dup.position(pos);
                            dup.get(rowBuf, 0, w * 4);
                            cachedTightRgba.put(rowBuf);
                        }
                    }
                    cachedTightRgba.rewind();
                    cachedW = w;
                    cachedH = h;
                    FrameSink current = activeSink;
                    if (current != null) {
                        current.onFrame(cachedTightRgba, w, h, w * 4);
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
        cachedTightRgba = null;
        cachedW = 0;
        cachedH = 0;
        if (captureThread != null) {
            captureThread.quitSafely();
            captureThread = null;
            captureHandler = null;
        }
    }

    @Override
    public void onDestroy() {
        stopCaptureInternal();
        FrameSink sink = activeSink;
        if (sink != null) sink.onStopped();
        super.onDestroy();
    }
}

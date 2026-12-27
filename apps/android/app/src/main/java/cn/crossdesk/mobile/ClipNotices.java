package cn.crossdesk.mobile;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.Build;
import android.os.SystemClock;

/** Silent notifications of clipboard sync. What was copied never appears on the lock screen. */
final class ClipNotices {
    static final int SERVICE = 43, RECEIVED = 44, STOPPED = 45, DEVICES = 46;
    private static final String RUNNING = "clip_sync", CONTENTS = "clip_received";
    private final Context context;
    private final ClipSync sync;
    private final NotificationManager manager;
    private String shownStatus = "", shownCard = "";
    private long shownAt;
    private boolean serviceRunning;

    ClipNotices(Context context, ClipSync sync) {
        this.context = context;
        this.sync = sync;
        manager = context.getSystemService(NotificationManager.class);
    }
    private void channels() {
        NotificationChannel running = new NotificationChannel(RUNNING, L10n.tr("跨设备复制粘贴"), NotificationManager.IMPORTANCE_LOW);
        running.setShowBadge(false);
        manager.createNotificationChannel(running);
        NotificationChannel contents = new NotificationChannel(CONTENTS, L10n.tr("其他设备复制的内容"), NotificationManager.IMPORTANCE_LOW);
        contents.setSound(null, null);
        contents.enableVibration(false);
        contents.setShowBadge(false);
        contents.setLockscreenVisibility(Notification.VISIBILITY_PRIVATE);
        manager.createNotificationChannel(contents);
    }
    private PendingIntent open() {
        return PendingIntent.getActivity(context, 0, new Intent(context, MainActivity.class).setAction(MainActivity.OPEN_CLIP_SYNC)
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP),
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }
    private Notification.Action action(String title, String action, String item) {
        Intent intent = new Intent(context, ClipSyncService.class).setAction(action)
                .setData(Uri.fromParts("clip", item, null));
        return new Notification.Action.Builder(null, title, PendingIntent.getService(context, 0, intent,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE)).build();
    }

    // --- The service ---------------------------------------------------------------

    Notification service() {
        channels();
        serviceRunning = true;
        shownStatus = sync.status();
        Notification.Builder builder = new Notification.Builder(context, RUNNING).setSmallIcon(R.drawable.ic_clip_sync)
                .setColor(MobileUi.BLUE).setContentTitle(L10n.tr("跨设备复制粘贴")).setContentText(shownStatus)
                .setContentIntent(open()).setOngoing(true).setOnlyAlertOnce(true).setShowWhen(false)
                .setCategory(Notification.CATEGORY_SERVICE).setVisibility(Notification.VISIBILITY_PRIVATE)
                .addAction(new Notification.Action.Builder(null, L10n.tr("发送剪贴板"), PendingIntent.getActivity(context, 0,
                        new Intent(context, ClipSendActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK),
                        PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE)).build())
                .addAction(sync.paused() ? action(L10n.tr("继续同步"), ClipSyncService.RESUME, "sync")
                        : action(L10n.tr("暂停 1 小时"), ClipSyncService.PAUSE, "sync"));
        if (Build.VERSION.SDK_INT >= 31) builder.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        return builder.build();
    }
    void showService() {
        if (serviceRunning && !sync.status().equals(shownStatus)) manager.notify(SERVICE, service());
    }
    void serviceEnded() { serviceRunning = false; }
    /** The system does not let the service start by itself. Opening YunDesk does. */
    void stopped() {
        channels();
        manager.notify(STOPPED, new Notification.Builder(context, RUNNING).setSmallIcon(R.drawable.ic_clip_sync)
                .setColor(MobileUi.BLUE).setContentTitle(L10n.tr("跨设备复制粘贴已停止")).setContentText(L10n.tr("点按打开 YunDesk 后继续"))
                .setContentIntent(open()).setAutoCancel(true).build());
    }
    void started() { manager.cancel(STOPPED); }

    // --- What arrived ----------------------------------------------------------------

    /**
     * A text that is on the clipboard would only disturb. In the background YunDesk cannot tell,
     * and some systems drop what it writes there, so then a tap on the notice copies it.
     */
    void show(ClipSync.Card card) {
        if (!sync.option("previews") || !ClipSync.get(context).cards().contains(card)) return;
        if (card.isText() && (card.state != ClipSync.Card.State.READY || card.confirmed)) return;
        boolean newest = sync.cards().get(0) == card;
        if (!newest && !card.id.equals(shownCard.split(" ")[0])) return;
        // The bar moves often; the system drops what comes more than a few times a second.
        String look = card.id + " " + card.state + card.confirmed;
        long now = SystemClock.elapsedRealtime();
        if (look.equals(shownCard) && (card.state != ClipSync.Card.State.RECEIVING || now - shownAt < 700)) return;
        shownCard = look;
        shownAt = now;
        channels();
        // Not every chat app takes a picture from the clipboard, and none a file. All take what is
        // shared to them, so that is what a tap does. Counts what fits, for the text below.
        Intent share = card.state == ClipSync.Card.State.READY ? sync.shareIntent(card.id) : null;
        PendingIntent sharing = share == null ? null : sharing(card, share);
        boolean send = sharing != null && !card.isText();
        String detail = detail(card, send);

        Notification.Builder builder = new Notification.Builder(context, CONTENTS).setSmallIcon(R.drawable.ic_clip_sync)
                .setColor(MobileUi.BLUE).setContentTitle(card.title()).setContentText(detail)
                .setSubText(card.device.isEmpty() ? null : L10n.format("来自 {0}", card.device))
                .setContentIntent(open()).setOnlyAlertOnce(true).setAutoCancel(true)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setPublicVersion(new Notification.Builder(context, CONTENTS).setSmallIcon(R.drawable.ic_clip_sync)
                        .setColor(MobileUi.BLUE).setContentTitle("YunDesk").setContentText(L10n.tr("收到其他设备复制的内容")).build());
        Bitmap picture = picture(card);
        if (picture != null) {
            Notification.BigPictureStyle style = new Notification.BigPictureStyle().bigPicture(picture);
            style.bigLargeIcon((Bitmap) null);
            builder.setLargeIcon(picture).setStyle(style);
        }
        if (!rest(card).isEmpty()) builder.setStyle(new Notification.BigTextStyle().bigText(detail));
        switch (card.state) {
            case OFFERED, FAILED -> builder.addAction(action(L10n.tr("下载"), ClipSyncService.FETCH, card.id));
            case RECEIVING -> {
                builder.setProgress(1000, card.size > 0 ? (int) (card.done * 1000 / card.size) : 0, card.done == 0);
                builder.addAction(action(L10n.tr("取消"), ClipSyncService.CANCEL, card.id));
            }
            case READY -> {
                PendingIntent copy = PendingIntent.getActivity(context, 2, ClipCopyActivity.intent(context, card.id),
                        PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
                builder.setContentIntent(send ? sharing : copy).addAction(new Notification.Action.Builder(null, L10n.tr("复制"), copy).build());
                if (sharing != null) builder.addAction(new Notification.Action.Builder(null, L10n.tr("分享到…"), sharing).build());
                // Without this leave nothing can be pasted before a tap here, and nobody looks for it in the settings.
                if (!ClipReader.always() && !ClipFront.allowed(context))
                    builder.addAction(new Notification.Action.Builder(null, L10n.tr("不点通知，直接粘贴"), PendingIntent.getActivity(context, 3,
                            new Intent(android.provider.Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + context.getPackageName()))
                                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE)).build());
            }
        }
        manager.notify(RECEIVED, builder.build());
    }
    /**
     * Each file gets a number of its own. To Android the lists of apps for two files are the same
     * thing, and of one that exists it replaces only the extras: the leave to read would stay with
     * the file before. The list also opens anew, instead of what an earlier one has left behind.
     */
    private PendingIntent sharing(ClipSync.Card card, Intent share) {
        String what = share.getClipData() == null ? card.id : share.getClipData().getItemAt(0).getUri().toString();
        return PendingIntent.getActivity(context, what.hashCode(),
                share.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_MULTIPLE_TASK),
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }
    /** It is on the clipboard after all. The notice for a text has done its work. */
    void taken(ClipSync.Card card) {
        if (!card.id.equals(shownCard.split(" ")[0])) return;
        if (card.isText()) { shownCard = ""; manager.cancel(RECEIVED); } else show(card);
    }
    static Bitmap picture(ClipSync.Card card) {
        return card.thumbnail == null ? null : BitmapFactory.decodeByteArray(card.thumbnail, 0, card.thumbnail.length);
    }
    static String detail(ClipSync.Card card) { return detail(card, false); }
    /** `send`: a tap shares it. */
    private static String detail(ClipSync.Card card, boolean send) {
        String size = card.isText() ? "" : ClipRules.size(card.size) + (card.duration > 0 ? " · " + ClipRules.duration(card.duration) : "");
        String state = switch (card.state) {
            case OFFERED -> "";
            case RECEIVING -> L10n.format("正在接收 {0}", card.size > 0 ? card.done * 100 / card.size + "%" : "");
            case READY -> send ? card.confirmed && card.isPicture() ? L10n.tr("可以直接粘贴；粘贴不了就点一下发送") : L10n.tr("点一下，选择发到哪个 App") : card.confirmed ? L10n.tr("可以直接粘贴了") : card.available() ? L10n.tr("点一下复制，然后就能粘贴") : "";
            case FAILED -> "space".equals(card.error) ? L10n.tr("磁盘空间不足") : L10n.tr("接收失败，对方可能已离线或文件已改动");
        };
        String all = size.isEmpty() ? state : state.isEmpty() ? size : size + " · " + state, rest = rest(card);
        return rest.isEmpty() ? all : all + "\n" + rest;
    }
    /** What Android could not hand over at once, and how to get it. Empty if that was everything. */
    static String rest(ClipSync.Card card) {
        if (!card.available()) return "";
        String text = "";
        if (card.pasted > 0 && card.pasted < card.total) text = L10n.format("文件较多，一次只能粘贴前 {0} 个，共 {1} 个。", card.pasted, card.total);
        if (card.shared > 0 && card.shared < card.total)
            text += (text.isEmpty() ? "" : "\n") + L10n.format("文件较多，一次只能分享前 {0} 个，共 {1} 个。", card.shared, card.total);
        if (text.isEmpty() || Build.VERSION.SDK_INT < 29) return text;
        return text + "\n" + L10n.tr("其余的可以用“保存到下载目录”取得。");
    }

    // --- Devices ------------------------------------------------------------------------

    void joined(ClipSync.Device device) { device(L10n.format("{0} 已加入跨设备复制粘贴", device.name)); }
    void keyChanged(ClipSync.Device device) { device(L10n.format("{0} 的密钥变了，已停止与它同步", device.name)); }
    void skipped(int count) { device(L10n.format("有 {0} 个项目没有复制：快捷方式或没有读取权限", count)); }
    private void device(String text) {
        channels();
        manager.notify(DEVICES, new Notification.Builder(context, RUNNING).setSmallIcon(R.drawable.ic_clip_sync)
                .setColor(MobileUi.BLUE).setContentTitle(L10n.tr("跨设备复制粘贴")).setContentText(text)
                .setStyle(new Notification.BigTextStyle().bigText(text)).setContentIntent(open()).setAutoCancel(true).build());
    }
    void clear() {
        shownCard = "";
        manager.cancel(RECEIVED);
        manager.cancel(DEVICES);
    }
}

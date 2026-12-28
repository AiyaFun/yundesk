package cn.crossdesk.mobile;

import android.Manifest;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.PowerManager;
import android.provider.Settings;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;
import java.util.List;

import static cn.crossdesk.mobile.MobileUi.*;

/** Settings of clipboard sync, the devices that take part, and what arrived lately. */
final class ClipSyncPage {
    private final MainActivity activity;
    private final MobileUi ui;
    private final ClipSync sync;
    private LinearLayout content;
    private boolean attached;
    private Part switches, received, devices, kinds, reading;
    private final Runnable update = this::update;
    private AlertDialog dialog;

    ClipSyncPage(MainActivity activity, MobileUi ui) {
        this.activity = activity;
        this.ui = ui;
        sync = ClipSync.get(activity);
    }

    /** A part of the page that is built again only when it looks different, so that the rest stays under the finger. */
    private final class Part {
        final LinearLayout box = ui.column();
        private String look;
        void show(String now, java.util.function.Consumer<LinearLayout> fill) {
            if (now.equals(look)) return;
            look = now;
            box.removeAllViews();
            fill.accept(box);
        }
    }

    void show() {
        content = activity.formPage("clipsync", L10n.tr("跨设备复制粘贴"), () -> { close(); activity.settings(); });
        attached = false;
        switches = part();
        received = part();
        devices = part();
        kinds = part();
        reading = part();
        sync.forget(update);
        sync.observe(update);
        sync.retry();
        update();
    }
    void close() {
        sync.forget(update);
        sync.openPairing(false);
        if (dialog != null) dialog.dismiss();
        dialog = null;
        content = null;
    }
    /** The user comes back from the system's settings. */
    void resumed() {
        if (content == null) return;
        update();
    }
    private Part part() {
        Part part = new Part();
        content.addView(part.box, new LinearLayout.LayoutParams(-1, -2));
        return part;
    }

    private void update() {
        if (content == null) return;
        if (content.isAttachedToWindow()) attached = true;
        else if (attached) { close(); return; } // Another page has taken its place.
        boolean on = sync.enabled();
        switches.show(on + sync.status() + sync.paused(), this::fillSwitches);
        StringBuilder look = new StringBuilder();
        for (ClipSync.Card card : sync.cards()) look.append(card.id).append(card.available()).append(ClipNotices.detail(card)).append('\n');
        received.show(on + look.toString(), box -> { if (on && !sync.cards().isEmpty()) fillReceived(box); });
        look = new StringBuilder();
        for (ClipSync.Device device : sync.devices()) look.append(device.key).append(device.name).append(device.state).append(device.enabled).append(device.own).append(device.across);
        ClipSync.Pairing pairing = sync.pairing();
        look.append(pairing.open).append(pairing.digits).append(pairing.peer).append(pairing.confirmed);
        for (String[] candidate : pairing.nearby) look.append(candidate[0]).append(candidate[1]);
        look.append(sync.addresses());
        devices.show(on + look.toString(), box -> { if (on) fillDevices(box); });
        kinds.show(on + String.valueOf(sync.otherNetworks()) + sync.otherNetworksTrouble(), box -> { if (on) fillKinds(box); });
        reading.show(on + String.valueOf(batteryFree()) + notificationsAllowed() + ClipFront.allowed(activity),
                box -> { if (on) fillReading(box); });
    }

    // --- On and off ---------------------------------------------------------------

    private void fillSwitches(LinearLayout box) {
        LinearLayout card = activity.section(box, "");
        toggle(card, L10n.tr("在我的设备之间共用剪贴板"), sync.enabled() ? sync.status() : "", sync.enabled(), on -> {
            sync.setEnabled(on);
            if (on) askForNotifications();
        });
        if (sync.enabled()) {
            ui.divider(card);
            if (sync.paused()) {
                activity.link(card, L10n.tr("继续同步"), "", sync::resume);
            } else {
                activity.link(card, L10n.tr("暂停 1 小时"), "", () -> sync.pause(ClipSync.HOUR));
                ui.divider(card);
                activity.link(card, L10n.tr("暂停，直到我恢复"), "", () -> sync.pause(0));
            }
        }
        activity.footer(box, L10n.tr("在一台设备上复制，在另一台直接粘贴。只在局域网内直接传输，不经过服务器。"));
    }
    private boolean notificationsAllowed() {
        return Build.VERSION.SDK_INT < 33
                || activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED;
    }
    private void askForNotifications() {
        if (!notificationsAllowed()) activity.requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 73);
    }

    // --- Received -------------------------------------------------------------------

    private void fillReceived(LinearLayout box) {
        LinearLayout card = activity.section(box, L10n.tr("最近收到"));
        boolean first = true;
        for (ClipSync.Card item : sync.cards()) {
            if (!first) ui.divider(card);
            first = false;
            LinearLayout row = ui.row();
            row.setPadding(ui.dp(16), ui.dp(10), ui.dp(10), ui.dp(10));
            Bitmap picture = ClipNotices.picture(item);
            if (picture != null) {
                ImageView image = new ImageView(activity);
                image.setScaleType(ImageView.ScaleType.CENTER_CROP);
                image.setImageBitmap(picture);
                image.setBackground(ui.background(SURFACE_SUBTLE, 8));
                image.setClipToOutline(true);
                image.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
                row.addView(image, ui.size(48, 48));
            } else {
                row.addView(ui.iconBadge(item.isText() ? "clipboard" : item.isImage() ? "image" : "file", 48, 10, SURFACE_SUBTLE, LINE, SECONDARY), ui.size(48, 48));
            }
            LinearLayout words = ui.column();
            words.setPadding(ui.dp(12), 0, ui.dp(8), 0);
            TextView title = ui.text(item.title().trim(), 15, false);
            title.setMaxLines(2);
            title.setEllipsize(TextUtils.TruncateAt.END);
            words.addView(title);
            String detail = ClipNotices.detail(item), from = item.device.isEmpty() ? "" : L10n.format("来自 {0}", item.device);
            TextView below = ui.text(from.isEmpty() || detail.isEmpty() ? from + detail : from + " · " + detail, 12, false);
            below.setTextColor(SECONDARY);
            words.addView(below);
            row.addView(words, new LinearLayout.LayoutParams(0, -2, 1));
            switch (item.state) {
                case OFFERED, FAILED -> row.addView(button(L10n.tr("下载"), () -> sync.fetch(item.id)));
                case RECEIVING -> row.addView(button(L10n.tr("取消"), () -> sync.cancel(item.id)));
                case READY -> {
                    if (!item.available()) break;
                    row.addView(button(L10n.tr("复制"), () -> toast(sync.copyAgain(item.id) ? copied(item) : L10n.tr("内容已清理，请重新复制"))));
                    row.addView(ui.iconButton("share", L10n.tr("分享到…"), () -> share(item)), ui.size(40, 40));
                    if (!item.isText() && Build.VERSION.SDK_INT >= 29)
                        row.addView(ui.iconButton("download", L10n.tr("保存到下载目录"), () -> sync.save(item.id,
                                saved -> toast(saved > 0 ? L10n.format("已保存 {0} 个文件到“下载/YunDesk”", saved) : L10n.tr("保存失败，请重试")))), ui.size(40, 40));
                }
            }
            card.addView(row);
        }
    }
    private void share(ClipSync.Card item) {
        Intent intent = sync.shareIntent(item.id);
        if (intent == null) toast(L10n.tr("内容已清理，请重新复制"));
        else {
            if (item.shared < item.total) toast(ClipNotices.rest(item));
            activity.startActivity(intent);
        }
    }
    static String copied(ClipSync.Card item) {
        return item.pasted < item.total ? ClipNotices.rest(item) : L10n.tr("可以直接粘贴了");
    }

    // --- Devices ----------------------------------------------------------------------

    private void fillDevices(LinearLayout box) {
        LinearLayout card = activity.section(box, L10n.tr("设备"));
        for (ClipSync.Device device : sync.devices()) {
            LinearLayout row = toggle(card, device.name, state(device), device.enabled, on -> sync.enableDevice(device.key, on));
            if ("key_changed".equals(device.state))
                row.addView(button(L10n.tr("是我的设备"), () -> sync.confirmDevice(device.key)), row.getChildCount() - 1);
            else if (!device.own)
                row.addView(button(L10n.tr("解除配对"), () -> confirm(L10n.tr("解除配对"), device.name, L10n.tr("解除配对"), () -> sync.unpair(device.key))), row.getChildCount() - 1);
            ui.divider(card);
        }
        ClipSync.Pairing pairing = sync.pairing();
        if (!pairing.digits.isEmpty()) fillDigits(card, pairing);
        else if (pairing.open) fillNearby(card, pairing);
        else activity.link(card, L10n.tr("配对新设备"), "", () -> sync.openPairing(true));
        ui.divider(card);
        activity.link(card, L10n.tr("找不到设备？填写对方的 IP 地址"), "", this::askForAddress);
        for (String address : sync.addresses()) {
            ui.divider(card);
            LinearLayout row = ui.row();
            row.setPadding(ui.dp(16), ui.dp(4), ui.dp(10), ui.dp(4));
            row.addView(ui.text(address, 15, false), new LinearLayout.LayoutParams(0, -2, 1));
            row.addView(ui.iconButton("close", L10n.tr("移除"), () -> sync.removeAddress(address)), ui.size(40, 40));
            card.addView(row);
        }
        activity.footer(box, L10n.tr("同一账号的设备会自动出现在这里，不用配对。"));
    }
    private static String state(ClipSync.Device device) {
        return switch (device.state) {
            case "linked" -> device.across ? L10n.tr("已连接（不同网络）") : L10n.tr("已连接");
            case "no_direct_path" -> L10n.tr("不在同一网络，暂时连不上");
            case "off" -> L10n.tr("已关闭同步");
            case "key_changed" -> L10n.tr("密钥已变化，请确认是不是你的设备");
            case "background" -> L10n.tr("手机在后台，打开 YunDesk 后同步");
            case "connecting" -> L10n.tr("正在连接…");
            case "account_unreachable" -> L10n.tr("连不上账号服务");
            default -> L10n.tr("未找到，可能不在同一网络");
        };
    }
    private void fillNearby(LinearLayout card, ClipSync.Pairing pairing) {
        LinearLayout box = padded(card);
        box.addView(ui.text(L10n.tr("配对新设备"), 16, true));
        ui.gap(box, 6);
        box.addView(note(L10n.tr("在对方设备上也打开这里并点“配对新设备”，然后在下面选择它。")));
        for (String[] candidate : pairing.nearby) {
            ui.gap(box, 10);
            box.addView(ui.secondaryButton(candidate[1], BLUE, () -> sync.pairWith(candidate[0])), ui.size(-1, 44));
        }
        if (pairing.nearby.isEmpty()) {
            ui.gap(box, 10);
            box.addView(note(L10n.tr("正在查找附近的设备…")));
        }
        ui.gap(box, 10);
        box.addView(ui.action(L10n.tr("取消"), SECONDARY, () -> sync.openPairing(false)), ui.size(-1, 40));
    }
    private void fillDigits(LinearLayout card, ClipSync.Pairing pairing) {
        LinearLayout box = padded(card);
        box.addView(ui.text(pairing.peer, 16, true));
        ui.gap(box, 6);
        box.addView(note(pairing.confirmed ? L10n.tr("等待对方确认…") : L10n.tr("两台设备显示的数字一样吗？")));
        TextView digits = ui.text(pairing.digits.substring(0, 3) + " " + pairing.digits.substring(3), 34, true);
        digits.setGravity(Gravity.CENTER);
        digits.setLetterSpacing(.12f);
        digits.setPadding(0, ui.dp(14), 0, ui.dp(14));
        // Read out one by one.
        digits.setContentDescription(String.join(" ", pairing.digits.split("")));
        box.addView(digits, ui.size(-1, -2));
        if (pairing.confirmed) return;
        LinearLayout actions = ui.row();
        actions.addView(ui.secondaryButton(L10n.tr("不一样"), RED, () -> sync.confirmPairing(false)), new LinearLayout.LayoutParams(0, ui.dp(44), 1));
        actions.addView(new View(activity), ui.size(10, 1));
        actions.addView(ui.primary(L10n.tr("一样"), () -> sync.confirmPairing(true)), new LinearLayout.LayoutParams(0, ui.dp(44), 1));
        box.addView(actions);
    }
    private void askForAddress() {
        LinearLayout card = ui.dialogCard();
        AlertDialog[] shown = new AlertDialog[1];
        card.addView(ui.dialogHeader(ui.iconBadge("desktop", 40, 13, BLUE_SOFT, BLUE_BORDER, BLUE), 40,
                L10n.tr("填写对方的地址"), null, () -> shown[0].dismiss()));
        ui.gap(card, 12);
        card.addView(note(L10n.tr("用于 VPN，或禁止设备互相发现的网络。对方要已在上面的设备列表里。")));
        ui.gap(card, 12);
        EditText input = new EditText(activity);
        input.setHint("192.168.1.5:52910");
        input.setContentDescription(L10n.tr("填写对方的地址"));
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        input.setSingleLine(true);
        input.setTextColor(INK);
        input.setPadding(ui.dp(14), 0, ui.dp(14), 0);
        input.setBackground(ui.background(BACKGROUND, 12));
        card.addView(input, ui.size(-1, 48));
        ui.gap(card, 16);
        card.addView(ui.primary(L10n.tr("添加"), () -> {
            if (sync.addAddress(input.getText().toString())) shown[0].dismiss();
            else input.setError(L10n.tr("请输入有效的 IP 或域名"));
        }), ui.size(-1, 46));
        dialog = shown[0] = ui.showCardDialog(activity, card, true);
    }

    // --- What takes part ------------------------------------------------------------------

    private void fillKinds(LinearLayout box) {
        LinearLayout way = activity.section(box, "");
        String trouble = sync.otherNetworksTrouble();
        toggle(way, L10n.tr("不同网络之间也同步"), !trouble.isEmpty() ? trouble : L10n.tr("手机用 5G 也能和电脑同步。先在同一个 Wi-Fi 下连上一次，电脑上也要打开这一项。"),
                sync.otherNetworks(), sync::setOtherNetworks);
        LinearLayout card = activity.section(box, L10n.tr("同步的内容"));
        option(card, L10n.tr("文字"), "", "text");
        ui.divider(card);
        option(card, L10n.tr("图片"), "", "images");
        ui.divider(card);
        option(card, L10n.tr("视频和文件"), L10n.tr("移动流量下收到后点“下载”才传输"), "files");
        ui.divider(card);
        option(card, L10n.tr("仅 Wi-Fi 下自动缓存 25 MB 以内文件"),
                L10n.tr("仅存临时缓存（不进下载目录），方便微信直接发；移动流量下禁止自动缓存"), "auto_fetch_files_wifi");
        ui.divider(card);
        option(card, L10n.tr("收到图片和文件时显示预览"), "", "previews");
        if (Build.VERSION.SDK_INT >= 29) {
            ui.divider(card);
            activity.link(card, L10n.tr("清理相册临时图"), L10n.tr("剪贴板图片 2 分钟内自动清理，也可立即清理"),
                    () -> sync.clearGalleryPictures(n -> toast(n > 0 ? L10n.format("已清理 {0} 张相册临时图", n) : L10n.tr("相册里没有待清理的临时图"))));
        }
        activity.footer(box, L10n.tr("相册里的视频和文件：在其他 App 里点“分享”，选择 YunDesk。"));
    }

    // --- How copies in other apps are noticed ------------------------------------------------

    private void fillReading(LinearLayout box) {
        boolean always = ClipReader.always();
        LinearLayout card = activity.section(box, L10n.tr("在其他 App 里复制后"));
        LinearLayout now = padded(card);
        LinearLayout line = ui.row();
        line.addView(ui.iconBadge(always ? "check" : "clipboard", 36, 11, always ? GREEN_SOFT : MobileUi.BLUE_SOFT,
                always ? GREEN_BORDER : MobileUi.BLUE_BORDER, always ? GREEN : BLUE), ui.size(36, 36));
        LinearLayout words = ui.column();
        words.setPadding(ui.dp(12), 0, 0, 0);
        words.addView(ui.text(always ? L10n.tr("自动发给其他设备") : L10n.tr("不用授权，点一下就发"), 16, true));
        if (!always) words.addView(note(L10n.tr("选中文字，点菜单里的“发到电脑”。\n已经复制了，点通知里的“发送剪贴板”。")));
        line.addView(words, new LinearLayout.LayoutParams(0, -2, 1));
        now.addView(line);
        if (!always) {
            ui.divider(card);
            boolean front = ClipFront.allowed(activity);
            guide(card, L10n.tr("不点通知，直接粘贴"), front ? L10n.tr("已允许") : L10n.tr("收到后自动写进剪贴板。要允许“显示在其他应用上层”；正在打字时键盘可能闪一下"),
                    front ? "" : L10n.tr("允许"), () -> open(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + activity.getPackageName()))));
        }
        LinearLayout alive = activity.section(box, L10n.tr("保持在后台运行"));
        guide(alive, L10n.tr("不受电池优化限制"), batteryFree() ? L10n.tr("已允许") : L10n.tr("熄屏后也能保持连接"),
                batteryFree() ? "" : L10n.tr("允许"), this::askForBattery);
        ui.divider(alive);
        guide(alive, L10n.tr("自启动"), L10n.tr("小米、华为、OPPO、vivo 等手机，要在应用信息里允许自启动和后台运行"), L10n.tr("去设置"),
                () -> open(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + activity.getPackageName()))));
        if (!notificationsAllowed()) {
            ui.divider(alive);
            guide(alive, L10n.tr("通知"), L10n.tr("用来显示收到的图片和文件"), L10n.tr("允许"), this::askForNotifications);
        }
        ui.gap(box, 12);
    }
    private boolean batteryFree() {
        return activity.getSystemService(PowerManager.class).isIgnoringBatteryOptimizations(activity.getPackageName());
    }
    @android.annotation.SuppressLint("BatteryLife") // Not on Google Play. Links that must outlive a dark screen are the point of it.
    private void askForBattery() {
        open(new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:" + activity.getPackageName())));
    }

    // --- Building blocks ---------------------------------------------------------------------

    private void open(Intent intent) {
        try { if (intent != null) activity.startActivity(intent); }
        catch (RuntimeException missing) { toast(L10n.tr("这台手机上打不开该设置")); }
    }
    private void toast(String text) { Toast.makeText(activity, text, Toast.LENGTH_SHORT).show(); }
    private void confirm(String title, String body, String yes, Runnable action) {
        dialog = ui.showConfirmCard(activity, "clipboard", false, title, body, null, null, L10n.tr("取消"), null, yes, action);
    }
    private LinearLayout padded(LinearLayout card) {
        LinearLayout box = ui.column();
        box.setPadding(ui.dp(16), ui.dp(14), ui.dp(16), ui.dp(14));
        card.addView(box);
        return box;
    }
    private TextView note(String text) {
        TextView view = ui.text(text, 13, false);
        view.setTextColor(SECONDARY);
        view.setLineSpacing(ui.dp(2), 1);
        return view;
    }
    private TextView button(String title, Runnable action) {
        TextView view = ui.text(title, 14, true);
        view.setTextColor(BLUE);
        view.setGravity(Gravity.CENTER);
        view.setPadding(ui.dp(12), 0, ui.dp(12), 0);
        view.setMinHeight(ui.dp(44));
        view.setBackgroundColor(Color.TRANSPARENT);
        view.setClickable(true);
        view.setFocusable(true);
        view.setOnClickListener(pressed -> action.run());
        return view;
    }
    private void guide(LinearLayout card, String title, String detail, String action, Runnable run) {
        LinearLayout row = ui.row();
        row.setPadding(ui.dp(16), ui.dp(10), ui.dp(4), ui.dp(10));
        row.setMinimumHeight(ui.dp(56));
        LinearLayout words = ui.column();
        words.addView(ui.text(title, 16, false));
        if (!detail.isEmpty()) words.addView(note(detail));
        row.addView(words, new LinearLayout.LayoutParams(0, -2, 1));
        if (action.isEmpty()) row.addView(new View(activity), ui.size(12, 1));
        else row.addView(button(action, run));
        card.addView(row);
    }
    private interface Change { void to(boolean on); }
    private void option(LinearLayout card, String title, String detail, String name) {
        toggle(card, title, detail, sync.option(name), on -> sync.setOption(name, on));
    }
    private LinearLayout toggle(LinearLayout card, String title, String detail, boolean on, Change change) {
        LinearLayout row = ui.row();
        row.setPadding(ui.dp(16), ui.dp(8), ui.dp(16), ui.dp(8));
        row.setMinimumHeight(ui.dp(52));
        LinearLayout words = ui.column();
        TextView name = ui.text(title, 16, false);
        words.addView(name);
        if (!detail.isEmpty()) words.addView(note(detail));
        row.addView(words, new LinearLayout.LayoutParams(0, -2, 1));
        Switch toggle = new Switch(activity);
        toggle.setContentDescription(title);
        toggle.setChecked(on);
        toggle.setOnCheckedChangeListener((button, checked) -> change.to(checked));
        row.addView(toggle);
        card.addView(row);
        return row;
    }
}

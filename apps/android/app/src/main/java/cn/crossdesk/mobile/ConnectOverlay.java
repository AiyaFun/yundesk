package cn.crossdesk.mobile;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.animation.PathInterpolator;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Seamless dark-glass connecting overlay that spans Connect -> ICE/DTLS -> First Frame
 * in one continuous surface without dialog-to-canvas visual breaks.
 */
@android.annotation.SuppressLint("ViewConstructor")
final class ConnectOverlay extends FrameLayout {
    enum Stage { CONNECTING, WAITING_FRAME, RECONNECTING }

    interface Callbacks {
        void onLogoTap();
        void onCancel();
        void onReconnect();
    }

    private final MobileUi ui;
    private final Callbacks callbacks;
    private final LinearLayout card;
    private final DualSquircleView logo;
    private final ShimmerBarView shimmer;
    private final TextView idBadge;
    private final TextView titleView;
    private final TextView subtitleView;
    private final TextView hintView;
    private final TextView reconnectBtn;
    private final TextView cancelBtn;
    private Stage stage = Stage.CONNECTING;
    private boolean dismissed;
    private final Runnable slowFrameWatchdog = this::onSlowFrameTimeout;
    private final Runnable resetHintTask = this::restoreDefaultHint;

    ConnectOverlay(Context context, MobileUi ui, Callbacks callbacks) {
        super(context);
        this.ui = ui;
        this.callbacks = callbacks;
        setClickable(true);
        setFocusable(true);

        // Subtle deep-navy radial backdrop so the glass card blends smoothly into the canvas.
        GradientDrawable scrim = new GradientDrawable(
                GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{0xFF0E1629, 0xFF070A12});
        scrim.setGradientType(GradientDrawable.RADIAL_GRADIENT);
        scrim.setGradientRadius(ui.dp(460));
        setBackground(scrim);

        card = ui.column();
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        card.setPadding(ui.dp(24), ui.dp(24), ui.dp(24), ui.dp(20));
        GradientDrawable glass = new GradientDrawable(
                GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{0xDE172035, 0xD40E1526});
        glass.setCornerRadius(ui.dp(24));
        glass.setStroke(Math.max(1, ui.dp(0.75f)), 0x24FFFFFF);
        card.setBackground(glass);
        card.setElevation(ui.dp(14));

        logo = new DualSquircleView(context);
        logo.setOnClickListener(v -> {
            logo.pulse();
            showTransientHint(stage == Stage.WAITING_FRAME
                    ? L10n.tr("⚡ 已发送画面同步请求…")
                    : L10n.tr("⚡ 已发送加速握手请求…"));
            if (callbacks != null) callbacks.onLogoTap();
        });
        card.addView(logo, ui.size(76, 76));
        ui.gap(card, 12);

        idBadge = new TextView(context);
        idBadge.setTextSize(11);
        idBadge.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        idBadge.setTextColor(0xFF7DD3FC);
        idBadge.setPadding(ui.dp(10), ui.dp(3), ui.dp(10), ui.dp(3));
        GradientDrawable badgeBg = new GradientDrawable();
        badgeBg.setColor(0x1F38BDF8);
        badgeBg.setCornerRadius(ui.dp(99));
        badgeBg.setStroke(Math.max(1, ui.dp(0.75f)), 0x3338BDF8);
        idBadge.setBackground(badgeBg);
        idBadge.setVisibility(GONE);
        card.addView(idBadge, new LinearLayout.LayoutParams(-2, -2));
        ui.gap(card, 10);

        titleView = new TextView(context);
        titleView.setTextSize(16);
        titleView.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        titleView.setLetterSpacing(0.01f);
        titleView.setTextColor(0xF5FFFFFF);
        titleView.setGravity(Gravity.CENTER);
        titleView.setText(L10n.tr("正在建立连接"));
        card.addView(titleView, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(card, 5);

        subtitleView = new TextView(context);
        subtitleView.setTextSize(12);
        subtitleView.setTextColor(0xA6CBD5E1);
        subtitleView.setGravity(Gravity.CENTER);
        subtitleView.setText(L10n.tr("正在连接信令服务器…"));
        card.addView(subtitleView, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(card, 14);

        shimmer = new ShimmerBarView(context);
        card.addView(shimmer, ui.size(136, 3));
        ui.gap(card, 11);

        hintView = new TextView(context);
        hintView.setTextSize(11);
        hintView.setTextColor(0x78CBD5E1);
        hintView.setGravity(Gravity.CENTER);
        hintView.setText(L10n.tr("轻点 Logo 可加速握手重连"));
        card.addView(hintView, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(card, 16);

        LinearLayout actionsRow = ui.row();
        actionsRow.setGravity(Gravity.CENTER);
        cancelBtn = ghostButton(context, L10n.tr("取消连接"), 0xFFE2E8F0, 0x16FFFFFF, 0x26FFFFFF, () -> {
            if (callbacks != null) callbacks.onCancel();
        });
        actionsRow.addView(cancelBtn, new LinearLayout.LayoutParams(0, ui.dp(38), 1f));

        View spacer = new View(context);
        actionsRow.addView(spacer, new LinearLayout.LayoutParams(ui.dp(10), 1));

        reconnectBtn = ghostButton(context, L10n.tr("重新连接"), 0xFF7DD3FC, 0x1F38BDF8, 0x3D38BDF8, () -> {
            if (callbacks != null) callbacks.onReconnect();
        });
        actionsRow.addView(reconnectBtn, new LinearLayout.LayoutParams(0, ui.dp(38), 1f));
        card.addView(actionsRow, new LinearLayout.LayoutParams(-1, -2));

        LayoutParams cardLp = new LayoutParams(ui.dp(296), -2, Gravity.CENTER);
        addView(card, cardLp);
    }

    private TextView ghostButton(Context context, String label, int textColor, int fill, int stroke, Runnable onClick) {
        TextView btn = new TextView(context);
        btn.setText(label);
        btn.setTextSize(12.5f);
        btn.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        btn.setTextColor(textColor);
        btn.setGravity(Gravity.CENTER);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(fill);
        bg.setCornerRadius(ui.dp(12));
        bg.setStroke(Math.max(1, ui.dp(0.75f)), stroke);
        btn.setBackground(bg);
        btn.setClickable(true);
        btn.setFocusable(true);
        btn.setOnClickListener(v -> onClick.run());
        return btn;
    }

    void setTargetLabel(String label) {
        if (label == null || label.isEmpty()) {
            idBadge.setVisibility(GONE);
        } else {
            idBadge.setText(label);
            idBadge.setVisibility(VISIBLE);
        }
    }

    private void applyBackdrop(boolean translucent) {
        GradientDrawable scrim = new GradientDrawable(
                GradientDrawable.Orientation.TOP_BOTTOM,
                translucent ? new int[]{0x940A101E, 0xC2070A12} : new int[]{0xFF0E1629, 0xFF070A12});
        scrim.setGradientType(GradientDrawable.RADIAL_GRADIENT);
        scrim.setGradientRadius(ui.dp(460));
        setBackground(scrim);
    }

    void setConnecting(String initialStatus) {
        dismissed = false;
        stage = Stage.CONNECTING;
        removeCallbacks(slowFrameWatchdog);
        removeCallbacks(resetHintTask);
        animate().cancel();
        applyBackdrop(false);
        setVisibility(VISIBLE);
        setAlpha(1f);
        setScaleX(1f);
        setScaleY(1f);
        logo.start();
        shimmer.start();
        titleView.setText(L10n.tr("正在建立连接"));
        subtitleView.setText(initialStatus != null && !initialStatus.isEmpty()
                ? initialStatus : L10n.tr("正在连接信令服务器…"));
        restoreDefaultHint();
        reconnectBtn.setText(L10n.tr("重新连接"));
        reconnectBtn.setVisibility(VISIBLE);
        cancelBtn.setText(L10n.tr("取消连接"));
    }

    void setReconnecting(String title, String subtitle) {
        dismissed = false;
        stage = Stage.RECONNECTING;
        removeCallbacks(slowFrameWatchdog);
        removeCallbacks(resetHintTask);
        animate().cancel();
        applyBackdrop(true);
        setVisibility(VISIBLE);
        setAlpha(1f);
        setScaleX(1f);
        setScaleY(1f);
        logo.start();
        shimmer.start();
        titleView.setText(title != null && !title.isEmpty() ? title : L10n.tr("网络波动，正在重新连接…"));
        subtitleView.setText(subtitle != null && !subtitle.isEmpty() ? subtitle : L10n.tr("画面已保留，恢复后将自动继续"));
        restoreDefaultHint();
        reconnectBtn.setText(L10n.tr("立即重连"));
        reconnectBtn.setVisibility(VISIBLE);
        cancelBtn.setText(L10n.tr("断开"));
    }

    void setReconnectingText(String title, String subtitle) {
        if (dismissed || stage != Stage.RECONNECTING) return;
        if (title != null && !title.isEmpty()) crossfadeText(titleView, title);
        if (subtitle != null && !subtitle.isEmpty()) crossfadeText(subtitleView, subtitle);
    }

    void setStatusText(String status) {
        if (dismissed || (stage != Stage.CONNECTING && stage != Stage.RECONNECTING) || status == null || status.isEmpty()) return;
        crossfadeText(subtitleView, status);
    }

    void setWaitingForFrame() {
        if (dismissed) return;
        stage = Stage.WAITING_FRAME;
        removeCallbacks(slowFrameWatchdog);
        removeCallbacks(resetHintTask);
        crossfadeText(titleView, L10n.tr("等待远端画面…"));
        crossfadeText(subtitleView, L10n.tr("已连接 · 正在接收首帧"));
        restoreDefaultHint();
        cancelBtn.setText(L10n.tr("断开"));
        postDelayed(slowFrameWatchdog, 8000);
    }

    void dismissOnFirstFrame(View videoView) {
        if (dismissed) return;
        dismissed = true;
        removeCallbacks(slowFrameWatchdog);
        removeCallbacks(resetHintTask);
        if (videoView != null && videoView.getAlpha() < 1f) {
            videoView.animate().cancel();
            videoView.animate().alpha(1f).setDuration(80)
                    .setInterpolator(new PathInterpolator(0.22f, 1f, 0.36f, 1f)).start();
        }
        animate().cancel();
        animate().alpha(0f).scaleX(0.985f).scaleY(0.985f).setDuration(75)
                .setInterpolator(new PathInterpolator(0.4f, 0f, 0.2f, 1f))
                .withEndAction(() -> {
                    setVisibility(GONE);
                    logo.stop();
                    shimmer.stop();
                }).start();
    }

    private void onSlowFrameTimeout() {
        if (dismissed || stage != Stage.WAITING_FRAME) return;
        crossfadeText(subtitleView, L10n.tr("远端画面较慢，可轻点 Logo 刷新"));
        reconnectBtn.setVisibility(VISIBLE);
    }

    private void showTransientHint(String text) {
        removeCallbacks(resetHintTask);
        hintView.setText(text);
        hintView.setTextColor(0xFF7DD3FC);
        postDelayed(resetHintTask, 1400);
    }

    private void restoreDefaultHint() {
        hintView.setText(stage == Stage.WAITING_FRAME
                ? L10n.tr("轻点 Logo 请求刷新画面")
                : L10n.tr("轻点 Logo 可加速握手重连"));
        hintView.setTextColor(0x78CBD5E1);
    }

    private static void crossfadeText(TextView view, String next) {
        if (next.contentEquals(view.getText())) return;
        view.animate().cancel();
        view.animate().alpha(0f).setDuration(90).withEndAction(() -> {
            view.setText(next);
            view.animate().alpha(1f).setDuration(130).start();
        }).start();
    }

    @Override protected void onDetachedFromWindow() {
        removeCallbacks(slowFrameWatchdog);
        removeCallbacks(resetHintTask);
        logo.stop();
        shimmer.stop();
        super.onDetachedFromWindow();
    }
}

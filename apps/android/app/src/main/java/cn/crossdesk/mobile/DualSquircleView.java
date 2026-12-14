package cn.crossdesk.mobile;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.animation.PathInterpolator;

/** Logo-native vector dual-squircle connecting emblem with breathing glow and tap pulse. */
final class DualSquircleView extends View {
    private final Paint backPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint frontPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint bridgePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint dotPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint ringPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path backPath = new Path();
    private final Path frontPath = new Path();
    private final Path bridgePath = new Path();
    private final RectF rect = new RectF();
    private final ValueAnimator breath = ValueAnimator.ofFloat(0f, 1f);
    private ValueAnimator pulseAnim;
    private float t;
    private float pulse;

    DualSquircleView(Context context) {
        super(context);
        ringPaint.setStyle(Paint.Style.STROKE);
        dotPaint.setColor(0xFFFFFFFF);
        breath.setDuration(2400);
        breath.setRepeatCount(ValueAnimator.INFINITE);
        breath.setRepeatMode(ValueAnimator.REVERSE);
        breath.setInterpolator(new PathInterpolator(0.45f, 0f, 0.55f, 1f));
        breath.addUpdateListener(a -> {
            t = (float) a.getAnimatedValue();
            invalidate();
        });
        setClickable(true);
        setFocusable(true);
        setContentDescription(L10n.tr("轻点 Logo 请求刷新画面"));
    }

    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        if (w <= 0 || h <= 0) return;
        float cx = w * 0.5f, cy = h * 0.5f;
        float r = Math.min(w, h) * 0.5f;
        glowPaint.setShader(new RadialGradient(
                cx, cy, r,
                new int[]{0x5C38BDF8, 0x222563EB, 0x001D4ED8},
                new float[]{0f, 0.52f, 1f},
                Shader.TileMode.CLAMP));
        frontPaint.setShader(new LinearGradient(
                cx - r * 0.6f, cy - r * 0.6f, cx + r * 0.25f, cy + r * 0.25f,
                0xFF67E8F9, 0xFF0EA5E9, Shader.TileMode.CLAMP));
        backPaint.setShader(new LinearGradient(
                cx - r * 0.2f, cy - r * 0.2f, cx + r * 0.65f, cy + r * 0.65f,
                0xFF3B82F6, 0xFF1D4ED8, Shader.TileMode.CLAMP));
        bridgePaint.setShader(new LinearGradient(
                cx - r * 0.2f, cy - r * 0.25f, cx + r * 0.2f, cy + r * 0.25f,
                0xFFF0F9FF, 0xFF93C5FD, Shader.TileMode.CLAMP));
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (ValueAnimator.areAnimatorsEnabled()) {
            if (!breath.isStarted()) breath.start();
        } else {
            t = 0.5f;
        }
    }

    @Override protected void onDetachedFromWindow() {
        stop();
        super.onDetachedFromWindow();
    }

    void start() {
        if (ValueAnimator.areAnimatorsEnabled()) {
            if (!breath.isStarted()) breath.start();
        } else {
            t = 0.5f;
        }
    }

    void stop() {
        breath.cancel();
        if (pulseAnim != null) {
            pulseAnim.cancel();
            pulseAnim = null;
        }
    }

    void pulse() {
        if (pulseAnim != null) pulseAnim.cancel();
        pulseAnim = ValueAnimator.ofFloat(1f, 0f);
        pulseAnim.setDuration(520);
        pulseAnim.setInterpolator(new PathInterpolator(0.22f, 1f, 0.36f, 1f));
        pulseAnim.addUpdateListener(a -> {
            pulse = (float) a.getAnimatedValue();
            invalidate();
        });
        pulseAnim.start();
        performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
    }

    @Override protected void onDraw(Canvas c) {
        float w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0) return;
        float cx = w * 0.5f, cy = h * 0.5f;
        float minDim = Math.min(w, h);
        float s = minDim * 0.44f;
        float rad = s * 0.30f;
        float off = s * (0.21f + 0.032f * t - 0.065f * pulse);

        // Ambient radial glow behind the dual panels.
        glowPaint.setAlpha((int) (255 * (0.42f + 0.26f * t + 0.32f * pulse)));
        c.drawCircle(cx, cy, minDim * 0.5f, glowPaint);

        // Tap ripple ring expanding outward.
        if (pulse > 0.01f) {
            float progress = 1f - pulse;
            float ringR = minDim * (0.26f + 0.22f * progress);
            ringPaint.setStrokeWidth(Math.max(1.5f, minDim * 0.025f * pulse));
            ringPaint.setColor(0xFF38BDF8);
            ringPaint.setAlpha((int) (185 * pulse));
            c.drawCircle(cx, cy, ringR, ringPaint);
        }

        // Back (royal blue) squircle — bottom-right.
        float bx = cx + off, by = cy + off * 0.62f;
        backPath.reset();
        rect.set(bx - s * 0.5f, by - s * 0.5f, bx + s * 0.5f, by + s * 0.5f);
        backPath.addRoundRect(rect, rad, rad, Path.Direction.CW);
        backPaint.setAlpha(242);
        c.drawPath(backPath, backPaint);

        // Front (sky cyan) squircle — top-left.
        float fx = cx - off, fy = cy - off * 0.62f;
        frontPath.reset();
        rect.set(fx - s * 0.5f, fy - s * 0.5f, fx + s * 0.5f, fy + s * 0.5f);
        frontPath.addRoundRect(rect, rad, rad, Path.Direction.CW);
        frontPaint.setAlpha(232);
        c.drawPath(frontPath, frontPaint);

        // Luminous intersection bridge where both panels overlap.
        bridgePath.reset();
        bridgePath.op(frontPath, backPath, Path.Op.INTERSECT);
        bridgePaint.setAlpha((int) (255 * (0.46f + 0.30f * t + 0.24f * pulse)));
        c.drawPath(bridgePath, bridgePaint);

        // Signature white corner dot on the front panel.
        dotPaint.setAlpha((int) (255 * (0.82f + 0.18f * t)));
        c.drawCircle(fx - s * 0.23f, fy - s * 0.23f, s * 0.072f, dotPaint);
    }
}

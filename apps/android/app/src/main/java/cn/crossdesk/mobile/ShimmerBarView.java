package cn.crossdesk.mobile;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.View;
import android.view.animation.LinearInterpolator;

/** Slim translucent shimmer progress bar for the dark-glass connecting overlay. */
final class ShimmerBarView extends View {
    private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint beamPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final Matrix matrix = new Matrix();
    private LinearGradient shader;
    private final ValueAnimator sweep = ValueAnimator.ofFloat(0f, 1f);
    private float phase;

    ShimmerBarView(Context context) {
        super(context);
        trackPaint.setColor(0x1FFFFFFF);
        sweep.setDuration(1400);
        sweep.setRepeatCount(ValueAnimator.INFINITE);
        sweep.setInterpolator(new LinearInterpolator());
        sweep.addUpdateListener(a -> {
            phase = (float) a.getAnimatedValue();
            invalidate();
        });
    }

    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        if (w <= 0 || h <= 0) return;
        float beamW = w * 0.48f;
        shader = new LinearGradient(
                0f, 0f, beamW, 0f,
                new int[]{0x0038BDF8, 0xCC38BDF8, 0xFF60A5FA, 0x0038BDF8},
                new float[]{0f, 0.38f, 0.65f, 1f},
                Shader.TileMode.CLAMP);
        beamPaint.setShader(shader);
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (ValueAnimator.areAnimatorsEnabled()) {
            if (!sweep.isStarted()) sweep.start();
        } else {
            phase = 0.5f;
        }
    }

    @Override protected void onDetachedFromWindow() {
        stop();
        super.onDetachedFromWindow();
    }

    void start() {
        if (ValueAnimator.areAnimatorsEnabled()) {
            if (!sweep.isStarted()) sweep.start();
        } else {
            phase = 0.5f;
        }
    }

    void stop() {
        sweep.cancel();
    }

    @Override protected void onDraw(Canvas c) {
        float w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0) return;
        float r = h * 0.5f;
        rect.set(0f, 0f, w, h);
        c.drawRoundRect(rect, r, r, trackPaint);
        if (shader == null) return;
        float beamW = w * 0.48f;
        float tx = -beamW + (w + beamW) * phase;
        matrix.setTranslate(tx, 0f);
        shader.setLocalMatrix(matrix);
        c.drawRoundRect(rect, r, r, beamPaint);
    }
}

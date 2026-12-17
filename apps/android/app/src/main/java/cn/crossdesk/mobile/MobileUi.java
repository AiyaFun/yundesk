package cn.crossdesk.mobile;

import android.content.Context;
import android.graphics.*;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.view.*;
import android.widget.*;

/** Shared visual tokens matching the SwiftUI mobile screens. Values are in dp/sp. */
final class MobileUi {
    static final int BACKGROUND=0xFFF4F7FC, SURFACE_SUBTLE=0xFFF1F5F9, SURFACE_CARD_ALT=0xFFF8FAFC,
            INK=0xFF0F172A, SECONDARY=0xFF64748B,
            LINE=0xFFE2E8F0, BLUE=0xFF2563EB, BLUE_SOFT=0xFFEFF6FF, BLUE_BORDER=0xFFBFDBFE,
            RED=0xFFEF4444, RED_SOFT=0xFFFEF2F2, RED_BORDER=0xFFFECACA,
            GREEN=0xFF10B981, GREEN_SOFT=0xFFECFDF5, GREEN_BORDER=0xFFA7F3D0,
            AMBER=0xFFF59E0B, AMBER_SOFT=0xFFFFFBEB;
    // Unified modern card & segmented dimensions matching Desktop Slint tokens.
    static final int SETTINGS_CARD_RADIUS=20, DIALOG_CARD_RADIUS=22, SEGMENT_HEIGHT=34, SEGMENT_INSET=3;
    final Context context;
    MobileUi(Context context) { this.context=context; }
    int dp(float value) { return Math.round(value*context.getResources().getDisplayMetrics().density); }
    GradientDrawable background(int color,int radius) {
        GradientDrawable shape=new GradientDrawable();shape.setColor(color);shape.setCornerRadius(dp(radius));return shape;
    }
    void card(View view,int radius) { GradientDrawable shape=background(Color.WHITE,radius);shape.setStroke(Math.max(1,dp(.75f)),LINE);view.setBackground(shape);view.setClipToOutline(true); }
    FrameLayout shadowCard(View content,int radius) {
        card(content,radius);
        FrameLayout wrapper=new FrameLayout(context);
        wrapper.setClipChildren(false);wrapper.setClipToPadding(false);
        wrapper.setBackground(new CardShadow(dp(radius),dp(16),dp(6)));
        wrapper.addView(content,new FrameLayout.LayoutParams(-1,-2));
        return wrapper;
    }
    LinearLayout column() { LinearLayout v=new LinearLayout(context);v.setOrientation(LinearLayout.VERTICAL);return v; }
    LinearLayout pageColumn(int maxWidth) {
        LinearLayout v=new LinearLayout(context){
            @Override protected void onMeasure(int widthSpec,int heightSpec){
                if(maxWidth>0&&MeasureSpec.getSize(widthSpec)>dp(maxWidth))
                    widthSpec=MeasureSpec.makeMeasureSpec(dp(maxWidth),MeasureSpec.EXACTLY);
                super.onMeasure(widthSpec,heightSpec);
            }
        };
        v.setOrientation(LinearLayout.VERTICAL);return v;
    }
    LinearLayout row() { LinearLayout v=new LinearLayout(context);v.setGravity(Gravity.CENTER_VERTICAL);return v; }
    TextView text(String title,int size,boolean bold) {
        TextView v=new TextView(context);v.setText(title);v.setTextSize(size);v.setTextColor(INK);v.setIncludeFontPadding(false);
        if(bold)v.setTypeface(null,Typeface.BOLD);return v;
    }
    void attachSpringTouch(View v) {
        v.setOnTouchListener((view, event) -> {
            int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN && view.isEnabled()) {
                view.animate().cancel();
                view.animate().scaleX(0.95f).scaleY(0.95f).setDuration(95)
                        .setInterpolator(new android.view.animation.DecelerateInterpolator()).start();
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                view.animate().cancel();
                view.animate().scaleX(1f).scaleY(1f).setDuration(220)
                        .setInterpolator(new android.view.animation.OvershootInterpolator(1.7f)).start();
                if (action == MotionEvent.ACTION_UP && view.isEnabled()) {
                    view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
                }
            }
            return false;
        });
    }
    void animateCardIn(View cardView) {
        cardView.setAlpha(0f);
        cardView.setScaleX(0.91f);
        cardView.setScaleY(0.91f);
        cardView.setTranslationY(dp(12));
        cardView.animate()
                .alpha(1f).scaleX(1f).scaleY(1f).translationY(0f)
                .setDuration(240)
                .setInterpolator(new android.view.animation.OvershootInterpolator(1.15f))
                .start();
    }
    TextView action(String title,int color,Runnable click) {
        TextView v=text(title,16,true);v.setGravity(Gravity.CENTER);v.setTextColor(color);
        v.setMinHeight(dp(48));v.setClickable(true);v.setFocusable(true);v.setOnClickListener(ignored->click.run());
        attachSpringTouch(v);
        v.setAccessibilityDelegate(new View.AccessibilityDelegate(){@Override public void onInitializeAccessibilityNodeInfo(View host,android.view.accessibility.AccessibilityNodeInfo info){super.onInitializeAccessibilityNodeInfo(host,info);info.setClassName("android.widget.Button");}});
        return v;
    }
    TextView primary(String title,Runnable click) {
        TextView v=action(title,Color.WHITE,click);
        v.setMaxLines(2);v.setAutoSizeTextTypeUniformWithConfiguration(11,16,1,android.util.TypedValue.COMPLEX_UNIT_SP);
        GradientDrawable gradient=new GradientDrawable(GradientDrawable.Orientation.TL_BR,new int[]{0xFF3B82F6,0xFF2563EB,0xFF1D4ED8});
        gradient.setCornerRadius(dp(14));
        gradient.setStroke(Math.max(1,dp(.5f)),0x33FFFFFF);
        v.setBackground(gradient);return v;
    }
    View iconButton(String icon,String label,Runnable click) {
        FrameLayout box=new FrameLayout(context);
        GradientDrawable bg=background(SURFACE_SUBTLE,12);
        bg.setStroke(Math.max(1,dp(.5f)),LINE);
        box.setBackground(bg);
        Icon glyph=new Icon(context,icon,INK);FrameLayout.LayoutParams p=new FrameLayout.LayoutParams(dp(20),dp(20),Gravity.CENTER);box.addView(glyph,p);
        box.setContentDescription(label);box.setClickable(true);box.setFocusable(true);box.setOnClickListener(v->click.run());
        attachSpringTouch(box);
        return box;
    }
    Icon icon(String name,int color) { return new Icon(context,name,color); }
    TextView secondaryButton(String title,int textColor,Runnable click) {
        TextView v=action(title,textColor,click);
        v.setMinHeight(dp(44));v.setTextSize(14);
        v.setPadding(dp(14),0,dp(14),0);
        GradientDrawable bg=background(textColor==BLUE?BLUE_SOFT:SURFACE_SUBTLE,14);
        bg.setStroke(Math.max(1,dp(0.75f)),textColor==BLUE?BLUE_BORDER:LINE);
        v.setBackground(bg);return v;
    }
    TextView dangerButton(String title,boolean solid,Runnable click) {
        TextView v=action(title,solid?Color.WHITE:RED,click);
        v.setMinHeight(dp(44));v.setTextSize(14);
        v.setPadding(dp(14),0,dp(14),0);
        GradientDrawable bg=background(solid?RED:RED_SOFT,14);
        bg.setStroke(Math.max(1,dp(0.75f)),solid?0x33FFFFFF:RED_BORDER);
        v.setBackground(bg);return v;
    }
    TextView pillChip(String title,String iconName,int textColor,int bgColor,int borderColor,Runnable click) {
        TextView v=text(title,12,true);
        v.setTextColor(textColor);v.setGravity(Gravity.CENTER);
        v.setPadding(dp(11),dp(6),dp(11),dp(6));
        GradientDrawable bg=background(bgColor,11);
        bg.setStroke(Math.max(1,dp(0.75f)),borderColor);
        v.setBackground(bg);
        v.setClickable(true);v.setFocusable(true);
        v.setOnClickListener(ignored->click.run());
        attachSpringTouch(v);
        return v;
    }
    FrameLayout iconBadge(String iconName,int boxDp,int radiusDp,int bgColor,int borderColor,int iconColor) {
        FrameLayout box=new FrameLayout(context);
        GradientDrawable bg=background(bgColor,radiusDp);
        if(borderColor!=0)bg.setStroke(Math.max(1,dp(0.75f)),borderColor);
        box.setBackground(bg);
        int glyphDp=Math.max(16,Math.round(boxDp*0.5f));
        box.addView(new Icon(context,iconName,iconColor),new FrameLayout.LayoutParams(dp(glyphDp),dp(glyphDp),Gravity.CENTER));
        return box;
    }
    FrameLayout brandBadge(int boxDp,int radiusDp) {
        FrameLayout box=new FrameLayout(context);
        GradientDrawable bg=background(BLUE_SOFT,radiusDp);
        bg.setStroke(Math.max(1,dp(0.75f)),BLUE_BORDER);
        box.setBackground(bg);box.setClipToOutline(true);
        ImageView img=new ImageView(context);
        img.setImageResource(R.drawable.mobile_brand);
        img.setScaleType(ImageView.ScaleType.CENTER_CROP);
        img.setBackground(background(Color.WHITE,Math.max(8,radiusDp-2)));
        img.setClipToOutline(true);
        int inner=Math.max(20,boxDp-6);
        box.addView(img,new FrameLayout.LayoutParams(dp(inner),dp(inner),Gravity.CENTER));
        return box;
    }
    static final class DraggableCardLayout extends LinearLayout {
        private final int slop;
        private final int headerZonePx;
        private final int minVisiblePx;
        private Window dialogWindow;
        private float startRawX, startRawY;
        private int origWinX, origWinY;
        private boolean eligible, dragging;

        DraggableCardLayout(Context ctx, MobileUi ui) {
            super(ctx);
            setOrientation(VERTICAL);
            slop = Math.max(ui.dp(8), ViewConfiguration.get(ctx).getScaledTouchSlop());
            headerZonePx = ui.dp(84);
            minVisiblePx = ui.dp(72);
        }

        void bindDialogWindow(Window w) {
            this.dialogWindow = w;
        }

        private static boolean hitsScrollableOrEditable(View root, float rawX, float rawY) {
            if (root == null || root.getVisibility() != VISIBLE) return false;
            int[] loc = new int[2];
            root.getLocationOnScreen(loc);
            if (rawX < loc[0] || rawX >= loc[0] + root.getWidth() ||
                rawY < loc[1] || rawY >= loc[1] + root.getHeight()) {
                return false;
            }
            if (root instanceof EditText || root instanceof AbsSeekBar) return true;
            if ((root instanceof ScrollView || root instanceof HorizontalScrollView || root instanceof AbsListView) &&
                (root.canScrollVertically(1) || root.canScrollVertically(-1) ||
                 root.canScrollHorizontally(1) || root.canScrollHorizontally(-1))) {
                return true;
            }
            if (root instanceof ViewGroup vg) {
                for (int i = vg.getChildCount() - 1; i >= 0; i--) {
                    if (hitsScrollableOrEditable(vg.getChildAt(i), rawX, rawY)) return true;
                }
            }
            return false;
        }

        @Override
        public boolean onInterceptTouchEvent(MotionEvent ev) {
            if (dialogWindow == null) return super.onInterceptTouchEvent(ev);
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    startRawX = ev.getRawX();
                    startRawY = ev.getRawY();
                    WindowManager.LayoutParams lp = dialogWindow.getAttributes();
                    origWinX = lp.x;
                    origWinY = lp.y;
                    dragging = false;
                    eligible = !hitsScrollableOrEditable(this, startRawX, startRawY);
                    break;
                case MotionEvent.ACTION_MOVE:
                    if (eligible && Math.hypot(ev.getRawX() - startRawX, ev.getRawY() - startRawY) > slop) {
                        dragging = true;
                        ViewParent parent = getParent();
                        if (parent != null) parent.requestDisallowInterceptTouchEvent(true);
                        return true;
                    }
                    break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    dragging = false;
                    eligible = false;
                    break;
            }
            return super.onInterceptTouchEvent(ev);
        }

        @Override
        public boolean onTouchEvent(MotionEvent ev) {
            if (dialogWindow == null) return super.onTouchEvent(ev);
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    return eligible || super.onTouchEvent(ev);
                case MotionEvent.ACTION_MOVE:
                    if (!dragging && eligible &&
                        Math.hypot(ev.getRawX() - startRawX, ev.getRawY() - startRawY) > slop) {
                        dragging = true;
                    }
                    if (dragging) {
                        android.util.DisplayMetrics dm = getResources().getDisplayMetrics();
                        int dx = Math.round(ev.getRawX() - startRawX);
                        int dy = Math.round(ev.getRawY() - startRawY);
                        int maxX = Math.max(0, (dm.widthPixels + getWidth()) / 2 - minVisiblePx);
                        int maxY = Math.max(0, (dm.heightPixels + getHeight()) / 2 - minVisiblePx);
                        WindowManager.LayoutParams lp = dialogWindow.getAttributes();
                        lp.x = Math.max(-maxX, Math.min(maxX, origWinX + dx));
                        lp.y = Math.max(-maxY, Math.min(maxY, origWinY + dy));
                        dialogWindow.setAttributes(lp);
                        return true;
                    }
                    break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (dragging) {
                        dragging = false;
                        eligible = false;
                        return true;
                    }
                    dragging = false;
                    eligible = false;
                    break;
            }
            return super.onTouchEvent(ev);
        }
    }

    LinearLayout dialogCard() {
        DraggableCardLayout card=new DraggableCardLayout(context,this);
        card.setPadding(dp(20),dp(10),dp(20),dp(18));
        GradientDrawable bg=background(Color.WHITE,DIALOG_CARD_RADIUS);
        bg.setStroke(Math.max(1,dp(0.75f)),LINE);
        card.setBackground(bg);
        card.setElevation(dp(12));
        FrameLayout gripRow=new FrameLayout(context);
        View gripPill=new View(context);
        gripPill.setBackground(background(0xFFCBD5E1,2));
        gripRow.addView(gripPill,new FrameLayout.LayoutParams(dp(36),dp(4),Gravity.CENTER));
        LinearLayout.LayoutParams glp=new LinearLayout.LayoutParams(-1,dp(12));
        glp.bottomMargin=dp(6);
        card.addView(gripRow,glp);
        return card;
    }
    LinearLayout dialogHeader(View badge,int badgeDp,String titleText,String subtitleText,Runnable onClose) {
        LinearLayout head=row();
        if(badge!=null){
            LinearLayout.LayoutParams bp=size(badgeDp,badgeDp);
            bp.rightMargin=dp(12);
            head.addView(badge,bp);
        }
        LinearLayout titles=column();
        TextView t=text(titleText,17,true);
        titles.addView(t);
        if(subtitleText!=null&&!subtitleText.isEmpty()){
            gap(titles,3);
            TextView sub=text(subtitleText,12,false);
            sub.setTextColor(SECONDARY);
            titles.addView(sub);
        }
        head.addView(titles,new LinearLayout.LayoutParams(0,-2,1));
        if(onClose!=null){
            View closeBtn=iconButton("close",L10n.tr("关闭"),onClose);
            LinearLayout.LayoutParams cp=size(32,32);
            cp.leftMargin=dp(8);
            head.addView(closeBtn,cp);
        }
        return head;
    }
    InteractiveLogoOrb interactiveLogo(int outerDp,boolean orbitMode,Runnable onTap) {
        return new InteractiveLogoOrb(context,this,outerDp,orbitMode,onTap);
    }

    View loadingDots() {
        return new RhythmicDotsView(context, this);
    }
    android.app.AlertDialog showCardDialog(Context hostContext,View cardView,boolean cancelable) {
        android.app.AlertDialog dialog=new android.app.AlertDialog.Builder(hostContext)
                .setView(cardView).setCancelable(cancelable).create();
        dialog.show();
        Window w=dialog.getWindow();
        if(w!=null){
            w.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE|WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
            w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
            w.setBackgroundDrawable(new android.graphics.drawable.ColorDrawable(Color.TRANSPARENT));
            w.setDimAmount(0.26f);
            android.util.DisplayMetrics dm=hostContext.getResources().getDisplayMetrics();
            int targetW=Math.min(dp(420),Math.round(Math.min(dm.widthPixels,Math.max(dp(340),dm.widthPixels))*0.92f));
            w.setLayout(targetW,WindowManager.LayoutParams.WRAP_CONTENT);
            if(cardView instanceof DraggableCardLayout dc){
                dc.bindDialogWindow(w);
            }
        }
        animateCardIn(cardView);
        return dialog;
    }
    android.app.AlertDialog showConfirmCard(Context hostContext,String iconName,boolean danger,
                                            String titleText,String bodyText,
                                            String neutralLabel,Runnable onNeutral,
                                            String cancelLabel,Runnable onCancel,
                                            String confirmLabel,Runnable onConfirm) {
        LinearLayout card=dialogCard();
        final android.app.AlertDialog[] ref=new android.app.AlertDialog[1];
        FrameLayout badge=iconBadge(iconName,40,13,
                danger?RED_SOFT:BLUE_SOFT,danger?RED_BORDER:BLUE_BORDER,danger?RED:BLUE);
        card.addView(dialogHeader(badge,40,titleText,null,cancelLabel!=null?()->{
            if(ref[0]!=null)ref[0].dismiss();
            if(onCancel!=null)onCancel.run();
        }:null));
        if(bodyText!=null&&!bodyText.isEmpty()){
            gap(card,12);
            ScrollView bodyScroll=new ScrollView(hostContext);
            TextView msg=text(bodyText,14,false);
            msg.setTextColor(SECONDARY);
            msg.setLineSpacing(0,1.25f);
            msg.setTextIsSelectable(true);
            bodyScroll.addView(msg);
            card.addView(bodyScroll,new LinearLayout.LayoutParams(-1,-2));
        }
        if(neutralLabel!=null&&!neutralLabel.isEmpty()){
            gap(card,12);
            TextView neutralBtn=secondaryButton(neutralLabel,BLUE,()->{
                if(onNeutral!=null)onNeutral.run();
            });
            card.addView(neutralBtn,new LinearLayout.LayoutParams(-1,dp(40)));
        }
        gap(card,16);
        LinearLayout actionsRow=row();
        if(cancelLabel!=null&&!cancelLabel.isEmpty()){
            TextView cancelBtn=secondaryButton(cancelLabel,INK,()->{
                if(ref[0]!=null)ref[0].dismiss();
                if(onCancel!=null)onCancel.run();
            });
            actionsRow.addView(cancelBtn,new LinearLayout.LayoutParams(0,dp(44),1));
        }
        if(confirmLabel!=null&&!confirmLabel.isEmpty()){
            if(actionsRow.getChildCount()>0){
                View sp=new View(hostContext);
                actionsRow.addView(sp,new LinearLayout.LayoutParams(dp(10),1));
            }
            TextView okBtn=danger
                    ? dangerButton(confirmLabel,true,()->{if(ref[0]!=null)ref[0].dismiss();if(onConfirm!=null)onConfirm.run();})
                    : primary(confirmLabel,()->{if(ref[0]!=null)ref[0].dismiss();if(onConfirm!=null)onConfirm.run();});
            okBtn.setMinHeight(dp(44));okBtn.setTextSize(14);
            actionsRow.addView(okBtn,new LinearLayout.LayoutParams(0,dp(44),1.15f));
        }
        card.addView(actionsRow);
        ref[0]=showCardDialog(hostContext,card,cancelLabel!=null);
        return ref[0];
    }
    android.app.AlertDialog showChoiceCard(Context hostContext,String iconName,String titleText,String subtitleText,
                                           String[] items,int selectedIndex,boolean[] dangerItems,
                                           java.util.function.IntConsumer onSelect) {
        LinearLayout card=dialogCard();
        final android.app.AlertDialog[] ref=new android.app.AlertDialog[1];
        FrameLayout badge=iconBadge(iconName,38,12,BLUE_SOFT,BLUE_BORDER,BLUE);
        card.addView(dialogHeader(badge,38,titleText,subtitleText,()->{if(ref[0]!=null)ref[0].dismiss();}));
        gap(card,12);
        ScrollView scroll=new ScrollView(hostContext){
            @Override protected void onMeasure(int wSpec,int hSpec){
                int maxH=dp(320);
                if(MeasureSpec.getMode(hSpec)!=MeasureSpec.EXACTLY)
                    hSpec=MeasureSpec.makeMeasureSpec(maxH,MeasureSpec.AT_MOST);
                super.onMeasure(wSpec,hSpec);
            }
        };
        LinearLayout list=column();
        for(int i=0;i<items.length;i++){
            final int idx=i;
            boolean sel=(i==selectedIndex);
            boolean isDanger=(dangerItems!=null&&i<dangerItems.length&&dangerItems[i]);
            LinearLayout itemRow=row();
            itemRow.setPadding(dp(14),dp(12),dp(14),dp(12));
            GradientDrawable rowBg=background(sel?BLUE_SOFT:(isDanger?RED_SOFT:SURFACE_CARD_ALT),13);
            rowBg.setStroke(Math.max(1,dp(0.75f)),sel?BLUE_BORDER:(isDanger?RED_BORDER:LINE));
            itemRow.setBackground(rowBg);
            TextView lbl=text(items[i],14,sel||isDanger);
            lbl.setTextColor(isDanger?RED:(sel?BLUE:INK));
            itemRow.addView(lbl,new LinearLayout.LayoutParams(0,-2,1));
            if(sel){
                itemRow.addView(icon("check",BLUE),size(18,18));
            }
            itemRow.setClickable(true);itemRow.setFocusable(true);
            attachSpringTouch(itemRow);
            itemRow.setOnClickListener(v->{
                if(ref[0]!=null)ref[0].dismiss();
                if(onSelect!=null)onSelect.accept(idx);
            });
            if(i>0)gap(list,7);
            list.addView(itemRow,new LinearLayout.LayoutParams(-1,-2));
        }
        scroll.addView(list);
        card.addView(scroll,new LinearLayout.LayoutParams(-1,-2));
        ref[0]=showCardDialog(hostContext,card,true);
        return ref[0];
    }
    void gap(LinearLayout parent,int height){parent.addView(new View(context),new LinearLayout.LayoutParams(1,dp(height)));}
    void divider(LinearLayout parent){View line=new View(context);line.setBackgroundColor(LINE);parent.addView(line,new LinearLayout.LayoutParams(-1,dp(.5f)));}
    LinearLayout.LayoutParams size(int width,int height){return new LinearLayout.LayoutParams(width<0?width:dp(width),height<0?height:dp(height));}
    /** The iOS connection panel uses black at 5.5%, blur 14, y 5, rather than elevation. */
    private static final class CardShadow extends Drawable {
        private final Paint bitmapPaint=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.FILTER_BITMAP_FLAG);
        private final float cornerRadius,blurRadius,offsetY;
        private final int inset;
        private Bitmap bitmap;
        CardShadow(float cornerRadius,float blurRadius,float offsetY) {
            this.cornerRadius=cornerRadius;this.blurRadius=blurRadius;this.offsetY=offsetY;
            inset=(int)Math.ceil(blurRadius*2+Math.abs(offsetY));
        }
        @Override protected void onBoundsChange(Rect bounds) {
            bitmap=null;
            if(bounds.isEmpty())return;
            // Render once on a bitmap canvas: shadow layers need software rendering on API 26.
            bitmap=Bitmap.createBitmap(bounds.width()+inset*2,bounds.height()+inset*2,Bitmap.Config.ARGB_8888);
            bitmap.setDensity(Bitmap.DENSITY_NONE);
            Paint shadowPaint=new Paint(Paint.ANTI_ALIAS_FLAG);
            shadowPaint.setColor(Color.WHITE);
            shadowPaint.setShadowLayer(blurRadius,0,offsetY,Color.argb(Math.round(255*.055f),0,0,0));
            new Canvas(bitmap).drawRoundRect(inset,inset,inset+bounds.width(),inset+bounds.height(),cornerRadius,cornerRadius,shadowPaint);
        }
        @Override public void draw(Canvas canvas) {
            if(bitmap!=null)canvas.drawBitmap(bitmap,getBounds().left-inset,getBounds().top-inset,bitmapPaint);
        }
        @Override public void setAlpha(int alpha) { bitmapPaint.setAlpha(alpha);invalidateSelf(); }
        @Override public void setColorFilter(ColorFilter filter) { bitmapPaint.setColorFilter(filter);invalidateSelf(); }
        // Drawable still requires this abstract method, including on API 26.
        @SuppressWarnings("deprecation")
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
    @android.annotation.SuppressLint("ViewConstructor") // Programmatic icon primitive, not inflated from XML.
    static final class Icon extends View {
        private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG); private String name;
        Icon(Context context,String name,int color){super(context);this.name=name;paint.setColor(color);setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);}
        void setName(String value){if(name.equals(value))return;name=value;invalidate();}
        @Override protected void onDraw(Canvas c){
            c.save();c.scale(getWidth()/24f,getHeight()/24f);paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(1.7f);paint.setStrokeCap(Paint.Cap.ROUND);paint.setStrokeJoin(Paint.Join.ROUND);
            switch(name){
                case "settings":
                    Path gear=new Path();
                    float[] toothAngles={-17,-10,10,17};
                    for(int tooth=0;tooth<8;tooth++){
                        for(int corner=0;corner<4;corner++){
                            double angle=Math.toRadians(tooth*45-90+toothAngles[corner]);
                            float radius=corner==0||corner==3?7.5f:10f;
                            float x=12+radius*(float)Math.cos(angle),y=12+radius*(float)Math.sin(angle);
                            if(tooth==0&&corner==0)gear.moveTo(x,y);else gear.lineTo(x,y);
                        }
                    }
                    gear.close();c.drawPath(gear,paint);c.drawCircle(12,12,3.2f,paint);break;
                case "envelope":
                    c.drawRoundRect(2,5,22,19,2,2,paint);path(c,3,6,12,13,21,6);break;
                case "history":
                    c.drawArc(4,4,21,21,215,315,false,paint);path(c,3,4,3,10,9,10);path(c,12,7,12,13,16,15);break;
                case "back":path(c,15,4,7,12,15,20);break;
                case "rotate":
                    c.drawRoundRect(8,5,16,19,1.5f,1.5f,paint);
                    c.drawArc(2,2,22,22,155,105,false,paint);path(c,2,12,3,16,6,13);
                    c.drawArc(2,2,22,22,335,105,false,paint);path(c,18,11,21,8,22,12);break;
                case "refresh":c.drawArc(4,4,20,20,35,310,false,paint);path(c,20,3,20,9,14,9);break;
                case "close":path(c,6,6,18,18);path(c,18,6,6,18);break;
                case "arrow":path(c,4,12,20,12);path(c,14,6,20,12,14,18);break;
                case "keyboard_hide":
                    c.drawRoundRect(2,2,22,16,2,2,paint);for(int y=6;y<=9;y+=3)for(int x=6;x<=18;x+=4)c.drawPoint(x,y,paint);c.drawLine(7,13,17,13,paint);path(c,7,20,12,23,17,20);break;
                case "gamepad":
                    path(c,2,16,4,7,7,5,17,5,20,7,22,16,20,19,17,18,14,15,10,15,7,18,4,19,2,16);
                    path(c,6,10,10,10);path(c,8,8,8,12);c.drawPoint(15,11,paint);c.drawPoint(18,9,paint);break;
                case "keyboard":
                    c.drawRoundRect(2,5,22,19,3,3,paint);for(int y=9;y<=12;y+=3)for(int x=6;x<=18;x+=4)c.drawPoint(x,y,paint);c.drawLine(7,16,17,16,paint);break;
                case "display":c.drawRoundRect(2,3,22,17,2,2,paint);path(c,12,17,12,21);path(c,7,21,17,21);break;
                case "monitor_eye":
                    paint.setStrokeWidth(2);
                    c.drawRoundRect(2,3,22,17,2,2,paint);
                    path(c,12,17,12,21);
                    path(c,8,21,16,21);
                    Path eye = new Path();
                    eye.setFillType(Path.FillType.EVEN_ODD);
                    eye.moveTo(5,10);
                    eye.quadTo(12,2,19,10);
                    eye.quadTo(12,18,5,10);
                    eye.close();
                    eye.addCircle(12,10,2.3f,Path.Direction.CCW);
                    eye.addCircle(12,10,1,Path.Direction.CW);
                    paint.setStyle(Paint.Style.FILL);
                    c.drawPath(eye,paint);
                    break;
                case "sliders":
                    for(int y=6;y<=18;y+=6){c.drawLine(3,y,21,y,paint);c.drawCircle(y==12?15:8,y,2,paint);}break;
                case "audio":path(c,3,9,7,9,12,4,12,20,7,15,3,15,3,9);c.drawArc(10,5,21,19,-65,130,false,paint);break;
                case "mouse":c.drawRoundRect(5,2,19,22,7,7,paint);path(c,12,3,12,10);break;
                case "folder":path(c,2,19,2,5,9,5,12,8,22,8,22,19,2,19);break;
                case "chart":path(c,3,3,3,21,22,21);path(c,7,17,7,13);path(c,12,17,12,8);path(c,18,17,18,4);break;
                case "lock":c.drawRoundRect(5,10,19,22,2,2,paint);c.drawArc(8,2,16,15,180,180,false,paint);c.drawPoint(12,16,paint);break;
                case "key":
                    paint.setStyle(Paint.Style.FILL);c.drawCircle(7,8,5,paint);paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(4);path(c,10,11,19,20);path(c,15,16,18,13);path(c,18,19,21,16);
                    paint.setStyle(Paint.Style.FILL);int keyColor=paint.getColor();paint.setColor(Color.WHITE);c.drawCircle(6,7,1.5f,paint);paint.setColor(keyColor);break;
                case "unlock":c.drawRoundRect(5,10,19,22,2,2,paint);c.drawArc(8,2,16,15,180,150,false,paint);c.drawPoint(12,16,paint);break;
                case "clipboard":c.drawRoundRect(4,4,20,22,2,2,paint);c.drawRoundRect(8,2,16,7,2,2,paint);break;
                case "eye":path(c,2,12,6,7,12,5,18,7,22,12,18,17,12,19,6,17,2,12);c.drawCircle(12,12,3,paint);break;
                case "eye_off":
                    Path hiddenEye=new Path();
                    hiddenEye.moveTo(10,5);hiddenEye.cubicTo(15,4,19,8,22,12);
                    hiddenEye.quadTo(20.4f,14.7f,18,17);
                    hiddenEye.moveTo(6,6);hiddenEye.quadTo(3.5f,8.5f,2,12);
                    hiddenEye.cubicTo(7,20,13,21,18,17);
                    hiddenEye.moveTo(10,10);hiddenEye.cubicTo(8,13,11,16,14,14);
                    c.drawPath(hiddenEye,paint);path(c,3,3,21,21);break;
                case "chat":
                    Path bubble=new Path();
                    bubble.moveTo(5,4);bubble.lineTo(19,4);
                    bubble.quadTo(21,4,21,6);bubble.lineTo(21,15);
                    bubble.quadTo(21,17,19,17);bubble.lineTo(10,17);
                    bubble.lineTo(5.5f,20.5f);bubble.lineTo(5.5f,17);
                    bubble.lineTo(5,17);bubble.quadTo(3,17,3,15);
                    bubble.lineTo(3,6);bubble.quadTo(3,4,5,4);bubble.close();
                    c.drawPath(bubble,paint);
                    path(c,7.5f,9,16.5f,9);path(c,7.5f,12.5f,13.5f,12.5f);break;
                case "share":
                    path(c,14,4,20,10,14,16);
                    Path shareArc=new Path();
                    shareArc.moveTo(20,10);shareArc.cubicTo(11,10,7,13,5,19);
                    c.drawPath(shareArc,paint);
                    path(c,10,6,5,6,5,20,19,20,19,16);break;
                case "desktop":
                    c.drawRoundRect(2.5f,3.5f,21.5f,17.5f,2.2f,2.2f,paint);
                    path(c,7.5f,14.2f,16.5f,14.2f);
                    path(c,9,20.5f,15,20.5f);path(c,12,17.5f,12,20.5f);break;
                case "portrait":
                    c.drawRoundRect(6.5f,2.5f,17.5f,21.5f,2.2f,2.2f,paint);
                    path(c,10.5f,18.5f,13.5f,18.5f);
                    c.drawArc(2.5f,5f,21.5f,19f,-40,55,false,paint);break;
                case "touch":
                    c.drawArc(6.5f,2.5f,17.5f,13.5f,195,150,false,paint);
                    path(c,12,8,12,17);
                    c.drawRoundRect(8,13,17.5f,21.5f,3.5f,3.5f,paint);break;
                case "cursor":
                    Path ptr=new Path();
                    ptr.moveTo(5.5f,3.5f);ptr.lineTo(5.5f,18.5f);
                    ptr.lineTo(9.8f,14.5f);ptr.lineTo(13.2f,20.5f);
                    ptr.lineTo(15.6f,19.2f);ptr.lineTo(12.2f,13.2f);
                    ptr.lineTo(18f,13.2f);ptr.close();
                    c.drawPath(ptr,paint);break;
                case "upload":
                    path(c,12,15,12,4);path(c,7.5f,8.5f,12,4,16.5f,8.5f);
                    path(c,4,15,4,19.5f,20,19.5f,20,15);break;
                case "download":
                    path(c,12,4,12,15);path(c,7.5f,10.5f,12,15,16.5f,10.5f);
                    path(c,4,15,4,19.5f,20,19.5f,20,15);break;
                case "file":
                    path(c,6,3,14,3,19,8,19,21,6,21,6,3);
                    path(c,14,3,14,8,19,8);
                    path(c,9,13,16,13);path(c,9,16.5f,14,16.5f);break;
                case "image":
                    c.drawRoundRect(3,4,21,20,2.5f,2.5f,paint);
                    c.drawCircle(8.5f,9.2f,1.6f,paint);
                    path(c,4,18.5f,9.5f,13,13.5f,16.5f,16.5f,13.8f,20.5f,18.5f);break;
                case "video":
                    c.drawRoundRect(3,4.5f,21,19.5f,2.5f,2.5f,paint);
                    Path tri=new Path();
                    tri.moveTo(10,9);tri.lineTo(16,12);tri.lineTo(10,15);tri.close();
                    c.drawPath(tri,paint);break;
                case "archive":
                    c.drawRoundRect(3.5f,4,20.5f,8.5f,1.5f,1.5f,paint);
                    c.drawRoundRect(5,8.5f,19,20,2f,2f,paint);
                    path(c,10,12.5f,14,12.5f);path(c,12,8.5f,12,16.5f);break;
                case "upgrade":
                    c.drawCircle(12,12,9,paint);
                    path(c,12,16.5f,12,7.5f);
                    path(c,8.2f,11.2f,12,7.5f,15.8f,11.2f);break;
                case "warning":
                    Path triWarn=new Path();
                    triWarn.moveTo(12,3.5f);triWarn.lineTo(21,19.5f);triWarn.lineTo(3,19.5f);triWarn.close();
                    c.drawPath(triWarn,paint);
                    path(c,12,9.5f,12,14);c.drawPoint(12,17,paint);break;
                case "check":
                    path(c,5,12.5f,10,17.5f,19,7.5f);break;
                case "terminal":
                    c.drawRoundRect(3,4.5f,21,19.5f,3f,3f,paint);
                    path(c,7,9.5f,10.5f,12.5f,7,15.5f);
                    path(c,12.5f,15.5f,17,15.5f);break;
                default:c.drawCircle(12,12,9,paint);path(c,12,10,12,17);c.drawPoint(12,6,paint);
            }c.restore();
        }
        private void path(Canvas c,float... values){Path p=new Path();p.moveTo(values[0],values[1]);for(int i=2;i<values.length;i+=2)p.lineTo(values[i],values[i+1]);c.drawPath(p,paint);}
    }

    /**
     * Full-bleed Squircle YunDesk Brand Logo with matching squircle ambient breathing glow
     * (ZERO white padding box, ZERO circular rings — unified squircle geometry throughout).
     */
    @android.annotation.SuppressLint("ViewConstructor")
    static final class InteractiveLogoOrb extends FrameLayout {
        private final SquircleAuraView halo;
        private final ImageView logoImg;

        InteractiveLogoOrb(Context ctx, MobileUi ui, int outerDp, boolean orbitMode, Runnable onTap) {
            super(ctx);
            setClipChildren(false);
            setClipToPadding(false);
            int iconDp = outerDp <= 44 ? Math.max(30, outerDp - 4) : Math.max(42, Math.round(outerDp * 0.72f));
            int radiusDp = Math.max(8, Math.round(iconDp * 0.23f));

            halo = new SquircleAuraView(ctx, ui, iconDp, radiusDp, orbitMode);
            addView(halo, new LayoutParams(ui.dp(outerDp), ui.dp(outerDp), Gravity.CENTER));

            logoImg = new ImageView(ctx);
            logoImg.setImageResource(R.drawable.mobile_brand);
            logoImg.setScaleType(ImageView.ScaleType.CENTER_CROP);
            logoImg.setBackground(ui.background(0xFF1D4ED8, radiusDp));
            logoImg.setClipToOutline(true);
            logoImg.setElevation(ui.dp(outerDp <= 44 ? 2 : 5));
            addView(logoImg, new LayoutParams(ui.dp(iconDp), ui.dp(iconDp), Gravity.CENTER));

            setClickable(true);
            setFocusable(true);
            setContentDescription("YunDesk");
            setOnTouchListener((v, ev) -> {
                int act = ev.getActionMasked();
                if (act == MotionEvent.ACTION_DOWN) {
                    logoImg.animate().cancel();
                    logoImg.animate().scaleX(0.92f).scaleY(0.92f)
                            .setDuration(90).setInterpolator(new android.view.animation.DecelerateInterpolator()).start();
                } else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) {
                    logoImg.animate().cancel();
                    if (act == MotionEvent.ACTION_UP) {
                        performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
                        triggerBurst();
                        logoImg.animate().scaleX(1.05f).scaleY(1.05f).setDuration(120)
                                .withEndAction(() -> logoImg.animate().scaleX(1f).scaleY(1f)
                                        .setDuration(200).setInterpolator(new android.view.animation.OvershootInterpolator(1.6f)).start())
                                .start();
                        if (onTap != null) onTap.run();
                    } else {
                        logoImg.animate().scaleX(1f).scaleY(1f).setDuration(160).start();
                    }
                }
                return true;
            });
        }

        void setOrbitMode(boolean orbit) { halo.setOrbitMode(orbit); }
        void setProgress(float fraction) { halo.setProgress(fraction); }
        void triggerBurst() { halo.triggerBurst(); }

        private static final class SquircleAuraView extends View {
            private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
            private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
            private final RectF rect = new RectF();
            private final MobileUi ui;
            private final int iconDp;
            private final int radiusDp;
            private boolean orbitMode;
            private float phase = 0f;
            private float burst = -1f;
            private float progress = -1f;
            private android.animation.ValueAnimator loopAnim;
            private android.animation.ValueAnimator burstAnim;

            SquircleAuraView(Context ctx, MobileUi ui, int iconDp, int radiusDp, boolean orbitMode) {
                super(ctx);
                this.ui = ui;
                this.iconDp = iconDp;
                this.radiusDp = radiusDp;
                this.orbitMode = orbitMode;
                fillPaint.setStyle(Paint.Style.FILL);
                strokePaint.setStyle(Paint.Style.STROKE);
                strokePaint.setStrokeCap(Paint.Cap.ROUND);
            }

            void setOrbitMode(boolean value) { this.orbitMode = value; invalidate(); }
            void setProgress(float value) { this.progress = Math.max(-1f, Math.min(1f, value)); invalidate(); }

            void triggerBurst() {
                if (burstAnim != null) burstAnim.cancel();
                burstAnim = android.animation.ValueAnimator.ofFloat(0f, 1f);
                burstAnim.setDuration(460);
                burstAnim.setInterpolator(new android.view.animation.DecelerateInterpolator());
                burstAnim.addUpdateListener(a -> { burst = (float) a.getAnimatedValue(); invalidate(); });
                burstAnim.addListener(new android.animation.AnimatorListenerAdapter() {
                    @Override public void onAnimationEnd(android.animation.Animator animation) { burst = -1f; invalidate(); }
                });
                burstAnim.start();
            }

            @Override protected void onAttachedToWindow() {
                super.onAttachedToWindow();
                if (loopAnim != null) loopAnim.cancel();
                loopAnim = android.animation.ValueAnimator.ofFloat(0f, 1f);
                loopAnim.setDuration(2000);
                loopAnim.setRepeatCount(android.animation.ValueAnimator.INFINITE);
                loopAnim.setInterpolator(new android.view.animation.LinearInterpolator());
                loopAnim.addUpdateListener(a -> { phase = (float) a.getAnimatedValue(); invalidate(); });
                loopAnim.start();
            }

            @Override protected void onDetachedFromWindow() {
                if (loopAnim != null) { loopAnim.cancel(); loopAnim = null; }
                if (burstAnim != null) { burstAnim.cancel(); burstAnim = null; }
                super.onDetachedFromWindow();
            }

            @Override protected void onDraw(Canvas c) {
                float cx = getWidth() * 0.5f, cy = getHeight() * 0.5f;
                float halfIcon = ui.dp(iconDp) * 0.5f;
                float maxHalf = Math.min(cx, cy) - ui.dp(1.5f);
                if (maxHalf <= halfIcon) return;

                float breath = 0.5f + 0.5f * (float) Math.sin(phase * Math.PI * 2.0);
                float spread = maxHalf - halfIcon;

                // Outer soft diffused squircle glow (same corner ratio, zero circles!)
                float outerHalf = halfIcon + spread * (orbitMode ? (0.45f + 0.55f * breath) : (0.30f + 0.30f * breath));
                float outerCorner = outerHalf * 2f * 0.24f;
                fillPaint.setColor(Color.argb(Math.round((orbitMode ? 24 : 14) + (orbitMode ? 22 : 10) * breath), 37, 99, 235));
                rect.set(cx - outerHalf, cy - outerHalf, cx + outerHalf, cy + outerHalf);
                c.drawRoundRect(rect, outerCorner, outerCorner, fillPaint);

                // Inner soft squircle cushion right behind the icon
                float innerHalf = halfIcon + spread * (0.22f + 0.28f * breath);
                float innerCorner = innerHalf * 2f * 0.24f;
                fillPaint.setColor(Color.argb(Math.round((orbitMode ? 32 : 18) + 18 * breath), 59, 130, 246));
                rect.set(cx - innerHalf, cy - innerHalf, cx + innerHalf, cy + innerHalf);
                c.drawRoundRect(rect, innerCorner, innerCorner, fillPaint);

                // Tap squircle ripple
                if (burst >= 0f) {
                    float bHalf = halfIcon + spread * (0.15f + 0.85f * burst);
                    float bCorner = bHalf * 2f * 0.24f;
                    strokePaint.setStrokeWidth(ui.dp(1.8f * (1f - burst * 0.5f)));
                    strokePaint.setColor(Color.argb(Math.round(140 * (1f - burst)), 37, 99, 235));
                    rect.set(cx - bHalf, cy - bHalf, cx + bHalf, cy + bHalf);
                    c.drawRoundRect(rect, bCorner, bCorner, strokePaint);
                }
            }
        }
    }

    static final class RhythmicDotsView extends View {
        private final Paint dotPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final MobileUi ui;
        private float phase = 0f;
        private android.animation.ValueAnimator anim;

        RhythmicDotsView(Context ctx, MobileUi ui) {
            super(ctx);
            this.ui = ui;
            dotPaint.setStyle(Paint.Style.FILL);
        }

        @Override protected void onAttachedToWindow() {
            super.onAttachedToWindow();
            if (anim != null) anim.cancel();
            anim = android.animation.ValueAnimator.ofFloat(0f, 1f);
            anim.setDuration(1100);
            anim.setRepeatCount(android.animation.ValueAnimator.INFINITE);
            anim.setInterpolator(new android.view.animation.LinearInterpolator());
            anim.addUpdateListener(a -> { phase = (float) a.getAnimatedValue(); invalidate(); });
            anim.start();
        }

        @Override protected void onDetachedFromWindow() {
            if (anim != null) { anim.cancel(); anim = null; }
            super.onDetachedFromWindow();
        }

        @Override protected void onDraw(Canvas c) {
            float cy = getHeight() * 0.5f;
            float cx = getWidth() * 0.5f;
            float gap = ui.dp(10f);
            for (int i = 0; i < 3; i++) {
                double angle = (phase - i * 0.18) * Math.PI * 2.0;
                float wave = 0.5f + 0.5f * (float) Math.sin(angle);
                float r = ui.dp(2.4f + 1.3f * wave);
                dotPaint.setColor(Color.argb(Math.round(75 + 180 * wave), 37, 99, 235));
                c.drawCircle(cx + (i - 1) * gap, cy, r, dotPaint);
            }
        }
    }
}

package cn.crossdesk.mobile;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.view.*;
import android.widget.*;
import java.util.function.IntConsumer;
import static cn.crossdesk.mobile.MobileUi.*;

/** Safe-area overlay: a draggable 54 dp orb, an adaptive menu and a docked keyboard. */
@android.annotation.SuppressLint("ViewConstructor")
final class SessionControls extends FrameLayout {
    interface Actions {
        void disconnect(); void display(); void clipboard(); void sessionChat(); default void remoteTerminal() {} void key(int code);
        void chord(int code,int[] modifiers); void shortcut(int code); void text(String value); void mute(); void mouse();
        /** Toggles the virtual mouse bar and saves the choice for later sessions. */
        void virtualMouse();
        /** Persisted {@link RemoteOrientation} mode for this session. */
        int orientationMode();
        void setOrientationMode(int mode);
        /** False on tablets, in multi-window and in picture-in-picture, where the system decides. */
        default boolean orientationAvailable() { return false; }
        default boolean textEdit(int deletions,String value){return false;}
        void videoSettings(int field,int value);
        void retryVideoSettings();
        default void requestKeyFrame() { }
        default void cancelConnecting() { disconnect(); }
        default void reconnect() { }
        default void displayResolution(RemoteDisplayResolutions.Mode mode) { }
        void sendFile(); default void pickFiles() { sendFile(); } void saveFile(); void secureAttention();
        default void releasePhysicalKeys() { }
        default void togglePrivacy() { }
        default void unlockPassword() { }
        default void editUnlockPassword() { }
        default boolean remotePortrait() { return false; }
        default void toggleRemotePortrait() { }
        default void toggleTransferPause() { }
        default void cancelTransfer() { }
        default void showRemoteDesktop() { }
        default void reshareLastFile() { }
        default void switchRemoteIme() { }
        default void bootSettings() { }
    }
    private final MobileUi ui;
    private final Actions actions;
    private final FrameLayout orb, orbFace;
    private final ConnectOverlay waiting;
    private boolean waitingDismissed;
    private View shield;
    private LinearLayout menu;
    private final RemoteKeyboard keyboard;
    private final IntConsumer keyboardInsetChanged;
    private VirtualMouseBar mouseBar;
    private boolean mouseVisible = true, pictureInPicture;
    private ScrollView menuScroll;
    private int menuColumns=3;
    private final ViewTreeObserver.OnGlobalLayoutListener legacyKeyboardLayout=this::legacyKeyboardLayout;
    private void legacyKeyboardLayout(){
        if(android.os.Build.VERSION.SDK_INT>=30)return;
        android.graphics.Rect visible=new android.graphics.Rect();getWindowVisibleDisplayFrame(visible);
        int height=Math.max(0,getRootView().getHeight()-visible.bottom);
        keyboardInsets(height,height>ui.dp(80),0);
    }
    private TextView videoFeedback,resolutionButton,resolutionFeedback;
    private RemoteDisplayResolutions resolutions=new RemoteDisplayResolutions();
    private int resolutionDisplay;
    private android.app.AlertDialog resolutionDialog;
    private RemotePrivacyScreen privacy=new RemotePrivacyScreen();
    private final LinearLayout privacyNotice;
    private final TextView privacyNoticeText;
    private int videoBottom;
    private View privacyButton;
    private MobileUi.Icon privacyIcon;
    private TextView privacyFeedback,privacyCaption;
    private TextView transferLabel,saveFileButton;
    private String transferStatus="";
    private boolean hasReceivedFile;
    private String menuPage="controls";
    private RemoteNetworkStatistics.Snapshot network=new RemoteNetworkStatistics().snapshot(0);
    private RemoteVideoSettings settings=new RemoteVideoSettings(1);
    private final java.util.List<SettingRow> settingRows=new java.util.ArrayList<>();
    private TextView[][] trafficCells;
    private LinearLayout[] trafficRows;
    private static final int CONNECTION_MODE = 4, LOCAL_ENDPOINT = 5, REMOTE_ENDPOINT = 6, ENCRYPTION = 7;
    private TextView[] networkDetails;
    private boolean endpointsExpanded;
    private View encryptionLock,encryptionOpen;
    private boolean muted,relative=true,secureAttentionVisible,moreControlsExpanded;
    private String hostPlatform="macos";
    private boolean orbDockedLeft, orbDragging, orbPressed, orbHovered, orbIdle;
    private float orbDragX, orbY;
    private final Runnable hideIdleOrb = () -> setOrbIdle(true);
    SessionControls(Context context,MobileUi ui,IntConsumer keyboardInsetChanged,Actions actions){
        super(context);this.ui=ui;this.actions=actions;
        this.keyboardInsetChanged = keyboardInsetChanged;
        keyboard=new RemoteKeyboard(context,ui,actions,this::onKeyboardChanged);
        addView(keyboard,new LayoutParams(-1,ui.dp(44),Gravity.BOTTOM));
        // This container must remain transparent to remote touch outside its controls.
        waiting = new ConnectOverlay(context, ui, new ConnectOverlay.Callbacks() {
            @Override public void onLogoTap() { actions.requestKeyFrame(); }
            @Override public void onCancel() { actions.cancelConnecting(); }
            @Override public void onReconnect() { actions.reconnect(); }
        });
        privacyNotice = ui.row();
        android.graphics.drawable.GradientDrawable noticeBackground = ui.background(0xF7FFFFFF, 16);
        noticeBackground.setStroke(Math.max(1, ui.dp(0.75f)), MobileUi.BLUE_BORDER);
        privacyNotice.setBackground(noticeBackground);
        privacyNotice.setElevation(ui.dp(8));
        privacyNotice.setPadding(ui.dp(12), ui.dp(4), ui.dp(6), ui.dp(4));
        // Taps on the warning must not reach the remote desktop behind it.
        privacyNotice.setClickable(true);
        privacyNotice.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        privacyNoticeText = ui.text("", 13, false);
        privacyNotice.addView(ui.iconBadge("eye", 30, 10, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, MobileUi.BLUE), ui.size(30, 30));
        privacyNoticeText.setTextColor(MobileUi.INK);
        privacyNoticeText.setPadding(ui.dp(10), ui.dp(8), 0, ui.dp(8));
        privacyNoticeText.setMaxWidth(ui.dp(420));
        privacyNoticeText.setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);
        privacyNotice.addView(privacyNoticeText, new LinearLayout.LayoutParams(0, -2, 1));
        View dismissNotice = ui.iconButton("close", L10n.tr("知道了"), () -> privacyNotice.setVisibility(GONE));
        LinearLayout.LayoutParams dismissLp = ui.size(30, 30);
        dismissLp.leftMargin = ui.dp(8);
        privacyNotice.addView(dismissNotice, dismissLp);
        LayoutParams noticeLayout = new LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        noticeLayout.setMargins(ui.dp(12), 0, ui.dp(12), 0);
        privacyNotice.setVisibility(GONE);
        addView(privacyNotice, noticeLayout);
        orb = new FrameLayout(context);
        orb.setContentDescription(L10n.tr("展开远程控制菜单"));
        orb.setFocusable(true);
        orb.setClipChildren(false);
        orb.setElevation(ui.dp(7));
        addView(orb, new LayoutParams(ui.dp(54), ui.dp(54)));
        // The face retracts at idle while the full button stays available for input.
        orbFace = new FrameLayout(context);
        orbFace.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
        orbFace.setBackground(ui.background(0xFFF5F5F7, 27));
        orbFace.setElevation(ui.dp(7));
        orb.addView(orbFace, new LayoutParams(-1, -1));
        ImageView brand=new ImageView(context);brand.setImageResource(R.drawable.mobile_brand);brand.setScaleType(ImageView.ScaleType.CENTER_CROP);brand.setBackground(ui.background(Color.WHITE,23));brand.setClipToOutline(true);brand.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        orbFace.addView(brand, new LayoutParams(ui.dp(46), ui.dp(46), Gravity.CENTER));
        drag(orb,orb,()->{
            orbFace.performHapticFeedback(android.view.HapticFeedbackConstants.KEYBOARD_TAP);
            orbFace.animate().cancel();
            orbFace.animate().scaleX(0.90f).scaleY(0.90f).setDuration(80)
                .withEndAction(()->orbFace.animate().scaleX(1f).scaleY(1f).setDuration(200)
                    .setInterpolator(new android.view.animation.OvershootInterpolator(1.9f)).start()).start();
            if(menu==null)openMenu("controls");else closeMenu();
        });
        orbY = ui.dp(17);
        orb.setOnHoverListener((v, event) -> {
            if (event.getActionMasked() == MotionEvent.ACTION_HOVER_ENTER ||
                    event.getActionMasked() == MotionEvent.ACTION_HOVER_EXIT) {
                orbHovered = event.getActionMasked() == MotionEvent.ACTION_HOVER_ENTER;
                updateOrbIdleTimer();
            }
            return false;
        });
        installQuickDock();
        installTransferBar();
        addView(waiting, new LayoutParams(-1, -1));
    }
    private LinearLayout transferBarContainer;
    private LinearLayout transferPill;
    private View transferBarTrack, transferBarFill;
    private TextView transferBarText, transferPauseBtn, transferCancelBtn;
    private boolean transferPillCustomPos;
    private float transferPillX, transferPillY;
    private boolean menuCustomPos;
    private float menuCustomX, menuCustomY;

    private static boolean hitsGestureOrScrollableChild(View root, float rawX, float rawY) {
        if (root == null || root.getVisibility() != VISIBLE) return false;
        int[] loc = new int[2];
        root.getLocationOnScreen(loc);
        if (rawX < loc[0] || rawX >= loc[0] + root.getWidth() ||
            rawY < loc[1] || rawY >= loc[1] + root.getHeight()) {
            return false;
        }
        if (root instanceof VirtualMouseBar || root instanceof EditText || root instanceof AbsSeekBar) {
            return true;
        }
        if ((root instanceof ScrollView || root instanceof HorizontalScrollView || root instanceof AbsListView) &&
            (root.canScrollVertically(1) || root.canScrollVertically(-1) ||
             root.canScrollHorizontally(1) || root.canScrollHorizontally(-1))) {
            return true;
        }
        if (root instanceof ViewGroup vg) {
            for (int i = vg.getChildCount() - 1; i >= 0; i--) {
                if (hitsGestureOrScrollableChild(vg.getChildAt(i), rawX, rawY)) return true;
            }
        }
        return false;
    }

    private LinearLayout makeInterceptDraggableColumn(int maxDragStartY, java.util.function.BiConsumer<Float, Float> onDelta, Runnable onBegin) {
        final int slop = Math.max(ui.dp(8), ViewConfiguration.get(getContext()).getScaledTouchSlop());
        return new LinearLayout(getContext()) {
            private float downRawX, downRawY, lastRawX, lastRawY;
            private boolean eligible, dragging;
            {
                setOrientation(VERTICAL);
            }
            @Override public boolean onInterceptTouchEvent(MotionEvent ev) {
                switch (ev.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        downRawX = lastRawX = ev.getRawX();
                        downRawY = lastRawY = ev.getRawY();
                        dragging = false;
                        eligible = (maxDragStartY <= 0 || ev.getY() <= maxDragStartY) &&
                                !hitsGestureOrScrollableChild(this, downRawX, downRawY);
                        if (eligible && onBegin != null) onBegin.run();
                        break;
                    case MotionEvent.ACTION_MOVE:
                        if (eligible && Math.hypot(ev.getRawX() - downRawX, ev.getRawY() - downRawY) > slop) {
                            dragging = true;
                            lastRawX = ev.getRawX();
                            lastRawY = ev.getRawY();
                            if (getParent() != null) getParent().requestDisallowInterceptTouchEvent(true);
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
            @Override public boolean onTouchEvent(MotionEvent ev) {
                switch (ev.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        return eligible || super.onTouchEvent(ev);
                    case MotionEvent.ACTION_MOVE:
                        if (!dragging && eligible && Math.hypot(ev.getRawX() - downRawX, ev.getRawY() - downRawY) > slop) {
                            dragging = true;
                            lastRawX = ev.getRawX();
                            lastRawY = ev.getRawY();
                        }
                        if (dragging) {
                            float dx = ev.getRawX() - lastRawX;
                            float dy = ev.getRawY() - lastRawY;
                            lastRawX = ev.getRawX();
                            lastRawY = ev.getRawY();
                            onDelta.accept(dx, dy);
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
        };
    }

    private void installTransferBar() {
        transferBarContainer = ui.column();
        transferBarContainer.setGravity(Gravity.CENTER_HORIZONTAL);
        transferBarContainer.setVisibility(GONE);

        FrameLayout lineWrap = new FrameLayout(getContext());
        transferBarTrack = new View(getContext());
        transferBarTrack.setBackgroundColor(0x382563EB);
        lineWrap.addView(transferBarTrack, new FrameLayout.LayoutParams(-1, ui.dp(4)));
        transferBarFill = new View(getContext());
        transferBarFill.setBackgroundColor(BLUE);
        lineWrap.addView(transferBarFill, new FrameLayout.LayoutParams(ui.dp(12), ui.dp(4)));
        transferBarContainer.addView(lineWrap, new LinearLayout.LayoutParams(-1, ui.dp(4)));
        addView(transferBarContainer, new LayoutParams(-1, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL));

        final int slop = Math.max(ui.dp(8), ViewConfiguration.get(getContext()).getScaledTouchSlop());
        LinearLayout pill = new LinearLayout(getContext()) {
            private float downRawX, downRawY, origX, origY;
            private boolean dragging;
            {
                setOrientation(HORIZONTAL);
            }
            @Override public boolean onInterceptTouchEvent(MotionEvent ev) {
                switch (ev.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        downRawX = ev.getRawX();
                        downRawY = ev.getRawY();
                        origX = getX();
                        origY = getY();
                        dragging = false;
                        break;
                    case MotionEvent.ACTION_MOVE:
                        if (Math.hypot(ev.getRawX() - downRawX, ev.getRawY() - downRawY) > slop) {
                            dragging = true;
                            if (getParent() != null) getParent().requestDisallowInterceptTouchEvent(true);
                            return true;
                        }
                        break;
                    case MotionEvent.ACTION_UP:
                    case MotionEvent.ACTION_CANCEL:
                        dragging = false;
                        break;
                }
                return super.onInterceptTouchEvent(ev);
            }
            @Override public boolean onTouchEvent(MotionEvent ev) {
                switch (ev.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        return true;
                    case MotionEvent.ACTION_MOVE:
                        if (!dragging && Math.hypot(ev.getRawX() - downRawX, ev.getRawY() - downRawY) > slop) {
                            dragging = true;
                        }
                        if (dragging) {
                            transferPillCustomPos = true;
                            transferPillX = bound(origX + (ev.getRawX() - downRawX), ui.dp(6), getWidth() > 0 ? SessionControls.this.getWidth() - getWidth() - ui.dp(6) : origX);
                            transferPillY = bound(origY + (ev.getRawY() - downRawY), ui.dp(6), getHeight() > 0 ? SessionControls.this.getHeight() - getHeight() - ui.dp(6) : origY);
                            positionTransferPill();
                            return true;
                        }
                        break;
                    case MotionEvent.ACTION_UP:
                    case MotionEvent.ACTION_CANCEL:
                        if (dragging) {
                            dragging = false;
                            return true;
                        }
                        break;
                }
                return super.onTouchEvent(ev);
            }
        };
        pill.setGravity(Gravity.CENTER_VERTICAL);
        pill.setElevation(ui.dp(6));
        pill.setPadding(ui.dp(12), ui.dp(5), ui.dp(8), ui.dp(5));
        android.graphics.drawable.GradientDrawable pillBg = ui.background(0xE80F172A, 17);
        pillBg.setStroke(Math.max(1, ui.dp(0.75f)), 0x33FFFFFF);
        pill.setBackground(pillBg);
        pill.setVisibility(GONE);

        transferBarText = ui.text("", 12, true);
        transferBarText.setTextColor(Color.WHITE);
        transferBarText.setSingleLine(true);
        transferBarText.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        transferBarText.setMaxWidth(ui.dp(190));
        pill.addView(transferBarText, new LinearLayout.LayoutParams(-2, -2));

        transferPauseBtn = ui.text(L10n.tr("⏸ 暂停"), 11, true);
        transferPauseBtn.setTextColor(Color.WHITE);
        transferPauseBtn.setGravity(Gravity.CENTER);
        transferPauseBtn.setPadding(ui.dp(9), ui.dp(4), ui.dp(9), ui.dp(4));
        transferPauseBtn.setBackground(ui.background(0xFFF59E0B, 12));
        transferPauseBtn.setOnClickListener(v -> actions.toggleTransferPause());
        LinearLayout.LayoutParams pauseLp = new LinearLayout.LayoutParams(-2, -2);
        pauseLp.leftMargin = ui.dp(8);
        pill.addView(transferPauseBtn, pauseLp);

        transferCancelBtn = ui.text(L10n.tr("✕ 取消"), 11, true);
        transferCancelBtn.setTextColor(Color.WHITE);
        transferCancelBtn.setGravity(Gravity.CENTER);
        transferCancelBtn.setPadding(ui.dp(9), ui.dp(4), ui.dp(9), ui.dp(4));
        transferCancelBtn.setBackground(ui.background(0xFFEF4444, 12));
        transferCancelBtn.setOnClickListener(v -> actions.cancelTransfer());
        LinearLayout.LayoutParams cancelLp = new LinearLayout.LayoutParams(-2, -2);
        cancelLp.leftMargin = ui.dp(6);
        pill.addView(transferCancelBtn, cancelLp);

        transferPill = pill;
        LayoutParams pillLp = new LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        pillLp.topMargin = ui.dp(10);
        addView(transferPill, pillLp);
    }

    private void positionTransferPill() {
        if (transferPill == null || transferPill.getVisibility() != VISIBLE) return;
        if (!transferPillCustomPos) {
            transferPill.setTranslationX(0f);
            transferPill.setTranslationY(0f);
            return;
        }
        float clampedX = bound(transferPillX, ui.dp(6), getWidth() - transferPill.getWidth() - ui.dp(6));
        float clampedY = bound(transferPillY, ui.dp(6), getHeight() - transferPill.getHeight() - ui.dp(6));
        transferPill.setTranslationX(clampedX - transferPill.getLeft());
        transferPill.setTranslationY(clampedY - transferPill.getTop());
    }

    void updateTransferBar(boolean visible, double progress, String text, boolean paused, boolean failed) {
        if (transferBarContainer == null) return;
        if (!visible) {
            transferBarContainer.setVisibility(GONE);
            if (transferPill != null) transferPill.setVisibility(GONE);
            return;
        }
        transferBarContainer.setVisibility(VISIBLE);
        transferBarContainer.bringToFront();
        if (transferPill != null) {
            transferPill.setVisibility(VISIBLE);
            transferPill.bringToFront();
        }
        transferBarText.setText(text);
        double clamped = Math.max(0.03, Math.min(1.0, progress));
        int totalW = getWidth() > 0 ? getWidth() : getResources().getDisplayMetrics().widthPixels;
        ViewGroup.LayoutParams flp = transferBarFill.getLayoutParams();
        flp.width = Math.max(ui.dp(8), (int) Math.round(totalW * clamped));
        transferBarFill.setLayoutParams(flp);
        transferBarFill.setBackgroundColor(failed ? 0xFFDC2626 : paused ? 0xFFD97706 : progress >= 1.0 ? 0xFF16A34A : BLUE);
        boolean active = !failed && progress < 1.0;
        transferPauseBtn.setVisibility(active ? VISIBLE : GONE);
        transferCancelBtn.setVisibility(active ? VISIBLE : GONE);
        if (active) {
            transferPauseBtn.setText(paused ? L10n.tr("▶ 继续") : L10n.tr("⏸ 暂停"));
            transferPauseBtn.setBackground(ui.background(paused ? 0xFF16A34A : 0xFFF59E0B, 12));
        }
    }
    private LinearLayout quickDock;
    private boolean quickDockCollapsed = false;
    private boolean orientationAvailable;
    private float quickDockX = 0.5f, quickDockY = 1f;

    private void onKeyboardChanged() {
        if (quickDock != null && keyboard != null) {
            quickDock.setVisibility(keyboard.isOpen() ? GONE : VISIBLE);
        }
        requestLayout();
        positionMouse();
    }

    private void installQuickDock() {
        if (quickDock != null) removeView(quickDock);
        orientationAvailable = actions.orientationAvailable();
        quickDock = makeInterceptDraggableColumn(0, (dx, dy) -> {
            int width = quickDockTravelX(), height = quickDockTravelY();
            if (width > 0) quickDockX = bound(quickDockX + dx / width, 0f, 1f);
            if (height > 0) quickDockY = bound(quickDockY + dy / height, 0f, 1f);
            positionQuickDock();
            positionPrivacyNotice();
        }, null);
        quickDock.setGravity(Gravity.CENTER_HORIZONTAL);
        quickDock.setElevation(ui.dp(8));
        quickDock.setPadding(ui.dp(9), ui.dp(3), ui.dp(9), ui.dp(9));
        android.graphics.drawable.GradientDrawable bg = ui.background(0xF8FFFFFF, 22);
        bg.setStroke(Math.max(1, ui.dp(0.75f)), MobileUi.LINE);
        quickDock.setBackground(bg);

        FrameLayout topHandle = new FrameLayout(getContext());
        topHandle.setContentDescription(getContext().getString(R.string.move_quick_dock));
        View gripPill = new View(getContext());
        gripPill.setBackground(ui.background(0xFFCBD5E1, 2));
        topHandle.addView(gripPill, new FrameLayout.LayoutParams(ui.dp(36), ui.dp(4), Gravity.CENTER));
        if (!quickDockCollapsed) {
            TextView collapseBtn = ui.text("▾", 13, true);
            collapseBtn.setTextColor(0xFF94A3B8);
            collapseBtn.setGravity(Gravity.CENTER);
            collapseBtn.setOnClickListener(v -> {
                quickDockCollapsed = true;
                installQuickDock();
            });
            topHandle.addView(collapseBtn, new FrameLayout.LayoutParams(ui.dp(28), ui.dp(18), Gravity.END | Gravity.CENTER_VERTICAL));
        }
        quickDock.addView(topHandle, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, ui.dp(18)));
        drag(topHandle, quickDock, null);

        if (quickDockCollapsed) {
            TextView expand = quickDockPill(L10n.tr("▴ 快捷"), false, () -> {
                quickDockCollapsed = false;
                installQuickDock();
            });
            expand.setPadding(ui.dp(14), 0, ui.dp(14), 0);
            quickDock.addView(expand, new LinearLayout.LayoutParams(-2, ui.dp(30)));
        } else {
            LinearLayout row1 = ui.row();
            LinearLayout row2 = ui.row();

            // Row 1 (6 equal pills, zero horizontal scroll)
            addGridPill(row1, L10n.tr("键盘"), false, () -> { closeMenu(); toggleKeyboard(); }, false);
            row1.addView(quickDockGap());
            addGridPill(row1, L10n.tr("鼠标"), mouseVisible, this::toggleMouse, false);
            if (gameSession == null || !gameSession.isViewOnly()) {
                row1.addView(quickDockGap());
                TextView files = addGridPill(row1, L10n.tr("发文件"), false, () -> {
                    closeMenu();
                    closeKeyboard();
                    actions.pickFiles();
                }, false);
                files.setOnLongClickListener(v -> {
                    closeMenu();
                    closeKeyboard();
                    actions.sendFile();
                    return true;
                });
                row1.addView(quickDockGap());
                addGridPill(row1, L10n.tr("复制"), false, () -> actions.shortcut('C'), false);
                row1.addView(quickDockGap());
                addGridPill(row1, L10n.tr("粘贴"), false, () -> actions.shortcut('V'), false);
                row1.addView(quickDockGap());
                addGridPill(row1, L10n.tr("剪切"), false, () -> actions.shortcut('X'), false);
            }

            // Row 2 (6 equal pills, zero horizontal scroll)
            TextView unlockBtn = addGridPill(row2, "解锁", false, actions::unlockPassword, false);
            unlockBtn.setOnLongClickListener(v -> { actions.editUnlockPassword(); return true; });
            row2.addView(quickDockGap());
            addGridPill(row2, L10n.tr("切屏"), false, actions::display, false);
            row2.addView(quickDockGap());
            if (phoneUsable) {
                TextView apps = addGridPill(row2, L10n.tr("App"), false, this::openPhoneApps, false);
                // The pill looks like its neighbours, but takes touches over the full 48 dp.
                apps.setBackground(new android.graphics.drawable.InsetDrawable(apps.getBackground(), 0, ui.dp(9), 0, ui.dp(9)));
                apps.getLayoutParams().height = ui.dp(48);
            } else {
                addGridPill(row2, L10n.tr(actions.remotePortrait() ? "横屏" : "竖屏"), actions.remotePortrait(), () -> {
                    actions.toggleRemotePortrait();
                    installQuickDock();
                }, false);
            }
            row2.addView(quickDockGap());
            if (orientationAvailable) {
                String orientation = RemoteOrientation.label(actions.orientationMode());
                TextView rotate = addGridPill(row2, L10n.tr("旋转"), false, this::cycleOrientation, false);
                rotate.setContentDescription(L10n.tr("手机方向") + ": " + orientation);
                row2.addView(quickDockGap());
            }
            addGridPill(row2, L10n.tr("更多"), false, () -> {
                if (menu == null) openMenu("controls"); else closeMenu();
            }, false);
            row2.addView(quickDockGap());
            TextView disconnectBtn = addGridPill(row2, L10n.tr("断开"), false, () -> {
                closeMenu();
                closeKeyboard();
                actions.disconnect();
            }, true);
            disconnectBtn.setContentDescription(L10n.tr("断开连接"));

            quickDock.addView(row1, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, -2));
            View rowGap = new View(getContext());
            quickDock.addView(rowGap, new LinearLayout.LayoutParams(1, ui.dp(5)));
            quickDock.addView(row2, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, -2));

            if (gameSession == null || !gameSession.isViewOnly()) {
                LinearLayout row3 = ui.row();
                addGridPill(row3, L10n.tr("全选"), false, () -> actions.shortcut('A'), false);
                row3.addView(quickDockGap());
                addGridPill(row3, L10n.tr("撤销"), false, () -> actions.shortcut('Z'), false);
                row3.addView(quickDockGap());
                addGridPill(row3, L10n.tr("退格"), false, () -> actions.key(8), false);
                row3.addView(quickDockGap());
                addGridPill(row3, L10n.tr("删除"), false, () -> actions.key(46), false);
                row3.addView(quickDockGap());
                addGridPill(row3, L10n.tr("回车"), false, () -> actions.key(13), false);
                row3.addView(quickDockGap());
                addGridPill(row3, "Esc", false, () -> actions.key(27), false);
                View rowGap2 = new View(getContext());
                quickDock.addView(rowGap2, new LinearLayout.LayoutParams(1, ui.dp(5)));
                quickDock.addView(row3, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, -2));
            }

            if (mouseBar != null && mouseVisible && (gameSession == null || !gameSession.isViewOnly())) {
                View sep = new View(getContext());
                sep.setBackgroundColor(0x180F172A);
                LinearLayout.LayoutParams sepLp = new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, Math.max(1, ui.dp(0.75f)));
                sepLp.topMargin = ui.dp(6);
                quickDock.addView(sep, sepLp);
                if (mouseBar.getParent() instanceof ViewGroup) {
                    ((ViewGroup) mouseBar.getParent()).removeView(mouseBar);
                }
                mouseBar.setDocked(true);
                mouseBar.setVisibility(VISIBLE);
                quickDock.addView(mouseBar, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, ui.dp(40)));
            }
        }
        android.util.DisplayMetrics dm = getResources().getDisplayMetrics();
        int fallbackW = Math.max(ui.dp(320), Math.min(dm.widthPixels, dm.heightPixels));
        int availW = getWidth() > ui.dp(240) ? getWidth() : fallbackW;
        int maxDockW = Math.max(ui.dp(280), Math.min(availW - ui.dp(16), ui.dp(420)));
        quickDock.setScaleX(1f);
        quickDock.setScaleY(1f);
        LayoutParams lp = new LayoutParams(quickDockCollapsed ? -2 : maxDockW, -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        lp.setMargins(ui.dp(8), 0, ui.dp(8), ui.dp(10));
        quickDock.setVisibility(keyboard != null && keyboard.isOpen() ? GONE : VISIBLE);
        addView(quickDock, lp);
    }

    private int quickDockTravelX() {
        return Math.max(0, getWidth() - getPaddingLeft() - getPaddingRight() - quickDock.getWidth() - ui.dp(8) * 2);
    }

    private int quickDockTravelY() {
        return Math.max(0, getHeight() - getPaddingTop() - getPaddingBottom() - quickDock.getHeight() - ui.dp(20));
    }

    private void positionQuickDock() {
        float left = getPaddingLeft() + ui.dp(8) + quickDockX * quickDockTravelX();
        float top = getPaddingTop() + ui.dp(10) + quickDockY * quickDockTravelY();
        quickDock.setTranslationX(left - quickDock.getLeft());
        quickDock.setTranslationY(top - quickDock.getTop());
    }

    void refreshQuickDock() {
        installQuickDock();
    }

    private void cycleOrientation() {
        actions.setOrientationMode(RemoteOrientation.next(actions.orientationMode()));
        installQuickDock();
        if (menu != null && menuPage.equals("controls")) openMenu("controls");
    }

    /** Shows or hides the orientation control after split-screen, fold or picture-in-picture changes. */
    void refreshOrientationControl() {
        if (orientationAvailable == actions.orientationAvailable()) return;
        installQuickDock();
        if (menu != null && menuPage.equals("controls")) openMenu("controls");
    }

    private View quickDockGap() {
        return new View(getContext()) {{
            setLayoutParams(new LinearLayout.LayoutParams(ui.dp(4), 1));
        }};
    }

    private TextView addGridPill(LinearLayout row, String label, boolean active, Runnable onClick, boolean danger) {
        TextView btn = quickDockPill(label, active, onClick);
        btn.setPadding(ui.dp(2), 0, ui.dp(2), 0);
        btn.setTextSize(11.5f);
        if (danger) {
            btn.setTextColor(0xFFDC2626);
            android.graphics.drawable.GradientDrawable discBg = ui.background(0xFFFEF2F2, 15);
            discBg.setStroke(Math.max(1, ui.dp(0.5f)), 0xFFFECACA);
            btn.setBackground(discBg);
        }
        row.addView(btn, new LinearLayout.LayoutParams(0, ui.dp(30), 1f));
        return btn;
    }

    private TextView quickDockPill(String label, boolean active, Runnable onClick) {
        TextView btn = ui.text(label, 12, false);
        btn.setTypeface(android.graphics.Typeface.create("sans-serif-medium", android.graphics.Typeface.NORMAL));
        btn.setLetterSpacing(0.02f);
        btn.setGravity(Gravity.CENTER);
        btn.setSingleLine(true);
        btn.setPadding(ui.dp(11), 0, ui.dp(11), 0);
        btn.setTextColor(active ? Color.WHITE : 0xFF1E293B);
        android.graphics.drawable.GradientDrawable bg = ui.background(active ? MobileUi.BLUE : MobileUi.SURFACE_SUBTLE, 15);
        bg.setStroke(Math.max(1, ui.dp(0.5f)), active ? MobileUi.BLUE : MobileUi.LINE);
        btn.setBackground(bg);
        btn.setLayoutParams(new LinearLayout.LayoutParams(-2, ui.dp(32)));
        btn.setClickable(true);
        btn.setFocusable(true);
        ui.attachSpringTouch(btn);
        btn.setOnClickListener(v -> onClick.run());
        return btn;
    }
    void setRelative(boolean value){relative=value;if(menu!=null&&menuPage.equals("controls"))openMenu("controls");}
    void setHostPlatform(String platform){
        hostPlatform = (platform == null || platform.isEmpty()) ? "macos" : platform;
        keyboard.setPlatform(platform);
        boolean visible="windows".equals(platform);
        if(secureAttentionVisible==visible)return;
        secureAttentionVisible=visible;
        if(menu!=null&&menuPage.equals("controls"))openMenu("controls");
    }
    private NativeSession gameSession;
    // What the controls currently show. Compared in phoneChanged(), which runs far more often than these change.
    private boolean phoneAvailable, phoneEnabled, phoneOn, phoneUsable;
    private String phoneFailure = "";
    private RemoteAppsPanel phoneApps;
    void phoneChanged() {
        if (gameSession == null) return;
        PhoneSession phone = gameSession.phone;
        boolean dock = phoneUsable != phone.usable(), touch = phoneOn != phone.on();
        boolean menuRow = phoneAvailable != phone.available() || phoneEnabled != phone.enabled()
                || !phoneFailure.equals(phone.failure());
        phoneAvailable = phone.available();
        phoneEnabled = phone.enabled();
        phoneOn = phone.on();
        phoneUsable = phone.usable();
        phoneFailure = phone.failure();
        if (!phoneUsable) closePhoneApps();
        if (dock) installQuickDock();
        if (touch) {
            refreshTouchCapability();
            renderResolutions();
        } else if (menuRow && menu != null && menuPage.equals("controls")) openMenu("controls");
    }
    private void openPhoneApps() {
        closePhoneApps();
        closeMenu();
        closeKeyboard();
        cancelMouseInput();
        phoneApps = new RemoteAppsPanel(ui, gameSession.phone.apps);
        phoneApps.show(getContext());
    }
    void closePhoneApps() {
        if (phoneApps != null) phoneApps.dismiss();
        phoneApps = null;
    }
    boolean keyboardShown() { return keyboard.isOpen(); }
    private void addPhoneScreenSwitch(LinearLayout body) {
        Switch toggle = new Switch(getContext());
        toggle.setText(L10n.tr("手机屏"));
        toggle.setTextColor(INK);
        toggle.setChecked(phoneEnabled);
        toggle.setMinHeight(ui.dp(48));
        toggle.setOnCheckedChangeListener((button, checked) -> {
            if (checked != gameSession.phone.enabled()) gameSession.phone.toggle();
        });
        body.addView(toggle, new LinearLayout.LayoutParams(-1, -2));
        if (!phoneFailure.isEmpty()) {
            TextView failure = ui.text(PhoneMessages.error(phoneFailure), 12, false);
            failure.setTextColor(RED);
            failure.setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);
            body.addView(failure);
        }
        ui.gap(body, 6);
    }
    private void addDisplayMergeSwitch(LinearLayout body) {
        Switch toggle = new Switch(getContext());
        toggle.setText(L10n.tr("合并多屏"));
        toggle.setTextColor(INK);
        toggle.setChecked(gameSession.displayMergeEnabled());
        toggle.setMinHeight(ui.dp(48));
        toggle.setOnCheckedChangeListener((button, checked) -> {
            if (gameSession != null) gameSession.setDisplayMerge(checked);
        });
        body.addView(toggle, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(body, 6);
    }
    private RemoteVideoView gameVideo;
    private GamePadView gamePad;
    private boolean gameActive;
    private long lastKeyboardCloseMs;
    private SharedPreferences inputDefaults;

    private TextView copyButton;
    private long copyRequestedAt = -1;
    private final Runnable hideCopyButton = () -> { if (gameVideo != null) gameVideo.clearTextSelection(); };

    void attachTextSelection(RemoteVideoView video) {
        gameVideo = video;
        video.textSelectionChanged = this::showCopyButton;
    }
    /** Offers to copy right where the text was selected on the remote desktop. */
    private void showCopyButton(boolean visible) {
        removeCallbacks(hideCopyButton);
        if (!visible || menu != null || gameActive || pictureInPicture) {
            if (copyButton != null) copyButton.setVisibility(GONE);
            return;
        }
        if (copyButton == null) {
            copyButton = quickDockPill(L10n.tr("复制"), true, () -> {
                gameVideo.clearTextSelection();
                copyRequestedAt = android.os.SystemClock.elapsedRealtime();
                actions.shortcut('C');
            });
            copyButton.setTextSize(15);
            copyButton.setPadding(ui.dp(22), 0, ui.dp(22), 0);
            copyButton.setBackground(ui.background(MobileUi.BLUE, 22));
            copyButton.setElevation(ui.dp(12));
            addView(copyButton, new LayoutParams(-2, ui.dp(44)));
        }
        copyButton.setVisibility(VISIBLE);
        copyButton.bringToFront();
        positionCopyButton();
        postDelayed(hideCopyButton, 8000);
    }
    private void positionCopyButton() {
        if (copyButton == null || copyButton.getVisibility() != VISIBLE || copyButton.getWidth() == 0) return;
        int[] video = new int[2], own = new int[2];
        gameVideo.getLocationInWindow(video);
        getLocationInWindow(own);
        float[] point = gameVideo.textSelectionPoint();
        float x = point[0] + video[0] - own[0], y = point[1] + video[1] - own[1];
        int gap = ui.dp(28), margin = ui.dp(8);
        int bottom = keyboard.isOpen() ? keyboard.getTop() : getHeight();
        // Above the finger, or below it at the top of the screen.
        float top = y - gap - copyButton.getHeight();
        if (top < margin) top = y + gap;
        copyButton.setX(bound(x - copyButton.getWidth() / 2f, margin, getWidth() - copyButton.getWidth() - margin));
        copyButton.setY(bound(top, margin, bottom - copyButton.getHeight() - margin));
    }
    /** Confirms a copy once the text is on this phone. Android 13 and later show that themselves. */
    void clipboardReceived() {
        boolean requested = copyRequestedAt >= 0 && android.os.SystemClock.elapsedRealtime() - copyRequestedAt <= 3000;
        copyRequestedAt = -1;
        if (requested && android.os.Build.VERSION.SDK_INT < 33)
            Toast.makeText(getContext(), L10n.tr("已复制到剪贴板"), Toast.LENGTH_SHORT).show();
    }

    private void autoOpenKeyboardForTextField() {
        if (keyboard.isOpen() || menu != null || gameActive) return;
        if (gameSession != null && gameSession.isViewOnly()) return;
        if (android.os.SystemClock.elapsedRealtime() - lastKeyboardCloseMs < 1500) return;
        keyboard.bringToFront();
        keyboard.open();
    }

    void attachGamePad(NativeSession session, RemoteVideoView video, SharedPreferences defaults) {
        gameSession = session;
        installQuickDock();
        attachTextSelection(video);
        inputDefaults = defaults;
        video.setOnTextFieldTap(this::autoOpenKeyboardForTextField);
        if (!session.isViewOnly() && defaults.getBoolean("gameMode", false)) setGameActive(true);
        refreshTouchCapability();
        video.setStreamFrameRate(settings.applied.frameRate);
    }
    private void toggleNativeTouch() {
        inputDefaults.edit().putBoolean("nativeTouch", !gameVideo.nativeTouchEnabled()).apply();
        refreshTouchCapability();
    }
    void refreshTouchCapability() {
        if (gameVideo == null) return;
        gameVideo.setNativeTouch(!gameSession.isViewOnly() && !gameActive && !gameSession.phone.on() && inputDefaults.getBoolean("nativeTouch", false));
        positionMouse();
        if (menu != null && menuPage.equals("controls")) openMenu("controls");
    }
    private void toggleViewOnly() {
        if (gameSession == null) return;
        boolean enable = !gameSession.isViewOnly();
        actions.releasePhysicalKeys();
        if (enable) closeMenu();
        closeKeyboard();
        cancelMouseInput();
        gameSession.setViewOnly(enable);
        installQuickDock();
        gameVideo.updateGestureExclusion();
        setGameActive(!enable && inputDefaults.getBoolean("gameMode", false));
        refreshTouchCapability();
    }
    private void toggleGame() {
        closeMenu(); closeKeyboard(); cancelMouseInput();
        setGameActive(!gameActive);
        inputDefaults.edit().putBoolean("gameMode", gameActive).apply();
        refreshTouchCapability();
    }
    private void setGameActive(boolean active) {
        gameActive = active;
        gameVideo.setGameMode(gameActive);
        if (gamePad == null) {
            gamePad = new GamePadView(getContext(), gameSession);
            addView(gamePad, 0, new LayoutParams(-1, -1));
        }
        gamePad.setVisibility(gameActive && waitingDismissed ? VISIBLE : GONE);
    }
    void attachMouseBar(FrameLayout safeArea, int controlsIndex, VirtualMouseBar bar) {
        mouseBar = bar;
        mouseBar.setDocked(true);
        drag(bar.dragHandle, bar, null);
        installQuickDock();
    }
    void cancelMouseInput(){if(gameVideo!=null)gameVideo.releaseMouse();if(mouseBar!=null)mouseBar.cancelInput(); if(gameActive)gamePad.release();}
    void setPictureInPicture(boolean value){
        pictureInPicture=value;
        if(value){cancelMouseInput();closeMenu();closeKeyboard();closePhoneApps();}
        setVisibility(value?GONE:VISIBLE);positionMouse();updateOrbIdleTimer();
    }
    private void toggleMouse(){cancelMouseInput();closeMenu();actions.virtualMouse();}
    /** The preference is owned by the activity so the settings page shares it. */
    void setVirtualMouseVisible(boolean value){
        if(mouseVisible==value)return;
        mouseVisible=value;
        installQuickDock();
        positionMouse();
    }
    private void positionMouse(){
        if(mouseBar==null)return;
        boolean visible = gameSession != null && !gameSession.isViewOnly() &&
                VirtualMousePreference.shown(mouseVisible, gameActive, pictureInPicture, !waitingDismissed);
        if (!visible) {
            if (mouseBar.getVisibility() == VISIBLE) cancelMouseInput();
            mouseBar.setVisibility(GONE);
        } else {
            mouseBar.setVisibility(VISIBLE);
        }
        if (gameVideo != null) gameVideo.positionMouseBar(null, 0, 0);
    }
    void setMuted(boolean value){muted=value;if(menu!=null&&menuPage.equals("controls"))openMenu("controls");}
    boolean acceptsTouchpadScroll() { return menu == null && waitingDismissed; }
    boolean acceptsRemappedMouseButton() {
        return acceptsTouchpadScroll() && !keyboard.isOpen() && !gameActive;
    }
    boolean menuOpen() { return menu != null; }
    void dismissPanelOnBack() {
        if (menuOpen()) closeMenu();
        else closeKeyboard();
    }
    void replaceSession(NativeSession next) {
        gameSession = next;
        refreshTouchCapability();
    }
    void showConnecting(String targetLabel, String initialStatus) {
        waitingDismissed = false;
        waiting.setTargetLabel(targetLabel);
        waiting.setConnecting(initialStatus);
        waiting.bringToFront();
        positionMouse();
    }
    void showReconnecting(String targetLabel, String title, String subtitle) {
        waitingDismissed = false;
        waiting.setTargetLabel(targetLabel);
        waiting.setReconnecting(title, subtitle);
        waiting.bringToFront();
        positionMouse();
    }
    void updateReconnectStatus(String title, String subtitle) {
        waiting.setReconnectingText(title, subtitle);
    }
    void setConnectStatus(String status) { waiting.setStatusText(status); }
    void setWaitingForFrame() { waiting.setWaitingForFrame(); }
    void onFirstFrame(View videoView) {
        if (waitingDismissed) return;
        waitingDismissed = true;
        waiting.dismissOnFirstFrame(videoView);
        if (gameActive && gamePad != null) gamePad.setVisibility(VISIBLE);
        positionMouse();
    }
    void videoSize(int width,int height){onFirstFrame(gameVideo);}
    void resetVideoStatistics(){statistics(new RemoteNetworkStatistics.Snapshot(network.report,0,0,0,Double.NaN,network.rtt,network.remoteEncoder,network.localDecoder));}
    void statistics(RemoteNetworkStatistics.Snapshot value){network=value;renderNetwork();}
    void videoSettings(RemoteVideoSettings value){
        settings=value;
        if(gameVideo!=null)gameVideo.setStreamFrameRate(value.applied.frameRate);
        renderVideoSettings();
    }
    void displayResolutions(RemoteDisplayResolutions value,int display){resolutions=value;resolutionDisplay=display;renderResolutions();}
    void privacyScreen(RemotePrivacyScreen value){privacy=value;renderPrivacy();}
    void videoBottomChanged(int bottom) {
        if (bottom == videoBottom) return;
        videoBottom = bottom;
        positionPrivacyNotice();
    }

    private void positionPrivacyNotice() {
        if (privacyNotice.getVisibility() != VISIBLE || privacyNotice.getHeight() == 0) return;
        int gap = ui.dp(12);
        int limit = keyboard.isOpen() ? keyboard.getTop() : getHeight();
        int lowestTop = limit - privacyNotice.getHeight() - gap;
        // Use the letterbox below the video when available, or overlay its lower edge.
        float y = videoBottom > 0 ? Math.min(videoBottom + gap, lowestTop) : lowestTop;
        y = aboveOverlappingControl(y, mouseBar, gap);
        y = aboveOverlappingControl(y, orb, gap);
        y = aboveOverlappingControl(y, quickDock, gap);
        privacyNotice.setY(Math.max(0, y));
    }

    private float aboveOverlappingControl(float y, View control, int gap) {
        if (control != null && control.getVisibility() == VISIBLE &&
                privacyNotice.getRight() > control.getX() && privacyNotice.getLeft() < control.getX() + control.getWidth() &&
                y + privacyNotice.getHeight() > control.getY() && y < control.getY() + control.getHeight()) {
            return control.getY() - privacyNotice.getHeight() - gap;
        }
        return y;
    }
    private void addZoomButton(LinearLayout row, int label, float factor) {
        TextView button = ui.action(getContext().getString(label), BLUE, () -> {
            if (factor == 0f) gameVideo.resetViewport();
            else gameVideo.zoomViewport(factor);
        });
        button.setTextSize(12);
        button.setMinHeight(0);
        button.setBackground(ui.background(0xFFF0F0F2, 7));
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, ui.dp(36), 1);
        if (row.getChildCount() > 0) params.leftMargin = ui.dp(4);
        row.addView(button, params);
    }

    void fileStatus(String status,boolean received){transferStatus=status;hasReceivedFile=received;renderFileStatus();}
    private void renderFileStatus(){
        if(transferLabel!=null){transferLabel.setText(transferStatus);transferLabel.setVisibility(transferStatus.isEmpty()?GONE:VISIBLE);}
        if(saveFileButton!=null)saveFileButton.setVisibility(hasReceivedFile?VISIBLE:GONE);
    }
    private void closeMenu(){if(resolutionDialog!=null){resolutionDialog.dismiss();resolutionDialog=null;}resolutionButton=resolutionFeedback=null;if(menu!=null){removeView(menu);menu=null;menuScroll=null;}if(shield!=null){removeView(shield);shield=null;}videoFeedback=transferLabel=saveFileButton=null;privacyFeedback=privacyCaption=null;privacyButton=null;privacyIcon=null;trafficCells=null;trafficRows=null;networkDetails=null;encryptionLock=encryptionOpen=null;settingRows.clear();orb.setContentDescription(L10n.tr("展开远程控制菜单"));updateOrbIdleTimer();}
    private void openMenu(String page){
        cancelMouseInput();
        closeMenu();menuPage=page;
        shield=new View(getContext()) {
            @Override public boolean dispatchTouchEvent(MotionEvent event) {
                // Let touches starting on the exposed bar reach its own buttons.
                if (event.getActionMasked() == MotionEvent.ACTION_DOWN && mouseBar != null && mouseBar.isShown()) {
                    float x = event.getX() - mouseBar.getTranslationX();
                    float y = event.getY() - mouseBar.getTranslationY();
                    if (x >= 0 && y >= 0 && x < mouseBar.getWidth() && y < mouseBar.getHeight()) return false;
                }
                return super.dispatchTouchEvent(event);
            }
        };
        shield.setOnClickListener(v->closeMenu());addView(shield,new LayoutParams(-1,-1));
        menu=makeInterceptDraggableColumn(ui.dp(54),(dx,dy)->{
            if(menu==null)return;
            if(!menuCustomPos){
                menuCustomX=menu.getX();
                menuCustomY=menu.getY();
                menuCustomPos=true;
            }
            menuCustomX=bound(menuCustomX+dx,ui.dp(8),getWidth()-menu.getWidth()-ui.dp(8));
            menuCustomY=bound(menuCustomY+dy,ui.dp(8),getHeight()-menu.getHeight()-ui.dp(8));
            positionMenu();
        },null);
        menu.setPadding(ui.dp(11),ui.dp(7),ui.dp(11),ui.dp(10));ui.card(menu,20);menu.setElevation(ui.dp(14));
        menu.setClickable(true);
        menu.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        FrameLayout menuGrip=new FrameLayout(getContext());
        View menuGripPill=new View(getContext());
        menuGripPill.setBackground(ui.background(0xFFCBD5E1,2));
        menuGrip.addView(menuGripPill,new FrameLayout.LayoutParams(ui.dp(32),ui.dp(4),Gravity.CENTER));
        menu.addView(menuGrip,new LinearLayout.LayoutParams(-1,ui.dp(10)));
        LinearLayout header=ui.row();
        if(!page.equals("controls"))header.addView(ui.iconButton("back",L10n.tr("返回控制栏"),()->openMenu("controls")),ui.size(26,28));
        TextView title=ui.text(page.equals("controls")?L10n.tr("● 已连接"):page.equals("video")?L10n.tr("画面设置"):L10n.tr("网络状态"),13,true);
        header.addView(title,new LinearLayout.LayoutParams(0,-2,1));header.addView(ui.iconButton("close",L10n.tr("关闭控制栏"),this::closeMenu),ui.size(28,28));menu.addView(header);ui.gap(menu,6);
        if(page.equals("video")){videoFeedback=ui.text("",12,false);videoFeedback.setOnClickListener(v -> actions.retryVideoSettings());videoFeedback.setPadding(0,0,0,ui.dp(9));menu.addView(videoFeedback);}
        ScrollView scroll=new ScrollView(getContext());menuScroll=scroll;menu.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));LinearLayout body=ui.column();scroll.addView(body);
        if(page.equals("network")){
            // Reserve the scrollbar's width plus a gap before right-aligned statistics.
            scroll.setScrollBarStyle(View.SCROLLBARS_OUTSIDE_INSET);body.setPadding(0,0,ui.dp(6),0);
        }
        if(page.equals("controls")){
            if (phoneAvailable) addPhoneScreenSwitch(body);
            if (gameSession != null && !gameSession.isViewOnly()) addDisplayMergeSwitch(body);
            if (!gameActive && (gameSession == null || !gameSession.isViewOnly())) {
                int primaryMod = "macos".equals(hostPlatform) ? 91 : 17;
                LinearLayout quickRow = ui.row();
                String[] qLabels = {L10n.tr("全选"), L10n.tr("局部选"), L10n.tr("复制"), L10n.tr("粘贴"), L10n.tr("输入法")};
                Runnable[] qClicks = {
                    () -> { closeMenu(); actions.chord(65, new int[]{primaryMod}); },
                    () -> {
                        boolean next = gameVideo != null && !gameVideo.selectDragMode();
                        if (gameVideo != null) gameVideo.setSelectDragMode(next);
                        closeMenu();
                        if (next) Toast.makeText(getContext(), L10n.tr("单指拖动即可局部框选"), Toast.LENGTH_SHORT).show();
                    },
                    () -> { closeMenu(); actions.chord(67, new int[]{primaryMod}); },
                    () -> { closeMenu(); actions.chord(86, new int[]{primaryMod}); },
                    () -> { closeMenu(); actions.switchRemoteIme(); }
                };
                for (int i = 0; i < qLabels.length; i++) {
                    final int idx = i;
                    TextView pill = ui.action(qLabels[i], INK, () -> qClicks[idx].run());
                    pill.setTextSize(12);
                    pill.setMinHeight(0);
                    pill.setPadding(0, 0, 0, 0);
                    boolean activeSelect = (i == 1 && gameVideo != null && gameVideo.selectDragMode());
                    android.graphics.drawable.GradientDrawable qBg = ui.background(activeSelect ? 0xFFDBEAFE : MobileUi.BLUE_SOFT, 11);
                    qBg.setStroke(Math.max(1, ui.dp(0.5f)), MobileUi.BLUE_BORDER);
                    pill.setBackground(qBg);
                    pill.setTextColor(BLUE);
                    LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ui.dp(28), 1);
                    if (i > 0) lp.leftMargin = ui.dp(4);
                    quickRow.addView(pill, lp);
                }
                body.addView(quickRow, new LinearLayout.LayoutParams(-1, -2));
                ui.gap(body, 6);
            }
            int orientation = actions.orientationMode();
            String[] labels={L10n.tr("键盘"),mouseVisible?L10n.tr("隐藏鼠标"):L10n.tr("虚拟鼠标"),relative?L10n.tr("相对鼠标"):L10n.tr("绝对鼠标"),L10n.tr("显示器"),L10n.tr("画面"),muted?L10n.tr("静音"):L10n.tr("声音"),L10n.tr("传文件"),L10n.tr("网络"),"Ctrl+Alt+Del",L10n.tr("剪贴板"),L10n.tr("隐私屏"),L10n.tr(gameActive?"退游戏":"游戏"),L10n.tr("触控"),L10n.tr("仅观看"),RemoteOrientation.label(orientation),L10n.tr(actions.remotePortrait()?"电脑横屏":"电脑竖屏"),L10n.tr("对话框"),L10n.tr("电脑桌面"),L10n.tr("再次分享"),L10n.tr("远程终端"),L10n.tr("开机自启")};
            String[] icons={"keyboard","mouse","cursor","display","sliders","audio","upload","chart","lock","clipboard","eye","gamepad","touch","monitor_eye","rotate","portrait","chat","desktop","share","terminal","key"};
            Runnable[] clicks={()->{closeMenu();toggleKeyboard();},this::toggleMouse,actions::mouse,actions::display,()->openMenu("video"),actions::mute,actions::sendFile,()->openMenu("network"),actions::secureAttention,()->{closeMenu();actions.clipboard();},actions::togglePrivacy,this::toggleGame,this::toggleNativeTouch,this::toggleViewOnly,
                    this::cycleOrientation,()->{actions.toggleRemotePortrait();if(menu!=null)openMenu("controls");},()->{closeMenu();actions.sessionChat();},()->{closeMenu();actions.showRemoteDesktop();},()->{closeMenu();actions.reshareLastFile();},()->{closeMenu();actions.remoteTerminal();},()->{closeMenu();actions.bootSettings();}};
            menuColumns=4;
            java.util.List<Integer> visibleControls=new java.util.ArrayList<>();
            int[] primaryOrder = {0, 1, 2, 4, 5, 10, 6, 14};
            int[] extraOrder = {17, 20, 16, 19, 18, 9, 3, 15, 7, 13, 11, 12, 8};
            for (int index : primaryOrder) {
                if (gameSession != null && gameSession.isViewOnly() &&
                        index != 4 && index != 5 && index != 14) continue;
                if (index == 14 && !orientationAvailable) continue;
                if (index == 2 && gameVideo != null && gameVideo.nativeTouchEnabled()) continue;
                if (gameActive && index <= 2) continue;
                if (index == 10 && !privacy.desktopAvailable) continue;
                visibleControls.add(index);
            }
            for (int index : extraOrder) {
                if (index == 13 && gameSession == null) continue;
                if (gameSession != null && gameSession.isViewOnly() &&
                        index != 3 && index != 7 && index != 13) continue;
                if (index == 15 && phoneOn) continue;
                if (index == 12 && (gameActive || phoneOn || gameSession == null || !gameSession.supportsNativeTouch())) continue;
                if (index == 8 && !secureAttentionVisible) continue;
                visibleControls.add(index);
            }
            int controlCount=visibleControls.size();
            for(int row=0;row<(controlCount+menuColumns-1)/menuColumns;row++){LinearLayout line=ui.row();for(int col=0;col<menuColumns;col++){int position=row*menuColumns+col;if(position>=controlCount){View spacer=new View(getContext());LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,ui.dp(44),1);if(col>0)p.leftMargin=ui.dp(5);line.addView(spacer,p);continue;}int index=visibleControls.get(position);
                    boolean tileActive = (index == 12 && gameVideo.nativeTouchEnabled()) || (index == 13 && gameSession.isViewOnly())
                            || (index == 14 && orientation != RemoteOrientation.AUTO);
                    LinearLayout control=ui.column();control.setGravity(Gravity.CENTER);
                    android.graphics.drawable.GradientDrawable tileBg=ui.background(tileActive?MobileUi.BLUE_SOFT:MobileUi.SURFACE_SUBTLE,12);
                    tileBg.setStroke(Math.max(1,ui.dp(0.5f)),tileActive?MobileUi.BLUE_BORDER:MobileUi.LINE);
                    control.setBackground(tileBg);
                    MobileUi.Icon icon=ui.icon(icons[index],tileActive?BLUE:INK);control.addView(icon,ui.size(16,16));ui.gap(control,2);TextView caption=ui.text(labels[index],9,tileActive);caption.setTextColor(tileActive?BLUE:INK);caption.setMaxLines(1);caption.setAutoSizeTextTypeUniformWithConfiguration(7,9,1,android.util.TypedValue.COMPLEX_UNIT_SP);caption.setGravity(Gravity.CENTER);control.addView(caption);control.setContentDescription(labels[index]);control.setClickable(true);control.setFocusable(true);ui.attachSpringTouch(control);control.setOnClickListener(v->clicks[index].run());
                    if (tileActive) {
                        control.setSelected(true);
                    }
                    if(index==14)control.setContentDescription(L10n.tr("屏幕方向")+": "+labels[index]);
                    if(index==10){privacyButton=control;privacyIcon=icon;privacyCaption=caption;}
                    LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,ui.dp(44),1);if(col>0)p.leftMargin=ui.dp(5);line.addView(control,p);
                }body.addView(line);if((row+1)*menuColumns<controlCount)ui.gap(body,5);}
            privacyFeedback=ui.text("",10,false);privacyFeedback.setTextColor(SECONDARY);privacyFeedback.setPadding(0,ui.dp(4),0,0);privacyFeedback.setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);body.addView(privacyFeedback);renderPrivacy();
            transferLabel=ui.text(transferStatus,10,false);transferLabel.setTextColor(SECONDARY);transferLabel.setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);body.addView(transferLabel);
            saveFileButton=ui.action(L10n.tr("保存收到的文件"),BLUE,actions::saveFile);body.addView(saveFileButton);renderFileStatus();
        }else if(page.equals("network")){
            networkPage(body);
        }else{
            if (gameVideo != null) {
                TextView zoomTitle = ui.text(getContext().getString(R.string.local_view_zoom), 12, false);
                zoomTitle.setTextColor(SECONDARY);
                body.addView(zoomTitle);
                ui.gap(body, 5);
                LinearLayout zoom = ui.row();
                addZoomButton(zoom, R.string.local_view_zoom_out, 0.8f);
                addZoomButton(zoom, R.string.local_view_zoom_fit, 0f);
                addZoomButton(zoom, R.string.local_view_zoom_in, 1.25f);
                body.addView(zoom);
                ui.gap(body, 12);
            }
            TextView resolutionTitle=ui.text(L10n.tr("被控端分辨率"),12,false);resolutionTitle.setTextColor(SECONDARY);body.addView(resolutionTitle);ui.gap(body,5);
            resolutionButton=ui.action("",INK,this::chooseResolution);resolutionButton.setTextSize(13);resolutionButton.setBackground(ui.background(0xFFF0F0F2,7));body.addView(resolutionButton,ui.size(-1,34));
            resolutionFeedback=ui.text("",12,false);resolutionFeedback.setTextColor(SECONDARY);resolutionFeedback.setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);body.addView(resolutionFeedback);ui.gap(body,12);renderResolutions();
            settingRows.add(new SettingRow(body,0,L10n.tr("画面质量"),new String[]{L10n.tr("低"),L10n.tr("中"),L10n.tr("高")},new int[]{0,1,2}));ui.gap(body,12);
            settingRows.add(new SettingRow(body,1,L10n.tr("画面采集帧率"),new String[]{"30 fps","60 fps","120 fps","144 fps"},new int[]{30,60,120,144}));ui.gap(body,12);
            settingRows.add(new SettingRow(body,2,L10n.tr("画面偏好"),RemoteVideoSettings.preferences(),new int[]{0,1,2}));renderVideoSettings();
        }
        ui.gap(menu,6);
        LinearLayout bottomRow = ui.row();
        TextView disconnect=ui.action(L10n.tr("断开连接"),Color.WHITE,()->{closeMenu();closeKeyboard();actions.disconnect();});
        disconnect.setMinHeight(ui.dp(34));disconnect.setTextSize(13);disconnect.setBackground(ui.background(RED,12));
        bottomRow.addView(disconnect, new LinearLayout.LayoutParams(0, ui.dp(34), 2));
        menu.addView(bottomRow, new LinearLayout.LayoutParams(-1, -2));
        addView(menu,new LayoutParams(panelWidth(getWidth()),panelHeight(getHeight())));
        ui.animateCardIn(menu);
        orb.bringToFront();orb.setContentDescription(L10n.tr("收起远程控制菜单"));
        updateOrbIdleTimer();
    }
    private void renderPrivacy(){
        boolean showPrivacy = privacy.desktopAvailable && (gameSession == null || !gameSession.isViewOnly());
        if (menu != null && menuPage.equals("controls") && (privacyButton != null) != showPrivacy) {
            openMenu("controls");return;
        }
        long now=android.os.SystemClock.elapsedRealtime();privacy.tick(now);
        String warning = privacy.sessionWarning(now);
        // Acknowledging a warning hides it until the privacy state changes.
        if (!android.text.TextUtils.equals(privacyNoticeText.getText(), warning)) {
            privacyNotice.setVisibility(warning.isEmpty() ? GONE : VISIBLE);
            privacyNoticeText.setText(warning);
        }
        if (privacyFeedback != null) {
            String feedback = privacy.feedback(now);
            if (!android.text.TextUtils.equals(privacyFeedback.getText(), feedback)) privacyFeedback.setText(feedback);
            privacyFeedback.setVisibility(feedback.isEmpty() ? GONE : VISIBLE);
        }
        if(privacyButton==null)return;
        boolean enabled=privacy.enabled(now);String action=privacy.active()?L10n.tr("关闭隐私屏"):L10n.tr("开启隐私屏");
        privacyIcon.setName(enabled?"eye_off":"eye");
        privacyCaption.setText(privacy.buttonTitle(now));
        privacyButton.setSelected(enabled);
        privacyButton.setContentDescription(action+"，"+privacy.status(now));
        privacyButton.setEnabled(privacy.canToggle(now));privacyButton.setAlpha(privacyButton.isEnabled()?1f:.45f);
    }
    private final class SettingRow {
        final int field;final int[] values;final SegmentedControl group;
        SettingRow(LinearLayout body,int field,String title,String[] labels,int[] values){
            this.field=field;this.values=values;
            TextView label=ui.text(title,12,false);label.setTextColor(SECONDARY);body.addView(label);ui.gap(body,5);
            group=new SegmentedControl(ui,labels,selectionIndex(),settings.supported,index->actions.videoSettings(field,values[index]));
            group.setPadding(ui.dp(2),ui.dp(2),ui.dp(2),ui.dp(2));body.addView(group);
            for(int i=0;i<labels.length;i++){
                TextView button=(TextView)group.getChildAt(i);button.setTextSize(12);button.setMinHeight(ui.dp(28));button.setSingleLine();button.setAutoSizeTextTypeUniformWithConfiguration(9,12,1,android.util.TypedValue.COMPLEX_UNIT_SP);button.setContentDescription(title+"，"+labels[i]);
                button.setLayoutParams(new LinearLayout.LayoutParams(0,ui.dp(28),1));
            }
        }
        int selectionIndex(){
            if (!settings.pending && settings.appliedRequestId < 0) return -1;
            int selected=field==0?settings.selection.quality:field==1?settings.selection.frameRate:settings.selection.preference;
            for(int i=0;i<values.length;i++)if(values[i]==selected)return i;return 0;
        }
        void render(){
            group.setSelection(selectionIndex());group.setOptionsEnabled(settings.supported);
            if(field==1) for(int i=0;i<values.length;i++)
                group.getChildAt(i).setVisibility(values[i]<=60||settings.highFrameRate?VISIBLE:GONE);
        }
    }
    private void renderResolutions(){
        if(resolutionButton==null)return;
        RemoteDisplayResolutions.Display display=resolutions.display(resolutionDisplay);
        boolean enabled=!phoneOn && (gameSession == null || !gameSession.isViewOnly()) && display!=null&&!display.modes.isEmpty()&&!resolutions.pending;
        resolutionButton.setText(display==null?L10n.tr("设备不支持"):display.current.label()+" ▾");
        resolutionButton.setEnabled(enabled);resolutionButton.setAlpha(enabled?1f:.45f);
        String feedback=resolutions.feedback();resolutionFeedback.setText(feedback);resolutionFeedback.setVisibility(feedback.isEmpty()?GONE:VISIBLE);
    }
    private void chooseResolution(){
        RemoteDisplayResolutions.Display display=resolutions.display(resolutionDisplay);
        if(display==null||resolutions.pending||display.modes.isEmpty())return;
        String[] labels=new String[display.modes.size()];int selected=-1;
        for(int i=0;i<labels.length;i++){labels[i]=display.modes.get(i).label();if(display.current.same(display.modes.get(i)))selected=i;}
        resolutionDialog=ui.showChoiceCard(getContext(),"display",L10n.tr("被控端分辨率"),
            display.current.label(),labels,selected,null,index->{
                resolutionDialog=null;
                RemoteDisplayResolutions.Display current=resolutions.display(resolutionDisplay);
                if(current!=null&&current.id==display.id&&current.key.equals(display.key))actions.displayResolution(display.modes.get(index));
            });
    }
    private void renderVideoSettings(){
        if (videoFeedback != null) {
            String feedback = settings.feedback();
            videoFeedback.setText(feedback);
            videoFeedback.setEnabled(settings.failed);
            videoFeedback.setTextColor(settings.failed ? BLUE : SECONDARY);
            videoFeedback.setVisibility(feedback.isEmpty() ? GONE : VISIBLE);
        }
        for(SettingRow row:settingRows)row.render();
    }
    private void networkPage(LinearLayout body){
        endpointsExpanded = false;
        trafficCells=new TextView[4][3];trafficRows=new LinearLayout[4];String[] names={L10n.tr("视频"),L10n.tr("音频"),L10n.tr("数据"),L10n.tr("合计")};
        LinearLayout heading=trafficRow(body,"",new TextView[3],false);((TextView)heading.getChildAt(1)).setText(L10n.tr("接收"));((TextView)heading.getChildAt(2)).setText(L10n.tr("发送"));((TextView)heading.getChildAt(3)).setText(L10n.tr("丢包率"));
        for(int i=0;i<heading.getChildCount();i++)((TextView)heading.getChildAt(i)).setTextColor(SECONDARY);
        for(int i=0;i<4;i++)trafficRows[i]=trafficRow(body,names[i],trafficCells[i],i==3);
        ui.gap(body,10);ui.divider(body);ui.gap(body,10);
        String[] titles={L10n.tr("帧率"),L10n.tr("分辨率"),L10n.tr("画面延时"),L10n.tr("连接延时（RTT）"),L10n.tr("连接方式"),L10n.tr("本端地址"),L10n.tr("对端地址"),L10n.tr("媒体加密"),L10n.tr("被控端编码器"),L10n.tr("控制端解码器")};networkDetails=new TextView[titles.length];
        for(int i=0;i<titles.length;i++){LinearLayout row=ui.row();
            boolean longValue=i>=LOCAL_ENDPOINT && i!=ENCRYPTION;
            TextView title=ui.text(titles[i],12,false);title.setTextColor(SECONDARY);row.addView(title,longValue?new LinearLayout.LayoutParams(-2,-2):new LinearLayout.LayoutParams(0,-2,1));
            if(i==ENCRYPTION){encryptionLock=ui.icon("lock",GREEN);encryptionOpen=ui.icon("unlock",SECONDARY);for(View icon:new View[]{encryptionLock,encryptionOpen}){LinearLayout.LayoutParams p=ui.size(14,14);p.rightMargin=ui.dp(4);row.addView(icon,p);}}
            TextView value=ui.text("—",12,false);value.setFontFeatureSettings("tnum");
            if(longValue){value.setGravity(Gravity.END);value.setSingleLine();value.setEllipsize(android.text.TextUtils.TruncateAt.MARQUEE);value.setMarqueeRepeatLimit(-1);value.setSelected(true);LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,-2,1);p.leftMargin=ui.dp(8);row.addView(value,p);}else row.addView(value);
            if(i==CONNECTION_MODE) {
                row.setOnClickListener(v -> { endpointsExpanded=!endpointsExpanded; renderNetwork(); });
            }
            networkDetails[i]=value;
            LinearLayout.LayoutParams layout=new LinearLayout.LayoutParams(-1,-2);
            if(i>0)layout.topMargin=ui.dp(7);
            body.addView(row,layout);
        }
        renderNetwork();
    }
    private LinearLayout trafficRow(LinearLayout body,String title,TextView[] cells,boolean total){
        LinearLayout row=ui.row();row.setPadding(ui.dp(4),ui.dp(5),ui.dp(4),ui.dp(5));body.addView(row);if(total)row.setBackground(ui.background(0x122E7ADB,5));
        TextView label=ui.text(title,11,total);row.addView(label,ui.size(28,-2));
        for(int i=0;i<3;i++){TextView cell=ui.text("—",11,total);cell.setGravity(Gravity.END);cell.setSingleLine();cell.setFontFeatureSettings("tnum");cell.setAutoSizeTextTypeUniformWithConfiguration(8,11,1,android.util.TypedValue.COMPLEX_UNIT_SP);
            LinearLayout.LayoutParams p=i==2?ui.size(46,16):new LinearLayout.LayoutParams(0,ui.dp(16),1);p.leftMargin=ui.dp(4);row.addView(cell,p);cells[i]=cell;}
        return row;
    }
    private void renderNetwork(){
        if(trafficCells==null)return;
        String[] names={L10n.tr("视频"),L10n.tr("音频"),L10n.tr("数据"),L10n.tr("合计")};
        for(int i=0;i<4;i++){
            RemoteNetworkStatistics.Traffic traffic=network.report==null?null:network.report.traffic[i];
            String in=RemoteNetworkStatistics.bitrate(traffic==null?-1:traffic.inbound),out=RemoteNetworkStatistics.bitrate(traffic==null?-1:traffic.outbound),loss=RemoteNetworkStatistics.loss(traffic==null?Double.NaN:traffic.loss);
            trafficCells[i][0].setText(in);trafficCells[i][1].setText(out);trafficCells[i][2].setText(loss);trafficRows[i].setContentDescription(L10n.format("{0}，接收 {1}，发送 {2}，丢包率 {3}",names[i],in,out,loss));
        }
        boolean direct=network.report!=null && network.report.mode==0
                && !network.report.localEndpoint.isEmpty() && !network.report.remoteEndpoint.isEmpty();
        if(!direct) endpointsExpanded=false;
        View modeRow=(View)networkDetails[CONNECTION_MODE].getParent();
        modeRow.setClickable(direct);
        modeRow.setFocusable(direct);
        String mode=network.mode();
        if(direct) mode+=endpointsExpanded?"  ▾":"  ▸";
        String[] values={network.fps+" FPS",network.resolution(),RemoteNetworkStatistics.latency(network.latency),
                RemoteNetworkStatistics.latency(network.rtt),mode,direct?network.report.localEndpoint:"",
                direct?network.report.remoteEndpoint:"",network.report==null?"—":network.report.srtp?L10n.tr("SRTP 已启用"):L10n.tr("未启用"),
                network.remoteEncoder.isEmpty()?"—":network.remoteEncoder,network.localDecoder.isEmpty()?"—":network.localDecoder};
        for(int i=LOCAL_ENDPOINT;i<=REMOTE_ENDPOINT;i++)
            ((View)networkDetails[i].getParent()).setVisibility(endpointsExpanded?VISIBLE:GONE);
        // Reassigning identical text every statistics tick restarts the marquee.
        for(int i=0;i<values.length;i++)if(!android.text.TextUtils.equals(networkDetails[i].getText(),values[i]))networkDetails[i].setText(values[i]);
        networkDetails[CONNECTION_MODE].setTextColor(direct?BLUE:INK);
        networkDetails[ENCRYPTION].setTextColor(network.report!=null&&network.report.srtp?GREEN:SECONDARY);
        encryptionLock.setVisibility(network.report!=null&&network.report.srtp?VISIBLE:GONE);encryptionOpen.setVisibility(network.report!=null&&!network.report.srtp?VISIBLE:GONE);
    }
    private int controlColumns(){return 4;}
    private int panelWidth(int width){return Math.max(1,Math.min(width-ui.dp(16),ui.dp(276)));}
    private int panelHeight(int height){
        // First measure every row at its natural height, then cap only to the
        // safe viewport. The weighted ScrollView takes any remaining space.
        LinearLayout.LayoutParams scrollParams=(LinearLayout.LayoutParams)menuScroll.getLayoutParams();
        scrollParams.height=LayoutParams.WRAP_CONTENT;scrollParams.weight=0;
        menu.measure(MeasureSpec.makeMeasureSpec(panelWidth(getMeasuredWidth()),MeasureSpec.EXACTLY),
                     MeasureSpec.makeMeasureSpec(0,MeasureSpec.UNSPECIFIED));
        int contentHeight=menu.getMeasuredHeight();
        scrollParams.height=0;scrollParams.weight=1;
        menu.forceLayout();menuScroll.forceLayout();
        return Math.min(contentHeight,Math.max(1,height-ui.dp(16)));
    }
    private void positionMenu(){
        if(menu==null)return;
        float x=menuCustomPos?menuCustomX:(orbDockedLeft?orb.getRight()+ui.dp(12):orb.getLeft()-ui.dp(12)-menu.getWidth());
        float y=menuCustomPos?menuCustomY:orb.getY();
        menu.setX(bound(x,ui.dp(8),getWidth()-menu.getWidth()-ui.dp(8)));
        menu.setY(bound(y,ui.dp(8),getHeight()-menu.getHeight()-ui.dp(8)));
    }
    private void layoutOrb() {
        int width = orb.getMeasuredWidth(), height = orb.getMeasuredHeight();
        int maxX = Math.max(0, getWidth() - width);
        int left = orbDragging ? Math.round(bound(orbDragX, 0, maxX)) : (orbDockedLeft ? 0 : maxX);
        int top = Math.round(bound(orbY, ui.dp(8), getHeight() - height - ui.dp(8)));
        orb.layout(left, top, left + width, top + height);
    }
    private void setOrbIdle(boolean idle) {
        if (orbIdle == idle) return;
        orbIdle = idle;
        float halfWidth = orb.getWidth() / 2f;
        orbFace.animate().translationX(idle ? (orbDockedLeft ? -halfWidth : halfWidth) : 0)
                .alpha(idle ? 0.5f : 1f).setDuration(160)
                .setInterpolator(new android.view.animation.DecelerateInterpolator()).start();
    }
    private void updateOrbIdleTimer() {
        removeCallbacks(hideIdleOrb);
        if (isAttachedToWindow() && hasWindowFocus() && !pictureInPicture &&
                menu == null && !orbPressed && !orbHovered) {
            if (!orbIdle) postDelayed(hideIdleOrb, 3000);
        } else {
            setOrbIdle(false);
        }
    }
    private void finishOrbTouch() {
        if (orbDragging) {
            orbDockedLeft = orb.getLeft() + orb.getWidth() / 2f < getWidth() / 2f;
            orbDragging = false;
            menuCustomPos = false;
            layoutOrb();
            positionPrivacyNotice();
        }
        orbPressed = false;
        updateOrbIdleTimer();
    }
    boolean closeKeyboard(){
        boolean closed = keyboard.close();
        if (closed) lastKeyboardCloseMs = android.os.SystemClock.elapsedRealtime();
        return closed;
    }
    void resetKeyboardContext(){keyboard.resetContext();}
    void openSystemKeyboard(){
        if(keyboard.isOpen()||gameActive||!menuPage.isEmpty())return;
        if(android.os.SystemClock.elapsedRealtime()-lastKeyboardCloseMs<220)return;
        keyboard.bringToFront();
        keyboard.open();
    }
    void keyboardInsets(int height,boolean visible,int navigation){keyboard.updateInsets(height,visible,navigation);}
    private void toggleKeyboard(){keyboard.bringToFront();keyboard.toggle();}
    @android.annotation.SuppressLint("ClickableViewAccessibility") // Tap dispatches performClick; dragging is an additional action.
    private void drag(View handle,View target,Runnable tap){
        if (tap != null) handle.setOnClickListener(v -> tap.run());
        final int orbDragThreshold = Math.max(ui.dp(10), ViewConfiguration.get(getContext()).getScaledTouchSlop());
        handle.setOnTouchListener(new View.OnTouchListener() {
            float startX, startY, originX, originY;
            final boolean movesQuickDock = target == quickDock;
            boolean moved;
            int pointer = -1;

            private void updateDrag(MotionEvent event, int index) {
                // Indexed raw coordinates require API 29. Both handles use translation only.
                float rawX = event.getRawX() + (event.getX(index) - event.getX());
                float rawY = event.getRawY() + (event.getY(index) - event.getY());
                float dx = rawX - startX, dy = rawY - startY;
                double distance = Math.hypot(dx, dy);
                if (target == orb) {
                    if (!orbPressed || (!moved && distance < orbDragThreshold)) return;
                    orbDragging = true;
                    orbDragX = originX + dx;
                    orbY = bound(originY + dy, ui.dp(8), getHeight() - orb.getHeight() - ui.dp(8));
                    if (menu != null) closeMenu();
                    layoutOrb();
                } else if (movesQuickDock) {
                    if (!moved && distance < orbDragThreshold) return;
                    int width = quickDockTravelX(), height = quickDockTravelY();
                    if (width > 0) quickDockX = bound(originX + dx / width, 0f, 1f);
                    if (height > 0) quickDockY = bound(originY + dy / height, 0f, 1f);
                    positionQuickDock();
                } else {
                    if (!moved && distance <= ui.dp(4)) return;
                    gameVideo.dragMouseGrip(dx, dy);
                    startX = rawX; startY = rawY;
                }
                moved = true;
                positionPrivacyNotice();
            }

            @Override public boolean onTouch(View v, MotionEvent event) {
                switch (event.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        if (v.getParent() != null) {
                            v.getParent().requestDisallowInterceptTouchEvent(true);
                        }
                        if (movesQuickDock) {
                            originX = quickDockX;
                            originY = quickDockY;
                        }
                        if (target == orb) {
                            cancelMouseInput();
                            orbPressed = true;
                            updateOrbIdleTimer();
                            originX = orb.getLeft(); originY = orb.getTop();
                        }
                        pointer = event.getPointerId(0);
                        startX = event.getRawX(); startY = event.getRawY();
                        moved = false;
                        break;
                    case MotionEvent.ACTION_MOVE:
                        int index = event.findPointerIndex(pointer);
                        if (index >= 0) updateDrag(event, index);
                        break;
                    case MotionEvent.ACTION_POINTER_UP:
                    case MotionEvent.ACTION_UP:
                        if (event.getPointerId(event.getActionIndex()) == pointer) {
                            updateDrag(event, event.getActionIndex());
                            if (!moved && tap != null && (target != orb || orbPressed)) v.performClick();
                            if (target == orb) finishOrbTouch();
                            pointer = -1;
                        }
                        break;
                    case MotionEvent.ACTION_CANCEL:
                        if (target == orb) finishOrbTouch();
                        pointer = -1;
                        break;
                }
                return true;
            }
        });
    }
    void constrainPanels(){
        cancelMouseInput();
        if(menu!=null&&menuPage.equals("controls")&&menuColumns!=controlColumns())openMenu("controls");
        layoutOrb();
        if(menu!=null||keyboard.isOpen())requestLayout();
        positionMouse();
    }
    @Override protected void onMeasure(int widthSpec,int heightSpec){
        super.onMeasure(widthSpec,heightSpec);
        boolean resized=false;
        if(menu!=null){
            // Use this traversal's viewport, including rotation/inset changes, before drawing.
            ViewGroup.LayoutParams p=menu.getLayoutParams();int width=panelWidth(getMeasuredWidth()),height=panelHeight(getMeasuredHeight());
            // panelHeight performed an unconstrained measurement; always
            // measure again with the final cap, even when it did not change.
            p.width=width;p.height=height;resized=true;
        }
        if(quickDock!=null && !quickDockCollapsed && getMeasuredWidth()>ui.dp(240)){
            ViewGroup.LayoutParams qp=quickDock.getLayoutParams();
            int targetDockW=Math.max(ui.dp(280),Math.min(getMeasuredWidth()-ui.dp(16),ui.dp(420)));
            if(qp.width!=targetDockW){qp.width=targetDockW;resized=true;}
        }
        if(keyboard.isOpen()){
            LayoutParams p=(LayoutParams)keyboard.getLayoutParams();
            int height=keyboard.preferredHeight(),inset=keyboard.bottomInset();
            if(p.height!=height||p.bottomMargin!=inset){p.height=height;p.bottomMargin=inset;resized=true;}
        }
        if(resized)super.onMeasure(widthSpec,heightSpec);
    }
    @Override protected void onLayout(boolean changed,int left,int top,int right,int bottom){
        super.onLayout(changed,left,top,right,bottom);
        keyboardInsetChanged.accept(keyboard.isOpen() ? getHeight() - keyboard.getTop() : 0);
        layoutOrb();
        quickDock.setVisibility(keyboard.isOpen() || menu != null || gameActive ? INVISIBLE : VISIBLE);
        positionQuickDock();
        // New/rebuilt menus have real dimensions now; position them in the same frame.
        positionMenu();
        positionTransferPill();
        positionMouse();
        positionPrivacyNotice();
        positionCopyButton();
    }
    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (!focused) { orbHovered = false; finishOrbTouch(); }
        else updateOrbIdleTimer();
    }
    @Override protected void onAttachedToWindow(){super.onAttachedToWindow();if(android.os.Build.VERSION.SDK_INT<30)getViewTreeObserver().addOnGlobalLayoutListener(legacyKeyboardLayout);updateOrbIdleTimer();}
    @Override protected void onDetachedFromWindow(){closePhoneApps();removeCallbacks(hideIdleOrb);removeCallbacks(hideCopyButton);getViewTreeObserver().removeOnGlobalLayoutListener(legacyKeyboardLayout);cancelMouseInput();super.onDetachedFromWindow();}
    @Override protected void onSizeChanged(int width,int height,int oldWidth,int oldHeight){
        super.onSizeChanged(width,height,oldWidth,oldHeight);
        if(oldHeight>0&&height>0&&(width!=oldWidth||height!=oldHeight)){
            orbY=bound(orbY*height/(float)oldHeight,ui.dp(8),Math.max(ui.dp(8),height-orb.getHeight()-ui.dp(8)));
            orbFace.animate().cancel();
            orbIdle=false;
            orbFace.setTranslationX(0);
            orbFace.setAlpha(1f);
            updateOrbIdleTimer();
        }
        post(this::constrainPanels);
    }
    private static float bound(float value,float min,float max){return Math.max(min,Math.min(value,Math.max(min,max)));}
}

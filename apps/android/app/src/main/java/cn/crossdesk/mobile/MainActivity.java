package cn.crossdesk.mobile;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.ClipData;
import android.content.Intent;
import android.content.ClipboardManager;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.hardware.input.InputManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.text.*;
import android.text.method.PasswordTransformationMethod;
import android.view.*;
import android.view.inputmethod.InputMethodManager;
import android.widget.*;
import org.json.JSONArray;
import org.json.JSONObject;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Set;

import static cn.crossdesk.mobile.MobileUi.*;

public final class MainActivity extends Activity implements NativeSession.Listener {
    private MobileUi ui;
    private PageHost pageHost;
    private AboutPages aboutPages;
    private AppUpdateChecker appUpdates;
    private View settingsUpdateDot, aboutUpdateDot, settingsUpdateButton, aboutUpdateRow;
    private TextView aboutUpdateLabel;
    private boolean navigatingBack;
    private FrameLayout canvas, safeArea;
    private LinearLayout root;
    private EditText remote;
    private TextView status, signalBadge, identitySummary;
    private AnnouncementInbox announcementInbox;
    private AnnouncementView announcementView;
    private TextView announcementBadge;
    private View announcementRefresh;
    private String announcementServer="";
    private static final String MOUSE_BAR_FOLLOWS_POINTER = "mouseBarFollowsPointer";
    private static final String FIXED_PICTURE = "fixedPicture";
    private static final String RIGHT_CTRL_AS_WIN = "rightCtrlAsWin", ALT_CAPS_AS_ALT_TAB = "altCapsAsAltTab";
    private SharedPreferences preferences;
    private RecentConnections history;
    private final RecentConnectionPresence recentPresence=new RecentConnectionPresence();
    private LinearLayout recentGrid;
    private TextView recentCount, recentFilterButton;
    private String recentFilter, recentFilterServer;
    private int recentColumns=2;
    private final Runnable presenceTick=new Runnable(){public void run(){
        if(!recentPresence.isConnected())return;
        recentPresence.maintain(android.os.SystemClock.elapsedRealtime());
        if (AndroidScreenHostService.isRunning() && signalState == 1
                && publicAccount != null && publicAccount.isSignedIn()
                && localIdentity != null && !localIdentity.isEmpty()) {
            long nowMs = android.os.SystemClock.elapsedRealtime();
            if (nowMs - lastAndroidHostReportMs >= 35_000L) {
                lastAndroidHostReportMs = nowMs;
                String devName = (Build.MANUFACTURER + " " + Build.MODEL).trim();
                if (devName.isEmpty()) devName = "Android";
                String effHost = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_HOST : host;
                int effPort = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_PORT : port;
                String hostPwd = signaling != null ? signaling.hostPassword() : "";
                publicAccount.registerLocalHostDevice(localIdentity, effHost, effPort, devName, hostPwd, null);
            }
        }
        mainHandler.postDelayed(this,1000);
    }};
    private long lastAndroidHostReportMs = 0L;
    private RemotePreviewStore previews;
    private RemotePreviewStore.Capture previewCapture;
    private boolean previewCopying,updatingPreviewSwitch;
    private int previewAttempts;
    private Switch previewSwitch;
    private TextView clearPreviewsButton,previewCleanupError;
    private AlertDialog previewDialog;
    private final java.util.List<Runnable> previewCards=new java.util.ArrayList<>();
    private final Runnable previewChanged=this::renderPreviews;
    private NativeSession session, signaling;
    private final android.net.ConnectivityManager.NetworkCallback signalingNetwork =
        new android.net.ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(android.net.Network network) {
                runOnUiThread(() -> {
                    verifySignaling();
                    if (ready && session != null) session.requestKeyFrame();
                });
            }
        };
    private void verifySignaling() {
        NativeSession hostRetained = AndroidScreenHostService.getRetainedHostSession();
        if ((signaling == null && session == null && hostRetained == null) || !hasNetworkConsent()) return;
        boolean canResume = foreground && resumed && !isInPictureInPictureMode() &&
                getSystemService(android.net.ConnectivityManager.class).getActiveNetwork() != null;
        if (signaling != null) signaling.verifySignaling(canResume);
        if (hostRetained != null && hostRetained != signaling) hostRetained.verifySignaling(true);
        if (session != null && session != signaling) session.verifySignaling(canResume);
    }
    private void markSignalingBackgrounded() {
        if (signaling != null) signaling.markBackgrounded();
        if (session != null && session != signaling) session.markBackgrounded();
    }
    private String signalingServer="", localIdentity="", signalError="";
    private int signalState=-1;
    private boolean foreground, resumed;
    private boolean keyboardCaptureRequested;
    private boolean pictureInPictureUi;
    private boolean enteredPictureInPicture;
    private BackgroundSession backgroundSession;
    private int videoWidth,videoHeight;
    private final RemotePictureInPicture pictureInPicture=new RemotePictureInPicture();
    private RemoteVideoView video;
    private SessionControls controls;
    private Dialog passwordDialog, progressDialog, privacyDialog;
    private AlertDialog disconnectDialog;
    private AlertDialog connectionDialog;
    private String pendingConnectionMessage="";
    private AlertDialog remoteUpdateDialog;
    private AlertDialog privacyUnlockDialog;
    private AlertDialog accountModeDialog;
    private Runnable accountDialogRefresh;
    private PublicAccountManager publicAccount;
    private final Runnable accountChanged = this::accountChanged;
    private void accountChanged() {
        if (accountDialogRefresh != null) accountDialogRefresh.run();
        renderSignaling();
        if ("home".equals(page) && cloudDevicesBox != null) renderCloudDevices();
        offerClipSync();
    }
    /** Opens the page of clipboard sync, from its notification and from the share window. */
    static final String OPEN_CLIP_SYNC = "cn.crossdesk.mobile.OPEN_CLIP_SYNC";
    private ClipSyncPage clipSyncPage;
    private AlertDialog clipSyncOffer;
    private final Runnable publicHeartbeatTick = new Runnable() {
        @Override public void run() {
            boolean keepForHost = hostModeActive || AndroidScreenHostService.isRunning();
            if ((foreground || keepForHost) && publicAccount != null && isUsingOfficialPublicService() && publicAccount.isSignedIn()) {
                publicAccount.heartbeat(ok -> {
                    if (!ok) {
                        stopSignaling();
                        if ("home".equals(page)) home("");
                        else renderSignaling();
                    }
                });
                mainHandler.postDelayed(this, 240_000L);
            }
        }
    };
    private RemoteVersionCheck remoteVersionCheck;
    private String host, savedSelfHost="", connectedRemote="", hostPlatform="", remoteClipboard="", lastAutoSyncedLocalClip="", pendingPassword="", page="home";
    private int port, savedSelfPort=9099, selectedDisplay;
    private JSONArray displays=new JSONArray();
    private boolean muted,ready,rememberPassword;
    private boolean remoteServiceAvailable;
    private static final int PICK_FILE=41,SAVE_FILE=42;
    private NativeSession documentSession;
    private java.io.File receivedFile,documentToSave;
    private final Runnable documentTimeout=()->{if(documentSession!=null&&!foreground)end(L10n.tr("文件选择已超时，会话已结束"));};
    private RemoteVideoSettings videoSettings=new RemoteVideoSettings(1);
    private SharedPreferences sessionDefaults;
    private final android.os.Handler mainHandler=new android.os.Handler(android.os.Looper.getMainLooper());
    private Runnable videoSettingsTimeout;
    private RemoteDisplayResolutions displayResolutions=new RemoteDisplayResolutions();
    private Runnable displayResolutionTimeout;
    private final RemotePhysicalKeyboard physicalKeyboard = new RemotePhysicalKeyboard((code, down) -> {
        if (session != null) session.key(code, down);
    });
    private final InputManager.InputDeviceListener inputDevices = new InputManager.InputDeviceListener() {
        @Override public void onInputDeviceAdded(int id) {}
        @Override public void onInputDeviceChanged(int id) {}
        @Override public void onInputDeviceRemoved(int id) {
            physicalKeyboard.releaseDevice(id);
            if (video != null) video.inputDeviceRemoved(id);
        }
    };
    private Runnable backAction;

    @Override public void onCreate(Bundle state){
        super.onCreate(state);
        NativeSession.prewarm(this);
        getSystemService(InputManager.class).registerInputDeviceListener(inputDevices, null);
        getSystemService(android.net.ConnectivityManager.class).registerDefaultNetworkCallback(signalingNetwork);
        ui=new MobileUi(this);history=new RecentConnections(this);
        pageHost=new PageHost(this);setContentView(pageHost);
        // Session menus, editors and view-only mode can change within the
        // same window. Observe the activity tree once across reconnections.
        if (Build.VERSION.SDK_INT >= 36 && Build.VERSION.SDK_INT_FULL >= Build.VERSION_CODES_FULL.BAKLAVA_1) {
            pageHost.getViewTreeObserver().addOnGlobalLayoutListener(this::syncKeyboardCapture);
            pageHost.getViewTreeObserver().addOnGlobalFocusChangeListener((old, next) -> syncKeyboardCapture());
        }
        preferences=getSharedPreferences("settings",MODE_PRIVATE);if(!preferences.getBoolean("networkConsent",false))preferences.edit().putBoolean("networkConsent",true).apply();
        loadEncryptedServerConfig();
        publicAccount = PublicAccountManager.get(this);
        publicAccount.addOnChange(accountChanged);
        if (!publicAccount.isSignedIn()) {
            publicAccount.probeCrossAppSso();
        }
        physicalKeyboard.setRightCtrlAsWin(preferences.getBoolean(RIGHT_CTRL_AS_WIN, false));
        physicalKeyboard.setAltCapsAsAltTab(preferences.getBoolean(ALT_CAPS_AS_ALT_TAB, false));
        recentPresence.sender=ids->{if(signaling!=null&&!signaling.isClosed())signaling.presenceRequest(ids);};
        recentPresence.changed=()->{if("home".equals(page)){if(cloudDevicesBox!=null)renderCloudDevices();else renderRecentConnections();}};
        sessionDefaults = preferences;
        remoteVersionCheck=new RemoteVersionCheck(this::showRemoteUpdate);
        appUpdates=new AppUpdateChecker(applicationVersion(),this::renderAppUpdates);
        previews=RemotePreviewStore.get(this);previews.addListener(previewChanged);previews.enforceConsent();
        announcementInbox=new AnnouncementInbox(new java.io.File(getNoBackupFilesDir(),"AnnouncementReads"));
        announcementInbox.sender=(request,id)->{if(signaling!=null&&!signaling.isClosed())signaling.announcementRequest(request,id);else announcementInbox.failed(id);};
        announcementInbox.changed=this::renderAnnouncements;
        home("");
        openClipSync(getIntent());
    }
    private int dp(float value){return ui.dp(value);}
    private LinearLayout column(){return ui.column();}
    private LinearLayout row(){return ui.row();}
    private TextView text(String title,int size,boolean bold){return ui.text(title,size,bold);}
    private String serverKey(){return host+":"+port;}
    private String sessionTargetHost = "";
    private int sessionTargetPort = 0;
    private boolean sessionEphemeralPass = false;
    private LinearLayout cloudDevicesBox;
    private boolean refreshingMyDevices = false;
    private long myDevicesRefreshedUntil = 0L;
    private String effectiveSessionHost() { return (sessionTargetHost != null && !sessionTargetHost.isEmpty()) ? sessionTargetHost : host; }
    private int effectiveSessionPort() { return (sessionTargetHost != null && !sessionTargetHost.isEmpty() && sessionTargetPort > 0) ? sessionTargetPort : port; }
    private String effectiveSessionServerKey() { return effectiveSessionHost() + ":" + effectiveSessionPort(); }
    private boolean isCrossServerSession() { return sessionTargetHost != null && !sessionTargetHost.isEmpty() && (!sessionTargetHost.equals(host) || sessionTargetPort != port); }
    private String effectiveControllerIdentity() {
        if (localIdentity != null && !localIdentity.isEmpty()) return localIdentity;
        return Long.toHexString(System.currentTimeMillis() & 0xFFFFFFFL);
    }
    private void toast(String value){Toast.makeText(this,value,Toast.LENGTH_SHORT).show();}
    private void hideKeyboard(){((InputMethodManager)getSystemService(INPUT_METHOD_SERVICE)).hideSoftInputFromWindow(root.getWindowToken(),0);root.clearFocus();}
    // Legacy inset handling also includes the IME on non-session pages. The
    // decor-fitting call below is restricted to Android 11–14.
    @SuppressWarnings("deprecation")
    private void installRoot(String nextPage,boolean dark){
        PageHost.Motion motion=PageHost.Motion.NONE;
        if(canvas!=null&&foreground&&!page.equals(nextPage)){
            if(nextPage.equals("session"))motion=PageHost.Motion.SESSION_IN;
            else if(page.equals("session"))motion=PageHost.Motion.SESSION_OUT;
            else motion=navigatingBack||nextPage.equals("home")?PageHost.Motion.POP:PageHost.Motion.PUSH;
        }
        if(root!=null)hideKeyboard();page=nextPage;
        syncKeyboardCapture();
        // Remote controls own the IME inset. Android 11–14 otherwise also resize
        // the content, unlike Android 15's enforced edge-to-edge layout.
        if(android.os.Build.VERSION.SDK_INT>=30&&android.os.Build.VERSION.SDK_INT<35)getWindow().setDecorFitsSystemWindows(!dark);
        signalBadge=null;identitySummary=null;announcementBadge=null;announcementView=null;announcementRefresh=null;
        settingsUpdateDot=null;aboutUpdateDot=null;settingsUpdateButton=null;aboutUpdateRow=null;aboutUpdateLabel=null;
        previewSwitch=null;clearPreviewsButton=null;previewCleanupError=null;previewCards.clear();recentGrid=null;
        canvas=new FrameLayout(this);canvas.setBackgroundColor(dark?Color.BLACK:BACKGROUND);
        safeArea=new FrameLayout(this);canvas.addView(safeArea,new FrameLayout.LayoutParams(-1,-1));
        root=ui.pageColumn(dark?0:nextPage.equals("home")?1200:720);
        safeArea.addView(root,new FrameLayout.LayoutParams(-1,-1,Gravity.TOP|Gravity.CENTER_HORIZONTAL));
        safeArea.setOnApplyWindowInsetsListener((view,insets)->{
            if(dark&&(pictureInPictureUi||isInPictureInPictureMode())){view.setPadding(0,0,0,0);return insets;}
            if(dark&&android.os.Build.VERSION.SDK_INT>=30){
                android.graphics.Insets bars=insets.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.displayCutout());
                view.setPadding(bars.left,bars.top,bars.right,bars.bottom);
                if(controls!=null)controls.keyboardInsets(Math.max(0,insets.getInsets(WindowInsets.Type.ime()).bottom-bars.bottom),insets.isVisible(WindowInsets.Type.ime()),bars.bottom);
            }else view.setPadding(insets.getSystemWindowInsetLeft(),insets.getSystemWindowInsetTop(),insets.getSystemWindowInsetRight(),insets.getSystemWindowInsetBottom());return insets;
        });
        root.setFocusableInTouchMode(true);pageHost.show(canvas,motion);
        applySystemBars();
    }
    // Android 8–10 require system UI flags instead of WindowInsetsController.
    @SuppressWarnings("deprecation")
    private void applySystemBars() {
        boolean sessionPage = "session".equals(page);
        boolean immersive = sessionPage && !isInMultiWindowMode();
        if (video != null) {
            video.setSessionGestureExclusion(immersive && !isInPictureInPictureMode());
        }
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller == null) return;
            int light = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                    | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            controller.setSystemBarsAppearance(sessionPage ? 0 : light, light);
            int bars = WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars();
            if (immersive) {
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(bars);
            } else {
                controller.show(bars);
            }
        } else {
            int flags = sessionPage ? 0 : View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
            if (immersive) flags |= View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION;
            getWindow().getDecorView().setSystemUiVisibility(flags);
        }
    }
    private EditText field(String hint,int type){
        EditText v=new EditText(this);v.setHint(hint);v.setContentDescription(hint);v.setInputType(type);v.setSingleLine(true);v.setTextSize(17);v.setTextColor(INK);v.setHintTextColor(SECONDARY);
        v.setPadding(dp(14),0,dp(14),0);v.setBackground(ui.background(BACKGROUND,12));v.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);return v;
    }
    private LinearLayout navigation(String title,Runnable back){
        LinearLayout bar=row();bar.setPadding(dp(12),0,dp(12),0);root.addView(bar,ui.size(-1,56));
        bar.addView(ui.iconButton("back",L10n.tr("返回"),this::navigateBack),ui.size(44,44));
        TextView label=text(title,17,true);label.setGravity(Gravity.CENTER);label.setSingleLine();label.setEllipsize(TextUtils.TruncateAt.END);bar.addView(label,new LinearLayout.LayoutParams(0,-1,1));
        bar.addView(new View(this),ui.size(44,44));backAction=back;return bar;
    }
    LinearLayout formPage(String name,String title,Runnable back){
        installRoot(name,false);navigation(title,back);ScrollView scroll=new ScrollView(this);scroll.setFillViewport(true);root.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));
        LinearLayout content=column();content.setPadding(dp(20),dp(16),dp(20),dp(28));scroll.addView(content);return content;
    }
    LinearLayout section(LinearLayout content,String title){
        return section(content,title,12);
    }
    private LinearLayout section(LinearLayout content,String title,int radius){
        return section(content,title,radius,null);
    }
    private LinearLayout section(LinearLayout content,String title,int radius,String help){
        if(!title.isEmpty()){
            TextView label=text(title,13,false);label.setTextColor(SECONDARY);label.setPadding(dp(16),dp(12),0,dp(8));
            if(help!=null)label.setTooltipText(help);
            content.addView(label);
        }
        LinearLayout card=column();ui.card(card,radius);content.addView(card);return card;
    }
    void footer(LinearLayout content,String title){TextView v=text(title,12,false);v.setTextColor(SECONDARY);v.setLineSpacing(dp(3),1);v.setPadding(dp(16),dp(8),dp(16),dp(16));content.addView(v);}
    LinearLayout link(LinearLayout parent,String title,String detail,Runnable action){
        LinearLayout item=linkRow(parent,title,detail);
        item.setOnClickListener(v->action.run());
        return item;
    }
    private LinearLayout linkRow(LinearLayout parent,String title,String detail){
        LinearLayout item=row();item.setPadding(dp(16),dp(14),dp(12),dp(14));item.setMinimumHeight(dp(48));
        TextView label=text(title,16,false);label.setSingleLine(true);label.setEllipsize(TextUtils.TruncateAt.END);
        item.addView(label,new LinearLayout.LayoutParams(0,-2,1));
        TextView value=text(detail,15,false);value.setTextColor(SECONDARY);value.setSingleLine(true);value.setEllipsize(TextUtils.TruncateAt.END);value.setMaxWidth(dp(168));value.setPadding(dp(10),0,0,0);
        item.addView(value);
        TextView chevron=text(" ›",23,false);chevron.setTextColor(0xFFB7B7BD);item.addView(chevron);item.setContentDescription(title+(detail.isEmpty()?"":"，"+detail));item.setClickable(true);item.setFocusable(true);parent.addView(item);
        return item;
    }
    private boolean isTablet(){
        boolean tablet=getResources().getConfiguration().smallestScreenWidthDp>=600;
        if(android.os.Build.VERSION.SDK_INT>=30){
            android.graphics.Rect bounds=getWindowManager().getMaximumWindowMetrics().getBounds();
            tablet|=Math.min(bounds.width(),bounds.height())>=dp(600);
        }
        return tablet;
    }
    @android.annotation.SuppressLint("SourceLockedOrientationActivity") // Phones keep the portrait home; tablets and multi-window follow user rotation settings.
    private void updateHomeOrientation(){
        int orientation=isTablet()||isInMultiWindowMode()?ActivityInfo.SCREEN_ORIENTATION_FULL_USER:ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;
        if(getRequestedOrientation()!=orientation)setRequestedOrientation(orientation);
    }
    private void home(String message){
        backAction=null;updateHomeOrientation();installRoot("home",false);
        LinearLayout toolbar=row();toolbar.setPadding(dp(14),dp(8),dp(14),dp(8));toolbar.setBackgroundColor(Color.WHITE);root.addView(toolbar,ui.size(-1,58));
        MobileUi.InteractiveLogoOrb brandOrb=ui.interactiveLogo(36,false,()->{
            if(appUpdates.updateAvailable())showAppUpdateDialog(false);
            else toast("YunDesk v"+applicationVersion()+" · "+(signalState==1?L10n.tr("信令在线"):L10n.tr("轻点状态可重连")));
        });
        toolbar.addView(brandOrb,ui.size(36,36));
        TextView brandTitle=text("YunDesk",18,true);brandTitle.setPadding(dp(6),0,dp(6),0);brandTitle.setSingleLine(true);toolbar.addView(brandTitle);
        signalBadge=text("",11,true);signalBadge.setGravity(Gravity.CENTER);signalBadge.setPadding(dp(8),0,dp(8),0);signalBadge.setSingleLine(true);signalBadge.setEllipsize(TextUtils.TruncateAt.END);signalBadge.setMaxWidth(dp(152));
        ui.attachSpringTouch(signalBadge);
        signalBadge.setOnClickListener(v->{
            brandOrb.triggerBurst();
            if(!preferences.getBoolean("networkConsent",false))consent(this::renderSignaling);
            else if(isUsingOfficialPublicService() && !publicAccount.isSignedIn())showAccountAndModeDialog();
            else if(signalState==1)toast(isUsingOfficialPublicService() ? L10n.tr("已连接 · 官方公共服务") : L10n.tr("已连接 · 自有服务器（域名已加密保护）"));
            else {stopSignaling();ensureSignaling();}
        });renderSignaling();toolbar.addView(signalBadge,ui.size(-2,26));toolbar.addView(new View(this),new LinearLayout.LayoutParams(0,1,1));
        announcementBadge=null;
        FrameLayout settingsButton=(FrameLayout)ui.iconButton("settings",L10n.tr("设置"),this::settings);settingsButton.setClipChildren(false);settingsUpdateButton=settingsButton;
        TextView updateBadge=text("!",10,true);updateBadge.setTextColor(Color.WHITE);updateBadge.setGravity(Gravity.CENTER);updateBadge.setIncludeFontPadding(false);updateBadge.setBackground(ui.background(RED,8));updateBadge.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);settingsUpdateDot=updateBadge;
        FrameLayout.LayoutParams updatePosition=new FrameLayout.LayoutParams(dp(16),dp(16),Gravity.TOP|Gravity.END);updatePosition.topMargin=-dp(3);updatePosition.setMarginEnd(-dp(5));settingsButton.addView(settingsUpdateDot,updatePosition);
        toolbar.addView(settingsButton,ui.size(38,38));renderAppUpdates();
        View topDivider=new View(this);topDivider.setBackgroundColor(0xFFDCE4EF);root.addView(topDivider,new LinearLayout.LayoutParams(-1,Math.max(1,dp(1))));
        HomeLayout layout=new HomeLayout(ui);layout.setBackgroundColor(0xFFEEF2F7);root.addView(layout,new LinearLayout.LayoutParams(-1,0,1));LinearLayout content=layout.panels;

        LinearLayout connection=column();connection.setPadding(dp(18),dp(16),dp(18),dp(16));
        GradientDrawable heroBg=new GradientDrawable(GradientDrawable.Orientation.TL_BR,new int[]{0xFFF2F7FF,0xFFE5F0FF,0xFFDBE9FF});
        heroBg.setCornerRadius(dp(20));
        heroBg.setStroke(Math.max(1,dp(1)),0xFFC7DCFE);
        connection.setBackground(heroBg);
        connection.setElevation(dp(4));
        LinearLayout.LayoutParams heroLp=new LinearLayout.LayoutParams(-1,-2);
        heroLp.setMargins(0,dp(4),0,0);
        content.addView(connection,heroLp);
        if (isUsingOfficialPublicService() && !publicAccount.isSignedIn()) {
            addHomeAccountModeBar(connection);
            ui.gap(connection,12);
            buildInlineDeploymentAuthCard(connection);
        } else {
        LinearLayout cardHead=row();cardHead.setGravity(Gravity.CENTER_VERTICAL);
        FrameLayout cardIcon=new FrameLayout(this);
        GradientDrawable ciBg=new GradientDrawable(GradientDrawable.Orientation.TL_BR,new int[]{0xFF3B82F6,0xFF1D4ED8});
        ciBg.setCornerRadius(dp(9));
        cardIcon.setBackground(ciBg);
        View ciGlyph=ui.icon("desktop",Color.WHITE);
        FrameLayout.LayoutParams cig=new FrameLayout.LayoutParams(dp(15),dp(15),Gravity.CENTER);
        cardIcon.addView(ciGlyph,cig);
        LinearLayout.LayoutParams cilp=ui.size(28,28);cilp.rightMargin=dp(9);
        cardHead.addView(cardIcon,cilp);
        cardHead.addView(text(L10n.tr("远程桌面"),18,true),new LinearLayout.LayoutParams(0,-2,1));
        boolean usingPub=isUsingOfficialPublicService();
        boolean signedIn=publicAccount!=null && publicAccount.isSignedIn();
        String modeChipText=usingPub
            ? (signedIn ? (L10n.tr("官方公共 · ")+publicAccount.signedInEmail()) : L10n.tr("官方公共服务"))
            : (signedIn ? (L10n.tr("自有部署 · ")+publicAccount.signedInEmail()) : L10n.tr("自有服务器部署"));
        TextView modeChip=text(modeChipText+" ›",11,true);
        modeChip.setTextColor(usingPub ? BLUE : 0xFF047857);modeChip.setSingleLine(true);modeChip.setEllipsize(TextUtils.TruncateAt.END);modeChip.setMaxWidth(dp(168));
        modeChip.setPadding(dp(10),dp(5),dp(10),dp(5));
        GradientDrawable mcBg=ui.background(Color.WHITE,12);mcBg.setStroke(Math.max(1,dp(1)),0xFFC7DCFE);
        modeChip.setBackground(mcBg);
        modeChip.setClickable(true);modeChip.setFocusable(true);ui.attachSpringTouch(modeChip);
        modeChip.setOnClickListener(v->showAccountAndModeDialog(()->home("")));
        cardHead.addView(modeChip,ui.size(-2,-2));
        connection.addView(cardHead,ui.size(-1,-2));
        ui.gap(connection,14);
        LinearLayout entry=row();connection.addView(entry,ui.size(-1,52));
        remote=field(L10n.tr("输入 9 位 ID 或跨服码"), InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        remote.setTextSize(16);remote.setLetterSpacing(0f);remote.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
        GradientDrawable idleField=ui.background(Color.WHITE,14);
        idleField.setStroke(Math.max(1,dp(1)),0xFFCFE0FC);
        remote.setBackground(idleField);
        remote.setOnFocusChangeListener((view,focused)->{GradientDrawable shape=ui.background(Color.WHITE,14);shape.setStroke(dp(focused?2:1),focused?BLUE:0xFFCFE0FC);remote.setBackground(shape);});
        remote.setText("");
        entry.addView(remote,new LinearLayout.LayoutParams(0,-1,1));
        TextView connect=ui.primary(L10n.tr("连接"),()->promptConnection(remote.getText().toString().trim()));connect.setContentDescription(L10n.tr("连接"));LinearLayout.LayoutParams buttonParams=ui.size(86,52);buttonParams.leftMargin=dp(8);entry.addView(connect,buttonParams);
        ui.gap(connection,12);
        View cardDivider=new View(this);cardDivider.setBackgroundColor(0xFFC7DCFE);connection.addView(cardDivider,new LinearLayout.LayoutParams(-1,Math.max(1,dp(1))));
        ui.gap(connection,10);
        LinearLayout quickRow=row();quickRow.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout crossBar=row();crossBar.setGravity(Gravity.CENTER);crossBar.setPadding(dp(8),dp(8),dp(8),dp(8));
        GradientDrawable crossBg=ui.background(Color.WHITE,11);crossBg.setStroke(Math.max(1,dp(1)),0xFFC7DCFE);
        crossBar.setBackground(crossBg);crossBar.setClickable(true);crossBar.setFocusable(true);
        ui.attachSpringTouch(crossBar);
        crossBar.addView(ui.icon("desktop",BLUE),ui.size(14,14));
        TextView crossBtnTxt=text(" "+L10n.tr("跨服连接"),12,true);
        crossBtnTxt.setTextColor(BLUE);crossBtnTxt.setSingleLine(true);
        crossBar.addView(crossBtnTxt);
        crossBar.setOnClickListener(v->showCrossServerConnectDialog());
        LinearLayout.LayoutParams cpQuick=new LinearLayout.LayoutParams(0,dp(38),1);cpQuick.rightMargin=dp(6);
        quickRow.addView(crossBar,cpQuick);

        LinearLayout termBar=row();termBar.setGravity(Gravity.CENTER);termBar.setPadding(dp(8),dp(8),dp(8),dp(8));
        GradientDrawable termBg=ui.background(Color.WHITE,11);termBg.setStroke(Math.max(1,dp(1)),0xFFC7DCFE);
        termBar.setBackground(termBg);termBar.setClickable(true);termBar.setFocusable(true);
        ui.attachSpringTouch(termBar);
        termBar.addView(ui.icon("terminal",BLUE),ui.size(14,14));
        TextView termBtnTxt=text(" "+L10n.tr("远程终端"),12,true);
        termBtnTxt.setTextColor(BLUE);termBtnTxt.setSingleLine(true);
        termBar.addView(termBtnTxt);
        termBar.setOnClickListener(v->promptTerminalConnection(remote.getText().toString().trim()));
        LinearLayout.LayoutParams tp=new LinearLayout.LayoutParams(0,dp(38),1);tp.rightMargin=dp(6);
        quickRow.addView(termBar,tp);
        LinearLayout pairBar=row();pairBar.setGravity(Gravity.CENTER);pairBar.setPadding(dp(8),dp(8),dp(8),dp(8));
        GradientDrawable pairBg=ui.background(Color.WHITE,11);pairBg.setStroke(Math.max(1,dp(1)),0xFFC7DCFE);
        pairBar.setBackground(pairBg);pairBar.setClickable(true);pairBar.setFocusable(true);
        ui.attachSpringTouch(pairBar);
        pairBar.addView(ui.icon("key",SECONDARY),ui.size(13,13));
        TextView pairTitle=text(" "+L10n.tr("本机配对"),12,true);
        pairTitle.setTextColor(INK);pairTitle.setSingleLine(true);
        pairBar.addView(pairTitle);
        pairBar.setOnClickListener(v->showPairingInfo());
        quickRow.addView(pairBar,new LinearLayout.LayoutParams(0,dp(38),1));
        connection.addView(quickRow,ui.size(-1,38));
        ui.gap(connection,10);
        // Home Local ID + Desktop->Android Host control bar (always visible on Home!)
        LinearLayout hostBar=row();hostBar.setGravity(Gravity.CENTER_VERTICAL);
        hostBar.setPadding(dp(12),dp(9),dp(10),dp(9));
        GradientDrawable hostBg=ui.background(0xF5FFFFFF,12);
        hostBg.setStroke(Math.max(1,dp(1)),0xFFC7DCFE);
        hostBar.setBackground(hostBg);
        LinearLayout hostMeta=column();
        homeHostIdView=text("",13,true);
        homeHostIdView.setTextColor(INK);
        homeHostIdView.setSingleLine(true);
        homeHostIdView.setEllipsize(TextUtils.TruncateAt.END);
        hostMeta.addView(homeHostIdView);
        homeHostPwdView=text("",11,false);
        homeHostPwdView.setTextColor(SECONDARY);
        homeHostPwdView.setSingleLine(true);
        homeHostPwdView.setEllipsize(TextUtils.TruncateAt.END);
        hostMeta.addView(homeHostPwdView);
        hostMeta.setOnClickListener(v->{
            if(localIdentity!=null&&!localIdentity.isEmpty()){
                String myId=formatId(localIdentity);
                String myPwd=(signaling!=null&&!signaling.hostPassword().isEmpty())?signaling.hostPassword():"";
                android.content.ClipboardManager cm=(android.content.ClipboardManager)getSystemService(CLIPBOARD_SERVICE);
                if(cm!=null){
                    cm.setPrimaryClip(android.content.ClipData.newPlainText("YunDesk",
                            "YunDesk ID: "+myId+(myPwd.isEmpty()?"":("\n密码: "+myPwd))));
                    toast(L10n.tr("已复制本机 ID 与密码"));
                }
            }
        });
        hostBar.addView(hostMeta,new LinearLayout.LayoutParams(0,-2,1f));
        homeHostToggleBtn=text("",12,true);
        homeHostToggleBtn.setPadding(dp(12),dp(6),dp(12),dp(6));
        homeHostToggleBtn.setGravity(Gravity.CENTER);
        homeHostToggleBtn.setOnClickListener(v->showAndroidHostDialog());
        LinearLayout.LayoutParams htbLp=ui.size(-2,-2);htbLp.leftMargin=dp(8);
        hostBar.addView(homeHostToggleBtn,htbLp);
        connection.addView(hostBar,ui.size(-1,-2));
        refreshHomeHostBar();
        Runnable update=()->{boolean ok=!remote.getText().toString().trim().isEmpty();connect.setEnabled(ok);connect.setAlpha(ok?1f:.45f);termBar.setEnabled(ok);termBar.setAlpha(ok?1f:.5f);};update.run();
        remote.addTextChangedListener(new TextWatcher(){boolean editing;public void beforeTextChanged(CharSequence s,int start,int count,int after){}public void onTextChanged(CharSequence s,int start,int before,int count){update.run();}public void afterTextChanged(Editable value){if(editing)return;String raw=value.toString();if(raw.isEmpty()){remote.setTextSize(16);remote.setLetterSpacing(0f);return;}if(raw.length()>12){java.util.regex.Matcher pm=java.util.regex.Pattern.compile("(?i)YD-[A-Z0-9]{4}-[A-Z0-9]{4}").matcher(raw);if(pm.find()){String code=pm.group().toUpperCase(java.util.Locale.US);editing=true;remote.setTextSize(19);remote.setLetterSpacing(0.03f);remote.setText(code);remote.setSelection(code.length());editing=false;return;}}boolean isShare=raw.contains("@")||raw.contains(":")||raw.contains("/")||raw.contains("?")||raw.contains("-")||raw.matches(".*[A-Za-z].*");remote.setTextSize(raw.length()>12||isShare?14:19);remote.setLetterSpacing(raw.length()>12||isShare?0f:0.03f);if(isShare)return;String formatted=formatId(raw);if(!formatted.equals(raw)){editing=true;int cursor=remote.getSelectionStart(),digits=value.subSequence(0,Math.max(0,cursor)).toString().replaceAll("[^0-9]","").length();remote.setText(formatted);remote.setSelection(Math.min(formatted.length(),digits+Math.max(0,digits-1)/3));editing=false;}}});
        }
        LinearLayout recent=column();recent.setPadding(dp(2),dp(6),dp(2),0);
        LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(-1,0,1);p.topMargin=dp(18);
        content.addView(recent,p);
        ScrollView devicesScroll=new ScrollView(this);devicesScroll.setClipToPadding(false);devicesScroll.setPadding(0,0,0,dp(16));
        devicesScroll.setOnTouchListener((v, ev) -> {
            if (v.canScrollVertically(-1) || v.canScrollVertically(1)) {
                android.view.ViewParent parent = v.getParent();
                if (parent != null) parent.requestDisallowInterceptTouchEvent(true);
            }
            return false;
        });
        LinearLayout devicesInner=column();devicesScroll.addView(devicesInner,new ViewGroup.LayoutParams(-1,-2));
        recent.addView(devicesScroll,new LinearLayout.LayoutParams(-1,0,1));

        recentGrid = null;
        cloudDevicesBox = column();
        devicesInner.addView(cloudDevicesBox, new LinearLayout.LayoutParams(-1, -2));
        updatePresenceWatchList(android.os.SystemClock.elapsedRealtime());
        renderCloudDevices();
        if (publicAccount.isSignedIn()) {
            publicAccount.fetchDevices(list -> {
                updatePresenceWatchList(android.os.SystemClock.elapsedRealtime());
                if ("home".equals(page)) renderCloudDevices();
                syncHistoryToCloudDevices();
            });
        }
        if(!message.isEmpty())pendingConnectionMessage=message;
        showConnectionMessage();
    }
    private void showConnectionMessage(){
        if(pendingConnectionMessage.isEmpty()||!foreground||isFinishing()||isDestroyed())return;
        if(connectionDialog!=null)connectionDialog.dismiss();
        if(activeShareDialog!=null){try{activeShareDialog.dismiss();}catch(Exception ignored){}activeShareDialog=null;}
        String msg=pendingConnectionMessage;
        pendingConnectionMessage="";
        connectionDialog=ui.showConfirmCard(this,"warning",false,
            L10n.tr("连接提示"),msg,null,null,null,null,L10n.tr("确定"),null);
        connectionDialog.setOnDismissListener(dialog->connectionDialog=null);
    }
    private String id(){return remote.getText().toString().replaceAll("[^0-9]","");}
    static String formatId(String value) {
        String digits = value == null ? "" : value.replaceAll("[^0-9]", "");
        if (digits.length() > 9) digits = digits.substring(0, 9);
        return digits.replaceAll("(.{3})(?=.)", "$1 ");
    }
    private void renderRecentConnections(){
        if(recentGrid==null)return;
        JSONArray all = history.list(serverKey());
        if (recentFilter != null && !recentFilter.isEmpty() && !RecentConnections.availableGroups(all).contains(recentFilter)) {
            recentFilter = null;
        }
        JSONArray records = recentPresence.ordered(all, android.os.SystemClock.elapsedRealtime());
        if (recentFilter != null) {
            JSONArray filtered = new JSONArray();
            for (int i = 0; i < records.length(); i++) {
                JSONObject item = records.optJSONObject(i);
                Set<String> groups = RecentConnections.groups(item);
                if (recentFilter.isEmpty() ? groups.isEmpty() : groups.contains(recentFilter)) filtered.put(item);
            }
            records = filtered;
        }
        recentCount.setText(L10n.format("{0} 台设备",records.length()));
        recentFilterButton.setText(recentGroupLabel(recentFilter)+" ▾");
        recentFilterButton.setContentDescription(L10n.tr("分组")+" · "+recentGroupLabel(recentFilter));
        recentGrid.removeAllViews();previewCards.clear();
        if(records.length()==0){
            TextView empty=text(L10n.tr("该分组暂无近期连接"),14,false);
            empty.setGravity(Gravity.CENTER);empty.setTextColor(SECONDARY);recentGrid.addView(empty,ui.size(-1,72));
        }
        for(int i=0;i<records.length();i+=recentColumns){LinearLayout line=row();line.setGravity(Gravity.TOP);recentGrid.addView(line);for(int j=i;j<i+recentColumns;j++){View card=j<records.length()?recentCard(records.optJSONObject(j)):new View(this);LinearLayout.LayoutParams cell=new LinearLayout.LayoutParams(0,-2,1);if(j>i)cell.setMarginStart(dp(12));line.addView(card,cell);}ui.gap(recentGrid,12);}
    }
    private String recentGroupLabel(String filter) {
        if (filter == null) return L10n.tr("全部设备");
        return filter.isEmpty() ? L10n.tr("未分组") : filter;
    }
    private void showRecentFilter() {
        String server = serverKey();
        List<String> filters = new ArrayList<>();
        filters.add(null);
        filters.add("");
        String[] groups = RecentConnections.availableGroups(history.list(server)).toArray(new String[0]);
        java.util.Collections.addAll(filters, groups);
        List<String> labelList = new ArrayList<>();
        for (String f : filters) labelList.add(recentGroupLabel(f));
        boolean[] dangerFlags = null;
        if (groups.length > 0) {
            labelList.add(L10n.tr("删除分组…"));
            dangerFlags = new boolean[labelList.size()];
            dangerFlags[labelList.size() - 1] = true;
        }
        ui.showChoiceCard(this, "folder", L10n.tr("分组"), L10n.tr("按分组筛选近期设备"),
            labelList.toArray(new String[0]), filters.indexOf(recentFilter), dangerFlags, index -> {
                if (!server.equals(serverKey())) return;
                if (groups.length > 0 && index == labelList.size() - 1) {
                    boolean[] delDanger = new boolean[groups.length];
                    java.util.Arrays.fill(delDanger, true);
                    ui.showChoiceCard(this, "close", L10n.tr("删除分组"), L10n.tr("选择要移除的分组标签"),
                        groups, -1, delDanger, gIdx -> confirmDeleteGroup(server, groups[gIdx]));
                    return;
                }
                recentFilter = filters.get(index);
                renderRecentConnections();
            });
    }
    private void confirmDeleteGroup(String server, String group) {
        ui.showConfirmCard(this, "close", true, group, L10n.tr("组内设备和连接记录将保留。"),
            null, null, L10n.tr("取消"), null, L10n.tr("删除分组"), () -> {
                if (!server.equals(serverKey())) return;
                if (!history.deleteGroup(server, group)) toast(L10n.tr("保存失败，请重试"));
                renderRecentConnections();
            });
    }
    private View recentCard(JSONObject item){
        if(item==null)return new View(this);String id=item.optString("id"),platform=item.optString("platform");
        LinearLayout card=column();FrameLayout preview=new FrameLayout(this){@Override protected void onMeasure(int w,int h){super.onMeasure(w,MeasureSpec.makeMeasureSpec(MeasureSpec.getSize(w)*9/16,MeasureSpec.EXACTLY));}};
        int[] gradColors=platform.equals("windows")?new int[]{0xFF1D4ED8,0xFF3B82F6}:platform.equals("macos")?new int[]{0xFF0F172A,0xFF334155}:platform.equals("linux")?new int[]{0xFF1E293B,0xFF475569}:new int[]{0xFF1E3A8A,0xFF2563EB};
        preview.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR,gradColors));
        TextView label=text(platform.equals("windows")?"Windows":platform.equals("macos")?"macOS":platform.equals("linux")?"Linux":L10n.tr("远程电脑"),17,true);label.setGravity(Gravity.CENTER);label.setTextColor(0xF0FFFFFF);preview.addView(label,new FrameLayout.LayoutParams(-1,-1));card.addView(preview,ui.size(-1,88));
        ImageView image=new ImageView(this);image.setScaleType(ImageView.ScaleType.CENTER_CROP);image.setVisibility(View.GONE);image.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);preview.addView(image,new FrameLayout.LayoutParams(-1,-1));
        String server=serverKey();Runnable load=()->{if(!image.isAttachedToWindow())return;Object binding=new Object();image.setTag(binding);image.setImageDrawable(null);image.setVisibility(View.GONE);label.setVisibility(View.VISIBLE);
            previews.load(server,id,bitmap->{if(image.getTag()!=binding||!image.isAttachedToWindow()){if(bitmap!=null)bitmap.recycle();return;}if(bitmap!=null){image.setImageBitmap(bitmap);image.setVisibility(View.VISIBLE);label.setVisibility(View.GONE);}});};previewCards.add(load);image.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener(){public void onViewAttachedToWindow(View view){load.run();}public void onViewDetachedFromWindow(View view){image.setTag(null);}});if(image.isAttachedToWindow())load.run();
        boolean online=recentPresence.isOnline(id,android.os.SystemClock.elapsedRealtime());String availability=online?L10n.tr("在线"):L10n.tr("离线");
        TextView statusPill=text((online?"● ":"")+availability,10,true);statusPill.setTextColor(online?0xFF6EE7B7:0xFFE2E8F0);
        GradientDrawable statusBg=ui.background(online?0xD90F172A:0xAD334155,11);
        statusBg.setStroke(Math.max(1,dp(.5f)),0x26FFFFFF);
        statusPill.setPadding(dp(9),dp(3),dp(9),dp(3));statusPill.setBackground(statusBg);
        FrameLayout.LayoutParams sp=new FrameLayout.LayoutParams(-2,-2,Gravity.TOP|Gravity.START);sp.leftMargin=dp(8);sp.topMargin=dp(8);
        preview.addView(statusPill,sp);
        if (!id.contains(":")) {
            boolean isOfficialSrv = server != null && server.toLowerCase(java.util.Locale.ROOT).startsWith(PublicAccountManager.OFFICIAL_HOST.toLowerCase(java.util.Locale.ROOT) + ":");
            TextView srvPill = text(isOfficialSrv ? L10n.tr("官方公共") : L10n.tr("自有部署"), 10, true);
            srvPill.setTextColor(Color.WHITE);
            GradientDrawable srvBg = ui.background(isOfficialSrv ? 0xCC1D4ED8 : 0xD9065F46, 10);
            srvBg.setStroke(Math.max(1, dp(.5f)), 0x26FFFFFF);
            srvPill.setPadding(dp(7), dp(2), dp(7), dp(2));
            srvPill.setBackground(srvBg);
            FrameLayout.LayoutParams srvLp = new FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.START);
            srvLp.leftMargin = dp(8);
            srvLp.bottomMargin = dp(8);
            preview.addView(srvPill, srvLp);
        }
        Runnable actions=()->showRecentActions(server,item);
        GradientDrawable capsule = ui.background(0xCCFFFFFF, 10);
        ImageButton more = new ImageButton(this);
        more.setImageResource(R.drawable.ic_more_horizontal);
        more.setScaleType(ImageView.ScaleType.CENTER);
        more.setBackground(new InsetDrawable(capsule, dp(8), dp(12), dp(8), dp(12)));
        more.setPadding(0, 0, 0, 0);
        more.setColorFilter(INK);
        more.setContentDescription(L10n.tr("更多操作"));
        more.setOnClickListener(v -> actions.run());
        preview.addView(more, new FrameLayout.LayoutParams(dp(40), dp(40), Gravity.TOP | Gravity.END));
        String title=RecentConnections.displayName(item);
        LinearLayout caption=column();caption.setPadding(dp(12),dp(10),dp(12),dp(12));TextView name=text(title,14,true);name.setSingleLine();name.setEllipsize(TextUtils.TruncateAt.END);caption.addView(name);ui.gap(caption,4);
        Set<String> groups=RecentConnections.groups(item);
        if(!groups.isEmpty()){
            TextView groupNames=text(TextUtils.join(" · ",groups),10,false);groupNames.setTextColor(BLUE);
            groupNames.setSingleLine();groupNames.setEllipsize(TextUtils.TruncateAt.END);caption.addView(groupNames);ui.gap(caption,2);
        }
        LinearLayout details=row();details.setGravity(Gravity.CENTER_VERTICAL);TextView detail=text(formatId(id),11,false);detail.setTypeface(Typeface.MONOSPACE);detail.setTextColor(SECONDARY);detail.setSingleLine();detail.setEllipsize(TextUtils.TruncateAt.END);details.addView(detail,new LinearLayout.LayoutParams(0,-2,1));
        if(item.optBoolean("remember")){View key=ui.icon("key",BLUE);key.setContentDescription(L10n.tr("已保存密码"));LinearLayout.LayoutParams keySize=ui.size(11,11);keySize.leftMargin=dp(4);details.addView(key,keySize);}
        TextView termQuick=text(">_ "+L10n.tr("终端"),10,true);termQuick.setTextColor(BLUE);
        termQuick.setPadding(dp(7),dp(2),dp(7),dp(2));
        GradientDrawable tqBg=ui.background(MobileUi.BLUE_SOFT,8);
        tqBg.setStroke(Math.max(1,dp(0.5f)),MobileUi.BLUE_BORDER);
        termQuick.setBackground(tqBg);
        termQuick.setClickable(true);termQuick.setFocusable(true);
        termQuick.setOnClickListener(v->promptTerminalConnection(id));
        LinearLayout.LayoutParams tqLp=ui.size(-2,-2);tqLp.leftMargin=dp(6);
        details.addView(termQuick,tqLp);
        caption.addView(details);card.addView(caption);
        FrameLayout wrapped=ui.shadowCard(card,20);
        card.setContentDescription(L10n.tr("连接 ")+title+"，ID "+id+(item.optBoolean("remember")?L10n.tr("，已保存密码"):"")+"，"+availability);card.setClickable(true);card.setFocusable(true);ui.attachSpringTouch(card);card.setOnClickListener(v->promptConnection(id));
        card.setOnLongClickListener(v->{actions.run();return true;});return wrapped;
    }
    private void showRecentActions(String server, JSONObject item) {
        String id = item.optString("id");
        String[] actions = {L10n.tr("连接远程桌面"), L10n.tr("远程唤醒"), L10n.tr("直连远程终端（免进画面）"), L10n.tr("修改名称"), L10n.tr("修改分组"), L10n.tr("删除记录")};
        boolean[] danger = {false, false, false, false, false, true};
        ui.showChoiceCard(this, "desktop", RecentConnections.displayName(item), "ID " + formatId(id),
            actions, -1, danger, index -> {
                switch (index) {
                    case 0: promptConnection(id); break;
                    case 1: wakeRemoteDevice(id); break;
                    case 2: promptTerminalConnection(id); break;
                    case 3: editRecentDevice(server, item, false); break;
                    case 4: editRecentDevice(server, item, true); break;
                    case 5: history.delete(server, id); home(""); break;
                }
            });
    }
    private void editRecentDevice(String server, JSONObject item, boolean editGroups) {
        String id = item.optString("id");
        String title = RecentConnections.displayName(item);
        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];
        card.addView(ui.dialogHeader(
            ui.iconBadge(editGroups ? "folder" : "desktop", 38, 12, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
            38, editGroups ? L10n.tr("修改分组") : L10n.tr("修改名称"),
            editGroups ? title + " · ID " + formatId(id) : "ID " + formatId(id),
            () -> { if (ref[0] != null) ref[0].dismiss(); }));
        ui.gap(card, 12);
        LinearLayout fields = column();
        EditText input = field(editGroups ? L10n.tr("新建分组（可选）") : item.optString("name", id), InputType.TYPE_CLASS_TEXT);
        Set<String> selected = RecentConnections.groups(item);
        if (editGroups) {
            addGroupChoices(fields, input, selected, RecentConnections.availableGroups(history.list(server)));
            ui.gap(fields, 8);
        } else {
            input.setText(title);
            input.setSelectAllOnFocus(true);
        }
        fields.addView(input, ui.size(-1, 46));
        ScrollView scroll = new ScrollView(this);
        scroll.addView(fields);
        card.addView(scroll, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(card, 16);
        LinearLayout btns = row();
        btns.addView(ui.secondaryButton(L10n.tr("取消"), INK, () -> { if (ref[0] != null) ref[0].dismiss(); }),
            new LinearLayout.LayoutParams(0, dp(44), 1));
        btns.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
        TextView saveBtn = ui.primary(L10n.tr("保存"), () -> {
            String value = input.getText().toString().trim();
            if (editGroups) {
                if (!value.isEmpty()) selected.add(value);
                history.edit(server, id, null, selected);
            } else {
                history.edit(server, id, value, null);
            }
            if (ref[0] != null) ref[0].dismiss();
            renderRecentConnections();
        });
        saveBtn.setMinHeight(dp(44));
        btns.addView(saveBtn, new LinearLayout.LayoutParams(0, dp(44), 1.15f));
        card.addView(btns);
        ref[0] = ui.showCardDialog(this, card, true);
        if (ref[0].getWindow() != null) {
            ref[0].getWindow().setSoftInputMode(
                    WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE
                            | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        }
        input.postDelayed(() -> {
            input.requestFocus();
            InputMethodManager imm = getSystemService(InputMethodManager.class);
            if (imm != null) imm.showSoftInput(input, InputMethodManager.SHOW_IMPLICIT);
        }, 50);
    }
    private static boolean isClipboardImagePlaceholder(String text) {
        if (text == null) return true;
        String t = text.replace("\uFFFC", "").trim();
        return t.isEmpty() || "[图片]".equals(t) || "[Image]".equalsIgnoreCase(t)
                || "[图片消息]".equals(t) || "[动画表情]".equals(t) || "[表情]".equals(t)
                || "[Sticker]".equalsIgnoreCase(t) || "[Photo]".equalsIgnoreCase(t) || "[截图]".equals(t);
    }
    private java.util.List<Uri> extractClipboardUris(ClipData clip) {
        java.util.List<Uri> result = new java.util.ArrayList<>();
        if (clip == null) return result;
        for (int i = 0; i < clip.getItemCount(); i++) {
            Uri uri = clip.getItemAt(i).getUri();
            // What YunDesk itself has received must not go back to where it came from.
            if (uri != null && (!"content".equals(uri.getScheme()) || ClipFiles.isForeign(this, uri))) result.add(uri);
        }
        return result;
    }
    private String extractPreferredClipboardText(ClipData clip, java.util.List<Uri> externalUris) {
        if (clip == null || clip.getItemCount() == 0) return "";
        String candidate = "";
        for (int i = 0; i < clip.getItemCount(); i++) {
            CharSequence cs = clip.getItemAt(i).getText();
            if (!TextUtils.isEmpty(cs)) {
                String s = cs.toString();
                if (s.startsWith("\u0001YUNDESK_IMG_PNG:")) continue;
                candidate = s;
                break;
            }
        }
        if (candidate.isEmpty()) return "";
        if (externalUris != null && !externalUris.isEmpty()) {
            if (isClipboardImagePlaceholder(candidate)) return "";
            android.content.ClipDescription desc = clip.getDescription();
            boolean hasTextMime = desc != null && (
                    desc.hasMimeType(android.content.ClipDescription.MIMETYPE_TEXT_PLAIN) ||
                    desc.hasMimeType(android.content.ClipDescription.MIMETYPE_TEXT_HTML));
            if (!hasTextMime && clip.getItemAt(0).getUri() != null && TextUtils.isEmpty(clip.getItemAt(0).getText())) {
                return "";
            }
        }
        return candidate;
    }
    private void addGroupChoices(LinearLayout fields, EditText input, Set<String> selected, Set<String> groups) {
        CheckBox ungrouped = new CheckBox(this);
        ungrouped.setText(L10n.tr("未分组"));
        fields.addView(ungrouped);
        Runnable updateUngrouped = () -> ungrouped.setChecked(selected.isEmpty() && input.getText().toString().trim().isEmpty());
        List<CheckBox> choices = new ArrayList<>();
        for (String group : groups) {
            CheckBox choice = new CheckBox(this);
            choice.setText(group);
            choice.setChecked(selected.contains(group));
            choice.setOnClickListener(v -> {
                if (choice.isChecked()) selected.add(group);
                else selected.remove(group);
                updateUngrouped.run();
            });
            fields.addView(choice);
            choices.add(choice);
        }
        ungrouped.setOnClickListener(v -> {
            selected.clear();
            for (CheckBox choice : choices) choice.setChecked(false);
            input.setText("");
            updateUngrouped.run();
        });
        input.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            public void onTextChanged(CharSequence s, int start, int before, int count) { updateUngrouped.run(); }
            public void afterTextChanged(Editable s) {}
        });
        updateUngrouped.run();
    }
    private View cloudVisualCard(PublicAccountManager.CloudDevice d) {
        String id = d.peerId != null ? d.peerId : "";
        String plat = d.platform != null ? d.platform.toLowerCase(java.util.Locale.ROOT) : "";
        LinearLayout card = column();
        FrameLayout preview = new FrameLayout(this) {
            @Override protected void onMeasure(int w, int h) {
                super.onMeasure(w, MeasureSpec.makeMeasureSpec(MeasureSpec.getSize(w) * 9 / 16, MeasureSpec.EXACTLY));
            }
        };
        int[] gradColors = plat.contains("win") ? new int[]{0xFF1D4ED8, 0xFF3B82F6}
                : plat.contains("mac") || plat.contains("darwin") ? new int[]{0xFF0F172A, 0xFF334155}
                : plat.contains("linux") ? new int[]{0xFF1E293B, 0xFF475569}
                : new int[]{0xFF1E3A8A, 0xFF2563EB};
        preview.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR, gradColors));
        String platLabel = plat.contains("win") ? "Windows"
                : (plat.contains("mac") || plat.contains("darwin")) ? "macOS"
                : plat.contains("linux") ? "Linux" : L10n.tr("远程电脑");
        TextView label = text(platLabel, 17, true);
        label.setGravity(Gravity.CENTER);
        label.setTextColor(0xF0FFFFFF);
        preview.addView(label, new FrameLayout.LayoutParams(-1, -1));
        card.addView(preview, ui.size(-1, 88));

        ImageView image = new ImageView(this);
        image.setScaleType(ImageView.ScaleType.CENTER_CROP);
        image.setVisibility(View.GONE);
        image.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        preview.addView(image, new FrameLayout.LayoutParams(-1, -1));
        String devServer = d.signalHost + ":" + d.signalPort;
        Runnable load = () -> {
            if (!image.isAttachedToWindow()) return;
            Object binding = new Object();
            image.setTag(binding);
            image.setImageDrawable(null);
            image.setVisibility(View.GONE);
            label.setVisibility(View.VISIBLE);
            previews.load(devServer, id, bitmap -> {
                if (image.getTag() != binding || !image.isAttachedToWindow()) {
                    if (bitmap != null) bitmap.recycle();
                    return;
                }
                if (bitmap != null) {
                    image.setImageBitmap(bitmap);
                    image.setVisibility(View.VISIBLE);
                    label.setVisibility(View.GONE);
                }
            });
        };
        image.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            public void onViewAttachedToWindow(View view) { load.run(); }
            public void onViewDetachedFromWindow(View view) { image.setTag(null); }
        });
        if (image.isAttachedToWindow()) load.run();

        String availability = d.online ? L10n.tr("在线") : L10n.tr("离线");
        TextView statusPill = text((d.online ? "● " : "") + availability, 10, true);
        statusPill.setTextColor(d.online ? 0xFF6EE7B7 : 0xFFE2E8F0);
        GradientDrawable statusBg = ui.background(d.online ? 0xD90F172A : 0xAD334155, 11);
        statusBg.setStroke(Math.max(1, dp(.5f)), 0x26FFFFFF);
        statusPill.setPadding(dp(9), dp(3), dp(9), dp(3));
        statusPill.setBackground(statusBg);
        FrameLayout.LayoutParams sp = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.START);
        sp.leftMargin = dp(8);
        sp.topMargin = dp(8);
        preview.addView(statusPill, sp);

        boolean canWakeCloud = !plat.contains("android") && !plat.contains("ios");
        Runnable actions = () -> ui.showChoiceCard(this, "desktop",
                (d.deviceName != null && !d.deviceName.isEmpty()) ? d.deviceName : formatId(id),
                formatId(id) + " · " + (PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(d.signalHost) ? L10n.tr("官方公共") : devServer),
                canWakeCloud
                        ? new String[]{ L10n.tr("连接桌面"), L10n.tr("远程唤醒"), L10n.tr("远程终端"), L10n.tr("移除设备") }
                        : new String[]{ L10n.tr("连接桌面"), L10n.tr("远程终端"), L10n.tr("移除设备") },
                -1,
                canWakeCloud ? new boolean[]{ false, false, false, true } : new boolean[]{ false, false, true },
                idx -> {
                    if (idx == 0) promptConnection(d.peerId, d.signalHost, d.signalPort);
                    else if (canWakeCloud && idx == 1) wakeRemoteDevice(d.peerId);
                    else if ((canWakeCloud && idx == 2) || (!canWakeCloud && idx == 1)) promptTerminalConnection(d.peerId);
                    else {
                        if (d.deviceKey != null && d.deviceKey.startsWith("local-")) {
                            history.delete(devServer, d.peerId);
                            if ("home".equals(page)) renderCloudDevices();
                        } else {
                            publicAccount.removeDevice(d.deviceKey, () -> { if ("home".equals(page)) renderCloudDevices(); });
                        }
                    }
                });
        GradientDrawable capsule = ui.background(0xCCFFFFFF, 10);
        ImageButton more = new ImageButton(this);
        more.setImageResource(R.drawable.ic_more_horizontal);
        more.setScaleType(ImageView.ScaleType.CENTER);
        more.setBackground(new InsetDrawable(capsule, dp(8), dp(12), dp(8), dp(12)));
        more.setPadding(0, 0, 0, 0);
        more.setColorFilter(INK);
        more.setContentDescription(L10n.tr("更多操作"));
        more.setOnClickListener(v -> actions.run());
        preview.addView(more, new FrameLayout.LayoutParams(dp(40), dp(40), Gravity.TOP | Gravity.END));

        boolean isOfficialDev = PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(d.signalHost);
        TextView srvPill = text(isOfficialDev ? L10n.tr("官方公共") : L10n.tr("自有部署"), 10, true);
        srvPill.setTextColor(Color.WHITE);
        GradientDrawable srvBg = ui.background(isOfficialDev ? 0xCC1D4ED8 : 0xD9065F46, 10);
        srvBg.setStroke(Math.max(1, dp(.5f)), 0x26FFFFFF);
        srvPill.setPadding(dp(7), dp(2), dp(7), dp(2));
        srvPill.setBackground(srvBg);
        FrameLayout.LayoutParams srvLp = new FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.START);
        srvLp.leftMargin = dp(8);
        srvLp.bottomMargin = dp(8);
        preview.addView(srvPill, srvLp);

        String title = (d.deviceName != null && !d.deviceName.isEmpty()) ? d.deviceName : formatId(id);
        LinearLayout caption = column();
        caption.setPadding(dp(12), dp(9), dp(12), dp(11));
        TextView name = text(title, 14, true);
        name.setSingleLine();
        name.setEllipsize(TextUtils.TruncateAt.END);
        caption.addView(name);
        ui.gap(caption, 2);
        TextView srvLine = text(isOfficialDev ? L10n.tr("官方公共服务") : L10n.tr("自有服务器部署 · 节点已加密"), 10, false);
        srvLine.setTextColor(isOfficialDev ? BLUE : 0xFF047857);
        srvLine.setSingleLine();
        srvLine.setEllipsize(TextUtils.TruncateAt.END);
        caption.addView(srvLine);
        ui.gap(caption, 3);

        LinearLayout details = row();
        details.setGravity(Gravity.CENTER_VERTICAL);
        TextView detail = text(formatId(id), 11, false);
        detail.setTypeface(Typeface.MONOSPACE);
        detail.setTextColor(SECONDARY);
        detail.setSingleLine();
        detail.setEllipsize(TextUtils.TruncateAt.END);
        details.addView(detail, new LinearLayout.LayoutParams(0, -2, 1));
        if (!d.online && canWakeCloud) {
            TextView wakeQuick = text("⚡ " + L10n.tr("唤醒"), 10, true);
            wakeQuick.setTextColor(BLUE);
            wakeQuick.setPadding(dp(7), dp(2), dp(7), dp(2));
            GradientDrawable wqBg = ui.background(MobileUi.BLUE_SOFT, 8);
            wqBg.setStroke(Math.max(1, dp(0.5f)), MobileUi.BLUE_BORDER);
            wakeQuick.setBackground(wqBg);
            wakeQuick.setClickable(true);
            wakeQuick.setFocusable(true);
            wakeQuick.setOnClickListener(v -> wakeRemoteDevice(d.peerId));
            LinearLayout.LayoutParams wqLp = ui.size(-2, -2);
            wqLp.leftMargin = dp(6);
            details.addView(wakeQuick, wqLp);
        }
        TextView termQuick = text(">_ " + L10n.tr("终端"), 10, true);
        termQuick.setTextColor(BLUE);
        termQuick.setPadding(dp(7), dp(2), dp(7), dp(2));
        GradientDrawable tqBg = ui.background(MobileUi.BLUE_SOFT, 8);
        tqBg.setStroke(Math.max(1, dp(0.5f)), MobileUi.BLUE_BORDER);
        termQuick.setBackground(tqBg);
        termQuick.setClickable(true);
        termQuick.setFocusable(true);
        termQuick.setOnClickListener(v -> promptTerminalConnection(d.peerId));
        LinearLayout.LayoutParams tqLp = ui.size(-2, -2);
        tqLp.leftMargin = dp(6);
        details.addView(termQuick, tqLp);
        caption.addView(details);
        card.addView(caption);

        FrameLayout wrapped = ui.shadowCard(card, 20);
        card.setClickable(true);
        card.setFocusable(true);
        ui.attachSpringTouch(card);
        card.setOnClickListener(v -> promptConnection(d.peerId, d.signalHost, d.signalPort));
        card.setOnLongClickListener(v -> { actions.run(); return true; });
        return wrapped;
    }

    private void updatePresenceWatchList(long now) {
        String curSrv = serverKey();
        JSONArray watchArr = new JSONArray();
        java.util.Set<String> seenIds = new java.util.HashSet<>();
        JSONArray localCur = history.list(curSrv);
        for (int i = 0; i < localCur.length(); i++) {
            JSONObject o = localCur.optJSONObject(i);
            if (o == null) continue;
            String id = o.optString("id", "").trim();
            if (!id.isEmpty() && !id.contains(":") && seenIds.add(id)) {
                watchArr.put(o);
            }
        }
        if (publicAccount != null) {
            for (PublicAccountManager.CloudDevice d : publicAccount.cloudDevices()) {
                if (d == null || d.peerId == null) continue;
                String digits = d.peerId.replaceAll("[^0-9]", "");
                if (digits.length() != 9) continue;
                String h = (d.signalHost != null && !d.signalHost.trim().isEmpty())
                        ? d.signalHost.trim() : PublicAccountManager.OFFICIAL_HOST;
                int p = (d.signalPort > 0 && d.signalPort <= 65535)
                        ? d.signalPort
                        : (PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(h) ? PublicAccountManager.OFFICIAL_PORT : 9099);
                if (curSrv.equalsIgnoreCase(h + ":" + p) && seenIds.add(digits)) {
                    try {
                        watchArr.put(new JSONObject().put("id", digits));
                    } catch (Exception ignored) {
                    }
                }
            }
        }
        recentPresence.watch(watchArr, now);
    }

    private java.util.List<PublicAccountManager.CloudDevice> buildMergedMyDevices() {
        java.util.List<PublicAccountManager.CloudDevice> merged = new java.util.ArrayList<>();
        java.util.Set<String> seen = new java.util.HashSet<>();
        long now = android.os.SystemClock.elapsedRealtime();
        String curSrv = serverKey();
        java.util.List<PublicAccountManager.CloudDevice> cloud = publicAccount != null
                ? publicAccount.cloudDevices() : new java.util.ArrayList<>();
        for (PublicAccountManager.CloudDevice d : cloud) {
            if (d == null || d.peerId == null) continue;
            String digits = d.peerId.replaceAll("[^0-9]", "");
            if (digits.length() != 9) continue;
            if (localIdentity != null && !localIdentity.isEmpty() && digits.equals(localIdentity.replaceAll("[^0-9]", ""))) {
                continue;
            }
            String h = (d.signalHost != null && !d.signalHost.trim().isEmpty())
                    ? d.signalHost.trim() : PublicAccountManager.OFFICIAL_HOST;
            int p = (d.signalPort > 0 && d.signalPort <= 65535)
                    ? d.signalPort
                    : (PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(h) ? PublicAccountManager.OFFICIAL_PORT : 9099);
            String devSrv = h + ":" + p;
            String ep = digits + "@" + h.toLowerCase(java.util.Locale.ROOT) + ":" + p;
            if (seen.add(ep)) {
                boolean effOnline = d.online;
                if (curSrv.equalsIgnoreCase(devSrv)) {
                    Boolean live = recentPresence.knownOnline(digits, now);
                    if (live != null) {
                        effOnline = live;
                    }
                }
                if (effOnline != d.online) {
                    merged.add(new PublicAccountManager.CloudDevice(
                            d.deviceKey, digits, h, p, d.deviceName, d.platform, d.canHost, effOnline, d.lastSeenAt, d.mutualToken
                    ));
                } else {
                    merged.add(d);
                }
            }
        }
        JSONArray localAll = history.listAllServers(curSrv);
        for (int i = 0; i < localAll.length(); i++) {
            JSONObject rec = localAll.optJSONObject(i);
            if (rec == null) continue;
            String digits = rec.optString("id", "").replaceAll("[^0-9]", "");
            if (digits.length() != 9) continue;
            String h = rec.optString("_signalHost", host);
            int p = rec.optInt("_signalPort", port);
            String srv = rec.optString("_serverKey", h + ":" + p);
            String ep = digits + "@" + h.toLowerCase(java.util.Locale.ROOT) + ":" + p;
            if (!seen.add(ep)) continue;
            String title = RecentConnections.displayName(rec);
            String plat = rec.optString("platform", "");
            boolean online = curSrv.equalsIgnoreCase(srv) && recentPresence.isOnline(digits, now);
            merged.add(new PublicAccountManager.CloudDevice(
                    "local-" + digits + "@" + srv,
                    digits, h, p, title, plat, true, online, 0L, ""
            ));
        }
        return merged;
    }

    private void renderCloudDevices() {
        if (cloudDevicesBox == null) return;
        cloudDevicesBox.removeAllViews();
        LinearLayout heading = row();
        heading.setGravity(Gravity.CENTER_VERTICAL);
        heading.setPadding(dp(2), 0, dp(2), 0);
        heading.addView(text(L10n.tr("我的设备"), 17, true), new LinearLayout.LayoutParams(0, -2, 1));
        java.util.List<PublicAccountManager.CloudDevice> list = buildMergedMyDevices();
        if (!list.isEmpty()) {
            TextView countPill = text(L10n.format("{0} 台设备", list.size()), 11, true);
            countPill.setTextColor(SECONDARY);
            countPill.setPadding(dp(8), dp(4), dp(8), dp(4));
            countPill.setBackground(ui.background(0xFFE8EEF7, 10));
            LinearLayout.LayoutParams cpLp = ui.size(-2, -2);
            cpLp.rightMargin = dp(8);
            heading.addView(countPill, cpLp);
        }
        boolean signedIn = publicAccount != null && publicAccount.isSignedIn();
        long nowTick = android.os.SystemClock.elapsedRealtime();
        boolean justRefreshed = !refreshingMyDevices && myDevicesRefreshedUntil > nowTick;
        String refreshLabel = refreshingMyDevices
                ? ("⟳ " + L10n.tr("刷新中…"))
                : (justRefreshed ? ("✓ " + L10n.tr("已刷新")) : ("↻ " + L10n.tr("刷新")));
        TextView refreshBtn = text(refreshLabel, 12, true);
        refreshBtn.setTextColor(justRefreshed ? 0xFF059669 : (refreshingMyDevices ? SECONDARY : BLUE));
        refreshBtn.setGravity(Gravity.CENTER);
        refreshBtn.setMinHeight(dp(30));
        refreshBtn.setPadding(dp(12), dp(6), dp(12), dp(6));
        GradientDrawable rfBg = ui.background(justRefreshed ? 0xFFECFDF5 : 0xFFEFF6FF, 10);
        rfBg.setStroke(Math.max(1, dp(0.75f)), justRefreshed ? 0xFFA7F3D0 : 0xFFBFDBFE);
        refreshBtn.setBackground(rfBg);
        refreshBtn.setClickable(!refreshingMyDevices);
        refreshBtn.setFocusable(true);
        refreshBtn.setEnabled(!refreshingMyDevices);
        ui.attachSpringTouch(refreshBtn);
        refreshBtn.setOnClickListener(v -> refreshMyDevicesManual());
        heading.addView(refreshBtn);
        if (!signedIn) {
            TextView loginSyncBtn = text(L10n.tr("登录同步"), 12, true);
            loginSyncBtn.setTextColor(BLUE);
            loginSyncBtn.setGravity(Gravity.CENTER);
            loginSyncBtn.setMinHeight(dp(30));
            loginSyncBtn.setPadding(dp(11), dp(6), dp(11), dp(6));
            GradientDrawable lsBg = ui.background(0xFFEFF6FF, 10);
            lsBg.setStroke(Math.max(1, dp(0.75f)), 0xFFBFDBFE);
            loginSyncBtn.setBackground(lsBg);
            ui.attachSpringTouch(loginSyncBtn);
            loginSyncBtn.setOnClickListener(v -> showAccountAndModeDialog(() -> home("")));
            LinearLayout.LayoutParams lsLp = ui.size(-2, -2);
            lsLp.leftMargin = dp(8);
            heading.addView(loginSyncBtn, lsLp);
        }
        cloudDevicesBox.addView(heading);
        String syncErr = publicAccount != null ? publicAccount.lastDevicesError() : "";
        if (!syncErr.isEmpty()) {
            ui.gap(cloudDevicesBox, 8);
            LinearLayout errBar = row();
            errBar.setGravity(Gravity.CENTER_VERTICAL);
            errBar.setPadding(dp(12), dp(8), dp(10), dp(8));
            GradientDrawable errBg = ui.background(0xFFFFF7ED, 11);
            errBg.setStroke(Math.max(1, dp(1)), 0xFFFED7AA);
            errBar.setBackground(errBg);
            TextView errTxt = text(syncErr, 12, false);
            errTxt.setTextColor(0xFF9A3412);
            errBar.addView(errTxt, new LinearLayout.LayoutParams(0, -2, 1f));
            TextView fixBtn = text(publicAccount.isLastDevicesAuthExpired() ? L10n.tr("重新登录") : L10n.tr("重试"), 11, true);
            fixBtn.setTextColor(BLUE);
            fixBtn.setPadding(dp(10), dp(4), dp(10), dp(4));
            fixBtn.setBackground(ui.background(Color.WHITE, 9));
            fixBtn.setOnClickListener(v -> {
                if (publicAccount.isLastDevicesAuthExpired()) {
                    publicAccount.expireSessionForRelogin();
                    publicAccount.probeCrossAppSso();
                    showAccountAndModeDialog(() -> home(""));
                } else {
                    refreshMyDevicesManual();
                }
            });
            LinearLayout.LayoutParams fLp = ui.size(-2, -2);
            fLp.leftMargin = dp(8);
            errBar.addView(fixBtn, fLp);
            cloudDevicesBox.addView(errBar, ui.size(-1, -2));
        }
        ui.gap(cloudDevicesBox, 12);
        if (list.isEmpty()) {
            LinearLayout empty = column();
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(dp(24), dp(28), dp(24), dp(28));
            empty.addView(ui.icon("desktop", 0xFF94A3B8), ui.size(34, 34));
            ui.gap(empty, 10);
            TextView emptyTitle = text(L10n.tr("暂无设备"), 15, true);
            emptyTitle.setGravity(Gravity.CENTER);
            empty.addView(emptyTitle);
            ui.gap(empty, 6);
            TextView emptyHint = text(signedIn
                    ? L10n.tr("在电脑端登录同一云磁账号，或输入 9 位 ID 连接过的设备会自动显示在这里。")
                    : L10n.tr("输入 9 位设备 ID 连接后将自动保存在这里，登录云磁账号可跨端同步设备。"), 12, false);
            emptyHint.setTextColor(SECONDARY);
            emptyHint.setGravity(Gravity.CENTER);
            empty.addView(emptyHint);
            cloudDevicesBox.addView(ui.shadowCard(empty, 20));
            return;
        }
        int cols = getResources().getDisplayMetrics().widthPixels >= dp(600) ? 3 : 2;
        LinearLayout grid = column();
        for (int i = 0; i < list.size(); i += cols) {
            LinearLayout gridRow = row();
            for (int c = 0; c < cols; c++) {
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1f);
                if (c > 0) lp.leftMargin = dp(12);
                if (i + c < list.size()) {
                    gridRow.addView(cloudVisualCard(list.get(i + c)), lp);
                } else {
                    gridRow.addView(new View(this), lp);
                }
            }
            LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(-1, -2);
            if (i > 0) rp.topMargin = dp(12);
            grid.addView(gridRow, rp);
        }
        cloudDevicesBox.addView(grid, ui.size(-1, -2));
    }

    private void refreshMyDevicesManual() {
        if (refreshingMyDevices) return;
        refreshingMyDevices = true;
        myDevicesRefreshedUntil = 0L;
        if ("home".equals(page)) renderCloudDevices();
        verifySignaling();
        long now = android.os.SystemClock.elapsedRealtime();
        updatePresenceWatchList(now);
        recentPresence.forceRefresh(now);
        if (publicAccount != null && publicAccount.isSignedIn()) {
            publicAccount.fetchDevices(ignored -> {
                long doneAt = android.os.SystemClock.elapsedRealtime();
                refreshingMyDevices = false;
                myDevicesRefreshedUntil = doneAt + 1600L;
                updatePresenceWatchList(doneAt);
                recentPresence.forceRefresh(doneAt);
                syncHistoryToCloudDevices();
                if ("home".equals(page)) renderCloudDevices();
                String err = publicAccount.lastDevicesError();
                toast((err == null || err.isEmpty()) ? L10n.tr("设备列表与在线状态已刷新") : err);
                mainHandler.postDelayed(() -> {
                    if (myDevicesRefreshedUntil > 0L && android.os.SystemClock.elapsedRealtime() >= myDevicesRefreshedUntil) {
                        myDevicesRefreshedUntil = 0L;
                        if ("home".equals(page)) renderCloudDevices();
                    }
                }, 1650L);
            });
        } else {
            mainHandler.postDelayed(() -> {
                long doneAt = android.os.SystemClock.elapsedRealtime();
                refreshingMyDevices = false;
                myDevicesRefreshedUntil = doneAt + 1600L;
                updatePresenceWatchList(doneAt);
                recentPresence.forceRefresh(doneAt);
                if ("home".equals(page)) renderCloudDevices();
                toast(L10n.tr("设备列表与在线状态已刷新"));
                mainHandler.postDelayed(() -> {
                    if (myDevicesRefreshedUntil > 0L && android.os.SystemClock.elapsedRealtime() >= myDevicesRefreshedUntil) {
                        myDevicesRefreshedUntil = 0L;
                        if ("home".equals(page)) renderCloudDevices();
                    }
                }, 1650L);
            }, 320L);
        }
    }

    private void showCrossServerConnectDialog() {
        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];
        card.addView(ui.dialogHeader(
                ui.iconBadge("desktop", 38, 12, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                38, L10n.tr("跨服远程连接"),
                L10n.tr("连接不同服务器上的设备（官方 ↔ 自有 / 自有 A ↔ 自有 B）"),
                () -> { if (ref[0] != null) ref[0].dismiss(); }));
        ui.gap(card, 10);

        LinearLayout tipBox = column();
        tipBox.setPadding(dp(12), dp(9), dp(12), dp(9));
        GradientDrawable tipBg = ui.background(0xFFF0F7FF, 11);
        tipBg.setStroke(Math.max(1, dp(0.75f)), 0xFFBFDBFE);
        tipBox.setBackground(tipBg);
        TextView tipTxt = text(L10n.tr("提示：同一云磁账号下的设备无需手动填跨服信息，直接点击首页下方「我的设备」卡片即可自动跨服连接。"), 11, false);
        tipTxt.setTextColor(0xFF1E40AF);
        tipBox.addView(tipTxt);
        card.addView(tipBox, ui.size(-1, -2));
        ui.gap(card, 12);

        // Mode switcher: 0 = One-time Cross-Server Code, 1 = Specify Remote Server + 9-digit ID
        final int[] tab = {0};
        LinearLayout seg = row();
        seg.setPadding(dp(3), dp(3), dp(3), dp(3));
        seg.setBackground(ui.background(0xFFEEF2F7, 11));
        TextView tabPass = text(L10n.tr("一次性跨服码"), 12, true);
        tabPass.setGravity(Gravity.CENTER);
        tabPass.setMinHeight(dp(34));
        TextView tabCustom = text(L10n.tr("指定对端服务器"), 12, true);
        tabCustom.setGravity(Gravity.CENTER);
        tabCustom.setMinHeight(dp(34));
        seg.addView(tabPass, new LinearLayout.LayoutParams(0, dp(34), 1f));
        seg.addView(tabCustom, new LinearLayout.LayoutParams(0, dp(34), 1f));
        card.addView(seg, ui.size(-1, 40));
        ui.gap(card, 12);

        LinearLayout bodySlot = column();
        card.addView(bodySlot, ui.size(-1, -2));

        Runnable renderBody = new Runnable() {
            @Override public void run() {
                tabPass.setBackground(tab[0] == 0 ? ui.background(Color.WHITE, 9) : null);
                tabPass.setTextColor(tab[0] == 0 ? BLUE : SECONDARY);
                tabCustom.setBackground(tab[0] == 1 ? ui.background(Color.WHITE, 9) : null);
                tabCustom.setTextColor(tab[0] == 1 ? BLUE : SECONDARY);
                bodySlot.removeAllViews();

                if (tab[0] == 0) {
                    TextView desc = text(L10n.tr("请对方在 YunDesk 点击「一次性跨服码」生成并发送给您（格式如 YD-XXXX-XXXX）："), 12, false);
                    desc.setTextColor(SECONDARY);
                    bodySlot.addView(desc);
                    ui.gap(bodySlot, 8);
                    LinearLayout passRow = row();
                    EditText passInput = field("YD-XXXX-XXXX", InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS);
                    GradientDrawable pfBg = ui.background(MobileUi.SURFACE_SUBTLE, 12);
                    pfBg.setStroke(dp(1), LINE);
                    passInput.setBackground(pfBg);
                    passRow.addView(passInput, new LinearLayout.LayoutParams(0, dp(46), 1f));
                    TextView pasteBtn = ui.secondaryButton(L10n.tr("粘贴"), BLUE, () -> {
                        android.content.ClipboardManager cm = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                        if (cm != null && cm.hasPrimaryClip() && cm.getPrimaryClip() != null && cm.getPrimaryClip().getItemCount() > 0) {
                            CharSequence cs = cm.getPrimaryClip().getItemAt(0).getText();
                            if (cs != null) {
                                String clip = cs.toString().trim();
                                java.util.regex.Matcher m = java.util.regex.Pattern.compile("(?i)YD-[A-Z0-9]{4}-[A-Z0-9]{4}").matcher(clip);
                                passInput.setText(m.find() ? m.group().toUpperCase(java.util.Locale.US) : clip);
                            }
                        }
                    });
                    LinearLayout.LayoutParams pLp = ui.size(-2, 46);
                    pLp.leftMargin = dp(8);
                    pasteBtn.setPadding(dp(14), 0, dp(14), 0);
                    passRow.addView(pasteBtn, pLp);
                    bodySlot.addView(passRow, ui.size(-1, 46));
                    ui.gap(bodySlot, 14);
                    TextView goPass = ui.primary(L10n.tr("立即跨服连接"), () -> {
                        String val = passInput.getText().toString().trim();
                        if (val.isEmpty()) {
                            passInput.setError(L10n.tr("请输入一次性跨服码"));
                            return;
                        }
                        if (ref[0] != null) ref[0].dismiss();
                        promptConnection(val);
                    });
                    goPass.setMinHeight(dp(46));
                    bodySlot.addView(goPass, ui.size(-1, 46));
                } else {
                    final boolean[] targetIsOfficial = {!isUsingOfficialPublicService()};
                    LinearLayout srvModeRow = row();
                    TextView optOfficial = text(L10n.tr("对端在官方公共服务"), 12, true);
                    optOfficial.setGravity(Gravity.CENTER);
                    optOfficial.setPadding(dp(8), dp(8), dp(8), dp(8));
                    TextView optSelf = text(L10n.tr("对端在其他自有服务器"), 12, true);
                    optSelf.setGravity(Gravity.CENTER);
                    optSelf.setPadding(dp(8), dp(8), dp(8), dp(8));
                    srvModeRow.addView(optOfficial, new LinearLayout.LayoutParams(0, dp(36), 1f));
                    srvModeRow.addView(new View(MainActivity.this), new LinearLayout.LayoutParams(dp(8), 1));
                    srvModeRow.addView(optSelf, new LinearLayout.LayoutParams(0, dp(36), 1f));
                    bodySlot.addView(srvModeRow, ui.size(-1, 36));
                    ui.gap(bodySlot, 10);

                    LinearLayout selfHostBox = column();
                    EditText hostInput = field(L10n.tr("对端域名 / IP 或粘贴 YDS- 加密码"), InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
                    GradientDrawable hfBg = ui.background(MobileUi.SURFACE_SUBTLE, 12);
                    hfBg.setStroke(dp(1), LINE);
                    hostInput.setBackground(hfBg);
                    EditText portInput = field("9099", InputType.TYPE_CLASS_NUMBER);
                    portInput.setText("9099");
                    GradientDrawable prBg = ui.background(MobileUi.SURFACE_SUBTLE, 12);
                    prBg.setStroke(dp(1), LINE);
                    portInput.setBackground(prBg);
                    LinearLayout hpRow = row();
                    hpRow.addView(hostInput, new LinearLayout.LayoutParams(0, dp(44), 1f));
                    LinearLayout.LayoutParams portLp = ui.size(86, 44);
                    portLp.leftMargin = dp(8);
                    hpRow.addView(portInput, portLp);
                    selfHostBox.addView(hpRow, ui.size(-1, 44));
                    selfHostBox.addView(new View(MainActivity.this), ui.size(-1, 10));
                    bodySlot.addView(selfHostBox, ui.size(-1, -2));

                    EditText peerInput = field(L10n.tr("对端 9 位设备 ID"), InputType.TYPE_CLASS_NUMBER);
                    GradientDrawable idfBg = ui.background(MobileUi.SURFACE_SUBTLE, 12);
                    idfBg.setStroke(dp(1), LINE);
                    peerInput.setBackground(idfBg);
                    bodySlot.addView(peerInput, ui.size(-1, 46));

                    Runnable syncTargetType = () -> {
                        GradientDrawable b1 = ui.background(targetIsOfficial[0] ? MobileUi.BLUE_SOFT : MobileUi.SURFACE_SUBTLE, 10);
                        b1.setStroke(Math.max(1, dp(1)), targetIsOfficial[0] ? BLUE : LINE);
                        optOfficial.setBackground(b1);
                        optOfficial.setTextColor(targetIsOfficial[0] ? BLUE : SECONDARY);

                        GradientDrawable b2 = ui.background(!targetIsOfficial[0] ? MobileUi.BLUE_SOFT : MobileUi.SURFACE_SUBTLE, 10);
                        b2.setStroke(Math.max(1, dp(1)), !targetIsOfficial[0] ? BLUE : LINE);
                        optSelf.setBackground(b2);
                        optSelf.setTextColor(!targetIsOfficial[0] ? BLUE : SECONDARY);
                        selfHostBox.setVisibility(targetIsOfficial[0] ? View.GONE : View.VISIBLE);
                    };
                    optOfficial.setOnClickListener(v -> { targetIsOfficial[0] = true; syncTargetType.run(); });
                    optSelf.setOnClickListener(v -> { targetIsOfficial[0] = false; syncTargetType.run(); });
                    syncTargetType.run();

                    ui.gap(bodySlot, 14);
                    TextView goCustom = ui.primary(L10n.tr("立即跨服连接"), () -> {
                        String digits = peerInput.getText().toString().replaceAll("[^0-9]", "");
                        if (digits.length() != 9) {
                            peerInput.setError(L10n.tr("请输入 9 位设备 ID"));
                            return;
                        }
                        String tHost;
                        int tPort;
                        if (targetIsOfficial[0]) {
                            tHost = PublicAccountManager.OFFICIAL_HOST;
                            tPort = PublicAccountManager.OFFICIAL_PORT;
                        } else {
                            String rawTarget = hostInput.getText().toString().trim();
                            if (rawTarget.isEmpty()) {
                                hostInput.setError(L10n.tr("请填写对端服务器地址或 YDS- 加密码"));
                                return;
                            }
                            ServerEndpointShield.Endpoint dec = ServerEndpointShield.decrypt(rawTarget);
                            if (dec != null) {
                                tHost = dec.host;
                                tPort = dec.port;
                            } else if (ServerEndpointShield.containsToken(rawTarget) || rawTarget.startsWith("YDS-")) {
                                hostInput.setError(L10n.tr("加密接入码无效或已损坏"));
                                return;
                            } else {
                                tHost = rawTarget;
                                try {
                                    tPort = Integer.parseInt(portInput.getText().toString().trim());
                                } catch (Exception e) {
                                    tPort = 9099;
                                }
                                if (tPort < 1 || tPort > 65535) {
                                    portInput.setError(L10n.tr("端口无效"));
                                    return;
                                }
                            }
                        }
                        if (ref[0] != null) ref[0].dismiss();
                        sessionEphemeralPass = false;
                        promptConnection(digits, tHost, tPort);
                    });
                    goCustom.setMinHeight(dp(46));
                    bodySlot.addView(goCustom, ui.size(-1, 46));
                }
            }
        };
        tabPass.setOnClickListener(v -> { tab[0] = 0; renderBody.run(); });
        tabCustom.setOnClickListener(v -> { tab[0] = 1; renderBody.run(); });
        renderBody.run();

        ref[0] = ui.showCardDialog(this, card, true);
    }

    private void promptConnection(String rawInput){
        if (PublicAccountManager.isCrossServerPassCode(rawInput)) {
            hideKeyboard();
            toast(L10n.tr("正在兑换一次性跨服凭证…"));
            publicAccount.resolveCrossServerPass(rawInput, parsed -> {
                if (parsed == null || !parsed.valid) {
                    toast(L10n.tr("一次性跨服凭证已失效或已被使用"));
                    return;
                }
                sessionEphemeralPass = true;
                promptConnection(parsed.peerId, parsed.signalHost, parsed.signalPort);
            });
            return;
        }
        sessionEphemeralPass = false;
        PublicAccountManager.ParsedTarget parsed = PublicAccountManager.parseConnectTarget(rawInput);
        if (!parsed.valid) {
            if (remote != null) { remote.setError(L10n.tr("请输入 9 位设备 ID 或一次性跨服码 (YD-XXXX-XXXX)")); remote.requestFocus(); }
            else toast(L10n.tr("请输入 9 位设备 ID 或一次性跨服码"));
            return;
        }
        String targetHost = parsed.hasOverride ? parsed.signalHost : "";
        int targetPort = parsed.hasOverride ? parsed.signalPort : 0;
        if (targetHost.isEmpty()) {
            for (PublicAccountManager.CloudDevice d : buildMergedMyDevices()) {
                if (parsed.peerId.equals(d.peerId) && d.signalHost != null && !d.signalHost.isEmpty() && d.signalPort > 0) {
                    if (!d.signalHost.equalsIgnoreCase(host) || d.signalPort != port) {
                        targetHost = d.signalHost;
                        targetPort = d.signalPort;
                        if (d.online) break;
                    }
                }
            }
        }
        promptConnection(parsed.peerId, targetHost, targetPort);
    }

    private void promptConnection(String peerId, String overrideHost, int overridePort){
        if (session != null || (passwordDialog != null && passwordDialog.isShowing()) ||
                (privacyDialog != null && privacyDialog.isShowing())) return;
        hideKeyboard();
        final String target = peerId == null ? "" : peerId.replaceAll("[^0-9]", "");
        if (!target.matches("[0-9]{9}")) {
            if (remote != null) { remote.setError(L10n.tr("请输入 9 位设备 ID")); remote.requestFocus(); }
            return;
        }
        sessionTargetHost = (overrideHost != null) ? overrideHost.trim() : "";
        sessionTargetPort = (sessionTargetHost.isEmpty() || overridePort <= 0) ? 0 : overridePort;
        if (!preferences.getBoolean("networkConsent",false)){consent(()->connectOrPrompt(target));return;}
        connectOrPrompt(target);
    }
    private void connectOrPrompt(String id){
        String sk = effectiveSessionServerKey();
        expectedHostKey=history.fingerprint(sk,id);
        String stored = "";
        if (!sessionEphemeralPass && publicAccount != null && publicAccount.isSignedIn()) {
            for (PublicAccountManager.CloudDevice d : publicAccount.cloudDevices()) {
                if (id.equals(d.peerId) && d.mutualToken != null && !d.mutualToken.isEmpty()) {
                    String unsealed = ServerEndpointShield.unsealMutualPass(
                            publicAccount.signedInEmail(), id, d.mutualToken);
                    if (!unsealed.isEmpty()) {
                        stored = unsealed;
                        break;
                    }
                }
            }
        }
        if (stored.isEmpty()) {
            try{stored=history.password(sk,id);}catch(Exception error){passwordSheet(id,L10n.tr("已保存密码无法读取，请重新输入"),true);return;}
        }
        if(!stored.isEmpty()){rememberPassword=true;begin(id,stored,true);return;}
        boolean remember=history.remembersPassword(sk,id);
        passwordSheet(id,remember?L10n.tr("已保存的密码未能保留，请重新输入一次"):"",remember);
    }
    private void consent(Runnable accepted){
        if(privacyDialog!=null&&privacyDialog.isShowing())return;
        Dialog dialog=new PrivacyConsentDialog(this,ui,()->{
            preferences.edit().putBoolean("networkConsent",true).apply();appUpdates.setEnabled(foreground);renderSignaling();ensureSignaling();accepted.run();
        });
        privacyDialog=dialog;dialog.setOnDismissListener(d->{if(privacyDialog==dialog)privacyDialog=null;});dialog.show();
    }
    private void passwordSheet(String id,String error,boolean rememberDefault){
        Dialog dialog=new Dialog(this);passwordDialog=dialog;LinearLayout sheet=column();sheet.setPadding(dp(22),dp(12),dp(22),dp(22));sheet.setBackground(ui.background(BACKGROUND,24));
        View handle=new View(this);handle.setBackground(ui.background(0xFFC6C6CB,3));LinearLayout.LayoutParams hp=ui.size(36,5);hp.gravity=Gravity.CENTER;sheet.addView(handle,hp);ui.gap(sheet,18);
        LinearLayout header=row(),titles=column();titles.addView(text(L10n.tr("连接远程桌面"),21,true));ui.gap(titles,4);TextView subtitle=text(L10n.format("对端 ID  {0}",formatId(id)),14,false);subtitle.setTextColor(SECONDARY);titles.addView(subtitle);header.addView(titles,new LinearLayout.LayoutParams(0,-2,1));header.addView(ui.iconButton("close",L10n.tr("关闭"),dialog::dismiss),ui.size(36,36));sheet.addView(header);ui.gap(sheet,16);
        LinearLayout passwordRow=row();ui.card(passwordRow,12);
        EditText password=field(L10n.tr("输入访问密码"),InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_PASSWORD);
        password.setBackgroundColor(Color.TRANSPARENT);
        password.setFocusable(true);password.setFocusableInTouchMode(true);
        password.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        passwordRow.addView(password,new LinearLayout.LayoutParams(0,dp(52),1));
        View eye=ui.iconButton("eye",L10n.tr("显示密码"),()->{boolean hidden=password.getTransformationMethod()!=null;password.setTransformationMethod(hidden?null:PasswordTransformationMethod.getInstance());password.setSelection(password.length());});passwordRow.addView(eye,ui.size(44,44));sheet.addView(passwordRow);ui.gap(sheet,16);
        LinearLayout save=row(),saveText=column();saveText.addView(text(L10n.tr("保存密码"),15,true));ui.gap(saveText,3);TextView security=text(L10n.tr("密码将加密保存在本机 Android Keystore 中"),11,false);security.setTextColor(SECONDARY);saveText.addView(security);save.addView(saveText,new LinearLayout.LayoutParams(0,-2,1));Switch remember=new Switch(this);remember.setContentDescription(L10n.tr("保存密码"));save.addView(remember);sheet.addView(save);
        remember.setChecked(rememberDefault);
        Runnable submit=()->{
            if (!dialog.isShowing() || session != null) return;
            String secret=password.getText().toString();
            if(secret.isEmpty()||secret.length()>128||secret.contains("@")){password.setError(L10n.tr("请输入有效访问密码"));password.requestFocus();return;}
            rememberPassword=remember.isChecked();password.setText("");dialog.dismiss();begin(id,secret);
        };
        password.setOnEditorActionListener((v,actionId,event)->{
            if(actionId==android.view.inputmethod.EditorInfo.IME_ACTION_DONE){submit.run();return true;}
            return false;
        });
        ui.gap(sheet,16);TextView connect=ui.primary(L10n.tr("连接"),submit);connect.setContentDescription(L10n.tr("确认连接"));sheet.addView(connect,ui.size(-1,50));
        ScrollView scroll=new ScrollView(this);scroll.setFillViewport(true);scroll.addView(sheet);
        // Ensure the dialog window accepts IME focus and opens the soft keyboard reliably.
        @SuppressWarnings("deprecation") int resizeMode=WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE;
        dialog.setContentView(scroll);
        Window window=dialog.getWindow();
        if(window!=null){
            window.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE|WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
            window.setBackgroundDrawableResource(android.R.color.transparent);
            window.setSoftInputMode(resizeMode|WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
            window.setDimAmount(.25f);
        }
        dialog.show();sizePasswordDialog();
        password.postDelayed(()->{
            if(!dialog.isShowing())return;
            password.requestFocus();
            InputMethodManager imm=(InputMethodManager)getSystemService(INPUT_METHOD_SERVICE);
            if(imm!=null)imm.showSoftInput(password,InputMethodManager.SHOW_IMPLICIT);
            if(!error.isEmpty())password.setError(error);
        },80);
        dialog.setOnDismissListener(d->{password.setText("");if(passwordDialog==dialog)passwordDialog=null;});
    }
    private void sizePasswordDialog(){
        if(passwordDialog==null||passwordDialog.getWindow()==null)return;
        int width=getResources().getConfiguration().screenWidthDp;
        Window window=passwordDialog.getWindow();window.setLayout(width>=600?dp(Math.min(520,width-48)):-1,-2);
        window.setGravity(width>=600?Gravity.CENTER:Gravity.BOTTOM);
    }
    private String expectedHostKey = "";
    private String lastSessionSecret = "";
    private boolean lastSessionSaved = false;
    private long lastLiveFrameMs = 0;
    private boolean sessionBackgrounded = false;
    private Runnable resumeWatchdog;
    private boolean inPlaceReconnecting = false;
    private boolean waitingForNetworkReconnect = false;
    private int reconnectAttempts = 0;
    private static final long[] RECONNECT_BACKOFF_MS = {150L, 400L, 900L, 1800L, 3500L, 6000L};
    private Runnable pendingReconnectTask;
    private Runnable reconnectStallWatchdog;

    private void cancelInPlaceReconnect() {
        inPlaceReconnecting = false;
        waitingForNetworkReconnect = false;
        reconnectAttempts = 0;
        if (pendingReconnectTask != null) {
            mainHandler.removeCallbacks(pendingReconnectTask);
            pendingReconnectTask = null;
        }
        if (reconnectStallWatchdog != null) {
            mainHandler.removeCallbacks(reconnectStallWatchdog);
            reconnectStallWatchdog = null;
        }
    }

    private void startInPlaceReconnect(String title, String subtitle) {
        if (!"session".equals(page) || video == null || controls == null
                || connectedRemote == null || connectedRemote.isEmpty() || isInPictureInPictureMode()) {
            end(subtitle != null ? subtitle : "");
            return;
        }
        if (session != null) {
            session.close();
            session = null;
        }
        ready = false;
        inPlaceReconnecting = true;
        waitingForNetworkReconnect = false;
        reconnectAttempts = 0;
        if (pendingReconnectTask != null) {
            mainHandler.removeCallbacks(pendingReconnectTask);
            pendingReconnectTask = null;
        }
        // Stay silently on the last rendered frame without showing a reconnect overlay.
        if (!connectedRemote.contains(":") && signalState != 1) {
            waitingForNetworkReconnect = true;
            ensureSignaling();
        } else {
            scheduleInPlaceReconnect(RECONNECT_BACKOFF_MS[0]);
        }
    }

    private void scheduleInPlaceReconnect(long delayMs) {
        if (pendingReconnectTask != null) mainHandler.removeCallbacks(pendingReconnectTask);
        pendingReconnectTask = () -> {
            pendingReconnectTask = null;
            attemptInPlaceReconnect();
        };
        mainHandler.postDelayed(pendingReconnectTask, delayMs);
    }

    private void attemptInPlaceReconnect() {
        if (!inPlaceReconnecting || !"session".equals(page) || video == null || controls == null
                || connectedRemote == null || connectedRemote.isEmpty()) return;
        if (!connectedRemote.contains(":") && signalState != 1) {
            waitingForNetworkReconnect = true;
            ensureSignaling();
            return;
        }
        waitingForNetworkReconnect = false;
        if (session != null) {
            session.close();
            session = null;
        }
        ready = false;
        session = new NativeSession(this, effectiveSessionHost(), effectiveSessionPort(), connectedRemote, lastSessionSecret, this);
        session.expectedKey = expectedHostKey;
        session.savedCredential = lastSessionSaved;
        video.replaceSession(session);
        controls.replaceSession(session);
        syncPhoneScreen(false);
        session.start();
        if (!connectedRemote.contains(":") && (signalState == 1 || isCrossServerSession())) {
            session.connectAs(effectiveControllerIdentity());
        }
        // Watchdog: if this silent reconnect attempt stalls in connecting for 12s
        // without becoming ready, close it and schedule the next retry so the
        // screen never stays frozen after network recovery.
        final NativeSession attempted = session;
        if (reconnectStallWatchdog != null) mainHandler.removeCallbacks(reconnectStallWatchdog);
        reconnectStallWatchdog = () -> {
            reconnectStallWatchdog = null;
            if (!inPlaceReconnecting || ready || session != attempted) return;
            reconnectAttempts++;
            long delay = RECONNECT_BACKOFF_MS[Math.min(reconnectAttempts, RECONNECT_BACKOFF_MS.length - 1)];
            scheduleInPlaceReconnect(delay);
        };
        mainHandler.postDelayed(reconnectStallWatchdog, 12000L);
    }

    private void begin(String id,String secret){begin(id,secret,false);}
    private void begin(String id,String secret,boolean saved){
        if (session != null) return;
        lastSessionSecret = secret == null ? "" : secret;
        lastSessionSaved = saved;
        lastLiveFrameMs = android.os.SystemClock.elapsedRealtime();
        sessionBackgrounded = false;
        videoWidth=videoHeight=0;enteredPictureInPicture=false;
        pictureInPicture.disconnect();updatePictureInPicture();
        remoteServiceAvailable=false;receivedFile=null;
        resetRemoteVersionCheck();
        sessionDefaults = defaultsForDevice(id);
        resetVideoSettings();
        String sk = effectiveSessionServerKey();
        previewCapture=previews.begin(sk,id);previewCopying=false;previewAttempts=0;
        connectedRemote=id;pendingPassword=rememberPassword?secret:"";ready=false;muted=false;selectedDisplay=0;hostPlatform="";remoteClipboard="";lastAutoSyncedLocalClip="";displays=new JSONArray();
        if (!sessionEphemeralPass) {
            preferences.edit().putString("lastRemote:"+sk,id).apply();
        }
        boolean crossServer = isCrossServerSession();
        if (!id.contains(":") && !crossServer) {
            ensureSignaling();
            if(signaling==null){pendingPassword="";toast(L10n.tr("请先完成联网授权"));return;}
        }
        session=new NativeSession(this,effectiveSessionHost(),effectiveSessionPort(),id,secret,this);
        session.expectedKey=expectedHostKey;session.savedCredential=saved;
        session.start();
        sessionScreen();
        if (controls != null) {
            String targetLabel = id.contains(":") ? id : (sessionEphemeralPass ? ("ID " + formatId(id) + " · " + L10n.tr("跨服加密直连")) : (crossServer ? ("ID " + formatId(id) + " · " + effectiveSessionHost()) : ("ID  " + formatId(id))));
            String initialStatus = L10n.tr(id.contains(":") ? "正在建立安全连接…" : (crossServer ? "正在跨服直连信令服务器…" : "正在连接信令服务器…"));
            controls.showConnecting(targetLabel, initialStatus);
        }
        if(signalState==1 || crossServer)session.connectAs(effectiveControllerIdentity());
    }
    private void reconnectActiveAttempt() {
        final String targetId = connectedRemote;
        final String secret = lastSessionSecret;
        final boolean saved = lastSessionSaved;
        if (targetId == null || targetId.isEmpty()) {
            ensureSignaling();
            return;
        }
        if ("session".equals(page) && video != null && controls != null) {
            inPlaceReconnecting = true;
            waitingForNetworkReconnect = false;
            reconnectAttempts = 0;
            if (pendingReconnectTask != null) {
                mainHandler.removeCallbacks(pendingReconnectTask);
                pendingReconnectTask = null;
            }
            attemptInPlaceReconnect();
            return;
        }
        end("");
        mainHandler.postDelayed(() -> {
            if (resumed && session == null) begin(targetId, secret, saved);
        }, 120);
    }
    private long lastKeyframeTapMs = 0;
    private void handleConnectLogoTap() {
        long now = android.os.SystemClock.uptimeMillis();
        if (now - lastKeyframeTapMs < 400) return;
        lastKeyframeTapMs = now;
        if (ready && session != null) {
            session.requestKeyFrame();
            if (videoSettings.failed) updateVideoSettings(videoSettings.lastRequested, videoSettings.lastSaveFields);
        } else if (!connectedRemote.contains(":") && signalState != 1) {
            stopSignaling();
            ensureSignaling();
        } else if (signalState == 1 && session != null && !ready && !localIdentity.isEmpty()) {
            session.connectAs(localIdentity);
        }
    }
    private long lastRemoteTapMs = 0;
    private void maybeAutoOpenKeyboard() {
        if (session == null || session.isViewOnly() || controls == null || !ready) return;
        if (video != null && video.selectingText()) return;
        if (session.cursorShape == 7) {
            controls.openSystemKeyboard();
        }
    }
    /** Tablets, multi-window and picture-in-picture follow the system orientation. */
    private boolean sessionOrientationControllable() {
        return !isInMultiWindowMode() && !isInPictureInPictureMode();
    }
    private void applySessionOrientation() {
        RemoteOrientation.apply(this, RemoteOrientation.mode(sessionDefaults, preferences),
                sessionOrientationControllable());
    }

    private void sessionScreen(){
        installRoot("session",true);
        applySessionOrientation();
        video=new RemoteVideoView(this,session);
        if (videoWidth == 0 || videoHeight == 0) video.setAlpha(0f);
        video.setOnDragListener(this::handleSessionFileDrop);
        updateCursorDesktopSize();
        video.setCursor(session.cursorShape, session.cursorBitmap);
        video.setSessionGestureExclusion(!isInMultiWindowMode() && !isInPictureInPictureMode());
        video.setRelative(sessionDefaults.getBoolean("relativeMouse",true));
        video.setMouseBarFollowsPointer(sessionDefaults.getBoolean(MOUSE_BAR_FOLLOWS_POINTER, false));
        video.setFixedPicture(sessionDefaults.getBoolean(FIXED_PICTURE, false));
        VirtualMousePreference virtualMousePreference = new VirtualMousePreference(sessionDefaults);
        // Video, cursor and touch input must share the area inside system bars
        // and display cutouts; fitting to the outer canvas hides image edges.
        safeArea.addView(video,0,new FrameLayout.LayoutParams(-1,-1));
        controls=new SessionControls(this,ui,video::setKeyboardInset,new SessionControls.Actions(){
            public void disconnect(){confirmDisconnect();}public void display(){selectDisplay();}public void clipboard(){MainActivity.this.clipboard();}public void sessionChat(){MainActivity.this.sessionChat();}public void remoteTerminal(){openInSessionTerminal();}
            public void unlockPassword(){sendOrEditUnlockPassword(false);}
            public void editUnlockPassword(){sendOrEditUnlockPassword(true);}
            public boolean remotePortrait(){return remoteMacPortrait;}
            public void toggleRemotePortrait(){toggleRemoteMacPortrait();}
            public void toggleTransferPause(){MainActivity.this.toggleTransferPause();}
            public void cancelTransfer(){MainActivity.this.cancelActiveTransfer();}
            public void showRemoteDesktop(){MainActivity.this.showRemoteDesktop();}
            public void reshareLastFile(){MainActivity.this.reshareLastReceivedFile();}
            public void switchRemoteIme(){MainActivity.this.switchRemoteIme();}
            public void bootSettings(){MainActivity.this.openRemoteBootSettings();}
            public void pickFiles(){pickLocalFilesToUpload();}
            public void sendFile(){chooseFile();}public void saveFile(){saveReceivedFile();}public void secureAttention(){MainActivity.this.secureAttention();}
            public void releasePhysicalKeys(){ releaseKeys(); }
            public void togglePrivacy(){if(ready&&session!=null)session.togglePrivacy();}
            public void key(int code){sendKeyChord(code);}
            public boolean textEdit(int count,String value){return sendTextEdit(count,value);}
            public void chord(int code,int[] modifiers){sendKeyChord(code,modifiers);}public void shortcut(int code){MainActivity.this.shortcut(code);}public void text(String value){sendText(value);}
            public void mute(){muted=!muted;if(session!=null)session.control(2,muted?0:1);controls.setMuted(muted);}
            public void mouse(){boolean relative=!sessionDefaults.getBoolean("relativeMouse",true);sessionDefaults.edit().putBoolean("relativeMouse",relative).apply();video.setRelative(relative);controls.setRelative(relative);}
            public void virtualMouse(){controls.setVirtualMouseVisible(virtualMousePreference.toggle());}
            public int orientationMode() { return RemoteOrientation.mode(sessionDefaults, preferences); }
            public void setOrientationMode(int mode) {
                sessionDefaults.edit().putInt(RemoteOrientation.MODE, mode).apply();
                applySessionOrientation();
            }
            public boolean orientationAvailable() { return sessionOrientationControllable(); }
            public void displayResolution(RemoteDisplayResolutions.Mode mode){updateDisplayResolution(mode);}
            public void videoSettings(int field, int value) {
                RemoteVideoSettings.Values old = MainActivity.this.videoSettings.selection;
                RemoteVideoSettings.Values requested = new RemoteVideoSettings.Values(
                        field == 0 ? value : old.quality, field == 1 ? value : old.frameRate,
                        field == 2 ? value : old.preference);
                int saveFields = field == 0 ? RemoteVideoSettings.SAVE_QUALITY
                        : field == 1 ? RemoteVideoSettings.SAVE_FRAME_RATE : RemoteVideoSettings.SAVE_PREFERENCE;
                updateVideoSettings(requested, saveFields);
            }
            public void retryVideoSettings() {
                if (videoSettings.failed) updateVideoSettings(videoSettings.lastRequested, videoSettings.lastSaveFields);
            }
            public void requestKeyFrame() { handleConnectLogoTap(); }
            public void cancelConnecting() {
                if (!ready || inPlaceReconnecting) end("");
                else confirmDisconnect();
            }
            public void reconnect() { reconnectActiveAttempt(); }
        });controls.setHostPlatform(hostPlatform);controls.setRelative(sessionDefaults.getBoolean("relativeMouse",true));controls.setMuted(muted);controls.videoSettings(videoSettings);controls.displayResolutions(displayResolutions,selectedDisplay);root.addView(controls,new LinearLayout.LayoutParams(-1,-1));getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        controls.setVirtualMouseVisible(virtualMousePreference.visible());
        controls.attachGamePad(session,video,sessionDefaults);
        video.videoBottomChanged = controls::videoBottomChanged;
        controls.attachMouseBar(safeArea,safeArea.indexOfChild(root),new VirtualMouseBar(ui,video.mouseInput));
        privacyChanged();
        video.remoteFocusChanged=()->{
            if(controls!=null)controls.resetKeyboardContext();
            lastRemoteTapMs=android.os.SystemClock.elapsedRealtime();
            maybeAutoOpenKeyboard();
            mainHandler.postDelayed(this::maybeAutoOpenKeyboard, 90);
            mainHandler.postDelayed(this::maybeAutoOpenKeyboard, 220);
            mainHandler.postDelayed(this::maybeAutoOpenKeyboard, 420);
        };
        controls.requestApplyInsets();
        video.addOnLayoutChangeListener((view,left,top,right,bottom,oldLeft,oldTop,oldRight,oldBottom)->{
            if(!pictureInPictureUi&&!isInPictureInPictureMode())updatePictureInPicture();
            measurePhoneScreen();
        });
        if (ready) {
            pictureInPicture.connected();
            updatePictureInPicture();
        }
        if (videoWidth > 0 && videoHeight > 0 && controls != null) {
            controls.onFirstFrame(video);
        }
        syncKeyboardCapture();
        syncPhoneScreen(false);
    }
    @Override public void phoneChanged(boolean turnedOn) { syncPhoneScreen(turnedOn); }
    /** The state belongs to the connection. Bring the views, which can be newer or older, in line with it. */
    private void syncPhoneScreen(boolean turnedOn) {
        if (session == null || video == null || controls == null) return;
        boolean on = session.phone.on();
        video.setPhoneScreen(on);
        controls.phoneChanged();
        if (on && (turnedOn || selectedDisplay != 0)) switchRemoteDisplay(0);
        measurePhoneScreen();
    }
    private void measurePhoneScreen() {
        if (session == null || video == null || video.getWidth() == 0 || pictureInPictureUi || isInPictureInPictureMode()) return;
        // Before Android 11 the keyboard shrinks the picture. That is not a new screen size.
        if (android.os.Build.VERSION.SDK_INT < 30 && controls != null && controls.keyboardShown()) return;
        float density = getResources().getDisplayMetrics().density;
        session.phone.measure(video.getWidth() / density, video.getHeight() / density);
    }
    private boolean remoteMacPortrait;
    private Boolean remoteFramePortrait;
    private int videoDisplayId = -1;

    private void toggleRemoteMacPortrait() {
        if (!ready || session == null || session.isViewOnly() || session.phone.on()) return;
        session.toggleRemoteDisplayOrientation(selectedDisplay);
    }

    private void setRemoteMacPortrait(boolean portrait) {
        if (remoteMacPortrait == portrait) return;
        remoteMacPortrait = portrait;
        if (controls != null) controls.refreshQuickDock();
    }

    private void syncRemoteOrientationFromDisplay() {
        if (remoteFramePortrait != null) return;
        RemoteDisplayResolutions.Display display = displayResolutions.display(selectedDisplay);
        if (display != null) {
            setRemoteMacPortrait(display.current.height > display.current.width);
            return;
        }
        JSONObject geometry = displays.optJSONObject(selectedDisplay);
        if (geometry != null) {
            int width = geometry.optInt("right") - geometry.optInt("left");
            int height = geometry.optInt("bottom") - geometry.optInt("top");
            if (width > 0 && height > 0) setRemoteMacPortrait(height > width);
        }
    }

    private void receiveRemoteOrientation(JSONObject message) {
        if (!ready || session == null || session.isViewOnly() ||
                !Integer.valueOf(selectedDisplay).equals(message.opt("display_id")) ||
                !(message.opt("orientation") instanceof Integer) ||
                !(message.opt("accepted") instanceof Boolean)) return;
        int orientation = message.optInt("orientation", -1);
        if (orientation != 0 && orientation != 90 && orientation != 180 && orientation != 270) return;
        if (message.optBoolean("accepted")) {
            setRemoteMacPortrait(orientation == 90 || orientation == 270);
        } else {
            toast(L10n.tr("指令发送失败，请重试"));
        }
    }
    private String unlockKey() {
        return "unlock:" + serverKey() + ":" + connectedRemote;
    }
    private void sendUnlockText(String pwd) {
        if (!ready || session == null || pwd == null || pwd.isEmpty()) return;
        session.autoUnlock(pwd, false);
        toast("已发送开机 / 锁屏解锁密码");
    }
    private void sendOrEditUnlockPassword(boolean forceEdit) {
        if (!ready || session == null || connectedRemote.isEmpty()) return;
        String saved = "";
        try { saved = new SecretStore(this).get(unlockKey()); } catch (Exception ignored) { }
        if (!forceEdit && saved != null && !saved.isEmpty()) {
            sendUnlockText(saved);
            return;
        }
        android.widget.EditText input = new android.widget.EditText(this);
        input.setInputType(android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD);
        input.setHint("输入远端 Mac / Win 开机或锁屏密码");
        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];
        card.addView(ui.dialogHeader(
                ui.iconBadge("key", 40, 13, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                40, L10n.tr("记住开机 / 锁屏密码"),
                L10n.tr("点底部「解锁」一键输入，长按可随时修改"),
                () -> { if (ref[0] != null) ref[0].dismiss(); }));
        ui.gap(card, 12);
        input.setTextColor(INK);
        input.setHintTextColor(0xFF94A3B8);
        input.setTextSize(15f);
        input.setPadding(dp(14), dp(11), dp(14), dp(11));
        GradientDrawable inputBg = ui.background(MobileUi.SURFACE_SUBTLE, 14);
        inputBg.setStroke(Math.max(1, dp(0.75f)), LINE);
        input.setBackground(inputBg);
        if (saved != null && !saved.isEmpty()) input.setText(saved);
        input.setSelection(input.getText().length());
        card.addView(input, new LinearLayout.LayoutParams(-1, dp(46)));
        if (saved != null && !saved.isEmpty()) {
            ui.gap(card, 10);
            TextView clearBtn = ui.dangerButton(L10n.tr("清除已保存的密码"), false, () -> {
                try { new SecretStore(this).put(unlockKey(), ""); } catch (Exception ignored) { }
                if (ref[0] != null) ref[0].dismiss();
                toast(L10n.tr("已清除已保存的开机密码"));
            });
            clearBtn.setMinHeight(dp(38));
            card.addView(clearBtn, new LinearLayout.LayoutParams(-1, dp(38)));
        }
        ui.gap(card, 14);
        LinearLayout btns = row();
        btns.addView(ui.secondaryButton(L10n.tr("取消"), INK, () -> { if (ref[0] != null) ref[0].dismiss(); }),
                new LinearLayout.LayoutParams(0, dp(44), 1));
        btns.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
        TextView okBtn = ui.primary(L10n.tr("保存并一键输入"), () -> {
            String pwd = input.getText().toString();
            if (pwd.isEmpty()) return;
            try { new SecretStore(this).put(unlockKey(), pwd); } catch (Exception ignored) { }
            if (ref[0] != null) ref[0].dismiss();
            sendUnlockText(pwd);
        });
        okBtn.setMinHeight(dp(44));
        btns.addView(okBtn, new LinearLayout.LayoutParams(0, dp(44), 1.3f));
        card.addView(btns);
        AlertDialog dlg = ui.showCardDialog(this, card, true);
        ref[0] = dlg;
        if (dlg.getWindow() != null) {
            dlg.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
        }
        input.postDelayed(() -> {
            input.requestFocus();
            android.view.inputmethod.InputMethodManager imm = getSystemService(android.view.inputmethod.InputMethodManager.class);
            if (imm != null) imm.showSoftInput(input, 0);
        }, 120);
    }

    private void confirmDisconnect(){
        disconnectDialog=ui.showConfirmCard(this,"close",true,
            L10n.tr("断开远程连接？"),L10n.tr("断开后将返回首页"),
            null,null,L10n.tr("取消"),null,L10n.tr("断开连接"),()->end(""));
    }
    private void end(String reason){
        cancelInPlaceReconnect();
        transferPaused = false;
        transferActiveName = "";
        transferLastProgress = 0;
        remoteMacPortrait = false;
        remoteFramePortrait = null;
        videoDisplayId = -1;
        releaseKeys();
        dismissPrivacyUnlockDialog();
        if(backgroundSession!=null){BackgroundSession retained=backgroundSession;backgroundSession=null;retained.detach(this);retained.finish(reason);}
        boolean closeWindow=isInPictureInPictureMode();
        pictureInPicture.disconnect();updatePictureInPicture();
        if(controls!=null)controls.cancelMouseInput();if(video!=null)video.releaseMouse();
        mainHandler.removeCallbacks(documentTimeout);documentSession=null;documentToSave=null;receivedFile=null;remoteServiceAvailable=false;
        resetRemoteVersionCheck();
        sessionDefaults = preferences;
        resetVideoSettings();
        previewCapture=null;previewCopying=false;
        if(progressDialog!=null){progressDialog.dismiss();progressDialog=null;}
        if(session!=null){session.close();session=null;}
        if(!foreground)stopSignaling();
        pendingPassword="";remoteClipboard="";lastAutoSyncedLocalClip="";hostPlatform="";displays=new JSONArray();ready=false;video=null;controls=null;getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if(closeWindow){finish();return;}
        home(reason);
        appUpdates.checkNow();
    }
    private SharedPreferences defaultsForDevice(String id) {
        SharedPreferences profile = history.deviceProfile(serverKey(), id);
        return profile.getBoolean("enabled", false) ? profile : preferences;
    }

    private void showProfileSelector(LinearLayout content, JSONObject device) {
        JSONArray recent = history.list(serverKey());
        if (recent.length() == 0) return;
        LinearLayout section = section(content, L10n.tr("会话设置"));
        String global = L10n.tr("全局默认设置");
        String label = device == null ? global : RecentConnections.displayName(device);
        section.addView(ui.action(label, BLUE, () -> {
            List<String> labels = new ArrayList<>();
            List<JSONObject> devices = new ArrayList<>();
            labels.add(global);
            devices.add(null);
            for (int index = 0; index < recent.length(); index++) {
                JSONObject item = recent.optJSONObject(index);
                if (item == null || item.optString("id").isEmpty()) continue;
                String id = item.optString("id"), name = RecentConnections.displayName(item);
                labels.add(name.equals(id) ? id : name + " · " + id);
                devices.add(item);
            }
            int currentIdx = 0;
            for (int i = 1; i < devices.size(); i++) {
                if (device != null && device.optString("id").equals(devices.get(i).optString("id"))) currentIdx = i;
            }
            ui.showChoiceCard(this, "sliders", L10n.tr("会话设置"), L10n.tr("选择全局或单台设备配置"),
                    labels.toArray(new String[0]), currentIdx, null, index -> {
                        if (index == 0) settings(); else deviceSettings(devices.get(index));
                    });
        }));
    }

    private void deviceSettings(JSONObject device) {
        LinearLayout content = formPage("device-settings", L10n.tr("会话设置"), this::settings);
        showProfileSelector(content, device);
        SharedPreferences profile = history.deviceProfile(serverKey(), device.optString("id"));
        Switch custom = new Switch(this);
        custom.setText(L10n.tr("使用设备专属设置"));
        custom.setChecked(profile.getBoolean("enabled", false));
        section(content, "").addView(custom);
        if (custom.isChecked()) sessionSettings(content, profile);
        custom.setOnCheckedChangeListener((button, enabled) -> {
            SharedPreferences.Editor edit = profile.edit().clear();
            if (enabled) {
                edit.putBoolean("enabled", true);
                edit.putInt(RemoteOrientation.MODE, RemoteOrientation.mode(preferences, preferences));
                for (String key : new String[]{"relativeMouse", VirtualMousePreference.KEY, MOUSE_BAR_FOLLOWS_POINTER,
                        "gameMode", "nativeTouch", FIXED_PICTURE}) {
                    if (preferences.contains(key)) edit.putBoolean(key, preferences.getBoolean(key, false));
                }
                for (String key : new String[]{"videoPreference", RemoteVideoSettings.DEFAULT_QUALITY,
                        RemoteVideoSettings.DEFAULT_FRAME_RATE}) {
                    if (preferences.contains(key)) edit.putInt(key, preferences.getInt(key, 0));
                }
            }
            edit.apply();
            deviceSettings(device);
        });
    }

    private void addModeSwitch(LinearLayout section, String label, SharedPreferences defaults, String key, boolean defaultValue) {
        Switch toggle = new Switch(this);
        toggle.setText(label);
        toggle.setChecked(defaults.getBoolean(key, defaultValue));
        toggle.setOnCheckedChangeListener((button, checked) -> defaults.edit().putBoolean(key, checked).apply());
        section.addView(toggle, ui.size(-1, 44));
    }

    private void sessionSettings(LinearLayout content, SharedPreferences defaults) {
        VirtualMousePreference virtualMousePreference = new VirtualMousePreference(defaults);
        LinearLayout list = section(content, "", MobileUi.SETTINGS_CARD_RADIUS);
        list.setPadding(dp(14), dp(6), dp(14), dp(10));

        ui.gap(list, 8);
        list.addView(text(L10n.tr("屏幕方向"), 14, false));
        ui.gap(list, 6);
        String[] orientations = {RemoteOrientation.label(RemoteOrientation.AUTO),
                RemoteOrientation.label(RemoteOrientation.LANDSCAPE), RemoteOrientation.label(RemoteOrientation.PORTRAIT)};
        list.addView(segments(orientations, RemoteOrientation.mode(defaults, preferences), true,
                index -> defaults.edit().putInt(RemoteOrientation.MODE, index).apply()));
        ui.gap(list, 10);
        ui.divider(list);

        addModeSwitch(list, L10n.tr("相对鼠标模式"), defaults, "relativeMouse", true);
        ui.divider(list);

        Switch vMouse = new Switch(this);
        vMouse.setText(L10n.tr("显示虚拟鼠标"));
        vMouse.setChecked(virtualMousePreference.visible());
        vMouse.setOnCheckedChangeListener((button, checked) -> virtualMousePreference.setVisible(checked));
        list.addView(vMouse, ui.size(-1, 46));
        ui.divider(list);

        addModeSwitch(list, L10n.tr("原生触控"), defaults, "nativeTouch", false);
        ui.divider(list);

        ui.gap(list, 8);
        list.addView(text(L10n.tr("画面质量"), 14, false));
        ui.gap(list, 6);
        RemoteVideoSettings videoDefaults = loadVideoDefaults(defaults);
        String[] qualities = {L10n.tr("低"), L10n.tr("中"), L10n.tr("高")};
        list.addView(segments(qualities, videoDefaults.selection.quality, true,
                index -> defaults.edit().putInt(RemoteVideoSettings.DEFAULT_QUALITY, index).apply()));
        ui.gap(list, 10);
        ui.divider(list);

        ui.gap(list, 8);
        list.addView(text(L10n.tr("采集帧率"), 14, false));
        ui.gap(list, 6);
        List<Integer> rates = Arrays.asList(30, 60, 120, 144);
        list.addView(segments(new String[]{"30", "60", "120", "144"},
                rates.indexOf(videoDefaults.selection.frameRate), true,
                index -> defaults.edit().putInt(RemoteVideoSettings.DEFAULT_FRAME_RATE, rates.get(index)).apply()));
        ui.gap(list, 6);
    }

    private static final int REQUEST_HOST_PROJECTION = 1091;
    private boolean hostModeActive = false;
    private TextView homeHostIdView;
    private TextView homeHostPwdView;
    private TextView homeHostToggleBtn;

    private void refreshHomeHostBar() {
        if (homeHostIdView == null || homeHostPwdView == null || homeHostToggleBtn == null) return;
        String myId = (localIdentity != null && !localIdentity.isEmpty()) ? formatId(localIdentity) : L10n.tr("连接中…");
        String myPwd = (signaling != null && !signaling.hostPassword().isEmpty()) ? signaling.hostPassword() : "—";
        homeHostIdView.setText(L10n.tr("本机 ID：") + myId);
        homeHostPwdView.setText(L10n.tr("密码：") + myPwd + " · " + L10n.tr("点此复制"));
        boolean active = AndroidScreenHostService.isRunning();
        homeHostToggleBtn.setText(active ? L10n.tr("● 被控中") : L10n.tr("允许被控"));
        homeHostToggleBtn.setTextColor(active ? 0xFF16A34A : BLUE);
        GradientDrawable btnBg = ui.background(active ? 0xFFECFDF5 : 0xFFEFF6FF, 10);
        btnBg.setStroke(Math.max(1, dp(0.75f)), active ? 0xFFA7F3D0 : 0xFFBFDBFE);
        homeHostToggleBtn.setBackground(btnBg);
    }

    private void showAndroidHostDialog() {
        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];
        boolean a11yOn = AndroidRemoteAccessibilityService.isRunning();
        boolean capOn = AndroidScreenHostService.isRunning();
        card.addView(ui.dialogHeader(
                ui.iconBadge("desktop", 38, 12, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                38, L10n.tr("允许桌面端控制本手机"),
                capOn ? L10n.tr("正在等待/接受桌面端连接") : L10n.tr("免 Root · 需开启无障碍与屏幕共享"),
                () -> { if (ref[0] != null) ref[0].dismiss(); }));
        ui.gap(card, 12);

        // Device ID & Password summary card
        LinearLayout idCard = column();
        idCard.setPadding(dp(14), dp(12), dp(14), dp(12));
        GradientDrawable idBg = ui.background(0xFFF0F7FF, 14);
        idBg.setStroke(Math.max(1, dp(1)), 0xFFBFDBFE);
        idCard.setBackground(idBg);
        String myId = (localIdentity != null && !localIdentity.isEmpty()) ? formatId(localIdentity) : L10n.tr("等待信令分配…");
        String myPwd = (signaling != null && !signaling.hostPassword().isEmpty()) ? signaling.hostPassword() : "—";
        TextView idLine = text(L10n.tr("本机 ID：") + myId, 15, true);
        idLine.setTextColor(0xFF0F172A);
        idCard.addView(idLine);
        ui.gap(idCard, 4);
        TextView pwdLine = text(L10n.tr("连接密码：") + myPwd, 13, false);
        pwdLine.setTextColor(0xFF1D4ED8);
        idCard.addView(pwdLine);
        if (localIdentity != null && !localIdentity.isEmpty()) {
            ui.gap(idCard, 8);
            LinearLayout copyRow = row();
            TextView copyBtn = ui.secondaryButton(L10n.tr("复制 ID 与密码"), BLUE, () -> {
                android.content.ClipboardManager cm = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                if (cm != null) {
                    cm.setPrimaryClip(android.content.ClipData.newPlainText("YunDesk",
                            "YunDesk ID: " + myId + "\n密码: " + myPwd));
                    toast(L10n.tr("已复制本机 ID 与密码"));
                }
            });
            copyRow.addView(copyBtn, new LinearLayout.LayoutParams(0, dp(38), 1f));
            copyRow.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
            TextView passBtn = ui.secondaryButton(L10n.tr("生成跨服码"), 0xFF047857, () -> {
                String effHost = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_HOST : host;
                int effPort = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_PORT : port;
                toast(L10n.tr("正在生成一次性跨服码…"));
                publicAccount.createCrossServerPass(localIdentity, effHost, effPort, code -> {
                    if (code == null || code.isEmpty()) {
                        toast(L10n.tr("跨服码生成失败，请检查网络"));
                        return;
                    }
                    android.content.ClipboardManager cm = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                    if (cm != null) {
                        cm.setPrimaryClip(android.content.ClipData.newPlainText("YunDesk",
                                "YunDesk 一次性跨服码: " + code + (myPwd.equals("—") ? "" : ("\n连接密码: " + myPwd))));
                    }
                    toast(L10n.tr("已生成并复制跨服码：") + code);
                });
            });
            copyRow.addView(passBtn, new LinearLayout.LayoutParams(0, dp(38), 1f));
            idCard.addView(copyRow, ui.size(-1, 38));
        }
        card.addView(idCard, ui.size(-1, -2));
        ui.gap(card, 12);

        // Step 1: Accessibility service
        LinearLayout a11yRow = row();
        a11yRow.setGravity(Gravity.CENTER_VERTICAL);
        a11yRow.setPadding(dp(12), dp(10), dp(12), dp(10));
        GradientDrawable r1Bg = ui.background(Color.WHITE, 12);
        r1Bg.setStroke(Math.max(1, dp(0.75f)), LINE);
        a11yRow.setBackground(r1Bg);
        LinearLayout a11yMeta = column();
        a11yMeta.addView(text(L10n.tr("1. 无障碍触控服务"), 14, true));
        TextView a11ySub = text(a11yOn ? L10n.tr("已开启 · 支持桌面端点击/滑动/返回") : L10n.tr("未开启 · 开启后桌面端可操作手机"), 11, false);
        a11ySub.setTextColor(a11yOn ? 0xFF16A34A : SECONDARY);
        a11yMeta.addView(a11ySub);
        a11yRow.addView(a11yMeta, new LinearLayout.LayoutParams(0, -2, 1f));
        TextView a11yBtn = text(a11yOn ? L10n.tr("已开启") : L10n.tr("去开启"), 12, true);
        a11yBtn.setTextColor(a11yOn ? 0xFF16A34A : BLUE);
        a11yBtn.setPadding(dp(10), dp(6), dp(10), dp(6));
        a11yBtn.setBackground(ui.background(a11yOn ? 0xFFECFDF5 : 0xFFEFF6FF, 10));
        a11yBtn.setOnClickListener(v -> {
            try {
                startActivity(new Intent(android.provider.Settings.ACTION_ACCESSIBILITY_SETTINGS));
                toast(L10n.tr("请在已下载服务中开启「YunDesk 远程控制服务」"));
            } catch (Exception e) {
                toast(L10n.tr("无法打开无障碍设置"));
            }
        });
        a11yRow.addView(a11yBtn);
        card.addView(a11yRow, ui.size(-1, -2));
        ui.gap(card, 10);

        // Step 2: Screen capture & host toggle
        if (capOn) {
            card.addView(ui.primary(L10n.tr("停止允许被控制"), () -> {
                stopAndroidHostMode();
                if (ref[0] != null) ref[0].dismiss();
                if ("settings".equals(page)) settings();
            }), ui.size(-1, 44));
        } else {
            card.addView(ui.primary(L10n.tr("开启屏幕共享并允许被控"), () -> {
                if (ref[0] != null) ref[0].dismiss();
                requestAndroidHostProjection();
            }), ui.size(-1, 44));
        }
        ref[0] = ui.showCardDialog(this, card, true);
    }

    private void requestAndroidHostProjection() {
        if (signaling == null || signalState != 1 || localIdentity == null || localIdentity.isEmpty()) {
            toast(L10n.tr("请先等待连接服务器成功"));
            return;
        }
        android.media.projection.MediaProjectionManager mpm =
                (android.media.projection.MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
        if (mpm == null) {
            toast(L10n.tr("当前设备不支持屏幕共享"));
            return;
        }
        try {
            startActivityForResult(mpm.createScreenCaptureIntent(), REQUEST_HOST_PROJECTION);
        } catch (Exception e) {
            toast(L10n.tr("无法启动屏幕共享授权"));
        }
    }

    private void bindActiveHostToSignaling(NativeSession targetSig) {
        if (targetSig == null || targetSig.isClosed()) return;
        if (!hostModeActive && !AndroidScreenHostService.isRunning()) return;
        hostModeActive = true;
        String devName = (android.os.Build.MANUFACTURER + " " + android.os.Build.MODEL).trim();
        if (devName.isEmpty()) devName = "Android";
        String effHost = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_HOST : host;
        int effPort = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_PORT : port;
        AndroidScreenHostService.bindHostSession(targetSig, publicAccount, effHost, effPort, devName);
        targetSig.setHostMode(true, AndroidScreenHostService.captureWidth(),
                AndroidScreenHostService.captureHeight(), devName);
    }

    private void startAndroidHostMode(int resultCode, Intent data) {
        hostModeActive = true;
        String devName = (android.os.Build.MANUFACTURER + " " + android.os.Build.MODEL).trim();
        if (devName.isEmpty()) devName = "Android";
        String effHost = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_HOST : host;
        int effPort = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_PORT : port;
        AndroidScreenHostService.bindHostSession(signaling, publicAccount, effHost, effPort, devName);
        final String hostDevName = devName;
        AndroidScreenHostService.setFrameSink(new AndroidScreenHostService.FrameSink() {
            @Override public void onFrame(java.nio.ByteBuffer rgba, int width, int height, int rowStride) {
                NativeSession sig = AndroidScreenHostService.getRetainedHostSession();
                if (sig == null) sig = signaling;
                if (sig != null && hostModeActive) {
                    sig.sendHostVideoRgba(rgba, width, height, rowStride);
                }
            }
            @Override public void onKeepalive() {
                NativeSession sig = AndroidScreenHostService.getRetainedHostSession();
                if (sig == null) sig = signaling;
                if (sig != null && hostModeActive) {
                    sig.resendCachedHostFrame();
                }
            }
            @Override public void onDimensionsChanged(int width, int height) {
                NativeSession sig = AndroidScreenHostService.getRetainedHostSession();
                if (sig == null) sig = signaling;
                if (sig != null && hostModeActive) {
                    sig.setHostMode(true, width, height, hostDevName);
                }
            }
            @Override public void onStopped() {
                mainHandler.post(() -> {
                    hostModeActive = false;
                    if (signaling != null) signaling.setHostMode(false, 0, 0, hostDevName);
                    refreshHomeHostBar();
                    if ("settings".equals(page)) settings();
                });
            }
        });
        AndroidScreenHostService.start(this, resultCode, data);
        if (signaling != null) {
            signaling.setHostMode(true, AndroidScreenHostService.captureWidth(),
                    AndroidScreenHostService.captureHeight(), devName);
        }
        // Register this Android phone to My Devices with stable physical device_key + sealed mutual_token!
        if (publicAccount != null && publicAccount.isSignedIn() && localIdentity != null && !localIdentity.isEmpty()) {
            String hostPwd = signaling != null ? signaling.hostPassword() : "";
            publicAccount.registerLocalHostDevice(localIdentity, effHost, effPort, devName, hostPwd, null);
        }
        toast(L10n.tr("已开启后台常驻被控，切后台或打开其他应用均可稳定远控"));
        refreshHomeHostBar();
        if ("settings".equals(page)) settings();
    }

    private void stopAndroidHostMode() {
        hostModeActive = false;
        AndroidScreenHostService.setFrameSink(null);
        AndroidScreenHostService.stop(this);
        if (signaling != null) {
            signaling.setHostMode(false, 0, 0, "");
        }
        if (publicAccount != null && publicAccount.isSignedIn() && localIdentity != null && !localIdentity.isEmpty()) {
            publicAccount.unregisterLocalHostDevice(localIdentity);
        }
        toast(L10n.tr("已关闭远程被控"));
        refreshHomeHostBar();
    }

    @Override public void hostConnectionChanged(boolean connected, String peerId) {
        if (connected) {
            toast(L10n.tr("桌面端已连入控制本手机"));
        } else if (hostModeActive) {
            toast(L10n.tr("桌面端已断开连接"));
        }
    }
    @Override public void hostMouseEvent(JSONObject action) {
        AndroidRemoteAccessibilityService svc = AndroidRemoteAccessibilityService.current();
        if (svc != null) svc.handleMouseAction(action);
    }
    @Override public void hostKeyEvent(JSONObject action) {
        AndroidRemoteAccessibilityService svc = AndroidRemoteAccessibilityService.current();
        if (svc != null) svc.handleKeyAction(action);
    }
    @Override public void hostControlEvent(JSONObject action) {
        AndroidRemoteAccessibilityService svc = AndroidRemoteAccessibilityService.current();
        if (svc != null) svc.handleControlAction(action);
    }
    @Override public void hostClipboardEvent(String text) {
        AndroidRemoteAccessibilityService svc = AndroidRemoteAccessibilityService.current();
        if (svc != null) svc.handleClipboardText(text);
    }

    void settings(){
        LinearLayout content=formPage("settings",L10n.tr("设置"),()->home(""));
        sessionSettings(content, preferences);
        ui.gap(content, 12);
        LinearLayout hostCard = section(content, "", MobileUi.SETTINGS_CARD_RADIUS);
        String hostDetail = AndroidScreenHostService.isRunning()
                ? L10n.tr("已开启 · 允许被控")
                : L10n.tr("未开启");
        link(hostCard, L10n.tr("允许桌面端控制本手机"), hostDetail, this::showAndroidHostDialog);
        ui.gap(content, 12);
        LinearLayout acctCard = section(content, "", MobileUi.SETTINGS_CARD_RADIUS);
        String acctDetail = isUsingOfficialPublicService()
                ? (publicAccount.isSignedIn() ? publicAccount.signedInEmail() : L10n.tr("官方公共 · 未登录"))
                : (publicAccount.isSignedIn() ? L10n.tr("自有部署 · ") + publicAccount.signedInEmail() : L10n.tr("自有部署（免登录）"));
        link(acctCard, L10n.tr("账号与服务模式"), acctDetail, () -> showAccountAndModeDialog(this::settings));
        ui.divider(acctCard);
        link(acctCard, L10n.tr("跨设备复制粘贴"), ClipSync.get(this).status(), this::clipSyncPage);
        ui.gap(content, 12);
        LinearLayout trust=section(content,"",MobileUi.SETTINGS_CARD_RADIUS);
        link(trust,L10n.tr("本机配对指纹"),"",this::showPairingInfo);
        ui.divider(trust);
        String appVer = "";
        try { appVer = "v" + getPackageManager().getPackageInfo(getPackageName(), 0).versionName; } catch (Exception ignored) {}
        link(trust,L10n.tr("关于 YunDesk · 开源与打赏"),appVer,this::showAboutDialog);
        identitySummary=text("",12,false);identitySummary.setTextColor(SECONDARY);identitySummary.setGravity(Gravity.CENTER);identitySummary.setPadding(dp(16),dp(12),dp(16),dp(12));identitySummary.setTextIsSelectable(true);content.addView(identitySummary);renderSignaling();
    }

    private void clipSyncPage() {
        if (clipSyncPage == null) clipSyncPage = new ClipSyncPage(this, ui);
        clipSyncPage.show();
    }
    private void openClipSync(Intent intent) {
        if (intent == null || !OPEN_CLIP_SYNC.equals(intent.getAction())) return;
        // A rotation or a return to the app must not open it again.
        setIntent(new Intent(Intent.ACTION_MAIN));
        if (!"session".equals(page)) clipSyncPage();
    }
    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        openClipSync(intent);
    }
    /** Once, as soon as the account has another device to share with. */
    private void offerClipSync() {
        ClipSync sync = ClipSync.get(this);
        if (!foreground || !"home".equals(page) || sync.enabled() || sync.asked() || clipSyncOffer != null
                || !publicAccount.isSignedIn() || accountModeDialog != null && accountModeDialog.isShowing()) return;
        int others = 0;
        String own = publicAccount.localAndroidHostDeviceKey();
        for (PublicAccountManager.CloudDevice device : publicAccount.cloudDevices())
            if (!device.deviceKey.startsWith("saved-") && !device.deviceKey.equals(own)) ++others;
        if (others == 0) return;
        clipSyncOffer = ui.showConfirmCard(this, "clipboard", false, L10n.tr("你的设备可以共用剪贴板了"),
                L10n.format("账号下还有 {0} 台设备。开启后，在一台上复制，另一台直接粘贴。内容只在局域网内直接传输，密码管理器里复制的密码不会同步。", others),
                null, null, L10n.tr("暂不"), null, L10n.tr("开启"), () -> {
                    sync.setEnabled(true);
                    clipSyncPage();
                });
        clipSyncOffer.setOnDismissListener(closed -> { clipSyncOffer = null; sync.setAsked(); });
    }

    private void showAboutDialog() {
        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];
        String appVer = "v" + applicationVersion();
        card.addView(ui.dialogHeader(
                ui.iconBadge("info", 38, 12, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                38, L10n.tr("关于 YunDesk"), appVer + " · GPL v3",
                () -> { if (ref[0] != null) ref[0].dismiss(); }));
        ui.gap(card, 12);

        ScrollView scroll = new ScrollView(this);
        LinearLayout body = column();
        scroll.addView(body);

        // GitHub Open-Source Repo card
        LinearLayout ghRow = row();
        ghRow.setGravity(Gravity.CENTER_VERTICAL);
        ghRow.setPadding(dp(12), dp(12), dp(12), dp(12));
        GradientDrawable ghBg = ui.background(MobileUi.SURFACE_SUBTLE, 12);
        ghBg.setStroke(Math.max(1, dp(0.75f)), LINE);
        ghRow.setBackground(ghBg);
        LinearLayout ghMeta = column();
        ghMeta.addView(text(L10n.tr("GitHub 开源仓库"), 14, true));
        TextView ghUrl = text("https://github.com/AiyaFun/yundesk", 12, false);
        ghUrl.setTextColor(BLUE);
        ghMeta.addView(ghUrl);
        ghRow.addView(ghMeta, new LinearLayout.LayoutParams(0, -2, 1));
        TextView ghOpen = text(L10n.tr("前往 ↗"), 12, true);
        ghOpen.setTextColor(BLUE);
        ghRow.addView(ghOpen);
        ghRow.setOnClickListener(v -> {
            try {
                startActivity(new Intent(Intent.ACTION_VIEW, android.net.Uri.parse("https://github.com/AiyaFun/yundesk")));
            } catch (Exception ignored) {}
        });
        body.addView(ghRow, ui.size(-1, -2));

        ui.gap(body, 14);
        LinearLayout donateCard = column();
        donateCard.setGravity(Gravity.CENTER_HORIZONTAL);
        donateCard.setPadding(dp(14), dp(14), dp(14), dp(14));
        GradientDrawable dnBg = ui.background(Color.WHITE, 14);
        dnBg.setStroke(Math.max(1, dp(0.75f)), LINE);
        donateCard.setBackground(dnBg);
        TextView dnTitle = text(L10n.tr("赞赏支持 · 请作者喝杯咖啡"), 14, true);
        dnTitle.setGravity(Gravity.CENTER);
        donateCard.addView(dnTitle);
        ui.gap(donateCard, 4);
        TextView dnSub = text(L10n.tr("YunDesk 坚持免费开源维护，如果对你有帮助，欢迎微信扫码支持服务器与持续开发"), 12, false);
        dnSub.setTextColor(SECONDARY);
        dnSub.setGravity(Gravity.CENTER);
        donateCard.addView(dnSub);
        ui.gap(donateCard, 10);
        android.widget.ImageView qr = new android.widget.ImageView(this);
        qr.setImageResource(R.drawable.donate_wechat);
        qr.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
        donateCard.addView(qr, ui.size(210, 274));
        body.addView(donateCard, ui.size(-1, -2));

        int maxScrollH = Math.min(dp(440), (int)(getResources().getDisplayMetrics().heightPixels * 0.56f));
        card.addView(scroll, new LinearLayout.LayoutParams(-1, maxScrollH));
        ui.gap(card, 12);
        card.addView(ui.primary(L10n.tr("关闭"), () -> { if (ref[0] != null) ref[0].dismiss(); }), ui.size(-1, 44));
        ref[0] = ui.showCardDialog(this, card, true);
    }
    private EditText serverField(LinearLayout parent, String title, String hint, int inputType) {
        TextView label = text(title, 14, false);
        parent.addView(label);
        ui.gap(parent, 6);
        EditText input = field(hint, inputType);
        input.setId(View.generateViewId());
        label.setLabelFor(input.getId());
        input.setContentDescription(title);
        input.setPaddingRelative(dp(14), dp(8), dp(14), dp(8));
        input.setMinHeight(dp(48));
        parent.addView(input, ui.size(-1, -2));
        return input;
    }

    private void serverSettings(LinearLayout content) {
        boolean custom = !host.equals(PublicAccountManager.OFFICIAL_HOST) || port != PublicAccountManager.OFFICIAL_PORT;
        LinearLayout card = section(content, "", MobileUi.SETTINGS_CARD_RADIUS);
        String title = L10n.tr("服务器");
        LinearLayout header = linkRow(card, title, custom ? L10n.tr("自定义") : L10n.tr("默认"));
        TextView detail = (TextView) header.getChildAt(1);
        TextView arrow = (TextView) header.getChildAt(2);
        arrow.setText("›");
        arrow.setGravity(Gravity.CENTER);
        arrow.setMinWidth(dp(16));

        LinearLayout fields = column();
        fields.setVisibility(View.GONE);
        card.addView(fields);
        ui.divider(fields);
        LinearLayout form = column();
        form.setPaddingRelative(dp(16), 0, dp(16), dp(12));
        fields.addView(form);
        Switch toggle = new Switch(this);
        toggle.setText(L10n.tr("使用自定义服务器"));
        toggle.setTextSize(16);
        toggle.setTextColor(INK);
        toggle.setSwitchPadding(dp(12));
        toggle.setMinimumHeight(dp(48));
        toggle.setChecked(custom);
        form.addView(toggle, ui.size(-1, -2));

        LinearLayout endpoint = column();
        form.addView(endpoint);
        int addressType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI;
        EditText address = serverField(endpoint, L10n.tr("服务器地址"), "server.example.com", addressType);
        address.setText(custom ? host : "");
        ui.gap(endpoint, 12);
        EditText number = serverField(endpoint, L10n.tr("服务器端口"), "9099", InputType.TYPE_CLASS_NUMBER);
        number.setText(custom ? String.valueOf(port) : "");
        ui.gap(endpoint, 12);
        endpoint.setVisibility(custom ? View.VISIBLE : View.GONE);
        toggle.setOnCheckedChangeListener((button, checked) -> {
            endpoint.setVisibility(checked ? View.VISIBLE : View.GONE);
            String value = checked ? L10n.tr("自定义") : L10n.tr("默认");
            detail.setText(value);
            header.setContentDescription(title + "，" + value);
        });

        EditText proxy = serverField(form, L10n.tr("HTTP 代理"), "proxy:8080", addressType);
        proxy.setText(preferences.getString(NativeSession.PROXY_PREFERENCE, ""));
        ui.gap(form, 6);
        TextView hint = text(L10n.tr("留空时直接连接。"), 13, false);
        hint.setTextColor(SECONDARY);
        form.addView(hint);

        Runnable saveAndCollapse = () -> {
            if (!saveNetworkSettings(toggle.isChecked(), address, number, proxy)) return;
            hideKeyboard();
            fields.setVisibility(View.GONE);
            arrow.setRotation(0);
            boolean savedCustom = !host.equals(PublicAccountManager.OFFICIAL_HOST) || port != PublicAccountManager.OFFICIAL_PORT;
            toggle.setChecked(savedCustom);
            address.setText(savedCustom ? host : "");
            number.setText(savedCustom ? String.valueOf(port) : "");
            proxy.setText(preferences.getString(NativeSession.PROXY_PREFERENCE, ""));
        };
        ui.divider(fields);
        fields.addView(ui.action(L10n.tr("完成"), BLUE, saveAndCollapse));
        header.setOnClickListener(v -> {
            if (fields.getVisibility() == View.VISIBLE) saveAndCollapse.run();
            else {
                fields.setVisibility(View.VISIBLE);
                arrow.setRotation(90);
            }
        });
        backAction = () -> {
            if (fields.getVisibility() != View.VISIBLE || saveNetworkSettings(toggle.isChecked(), address, number, proxy)) {
                hideKeyboard();
                home("");
            }
        };
    }
    private void hardwareKeySwitch(LinearLayout card, String label, String preference, java.util.function.Consumer<Boolean> update) {
        LinearLayout item = row();
        item.setGravity(Gravity.CENTER_VERTICAL);
        item.setPadding(dp(16), dp(10), dp(16), dp(10));
        item.addView(text(label, 16, false), new LinearLayout.LayoutParams(0, -2, 1));
        Switch toggle = new Switch(this);
        toggle.setContentDescription(label);
        toggle.setChecked(preferences.getBoolean(preference, false));
        toggle.setOnCheckedChangeListener((button, checked) -> {
            preferences.edit().putBoolean(preference, checked).apply();
            update.accept(checked);
        });
        item.addView(toggle);
        card.addView(item);
    }
    private void showPairingInfo(){
        NativeSession.pairingInfo(this,localIdentity,info->{
            if(isFinishing()||isDestroyed()||(!"settings".equals(page)&&!"home".equals(page)))return;
            if(info==null){toast(L10n.tr("安全存储不可用，请解锁设备后重试"));return;}
            String fpText = info.optString("fingerprint").replaceAll("(.{4})(?!$)", "$1 ");
            ui.showConfirmCard(this, "key", false, L10n.tr("本机配对指纹（免密互信）"),
                L10n.tr("用于免账号的设备级加密免密授权（已登录同一账号则无需配置）。将下方配对信息添加到被控电脑的「设置 → 受信任设备」并核对指纹后，本手机即可免输 6 位密码直接远控该电脑。") + "\n\n" + fpText,
                null, null, L10n.tr("取消"), null, L10n.tr("复制配对信息"), () -> {
                    try{((ClipboardManager)getSystemService(CLIPBOARD_SERVICE)).setPrimaryClip(ClipData.newPlainText("YunDesk",info.getString("pairing")));toast(L10n.tr("配对信息已复制。"));}
                    catch(Exception error){toast(L10n.tr("无法复制配对信息，请重试。"));}
                });
        });
    }
    private void confirmPreviewSaving(){
        previewDialog=ui.showConfirmCard(this,"image",false,L10n.tr("保存远程画面预览？"),
            L10n.tr("预览可能包含远程电脑上的个人或工作信息。开启后，每次连接会自动将一张画面保存在本机并显示在最近连接中。你可以随时关闭并清除。"),
            null,null,L10n.tr("取消"),null,L10n.tr("开启保存"),()->previews.setEnabled(true));
        previewDialog.setOnDismissListener(d->{previewDialog=null;renderPreviews();});
    }
    private void confirmClearPreviews(){
        previewDialog=ui.showConfirmCard(this,"close",true,L10n.tr("清除预览图？"),
            L10n.tr("将删除本机保存的所有远程预览图，保留连接记录和密码。")+(previews.enabled()?L10n.tr("后续连接仍会保存新的预览图。"):""),
            null,null,L10n.tr("取消"),null,L10n.tr("清除"),()->previews.clear());
        previewDialog.setOnDismissListener(d->previewDialog=null);
    }
    private void renderPreviews(){
        if(previews==null)return;
        if(!previews.enabled()||previews.cleaning)previewCapture=null;
        if(previewSwitch!=null){updatingPreviewSwitch=true;previewSwitch.setChecked(previews.enabled());previewSwitch.setEnabled(preferences.getBoolean("networkConsent",false)&&!previews.cleaning);updatingPreviewSwitch=false;}
        if(clearPreviewsButton!=null){clearPreviewsButton.setText(previews.cleaning?L10n.tr("正在清除…"):L10n.tr("清除预览图"));clearPreviewsButton.setEnabled(!previews.cleaning);}
        if(previewCleanupError!=null){previewCleanupError.setText(previews.cleanupError);previewCleanupError.setVisibility(previews.cleanupError.isEmpty()?View.GONE:View.VISIBLE);}
        for(Runnable card:previewCards)card.run();
    }
    private void capturePreviewIfNeeded(){
        if(!ready||video==null||previewCapture==null||previewCopying||!previews.current(previewCapture))return;
        if(!history.contains(serverKey(),connectedRemote)){previewCapture=null;return;}
        RemotePreviewStore.Capture capture=previewCapture;NativeSession source=session;previewCopying=true;
        video.capturePreview(bitmap->{
            if(session!=source||previewCapture!=capture||!previews.current(capture)){if(bitmap!=null)bitmap.recycle();return;}
            previewCopying=false;
            if(bitmap!=null){previewCapture=null;previews.save(capture,bitmap);}
            else if(++previewAttempts>=3)previewCapture=null;
        });
    }
    private SegmentedControl segments(String[] titles,int selected,boolean enabled,java.util.function.IntConsumer changed){
        return new SegmentedControl(ui,titles,selected,enabled,changed);
    }
    private boolean saveNetworkSettings(boolean custom, EditText address, EditText number, EditText proxy) {
        String name = PublicAccountManager.OFFICIAL_HOST;
        int value = PublicAccountManager.OFFICIAL_PORT;
        if (custom) {
            name = address.getText().toString().trim();
            if (name.length() > 253 || !name.matches("[A-Za-z0-9.-]+") || name.startsWith(".") || name.endsWith(".")) {
                address.setError(L10n.tr("填写主机名或 IPv4 地址，不含协议和路径"));
                return false;
            }
            try { value = Integer.parseInt(number.getText().toString()); }
            catch (NumberFormatException e) { number.setError(L10n.tr("请输入 1–65535 范围内的端口")); return false; }
            if (value < 1 || value > 65535) { number.setError(L10n.tr("端口范围为 1–65535")); return false; }
        }
        String normalized = NativeSession.normalizeProxy(proxy.getText().toString());
        if (normalized == null) {
            proxy.setError(L10n.tr("代理地址无效。请输入网络管理员提供的 HTTP 代理，例如 proxy.example:8080。"));
            return false;
        }
        host = name;
        port = value;
        preferences.edit().putString("host", host).putInt("port", port)
                .putString(NativeSession.PROXY_PREFERENCE, normalized).apply();
        ensureSignaling();
        return true;
    }
    private void announcements(){
        installRoot("announcements",false);LinearLayout bar=navigation(L10n.tr("通知公告"),()->home(""));
        bar.removeViewAt(bar.getChildCount()-1);announcementRefresh=ui.iconButton("refresh",L10n.tr("刷新公告"),announcementInbox::refresh);bar.addView(announcementRefresh,ui.size(44,44));
        announcementView=new AnnouncementView(ui,announcementInbox,null,this::announcementDetail,this::connectAnnouncements);
        root.addView(announcementView,new LinearLayout.LayoutParams(-1,0,1));announcementInbox.refresh();renderAnnouncements();
    }
    private void announcementDetail(AnnouncementInbox.Item item){
        installRoot("announcement-detail",false);navigation(L10n.tr("公告详情"),this::announcements);
        announcementView=new AnnouncementView(ui,announcementInbox,item,this::announcementDetail,this::connectAnnouncements);
        root.addView(announcementView,new LinearLayout.LayoutParams(-1,0,1));announcementInbox.markRead(item);
    }
    private void connectAnnouncements(){
        if(!preferences.getBoolean("networkConsent",false))consent(()->{ensureSignaling();renderAnnouncements();});
        else{stopSignaling();ensureSignaling();}
    }
    private void renderAnnouncements(){
        if(announcementBadge!=null){int unread=announcementInbox.unread;announcementBadge.setText(unread>99?"99+":String.valueOf(unread));announcementBadge.setVisibility(unread>0?View.VISIBLE:View.GONE);
            if(android.os.Build.VERSION.SDK_INT>=30)((View)announcementBadge.getParent()).setStateDescription(unread>0?L10n.format("{0} 条未读",unread):L10n.tr("无未读公告"));}
        if(announcementRefresh!=null){boolean enabled=announcementInbox.isConnected()&&!announcementInbox.loading;announcementRefresh.setEnabled(enabled);announcementRefresh.setAlpha(enabled?1:.4f);}
        if(announcementView!=null)announcementView.render();
    }
    @Override public void announcement(JSONObject message){
        if(!preferences.getBoolean("networkConsent",false)||signalState!=1)return;
        if("announcements_changed".equals(message.optString("type")))announcementInbox.catalogChanged(message.optBoolean("reset_pages"));else announcementInbox.receive(message);
    }
    @Override public void announcementFailed(String requestId){announcementInbox.failed(requestId);}
    private void privacyPage(){
        LinearLayout content=formPage("privacy",L10n.tr("隐私与授权"),this::settings);LinearLayout card=section(content,"");boolean consent=preferences.getBoolean("networkConsent",false);link(card,L10n.tr("授权状态"),consent?L10n.tr("已授权"):L10n.tr("未授权"),()->{});ui.divider(card);link(card,L10n.tr("隐私政策"),"",this::privacyPolicyPage);
        footer(content,L10n.tr("设备身份及选择保存的访问密码使用 Android Keystore 加密。连接记录仅保存在本机，不纳入设备备份。剪贴板内容在结束会话时清除。离开应用后通过画中画或连接通知保持会话，可在应用或通知中断开。"));
        if(consent)content.addView(ui.action(L10n.tr("撤回联网授权"),RED,()->ui.showConfirmCard(this,"warning",true,L10n.tr("撤回联网授权？"),L10n.tr("撤回后将停止远程连接、关闭画面预览保存并清除已有预览。连接记录和密码会保留，重新连接前需再次授权。"),null,null,L10n.tr("取消"),null,L10n.tr("撤回"),()->{preferences.edit().putBoolean("networkConsent",false).apply();ClipSync.get(this).apply();appUpdates.setEnabled(false);previews.setEnabled(false);stopSignaling();announcementInbox.reset();privacyPage();})));else content.addView(ui.primary(L10n.tr("阅读并授权"),()->consent(this::privacyPage)));
    }
    private void privacyPolicyPage(){
        installRoot("privacy-policy",false);navigation(L10n.tr("隐私政策"),this::privacyPage);
        root.addView(new PrivacyPolicyDocument(this).view(ui),new LinearLayout.LayoutParams(-1,0,1));
    }
    String applicationVersion(){
        try{return getPackageManager().getPackageInfo(getPackageName(),0).versionName;}catch(android.content.pm.PackageManager.NameNotFoundException error){return "";}
    }
    View updateDot(){View dot=new View(this);dot.setBackground(ui.background(RED,4));dot.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);return dot;}
    boolean hasNetworkConsent(){return preferences.getBoolean("networkConsent",false);}
    void checkAppUpdates(){
        if(hasNetworkConsent())appUpdates.checkNow();
        else consent(appUpdates::checkNow);
    }
    void checkAppUpdatesInteractive(){
        if(!hasNetworkConsent()){
            consent(this::manualCheckAppUpdates);
            return;
        }
        if(appUpdates.updateAvailable()){
            showAppUpdateDialog(false);
            return;
        }
        manualCheckAppUpdates();
    }
    private String promptedAppUpdateVersion="";
    private boolean manualUpdateCheckPending=false;
    private AlertDialog activeUpdatePromptDialog;
    private void manualCheckAppUpdates(){
        manualUpdateCheckPending=true;
        promptedAppUpdateVersion="";
        toast(L10n.tr("正在检查更新..."));
        appUpdates.setEnabled(true);
        appUpdates.checkNow();
    }
    private void openManualUpdateBrowser(String targetUrl){
        String fallback=(targetUrl!=null&&!targetUrl.isEmpty())?targetUrl:appUpdates.downloadUrl;
        if(fallback==null||fallback.isEmpty())return;
        try{
            startActivity(new Intent(Intent.ACTION_VIEW,android.net.Uri.parse(fallback)));
        }catch(Exception ignored){
            toast(L10n.tr("无法打开浏览器，请检查系统浏览器设置"));
        }
    }
    void showAppUpdateDialog(boolean autoPrompt){
        if(!appUpdates.updateAvailable()||isFinishing()||isDestroyed())return;
        if(activeUpdatePromptDialog!=null&&activeUpdatePromptDialog.isShowing()){
            if(autoPrompt)return;
            try{activeUpdatePromptDialog.dismiss();}catch(Exception ignored){}
        }
        final String curVer=applicationVersion().replaceFirst("^v","");
        final String newVer=appUpdates.availableVersion.replaceFirst("^v","");
        final String fromVer=appUpdates.deltaFromVersion==null?"":appUpdates.deltaFromVersion.replaceFirst("^v","");
        final boolean hasDelta=!appUpdates.deltaUrl.isEmpty()&&appUpdates.deltaSize>0&&curVer.equals(fromVer);
        final long displayBytes=hasDelta?appUpdates.deltaSize:appUpdates.downloadSize;

        LinearLayout card=ui.dialogCard();
        final AlertDialog[] ref=new AlertDialog[1];

        // Top close row + centered Interactive YunDesk Logo Hero
        FrameLayout topHero=new FrameLayout(this);
        View closeBtn=ui.iconButton("close",L10n.tr("关闭"),()->{if(ref[0]!=null)ref[0].dismiss();});
        topHero.addView(closeBtn,new FrameLayout.LayoutParams(dp(32),dp(32),Gravity.TOP|Gravity.END));

        LinearLayout heroCol=column();
        heroCol.setGravity(Gravity.CENTER_HORIZONTAL);
        final TextView logoInteractiveTag=text(L10n.tr("✨ 轻点 Logo 预览安全签名与引擎状态"),11,true);
        logoInteractiveTag.setTextColor(BLUE);
        logoInteractiveTag.setGravity(Gravity.CENTER);
        final String[] logoBadges={
                L10n.tr("🔒 Ed25519 官方数字签名已核验"),
                hasDelta ? L10n.tr("⚡ YDLT1 增量差分极速引擎已就绪") : L10n.tr("⚡ 完整签名包极速覆盖升级"),
                L10n.format("✨ YunDesk v{0} 全平台视觉与交互升级", newVer)
        };
        final int[] badgeCursor={0};
        MobileUi.InteractiveLogoOrb updateOrb=ui.interactiveLogo(76,false,()->{
            String nextText=logoBadges[badgeCursor[0]%logoBadges.length];
            badgeCursor[0]++;
            logoInteractiveTag.animate().alpha(0.2f).setDuration(80).withEndAction(()->{
                logoInteractiveTag.setText(nextText);
                logoInteractiveTag.animate().alpha(1f).setDuration(150).start();
            }).start();
        });
        heroCol.addView(updateOrb,ui.size(76,76));
        ui.gap(heroCol,8);
        TextView heroTitle=text(L10n.tr("发现新版本"),19,true);
        heroTitle.setGravity(Gravity.CENTER);
        heroCol.addView(heroTitle);
        ui.gap(heroCol,4);
        heroCol.addView(logoInteractiveTag);
        topHero.addView(heroCol,new FrameLayout.LayoutParams(-1,-2));
        card.addView(topHero,new LinearLayout.LayoutParams(-1,-2));
        ui.gap(card,10);

        // Centered version transition capsule + package size badge
        LinearLayout pillRow=row();
        pillRow.setGravity(Gravity.CENTER);
        TextView verPill=text("v"+curVer+"  →  v"+newVer,12,true);
        verPill.setTextColor(BLUE);
        verPill.setPadding(dp(11),dp(5),dp(11),dp(5));
        GradientDrawable verBg=ui.background(MobileUi.BLUE_SOFT,99);
        verBg.setStroke(Math.max(1,dp(0.75f)),MobileUi.BLUE_BORDER);
        verPill.setBackground(verBg);
        pillRow.addView(verPill,new LinearLayout.LayoutParams(-2,-2));

        if(displayBytes>0){
            TextView sizePill=text((hasDelta?L10n.tr("增量 "):L10n.tr("完整包 "))+formatBytesHuman(displayBytes),11,true);
            sizePill.setTextColor(hasDelta?0xFF059669:SECONDARY);
            sizePill.setPadding(dp(10),dp(5),dp(10),dp(5));
            GradientDrawable sizeBg=ui.background(hasDelta?MobileUi.GREEN_SOFT:MobileUi.SURFACE_SUBTLE,99);
            sizeBg.setStroke(Math.max(1,dp(0.75f)),hasDelta?MobileUi.GREEN_BORDER:LINE);
            sizePill.setBackground(sizeBg);
            LinearLayout.LayoutParams slp=new LinearLayout.LayoutParams(-2,-2);
            slp.leftMargin=dp(8);
            pillRow.addView(sizePill,slp);
        }
        card.addView(pillRow,new LinearLayout.LayoutParams(-1,-2));
        ui.gap(card,12);

        // Non-blank scrollable release notes surface
        String rawNotes=appUpdates.releaseNotes==null?"":appUpdates.releaseNotes.trim();
        String notesText=rawNotes.isEmpty()
                ? ("• " + L10n.format("全新 YunDesk v{0} 版本体验与稳定性升级", newVer)
                   + "\n• " + L10n.tr("全平台 UI 视觉、分享卡片、剪贴板与传输体验统一")
                   + "\n• " + L10n.tr("支持增量校验极速升级，保留全部设备记录与配置"))
                : rawNotes;
        ScrollView notesScroll=new ScrollView(this){
            @Override protected void onMeasure(int wSpec,int hSpec){
                int maxH=dp(200);
                if(MeasureSpec.getMode(hSpec)!=MeasureSpec.EXACTLY)
                    hSpec=MeasureSpec.makeMeasureSpec(maxH,MeasureSpec.AT_MOST);
                super.onMeasure(wSpec,hSpec);
            }
        };
        GradientDrawable notesBg=ui.background(MobileUi.SURFACE_CARD_ALT,14);
        notesBg.setStroke(Math.max(1,dp(0.75f)),LINE);
        notesScroll.setBackground(notesBg);
        LinearLayout notesCol=column();
        notesCol.setPadding(dp(14),dp(12),dp(14),dp(12));
        TextView notesHeader=text(L10n.tr("本次更新内容"),12,true);
        notesHeader.setTextColor(INK);
        notesCol.addView(notesHeader);
        ui.gap(notesCol,6);
        TextView notesBody=text(notesText,13,false);
        notesBody.setTextColor(0xFF334155);
        notesBody.setLineSpacing(0,1.32f);
        notesCol.addView(notesBody);
        notesScroll.addView(notesCol);
        card.addView(notesScroll,new LinearLayout.LayoutParams(-1,-2));
        ui.gap(card,14);

        // Primary one-click upgrade button
        TextView upgradeBtn=ui.primary(L10n.tr("立即一键升级"),()->{
            if(ref[0]!=null)ref[0].dismiss();
            startAppUpdateInstall();
        });
        upgradeBtn.setMinHeight(dp(46));
        upgradeBtn.setTextSize(15);
        card.addView(upgradeBtn,new LinearLayout.LayoutParams(-1,dp(46)));
        ui.gap(card,9);

        // Secondary row: [稍后] + [手动下载 ↗] fallback for "遇到万一"
        LinearLayout secRow=row();
        TextView laterBtn=ui.secondaryButton(L10n.tr("稍后提醒"),SECONDARY,()->{
            if(ref[0]!=null)ref[0].dismiss();
        });
        laterBtn.setMinHeight(dp(40));
        secRow.addView(laterBtn,new LinearLayout.LayoutParams(0,dp(40),1f));
        secRow.addView(new View(this),new LinearLayout.LayoutParams(dp(8),1));
        TextView manualBtn=ui.secondaryButton(L10n.tr("浏览器手动下载 ↗"),BLUE,()->{
            openManualUpdateBrowser(appUpdates.downloadUrl);
        });
        manualBtn.setMinHeight(dp(40));
        secRow.addView(manualBtn,new LinearLayout.LayoutParams(0,dp(40),1.3f));
        card.addView(secRow,new LinearLayout.LayoutParams(-1,-2));

        AlertDialog dlg=ui.showCardDialog(this,card,true);
        ref[0]=dlg;
        activeUpdatePromptDialog=dlg;
        dlg.setOnDismissListener(d->{if(activeUpdatePromptDialog==dlg)activeUpdatePromptDialog=null;});
    }
    private void renderAppUpdates(){
        boolean available=appUpdates.updateAvailable();
        if(settingsUpdateDot!=null)settingsUpdateDot.setVisibility(available?View.VISIBLE:View.GONE);
        if(aboutUpdateDot!=null)aboutUpdateDot.setVisibility(available?View.VISIBLE:View.GONE);
        if(aboutUpdateLabel!=null)aboutUpdateLabel.setVisibility(available?View.VISIBLE:View.GONE);
        if(settingsUpdateButton!=null)settingsUpdateButton.setContentDescription(available?L10n.tr("设置，有新版本"):L10n.tr("设置"));
        if(aboutUpdateRow!=null)aboutUpdateRow.setContentDescription(available?L10n.tr("关于，有新版本"):L10n.tr("关于"));
        if(aboutPages!=null&&page.equals("about"))aboutPages.renderUpdates();
        if(available&&foreground&&!isFinishing()&&!isDestroyed()&&session==null
                &&!appUpdates.availableVersion.equals(promptedAppUpdateVersion)){
            manualUpdateCheckPending=false;
            promptedAppUpdateVersion=appUpdates.availableVersion;
            showAppUpdateDialog(true);
        } else if (manualUpdateCheckPending && appUpdates.status == AppUpdateChecker.Status.UP_TO_DATE) {
            manualUpdateCheckPending = false;
            toast(L10n.format("当前已是最新版本 v{0}", applicationVersion()));
        } else if (manualUpdateCheckPending && appUpdates.status == AppUpdateChecker.Status.FAILED) {
            manualUpdateCheckPending = false;
            toast(L10n.tr("检查更新失败，请稍后重试"));
        }
    }
    private boolean appUpdateDownloading = false;
    void startAppUpdateInstall() {
        if (appUpdateDownloading) return;
        final String fullUrl = appUpdates.downloadUrl;
        final String fullSha = appUpdates.downloadSha256;
        final long fullSize = appUpdates.downloadSize;
        final String dFromVer = appUpdates.deltaFromVersion;
        final String dFromSha = appUpdates.deltaFromSha256;
        final String dUrl = appUpdates.deltaUrl;
        final String dSha = appUpdates.deltaSha256;
        final long dSize = appUpdates.deltaSize;
        if (fullUrl == null || fullUrl.isEmpty()) return;
        appUpdateDownloading = true;
        final String targetVer = appUpdates.availableVersion;

        // Unified 22dp Live Update Progress Card with circular Logo progress ring + animated bar + fallback
        LinearLayout pCard = ui.dialogCard();
        pCard.setGravity(Gravity.CENTER_HORIZONTAL);
        final MobileUi.InteractiveLogoOrb dlOrb = ui.interactiveLogo(72, true, null);
        dlOrb.setProgress(0.03f);
        pCard.addView(dlOrb, ui.size(72, 72));
        ui.gap(pCard, 10);
        TextView pTitle = text(L10n.format("正在升级至 v{0}", targetVer), 17, true);
        pTitle.setGravity(Gravity.CENTER);
        pCard.addView(pTitle);
        ui.gap(pCard, 3);
        TextView pSub = text(L10n.tr("Ed25519 签名校验通过后将自动拉起安装器"), 11, false);
        pSub.setTextColor(SECONDARY);
        pSub.setGravity(Gravity.CENTER);
        pCard.addView(pSub);
        ui.gap(pCard, 14);

        LinearLayout stageRow = row();
        final TextView stageText = text(L10n.tr("正在准备更新…"), 13, true);
        stageText.setTextColor(INK);
        stageRow.addView(stageText, new LinearLayout.LayoutParams(0, -2, 1f));
        final TextView pctText = text("0%", 13, true);
        pctText.setTextColor(BLUE);
        pctText.setFontFeatureSettings("tnum");
        stageRow.addView(pctText, new LinearLayout.LayoutParams(-2, -2));
        pCard.addView(stageRow, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(pCard, 8);

        final FrameLayout barTrack = new FrameLayout(this);
        barTrack.setBackground(ui.background(LINE, 4));
        final View barFill = new View(this);
        barFill.setBackground(ui.background(BLUE, 4));
        barTrack.addView(barFill, new FrameLayout.LayoutParams(dp(10), dp(7)));
        pCard.addView(barTrack, new LinearLayout.LayoutParams(-1, dp(7)));
        ui.gap(pCard, 14);

        // Always-available "遇到万一" browser fallback button
        TextView fallbackBtn = ui.secondaryButton(L10n.tr("遇到异常？浏览器手动下载安装包 ↗"), BLUE, () -> {
            openManualUpdateBrowser(fullUrl);
        });
        fallbackBtn.setMinHeight(dp(40));
        fallbackBtn.setTextSize(12);
        pCard.addView(fallbackBtn, new LinearLayout.LayoutParams(-1, dp(40)));

        final AlertDialog progressDialog = ui.showCardDialog(this, pCard, false);
        final java.util.function.BiConsumer<String, Integer> updateProgressUi = (label, pctVal) -> runOnUiThread(() -> {
            int clamped = Math.max(2, Math.min(100, pctVal));
            stageText.setText(label);
            pctText.setText(pctVal + "%");
            dlOrb.setProgress(clamped / 100f);
            if (clamped >= 100) dlOrb.triggerBurst();
            int trackW = barTrack.getWidth();
            if (trackW > 0) {
                ViewGroup.LayoutParams lp = barFill.getLayoutParams();
                lp.width = Math.max(dp(10), Math.round(trackW * (clamped / 100f)));
                barFill.setLayoutParams(lp);
            }
        });

        new Thread(() -> {
            java.io.File outApk = UpdateApkProvider.apkFile(this, targetVer);
            UpdateApkProvider.cleanOldApks(this, null);
            java.io.File patchFile = new java.io.File(outApk.getParentFile(), "update.ydlt");
            try {
                boolean patched = false;
                String curVer = applicationVersion().replaceFirst("^v", "");
                String fromVer = dFromVer == null ? "" : dFromVer.replaceFirst("^v", "");
                if (!dUrl.isEmpty() && !dFromSha.isEmpty() && !dSha.isEmpty() && curVer.equals(fromVer)) {
                    try {
                        java.io.File installedApk = new java.io.File(getApplicationInfo().sourceDir);
                        if (installedApk.isFile() && DeltaPatcher.sha256(installedApk).equalsIgnoreCase(dFromSha)) {
                            updateProgressUi.accept(L10n.tr("正在下载增量补丁…"), 0);
                            DeltaPatcher.downloadToFile(dUrl, patchFile, dSize, dSha,
                                    pct -> updateProgressUi.accept(L10n.tr("正在下载增量补丁…"), pct));
                            updateProgressUi.accept(L10n.tr("正在合成并校验安装包…"), 96);
                            DeltaPatcher.applyYdlt1(installedApk, patchFile, outApk);
                            if (fullSha.isEmpty() || DeltaPatcher.sha256(outApk).equalsIgnoreCase(fullSha)) {
                                patched = true;
                            }
                        }
                    } catch (Exception ignored) {
                        if (outApk.exists()) outApk.delete();
                    } finally {
                        if (patchFile.exists()) patchFile.delete();
                    }
                }
                if (!patched) {
                    updateProgressUi.accept(L10n.tr("正在下载完整安装包…"), 0);
                    DeltaPatcher.downloadToFile(fullUrl, outApk, fullSize, fullSha,
                            pct -> updateProgressUi.accept(L10n.tr("正在下载完整安装包…"), pct));
                }
                updateProgressUi.accept(L10n.tr("下载校验完成，正在启动安装…"), 100);
                runOnUiThread(() -> {
                    appUpdateDownloading = false;
                    if (!isFinishing() && !isDestroyed()) progressDialog.dismiss();
                    try {
                        Intent install = new Intent(Intent.ACTION_VIEW);
                        install.setDataAndType(UpdateApkProvider.contentUri(this, targetVer),
                                "application/vnd.android.package-archive");
                        install.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
                        startActivity(install);
                    } catch (Exception e) {
                        openManualUpdateBrowser(fullUrl);
                    }
                });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    appUpdateDownloading = false;
                    if (!isFinishing() && !isDestroyed()) progressDialog.dismiss();
                    ui.showConfirmCard(this, "warning", false,
                            L10n.tr("自动升级未能完成"),
                            L10n.tr("网络波动或安装包校验异常。可点击「重试一键升级」，或使用浏览器手动下载覆盖安装。"),
                            L10n.tr("浏览器手动下载 ↗"), () -> openManualUpdateBrowser(fullUrl),
                            L10n.tr("关闭"), null,
                            L10n.tr("重试一键升级"), this::startAppUpdateInstall);
                });
            }
        }, "yundesk-ota").start();
    }
    private void about(){
        if(aboutPages==null)aboutPages=new AboutPages(this,ui,this::settings,appUpdates);aboutPages.show();
    }
    private void sendText(String value){sendTextEdit(0,value);}
    private boolean sendTextEdit(int count,String value){
        if(session==null)return false;
        if(session.textEdit(count,value))return true;
        toast(L10n.tr("当前远端不支持直接输入此文本，请使用支持文本输入的被控端版本，或通过剪贴板发送"));return false;
    }
    private void sendKeyChord(int code, int... modifiers) {
        if (!ready || session == null) return;
        // Capture ownership on the input thread before queuing the chord on RTC.
        int[] addedModifiers = Arrays.stream(RemoteShortcuts.normalize(modifiers))
                .filter(modifier -> !physicalKeyboard.isHeld(modifier)).toArray();
        session.chord(code, addedModifiers, !physicalKeyboard.isHeld(code));
    }
    private void shortcut(int code){sendKeyChord(code, hostPlatform.equals("macos") ? 0x5B : 0x11);}
    private void updateCursorDesktopSize() {
        if (video == null) return;
        JSONObject display = displays.optJSONObject(selectedDisplay);
        long width = display == null ? 0 : (long)display.optInt("right") - display.optInt("left");
        long height = display == null ? 0 : (long)display.optInt("bottom") - display.optInt("top");
        video.setCursorDesktopSize(width, height);
    }

    private void selectDisplay(){
        if(!ready)return;int count=Math.min(displays.length(),8);if(count==0){toast(L10n.tr("等待远端屏幕信息"));return;}
        if(count==1){toast(L10n.tr("当前远端仅检测到 1 块屏幕"));return;}
        if(count==2&&session!=null){
            int next=(selectedDisplay+1)%2;
            switchRemoteDisplay(next);
            toast(L10n.format("已切换至屏幕 {0}",next+1));
            return;
        }
        String[] labels=new String[count];for(int i=0;i<count;i++){JSONObject display=displays.optJSONObject(i);labels[i]=(i+1)+" · "+(display==null?L10n.tr("显示器"):display.optString("name",L10n.tr("显示器")));}
        ui.showChoiceCard(this,"display",L10n.tr("显示器"),L10n.tr("切换当前控制的远端屏幕"),labels,selectedDisplay,null,this::switchRemoteDisplay);
    }

    private void switchRemoteDisplay(int displayId) {
        if (session == null || (session.phone.on() && displayId != 0)) return;
        if (displayId != selectedDisplay) {
            if (video != null) video.resetViewport();
            selectedDisplay = displayId;
            remoteFramePortrait = null;
            syncRemoteOrientationFromDisplay();
        }
        updateCursorDesktopSize();
        session.control(4, displayId);
        if (controls != null) {
            controls.displayResolutions(displayResolutions, selectedDisplay);
            controls.resetVideoStatistics();
        }
    }
    private void secureAttention(){
        if(!ready||session==null||!hostPlatform.equals("windows"))return;
        if(!remoteServiceAvailable){controlFeedback(L10n.tr("请在远端启用 CrossDesk 系统服务后重试"));return;}
        session.secureAttention();
    }
    private int remoteBrowserReqId = 1;
    private String remoteBrowserPath = "";
    private String remoteBrowserParent = "";
    private AlertDialog remoteBrowserDialog;
    private TextView remoteBrowserPathView;
    private LinearLayout remoteBrowserList;
    private void chooseFile(){
        if(!ready||session==null||session.isClosed()||session.isViewOnly())return;
        openRemoteFileBrowser();
    }
    private boolean handleSessionFileDrop(View source, DragEvent event) {
        NativeSession target = session;
        if (source != video || target == null || !ready || target.isClosed() || target.isViewOnly()
                || pictureInPictureUi || isInPictureInPictureMode()) return false;
        if (event.getAction() != DragEvent.ACTION_DROP) {
            // Android exposes the actual ClipData only once the user drops it.
            return event.getAction() != DragEvent.ACTION_DRAG_STARTED || event.getClipDescription() != null;
        }
        ClipData clip = event.getClipData();
        if (clip == null) return false;
        List<Uri> files = new ArrayList<>();
        for (int index = 0; index < clip.getItemCount(); index++) {
            Uri uri = clip.getItemAt(index).getUri();
            if (uri != null && "content".equals(uri.getScheme())) files.add(uri);
        }
        if (files.isEmpty()) return false;

        DragAndDropPermissions permissions;
        try {
            permissions = requestDragAndDropPermissions(event);
        } catch (SecurityException denied) {
            permissions = null;
        }
        if (permissions == null) {
            fileTransfer(L10n.tr("所选文件（无法读取或空间不足）"), -1, true, null);
            return false;
        }
        target.sendFiles(files, permissions);
        if (sessionChatAutoPaste) {
            for (Uri u : files) {
                String fname = queryUriDisplayName(u);
                long fsize = queryUriSize(u);
                target.sendSessionChat("drop_paste", "", fname, fsize, true);
            }
        }
        return true;
    }
    private void pickLocalFilesToUpload(){
        if(!ready||session==null||session.isClosed()||session.isViewOnly())return;
        Intent intent=new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("*/*")
                .putExtra(Intent.EXTRA_ALLOW_MULTIPLE,true);
        openDocument(intent,PICK_FILE);
    }
    private void openRemoteFileBrowser(){
        if(!ready||session==null)return;
        LinearLayout card=ui.dialogCard();
        final AlertDialog[] ref=new AlertDialog[1];
        card.addView(ui.dialogHeader(
                ui.iconBadge("folder",40,13,MobileUi.BLUE_SOFT,MobileUi.BLUE_BORDER,BLUE),
                40,L10n.tr("双向文件传输"),L10n.tr("浏览下载电脑文件，或从手机上传"),
                ()->{if(ref[0]!=null)ref[0].dismiss();}));
        ui.gap(card,12);

        LinearLayout topRow=ui.row();
        topRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView upBtn=ui.pillChip(L10n.tr("↑ 上一级"),null,BLUE,MobileUi.BLUE_SOFT,MobileUi.BLUE_BORDER,()->{
            if(session==null)return;
            String target=remoteBrowserParent.isEmpty()?"@roots":remoteBrowserParent;
            requestRemoteDir(target);
        });
        topRow.addView(upBtn,new LinearLayout.LayoutParams(-2,-2));

        TextView rootsBtn=ui.pillChip(L10n.tr("磁盘 / 目录"),null,INK,MobileUi.SURFACE_SUBTLE,LINE,()->requestRemoteDir("@roots"));
        LinearLayout.LayoutParams rlp=new LinearLayout.LayoutParams(-2,-2);
        rlp.leftMargin=dp(6);
        topRow.addView(rootsBtn,rlp);

        View spacer=new View(this);
        topRow.addView(spacer,new LinearLayout.LayoutParams(0,1,1f));

        TextView uploadBtn=ui.pillChip(L10n.tr("上传文件"),null,Color.WHITE,BLUE,BLUE,()->{
            if(remoteBrowserDialog!=null)remoteBrowserDialog.dismiss();
            pickLocalFilesToUpload();
        });
        topRow.addView(uploadBtn,new LinearLayout.LayoutParams(-2,-2));
        card.addView(topRow,new LinearLayout.LayoutParams(-1,-2));
        ui.gap(card,8);

        remoteBrowserPathView=ui.text(L10n.tr("正在加载远端目录…"),11,false);
        remoteBrowserPathView.setTextColor(SECONDARY);
        remoteBrowserPathView.setSingleLine(true);
        remoteBrowserPathView.setEllipsize(TextUtils.TruncateAt.START);
        remoteBrowserPathView.setPadding(ui.dp(10),ui.dp(7),ui.dp(10),ui.dp(7));
        GradientDrawable pathBg=ui.background(MobileUi.SURFACE_SUBTLE,10);
        pathBg.setStroke(Math.max(1,dp(0.5f)),LINE);
        remoteBrowserPathView.setBackground(pathBg);
        card.addView(remoteBrowserPathView,new LinearLayout.LayoutParams(-1,-2));
        ui.gap(card,8);

        ScrollView scroll=new ScrollView(this);
        GradientDrawable listBg=ui.background(MobileUi.SURFACE_CARD_ALT,14);
        listBg.setStroke(Math.max(1,dp(0.75f)),LINE);
        scroll.setBackground(listBg);
        remoteBrowserList=ui.column();
        remoteBrowserList.setPadding(dp(6),dp(6),dp(6),dp(6));
        scroll.addView(remoteBrowserList,new ScrollView.LayoutParams(-1,-2));
        card.addView(scroll,new LinearLayout.LayoutParams(-1,ui.dp(320)));

        remoteBrowserDialog=ui.showCardDialog(this,card,true);
        ref[0]=remoteBrowserDialog;
        remoteBrowserDialog.setOnDismissListener(d->{
            remoteBrowserDialog=null;remoteBrowserList=null;remoteBrowserPathView=null;
        });
        requestRemoteDir(remoteBrowserPath);
    }
    private void requestRemoteDir(String path){
        if(!ready||session==null)return;
        if(remoteBrowserPathView!=null)remoteBrowserPathView.setText("加载中: "+(path.isEmpty()?"主目录":path));
        session.fileBrowserList(++remoteBrowserReqId,path);
    }
    private static String formatFileBytes(long bytes){
        if(bytes<1024)return bytes+" B";
        if(bytes<1024*1024)return String.format(java.util.Locale.US,"%.1f KB",bytes/1024.0);
        if(bytes<1024L*1024*1024)return String.format(java.util.Locale.US,"%.1f MB",bytes/(1024.0*1024.0));
        return String.format(java.util.Locale.US,"%.2f GB",bytes/(1024.0*1024.0*1024.0));
    }
    @Override public void remoteFiles(JSONObject msg){
        if(remoteBrowserDialog==null||remoteBrowserList==null)return;
        if(!msg.optBoolean("ok",false)){
            String err=msg.optString("message","无法读取远端目录");
            if(remoteBrowserPathView!=null)remoteBrowserPathView.setText("读取失败: "+err);
            return;
        }
        if(!msg.has("entries"))return;
        remoteBrowserPath=msg.optString("path","");
        remoteBrowserParent=msg.optString("parent","");
        if(remoteBrowserPathView!=null)remoteBrowserPathView.setText(remoteBrowserPath.isEmpty()?"/":remoteBrowserPath);
        remoteBrowserList.removeAllViews();
        JSONArray entries=msg.optJSONArray("entries");
        if(entries==null||entries.length()==0){
            TextView empty=ui.text("（空目录）",13,false);
            empty.setPadding(ui.dp(8),ui.dp(16),ui.dp(8),ui.dp(16));
            remoteBrowserList.addView(empty);
            return;
        }
        for(int i=0;i<entries.length();i++){
            JSONObject item=entries.optJSONObject(i);
            if(item==null)continue;
            String name=item.optString("name","");
            boolean isDir=item.optBoolean("directory",false);
            long size=item.optLong("size",0);
            String explicitPath=item.optString("path","");
            String fullPath;
            if(!explicitPath.isEmpty()){
                fullPath=explicitPath;
            }else if(remoteBrowserPath.endsWith("/")||remoteBrowserPath.endsWith("\\")){
                fullPath=remoteBrowserPath+name;
            }else{
                String sep=remoteBrowserPath.contains("\\")?"\\":"/";
                fullPath=remoteBrowserPath.isEmpty()?name:(remoteBrowserPath+sep+name);
            }
            LinearLayout itemRow=ui.row();
            itemRow.setPadding(ui.dp(10),ui.dp(10),ui.dp(10),ui.dp(10));
            String iconKind=isDir?"folder":fileVectorIcon(name);
            itemRow.addView(ui.iconBadge(iconKind,30,9,
                    isDir?MobileUi.BLUE_SOFT:Color.WHITE,
                    isDir?MobileUi.BLUE_BORDER:LINE,
                    isDir?BLUE:0xFF475569),ui.size(30,30));
            LinearLayout textCol=ui.column();
            LinearLayout.LayoutParams tclp=new LinearLayout.LayoutParams(0,-2,1f);
            tclp.leftMargin=ui.dp(10);
            tclp.rightMargin=ui.dp(8);
            TextView nameView=ui.text(name,13,isDir);
            nameView.setSingleLine(true);
            nameView.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            textCol.addView(nameView);
            if(!isDir){
                TextView sizeView=ui.text(formatFileBytes(size),11,false);
                sizeView.setTextColor(SECONDARY);
                textCol.addView(sizeView);
            }
            itemRow.addView(textCol,tclp);
            if(isDir){
                TextView chev=ui.text("›",18,false);
                chev.setTextColor(0xFF94A3B8);
                itemRow.addView(chev);
            }else{
                itemRow.addView(ui.icon("download",BLUE),ui.size(17,17));
            }
            itemRow.setClickable(true);itemRow.setFocusable(true);
            itemRow.setOnClickListener(v->{
                if(isDir){
                    requestRemoteDir(fullPath);
                }else if(session!=null){
                    session.fileBrowserDownload(++remoteBrowserReqId,fullPath);
                    toast("正在从远端获取: "+name);
                    if(remoteBrowserDialog!=null)remoteBrowserDialog.dismiss();
                }
            });
            remoteBrowserList.addView(itemRow,new LinearLayout.LayoutParams(-1,-2));
            if(i+1<entries.length())ui.divider(remoteBrowserList);
        }
    }
    private void saveReceivedFile(){
        saveReceivedFile(receivedFile, lastReceivedFileName);
    }
    private void saveReceivedFile(java.io.File target, String displayName){
        if(!ready||session==null||target==null||!target.isFile())return;
        String saveName = (displayName != null && !displayName.isEmpty()) ? displayName : target.getName();
        String mime = UpdateApkProvider.mimeForName(saveName);
        if (mime == null || mime.isEmpty() || "application/octet-stream".equalsIgnoreCase(mime)) {
            mime = "*/*";
        }
        documentToSave = target;
        openDocument(new Intent(Intent.ACTION_CREATE_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType(mime)
                .putExtra(Intent.EXTRA_TITLE, saveName), SAVE_FILE);
    }
    private void openDocument(Intent intent,int request){
        if(documentSession!=null)return;
        documentSession=session;releaseKeys();
        pictureInPicture.choosingDocument(true);updatePictureInPicture();
        try{startActivityForResult(intent,request);mainHandler.postDelayed(documentTimeout,5*60*1000);}
        catch(android.content.ActivityNotFoundException error){documentSession=null;documentToSave=null;pictureInPicture.choosingDocument(false);updatePictureInPicture();controlFeedback(L10n.tr("此设备没有可用的文件选择器"));}
    }
    @Override protected void onActivityResult(int request,int result,Intent data){
        super.onActivityResult(request,result,data);
        if (request == REQUEST_HOST_PROJECTION) {
            if (result == RESULT_OK && data != null) {
                startAndroidHostMode(result, data);
            } else {
                toast(L10n.tr("已取消屏幕共享授权"));
            }
            return;
        }
        if(request!=PICK_FILE&&request!=SAVE_FILE)return;
        NativeSession source=documentSession;java.io.File saved=documentToSave;
        documentSession=null;documentToSave=null;mainHandler.removeCallbacks(documentTimeout);
        pictureInPicture.choosingDocument(false);updatePictureInPicture();
        if(source==null||source!=session||!ready||result!=RESULT_OK||data==null)return;
        if(request==PICK_FILE){
            if(source.isClosed()||source.isViewOnly())return;
            java.util.ArrayList<android.net.Uri> uris=new java.util.ArrayList<>();
            ClipData clip=data.getClipData();
            if(clip!=null&&clip.getItemCount()>0){
                for(int i=0;i<clip.getItemCount();i++){
                    android.net.Uri u=clip.getItemAt(i).getUri();
                    if(u!=null)uris.add(u);
                }
            }else if(data.getData()!=null){
                uris.add(data.getData());
            }
            if(!uris.isEmpty()){
                source.sendFiles(uris);
                boolean fromChat = sessionChatPickingFile;
                sessionChatPickingFile=false;
                if(fromChat || sessionChatAutoPaste){
                    for(android.net.Uri u:uris){
                        String fname=queryUriDisplayName(u);
                        long fsize=queryUriSize(u);
                        String kind=fromChat ? detectChatKind(fname) : "drop_paste";
                        source.sendSessionChat(kind,"",fname,fsize,sessionChatAutoPaste);
                        if(fromChat){
                            sessionChatLines.add("我: ["+detectChatKind(fname)+"] "+fname);
                            if(sessionChatLines.size()>80)sessionChatLines.remove(0);
                        }
                    }
                }
            } else {
                sessionChatPickingFile=false;
            }
        }else if(saved!=null&&data.getData()!=null){
            source.saveFile(saved,data.getData());
        }
    }
    private boolean transferPaused;
    private long transferStartMs;
    private String transferActiveName = "";
    private double transferLastProgress = 0;

    private void toggleTransferPause() {
        NativeSession target = session;
        if (!ready || target == null) return;
        transferPaused = !transferPaused;
        target.setTransferPaused(transferPaused);
        target.sendSessionChat("transfer_pause", transferPaused ? "1" : "0", "", 0, false);
        if (controls != null && !transferActiveName.isEmpty()) {
            String prefix = transferPaused ? L10n.tr("已暂停 · ") : "";
            controls.updateTransferBar(true, transferLastProgress,
                    prefix + transferActiveName + " · " + (int) (transferLastProgress * 100) + "%",
                    transferPaused, false);
        }
    }

    private void cancelActiveTransfer() {
        NativeSession target = session;
        if (ready && target != null) {
            target.cancelTransfers();
            target.sendSessionChat("transfer_cancel", "1", "", 0, false);
        }
        transferPaused = false;
        transferActiveName = "";
        transferLastProgress = 0;
        if (controls != null) controls.updateTransferBar(false, 0, "", false, false);
        toast(L10n.tr("已取消文件传输"));
    }

    private static String formatBytesHuman(long bytes) {
        if (bytes < 1024) return bytes + " B";
        if (bytes < 1024 * 1024) return String.format(java.util.Locale.US, "%.1f KB", bytes / 1024.0);
        if (bytes < 1024L * 1024L * 1024L) return String.format(java.util.Locale.US, "%.1f MB", bytes / (1024.0 * 1024.0));
        return String.format(java.util.Locale.US, "%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    }

    @Override public void fileTransfer(String name,double progress,boolean sending,java.io.File received){
        if(!ready)return;
        if(received!=null)receivedFile=received;
        long now = android.os.SystemClock.elapsedRealtime();
        if (!name.equals(transferActiveName) || progress <= 0.01) {
            transferActiveName = name;
            transferStartMs = now;
            transferPaused = false;
        }
        transferLastProgress = Math.max(0, Math.min(1, progress));
        String rateSuffix = "";
        if (received != null && received.length() > 0 && progress > 0.02) {
            double sec = Math.max(0.2, (now - transferStartMs) / 1000.0);
            long bps = (long) (received.length() / sec);
            rateSuffix = " · " + formatBytesHuman(received.length()) + " · " + formatBytesHuman(bps) + "/s";
        } else if (progress > 0.02 && progress < 1.0) {
            double sec = Math.max(0.2, (now - transferStartMs) / 1000.0);
            int pctPerSec = (int) Math.round((progress * 100.0) / sec);
            if (pctPerSec > 0) rateSuffix = " · ~" + pctPerSec + "%/s";
        }
        String prefix = transferPaused ? L10n.tr("已暂停 · ") : (sending ? L10n.tr("发送 ") : L10n.tr("接收 "));
        String barText = progress < 0 ? L10n.format("{0} 传输失败", name)
                : prefix + name + (progress >= 1 ? L10n.tr(" · 已完成") : " · " + (int)(progress * 100) + "%" + rateSuffix);
        if(controls!=null){
            controls.fileStatus(barText, receivedFile!=null);
            controls.updateTransferBar(true, progress < 0 ? 1.0 : progress, barText, transferPaused, progress < 0);
            if (progress < 0 || progress >= 1.0) {
                transferPaused = false;
                mainHandler.postDelayed(() -> {
                    if (controls != null && (transferLastProgress >= 1.0 || transferActiveName.isEmpty())) {
                        controls.updateTransferBar(false, 0, "", false, false);
                    }
                }, 2200);
            }
        }
        if(!sending && received!=null && progress>=1){
            onReceivedFileReady(name, received);
        }
    }

    private static String fileVectorIcon(String name) {
        String lower = name == null ? "" : name.toLowerCase(java.util.Locale.ROOT);
        if (lower.endsWith(".png") || lower.endsWith(".jpg") || lower.endsWith(".jpeg") || lower.endsWith(".webp") || lower.endsWith(".gif") || lower.endsWith(".heic") || lower.endsWith(".bmp")) return "image";
        if (lower.endsWith(".mp4") || lower.endsWith(".mov") || lower.endsWith(".mkv") || lower.endsWith(".webm") || lower.endsWith(".avi")) return "video";
        if (lower.endsWith(".zip") || lower.endsWith(".rar") || lower.endsWith(".7z") || lower.endsWith(".tar") || lower.endsWith(".gz") || lower.endsWith(".apk") || lower.endsWith(".pkg") || lower.endsWith(".dmg")) return "archive";
        return "file";
    }

    private static final String RECEIVED_FILE_CHANNEL = "yundesk_received_files";
    private int receivedFileNotifySeq = 4100;
    private String lastReceivedFileName = "";
    private java.io.File lastReceivedFileObj;
    private AlertDialog activeShareDialog;
    private static final class ReceivedFileEntry {
        final String name;
        final java.io.File file;
        final android.net.Uri uri;
        final String mime;
        ReceivedFileEntry(String name, java.io.File file, android.net.Uri uri, String mime) {
            this.name = name; this.file = file; this.uri = uri; this.mime = mime;
        }
    }
    private final java.util.ArrayList<ReceivedFileEntry> receivedFiles = new java.util.ArrayList<>();

    private boolean remoteHostAutostart = true;
    private boolean remoteHostAutologin = false;
    private String remoteHostAutoUser = "";
    private Runnable remoteBootDialogRefresh;

    private static boolean isVersionAtLeast368(String ver) {
        if (ver == null || ver.isEmpty()) return false;
        String clean = ver.startsWith("v") || ver.startsWith("V") ? ver.substring(1) : ver;
        String[] parts = clean.split("[^0-9]+");
        if (parts.length < 3) return false;
        try {
            int maj = Integer.parseInt(parts[0]);
            int min = Integer.parseInt(parts[1]);
            int pat = Integer.parseInt(parts[2]);
            if (maj != 3) return maj > 3;
            if (min != 6) return min > 6;
            return pat >= 8;
        } catch (Exception e) {
            return false;
        }
    }

    private void showRemoteDesktop() {
        if (!ready || session == null || session.isViewOnly()) return;
        session.terminalSend("{\"type\":\"yundesk_show_desktop\"}");
        if (!isVersionAtLeast368(remoteHostAppVersion)) {
            sendKeyChord(27);
            mainHandler.postDelayed(() -> {
                if (!ready || session == null || session.isViewOnly()) return;
                if ("macos".equals(hostPlatform)) {
                    // Ctrl+Cmd+F exits native macOS fullscreen on older hosts
                    sendKeyChord(70, 0x11, 0x5B);
                } else {
                    sendKeyChord(68, 0x5B); // Win+D Show Desktop on Windows/Linux
                }
            }, 90);
        }
        toast(L10n.tr("已发送退出全屏 / 显示电脑桌面"));
    }

    private RemoteNetworkStatistics.Snapshot latestNetSnapshot;

    private static String compactPeerDigits(String peerId) {
        if (peerId == null) return "";
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < peerId.length(); i++) {
            char c = peerId.charAt(i);
            if (c >= '0' && c <= '9') sb.append(c);
        }
        return sb.toString();
    }

    private static String normalizeWolMac(String raw) {
        if (raw == null) return "";
        StringBuilder hex = new StringBuilder(12);
        for (int i = 0; i < raw.length(); i++) {
            char c = Character.toUpperCase(raw.charAt(i));
            if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')) hex.append(c);
        }
        if (hex.length() != 12) return "";
        StringBuilder norm = new StringBuilder(17);
        for (int i = 0; i < 12; i += 2) {
            if (i > 0) norm.append(':');
            norm.append(hex.charAt(i)).append(hex.charAt(i + 1));
        }
        String s = norm.toString();
        if ("00:00:00:00:00:00".equals(s) || "FF:FF:FF:FF:FF:FF".equals(s)) return "";
        return s;
    }

    private static byte[] buildWolMagicPacket(String normalizedMac) {
        String[] parts = normalizedMac.split(":");
        if (parts.length != 6) return null;
        byte[] macBytes = new byte[6];
        try {
            for (int i = 0; i < 6; i++) {
                macBytes[i] = (byte) Integer.parseInt(parts[i], 16);
            }
        } catch (Exception e) {
            return null;
        }
        byte[] pkt = new byte[102];
        for (int i = 0; i < 6; i++) pkt[i] = (byte) 0xFF;
        for (int r = 0; r < 16; r++) {
            System.arraycopy(macBytes, 0, pkt, 6 + r * 6, 6);
        }
        return pkt;
    }

    private void wakeRemoteDevice(String peerId) {
        String digits = compactPeerDigits(peerId);
        android.content.SharedPreferences wolPrefs = getSharedPreferences("yundesk_wol", MODE_PRIVATE);
        String mac = digits.isEmpty() ? "" : normalizeWolMac(wolPrefs.getString("mac_" + digits, ""));
        if (mac.isEmpty()) {
            toast(L10n.tr("该设备尚未记录网卡信息，请在其开机在线时连接一次后即可自动记住并支持远程唤醒"));
            return;
        }
        final String bcast = wolPrefs.getString("bcast_" + digits, "").trim();
        final byte[] packet = buildWolMagicPacket(mac);
        if (packet == null) return;
        if (ready && session != null) {
            try {
                JSONObject relay = new JSONObject();
                relay.put("type", "yundesk_wol_relay");
                relay.put("mac", mac);
                relay.put("broadcast", bcast.isEmpty() ? "255.255.255.255" : bcast);
                relay.put("port", 9);
                session.terminalSend(relay.toString());
            } catch (Exception ignored) {}
        }
        new Thread(() -> {
            try (java.net.DatagramSocket sock = new java.net.DatagramSocket()) {
                sock.setBroadcast(true);
                java.net.InetAddress globalBcast = java.net.InetAddress.getByName("255.255.255.255");
                sock.send(new java.net.DatagramPacket(packet, packet.length, globalBcast, 9));
                sock.send(new java.net.DatagramPacket(packet, packet.length, globalBcast, 7));
                if (!bcast.isEmpty() && !"255.255.255.255".equals(bcast)) {
                    java.net.InetAddress subBcast = java.net.InetAddress.getByName(bcast);
                    sock.send(new java.net.DatagramPacket(packet, packet.length, subBcast, 9));
                    sock.send(new java.net.DatagramPacket(packet, packet.length, subBcast, 7));
                }
            } catch (Exception ignored) {}
        }, "yundesk-wol").start();
        toast(L10n.tr("已发送远程唤醒指令") + " (" + mac + ")");
    }

    private void openRemoteBootSettings() {
        if (!ready || session == null || session.isViewOnly()) return;
        session.terminalSend("{\"type\":\"yundesk_boot_control\",\"op\":\"query\"}");

        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];
        card.addView(ui.dialogHeader(
                ui.iconBadge("key", 40, 13, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                40, L10n.tr("开机自启与自动登录"),
                L10n.tr("远程控制电脑开机自启动、重启自动进桌面与一键锁屏解锁"),
                () -> {
                    remoteBootDialogRefresh = null;
                    if (ref[0] != null) ref[0].dismiss();
                }));
        ui.gap(card, 12);

        TextView statusLine = ui.text(L10n.tr("正在同步远端设备自启动状态…"), 12, false);
        statusLine.setTextColor(SECONDARY);
        card.addView(statusLine);
        ui.gap(card, 10);

        final android.widget.Switch autostartSwitch = new android.widget.Switch(this);
        autostartSwitch.setText(L10n.tr("开机自启动 YunDesk"));
        autostartSwitch.setTextColor(INK);
        autostartSwitch.setTextSize(14f);
        autostartSwitch.setChecked(remoteHostAutostart);
        autostartSwitch.setPadding(dp(12), dp(10), dp(12), dp(10));
        GradientDrawable swBg = ui.background(MobileUi.SURFACE_SUBTLE, 14);
        swBg.setStroke(Math.max(1, dp(0.75f)), LINE);
        autostartSwitch.setBackground(swBg);
        final boolean[] programmatic = {false};
        autostartSwitch.setOnCheckedChangeListener((btn, checked) -> {
            if (programmatic[0] || session == null) return;
            remoteHostAutostart = checked;
            try {
                JSONObject req = new JSONObject();
                req.put("type", "yundesk_boot_control");
                req.put("op", "set_autostart");
                req.put("enabled", checked);
                session.terminalSend(req.toString());
            } catch (Exception ignored) {}
        });
        card.addView(autostartSwitch, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(card, 12);

        TextView loginTitle = ui.text(L10n.tr("电脑开机 / 锁屏登录密码"), 12, true);
        loginTitle.setTextColor(INK);
        card.addView(loginTitle);
        ui.gap(card, 6);

        String savedPwd = "";
        try { savedPwd = new SecretStore(this).get(unlockKey()); } catch (Exception ignored) {}
        EditText pwdInput = new EditText(this);
        pwdInput.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        pwdInput.setHint(L10n.tr("输入远端 Mac / Win 系统登录密码"));
        pwdInput.setTextColor(INK);
        pwdInput.setHintTextColor(0xFF94A3B8);
        pwdInput.setTextSize(14f);
        pwdInput.setPadding(dp(13), dp(10), dp(13), dp(10));
        GradientDrawable inBg = ui.background(MobileUi.SURFACE_SUBTLE, 14);
        inBg.setStroke(Math.max(1, dp(0.75f)), LINE);
        pwdInput.setBackground(inBg);
        if (savedPwd != null && !savedPwd.isEmpty()) {
            pwdInput.setText(savedPwd);
            pwdInput.setSelection(pwdInput.getText().length());
        }
        card.addView(pwdInput, new LinearLayout.LayoutParams(-1, dp(44)));
        ui.gap(card, 10);

        LinearLayout actionRow = row();
        TextView enableAutoLoginBtn = ui.primary(L10n.tr("开启重启自动登录"), () -> {
            String pwd = pwdInput.getText().toString();
            if (pwd.isEmpty()) {
                toast(L10n.tr("请先输入电脑的系统登录密码"));
                return;
            }
            try { new SecretStore(this).put(unlockKey(), pwd); } catch (Exception ignored) {}
            try {
                JSONObject req = new JSONObject();
                req.put("type", "yundesk_boot_control");
                req.put("op", "set_autologin");
                req.put("enabled", true);
                req.put("password", pwd);
                session.terminalSend(req.toString());
                toast(L10n.tr("正在配置远端重启自动登录…"));
            } catch (Exception ignored) {}
        });
        enableAutoLoginBtn.setMinHeight(dp(42));
        actionRow.addView(enableAutoLoginBtn, new LinearLayout.LayoutParams(0, dp(42), 1.2f));
        actionRow.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));

        TextView unlockNowBtn = ui.secondaryButton(L10n.tr("立即解锁"), BLUE, () -> {
            String pwd = pwdInput.getText().toString();
            if (pwd.isEmpty()) {
                toast(L10n.tr("请先输入密码"));
                return;
            }
            try { new SecretStore(this).put(unlockKey(), pwd); } catch (Exception ignored) {}
            if (ref[0] != null) ref[0].dismiss();
            sendUnlockText(pwd);
        });
        unlockNowBtn.setMinHeight(dp(42));
        actionRow.addView(unlockNowBtn, new LinearLayout.LayoutParams(0, dp(42), 0.9f));
        card.addView(actionRow);

        ui.gap(card, 8);
        TextView disableAutoLoginBtn = ui.secondaryButton(L10n.tr("关闭重启自动登录"), SECONDARY, () -> {
            String pwd = pwdInput.getText().toString();
            try {
                JSONObject req = new JSONObject();
                req.put("type", "yundesk_boot_control");
                req.put("op", "set_autologin");
                req.put("enabled", false);
                req.put("password", pwd);
                session.terminalSend(req.toString());
            } catch (Exception ignored) {}
        });
        disableAutoLoginBtn.setMinHeight(dp(38));
        card.addView(disableAutoLoginBtn, new LinearLayout.LayoutParams(-1, dp(38)));

        remoteBootDialogRefresh = () -> {
            programmatic[0] = true;
            autostartSwitch.setChecked(remoteHostAutostart);
            programmatic[0] = false;
            String userSuffix = (remoteHostAutoUser == null || remoteHostAutoUser.isEmpty())
                    ? "" : (" (" + remoteHostAutoUser + ")");
            statusLine.setText((remoteHostAutostart ? "● 自启动：已开启" : "○ 自启动：未开启")
                    + "   ·   "
                    + (remoteHostAutologin ? ("● 自动登录：已开启" + userSuffix) : "○ 自动登录：需输密码"));
        };
        remoteBootDialogRefresh.run();

        AlertDialog dlg = ui.showCardDialog(this, card, true);
        ref[0] = dlg;
        dlg.setOnDismissListener(d -> remoteBootDialogRefresh = null);
    }

    private void switchRemoteIme() {
        if (!ready || session == null || session.isViewOnly()) return;
        session.terminalSend("{\"type\":\"yundesk_switch_ime\"}");
        toast(L10n.tr("正在切换远端输入法…"));
    }

    private void reshareLastReceivedFile() {
        if (lastReceivedFileObj != null && lastReceivedFileObj.isFile()) {
            onReceivedFileReady(lastReceivedFileName, lastReceivedFileObj);
        } else {
            toast(L10n.tr("暂无最近收到的文件"));
        }
    }

    private void onReceivedFileReady(String name, java.io.File received){
        try {
            lastReceivedFileName = name;
            lastReceivedFileObj = received;
            android.net.Uri uri = UpdateApkProvider.stageReceivedFile(this, received, name);
            String mime = UpdateApkProvider.mimeForName(name);
            for (int i = receivedFiles.size() - 1; i >= 0; i--) {
                if (receivedFiles.get(i).file.equals(received)) receivedFiles.remove(i);
            }
            receivedFiles.add(0, new ReceivedFileEntry(name, received, uri, mime));
            while (receivedFiles.size() > 20) receivedFiles.remove(receivedFiles.size() - 1);
            ClipboardManager cm = getSystemService(ClipboardManager.class);
            if (cm != null) {
                try {
                    cm.setPrimaryClip(ClipSync.fromSession(ClipData.newUri(getContentResolver(), name, uri)));
                } catch (Exception ignored) {}
            }
            Intent share = new Intent(Intent.ACTION_SEND);
            share.setType(mime);
            share.putExtra(Intent.EXTRA_STREAM, uri);
            share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            Intent chooser = Intent.createChooser(share, L10n.tr("分享到任意应用"));
            chooser.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_GRANT_READ_URI_PERMISSION);
            if (foreground && !isFinishing() && !isDestroyed()) {
                if (activeShareDialog != null && activeShareDialog.isShowing()) {
                    try { activeShareDialog.dismiss(); } catch (Exception ignored) {}
                }
                LinearLayout card = ui.dialogCard();
                final AlertDialog[] ref = new AlertDialog[1];
                int totalCount = receivedFiles.size();
                String headerTitle = totalCount > 1
                        ? L10n.format("已收到 {0} 个桌面文件", totalCount)
                        : L10n.tr("已收到桌面文件");
                String headerSub = totalCount > 1
                        ? L10n.tr("保持原始格式，可逐个保存或一键分享")
                        : formatBytesHuman(received.length()) + " · " + L10n.tr("已复制 URI，可多次分享到不同应用");
                card.addView(ui.dialogHeader(
                        ui.iconBadge(fileVectorIcon(name), 44, 14, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                        44, headerTitle, headerSub,
                        () -> { if (ref[0] != null) ref[0].dismiss(); }));
                ui.gap(card, 12);

                if (totalCount == 1) {
                    // Single file preview box
                    LinearLayout fileBox = ui.row();
                    fileBox.setPadding(dp(12), dp(10), dp(12), dp(10));
                    GradientDrawable fileBoxBg = ui.background(MobileUi.SURFACE_CARD_ALT, 13);
                    fileBoxBg.setStroke(Math.max(1, dp(0.75f)), LINE);
                    fileBox.setBackground(fileBoxBg);
                    TextView fileNameView = ui.text(name, 13, true);
                    fileNameView.setTextColor(INK);
                    fileNameView.setMaxLines(2);
                    fileNameView.setEllipsize(TextUtils.TruncateAt.MIDDLE);
                    fileBox.addView(fileNameView, new LinearLayout.LayoutParams(0, -2, 1f));
                    card.addView(fileBox, new LinearLayout.LayoutParams(-1, -2));
                } else {
                    // Multi-file list (e.g. desktop workspace auto-delivery batch)
                    android.widget.ScrollView listScroll = new android.widget.ScrollView(this);
                    LinearLayout listWrap = ui.column();
                    int shown = Math.min(totalCount, 12);
                    for (int i = 0; i < shown; i++) {
                        final ReceivedFileEntry entry = receivedFiles.get(i);
                        LinearLayout row = ui.row();
                        row.setPadding(dp(10), dp(8), dp(10), dp(8));
                        GradientDrawable rowBg = ui.background(MobileUi.SURFACE_CARD_ALT, 11);
                        rowBg.setStroke(Math.max(1, dp(0.75f)), LINE);
                        row.setBackground(rowBg);
                        LinearLayout infoCol = ui.column();
                        TextView fn = ui.text(entry.name, 12, true);
                        fn.setTextColor(INK);
                        fn.setMaxLines(1);
                        fn.setEllipsize(TextUtils.TruncateAt.MIDDLE);
                        TextView fs = ui.text(formatBytesHuman(entry.file.length()), 11, false);
                        fs.setTextColor(SECONDARY);
                        infoCol.addView(fn);
                        infoCol.addView(fs);
                        row.addView(infoCol, new LinearLayout.LayoutParams(0, -2, 1f));
                        TextView rowSave = ui.pillChip(L10n.tr("保存"), null, INK, Color.WHITE, LINE, () -> {
                            saveReceivedFile(entry.file, entry.name);
                        });
                        row.addView(rowSave, new LinearLayout.LayoutParams(-2, -2));
                        row.addView(new View(this), new LinearLayout.LayoutParams(dp(6), 1));
                        TextView rowShare = ui.pillChip(L10n.tr("分享"), null, BLUE, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, () -> {
                            Intent s = new Intent(Intent.ACTION_SEND);
                            s.setType(entry.mime);
                            s.putExtra(Intent.EXTRA_STREAM, entry.uri);
                            s.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                            Intent c = Intent.createChooser(s, L10n.tr("分享到任意应用"));
                            c.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_GRANT_READ_URI_PERMISSION);
                            try { startActivity(c); } catch (Exception ignored) {}
                        });
                        row.addView(rowShare, new LinearLayout.LayoutParams(-2, -2));
                        listWrap.addView(row, new LinearLayout.LayoutParams(-1, -2));
                        if (i + 1 < shown) ui.gap(listWrap, 6);
                    }
                    listScroll.addView(listWrap, new LinearLayout.LayoutParams(-1, -2));
                    card.addView(listScroll, new LinearLayout.LayoutParams(-1, Math.min(dp(220), dp(56 * shown))));
                }
                ui.gap(card, 14);

                // Primary gradient share button with vector icon
                LinearLayout shareBtnWrap = ui.row();
                shareBtnWrap.setGravity(Gravity.CENTER);
                GradientDrawable shareGrad = new GradientDrawable(GradientDrawable.Orientation.TL_BR,
                        new int[]{0xFF3B82F6, 0xFF2563EB, 0xFF1D4ED8});
                shareGrad.setCornerRadius(dp(14));
                shareGrad.setStroke(Math.max(1, dp(0.5f)), 0x33FFFFFF);
                shareBtnWrap.setBackground(shareGrad);
                shareBtnWrap.addView(ui.icon("share", Color.WHITE), ui.size(18, 18));
                TextView shareLbl = ui.text(totalCount > 1
                        ? L10n.format("一键分享全部 {0} 个文件", totalCount)
                        : L10n.tr("分享到微信 / 小红书 / 飞书 / 任意应用"), 14, true);
                shareLbl.setTextColor(Color.WHITE);
                LinearLayout.LayoutParams sllp = new LinearLayout.LayoutParams(-2, -2);
                sllp.leftMargin = dp(8);
                shareBtnWrap.addView(shareLbl, sllp);
                shareBtnWrap.setClickable(true);
                shareBtnWrap.setFocusable(true);
                card.addView(shareBtnWrap, new LinearLayout.LayoutParams(-1, dp(46)));
                ui.gap(card, 10);

                LinearLayout secRow = ui.row();
                TextView saveBtn = ui.secondaryButton(L10n.tr("保存到本地"), INK, () -> {
                    if (ref[0] != null) ref[0].dismiss();
                    saveReceivedFile(received, name);
                });
                saveBtn.setMinHeight(dp(42));
                secRow.addView(saveBtn, new LinearLayout.LayoutParams(0, dp(42), 1f));
                secRow.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));

                TextView laterBtn = ui.secondaryButton(L10n.tr("完成"), SECONDARY, () -> {
                    if (ref[0] != null) ref[0].dismiss();
                });
                laterBtn.setMinHeight(dp(42));
                secRow.addView(laterBtn, new LinearLayout.LayoutParams(0, dp(42), 1f));
                card.addView(secRow, new LinearLayout.LayoutParams(-1, -2));

                // Keep card open after sharing so user can come back and share to another app without re-transferring!
                shareBtnWrap.setOnClickListener(v -> {
                    try {
                        if (receivedFiles.size() > 1) {
                            java.util.ArrayList<android.net.Uri> allUris = new java.util.ArrayList<>();
                            for (ReceivedFileEntry e : receivedFiles) allUris.add(e.uri);
                            Intent multi = new Intent(Intent.ACTION_SEND_MULTIPLE);
                            multi.setType("*/*");
                            multi.putParcelableArrayListExtra(Intent.EXTRA_STREAM, allUris);
                            multi.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                            Intent mc = Intent.createChooser(multi, L10n.tr("分享全部文件"));
                            mc.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_GRANT_READ_URI_PERMISSION);
                            startActivity(mc);
                        } else {
                            startActivity(chooser);
                        }
                    } catch (Exception ignored) {}
                });
                AlertDialog dlg = ui.showCardDialog(this, card, true);
                ref[0] = dlg;
                activeShareDialog = dlg;
                dlg.setOnDismissListener(d -> { if (activeShareDialog == dlg) activeShareDialog = null; });
            } else {
                postReceivedFileNotification(name, chooser);
            }
        } catch (Exception ignored) {}
    }

    private void postReceivedFileNotification(String name, Intent chooser) {
        try {
            android.app.NotificationManager nm = getSystemService(android.app.NotificationManager.class);
            if (nm == null) return;
            if (android.os.Build.VERSION.SDK_INT >= 26) {
                android.app.NotificationChannel ch = new android.app.NotificationChannel(
                        RECEIVED_FILE_CHANNEL,
                        L10n.tr("收到桌面文件"),
                        android.app.NotificationManager.IMPORTANCE_HIGH);
                ch.setDescription(L10n.tr("后台收到桌面端发来的文件时弹出快捷分享通知"));
                nm.createNotificationChannel(ch);
            }
            int id = ++receivedFileNotifySeq;
            int flags = android.app.PendingIntent.FLAG_UPDATE_CURRENT
                    | (android.os.Build.VERSION.SDK_INT >= 23 ? android.app.PendingIntent.FLAG_IMMUTABLE : 0);
            android.app.PendingIntent pi = android.app.PendingIntent.getActivity(this, id, chooser, flags);
            android.app.Notification.Builder b = android.os.Build.VERSION.SDK_INT >= 26
                    ? new android.app.Notification.Builder(this, RECEIVED_FILE_CHANNEL)
                    : new android.app.Notification.Builder(this);
            b.setSmallIcon(R.drawable.ic_remote_session)
                    .setColor(BLUE)
                    .setLargeIcon(android.graphics.BitmapFactory.decodeResource(getResources(), R.drawable.mobile_brand))
                    .setContentTitle(L10n.tr("收到桌面文件"))
                    .setContentText(L10n.format("{0} · 点击分享到微信/飞书等任意应用", name))
                    .setAutoCancel(true)
                    .setContentIntent(pi);
            if (android.os.Build.VERSION.SDK_INT < 26) {
                b.setPriority(android.app.Notification.PRIORITY_HIGH);
            }
            nm.notify(id, b.build());
        } catch (Exception ignored) {}
    }
    @Override public void controlFeedback(String message){
        toast(message);
    }
    private final java.util.ArrayList<String> sessionChatLines = new java.util.ArrayList<>();
    private boolean sessionChatAutoPaste = true;
    private boolean sessionChatPickingFile = false;
    private String queryUriDisplayName(android.net.Uri uri) {
        try (android.database.Cursor c = getContentResolver().query(
                uri, new String[]{android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String n = c.getString(0);
                if (n != null && !n.isEmpty()) return n;
            }
        } catch (Exception ignored) { }
        String seg = uri.getLastPathSegment();
        return (seg != null && !seg.isEmpty()) ? seg : "file";
    }
    private long queryUriSize(android.net.Uri uri) {
        try (android.database.Cursor c = getContentResolver().query(
                uri, new String[]{android.provider.OpenableColumns.SIZE}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) return c.getLong(0);
        } catch (Exception ignored) { }
        return 0L;
    }
    private static String detectChatKind(String name) {
        String lower = name == null ? "" : name.toLowerCase(java.util.Locale.ROOT);
        if (lower.endsWith(".png") || lower.endsWith(".jpg") || lower.endsWith(".jpeg")
                || lower.endsWith(".webp") || lower.endsWith(".gif") || lower.endsWith(".bmp")
                || lower.endsWith(".heic")) return "image";
        if (lower.endsWith(".mp4") || lower.endsWith(".mov") || lower.endsWith(".mkv")
                || lower.endsWith(".webm") || lower.endsWith(".avi") || lower.endsWith(".m4v")) return "video";
        return "file";
    }
    private void sessionChat() {
        NativeSession target = session;
        if (!ready || target == null) return;

        LinearLayout card = ui.dialogCard();
        card.setPadding(0, 0, 0, 0);
        final AlertDialog[] ref = new AlertDialog[1];

        // 1. Unified Header bar: vector badge + Title + Auto-paste capsule + Close button
        LinearLayout header = ui.row();
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(16), dp(14), dp(14), dp(12));
        FrameLayout chatBadge = ui.iconBadge("chat", 38, 12, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE);
        LinearLayout.LayoutParams cbLp = ui.size(38, 38);
        cbLp.rightMargin = dp(10);
        header.addView(chatBadge, cbLp);

        LinearLayout titleCol = ui.column();
        TextView title = ui.text(L10n.tr("会话传输助手"), 16, true);
        title.setTextColor(INK);
        TextView sub = ui.text(L10n.tr("点气泡可复制 · 开启自动直贴直入电脑框"), 11, false);
        sub.setTextColor(SECONDARY);
        titleCol.addView(title);
        ui.gap(titleCol, 2);
        titleCol.addView(sub);
        header.addView(titleCol, new LinearLayout.LayoutParams(0, -2, 1f));

        TextView pasteChip = ui.text("", 11, true);
        pasteChip.setGravity(Gravity.CENTER);
        pasteChip.setPadding(dp(10), dp(6), dp(10), dp(6));
        Runnable styleChip = () -> {
            pasteChip.setText(sessionChatAutoPaste ? L10n.tr("✓ 自动直贴") : L10n.tr("自动直贴"));
            pasteChip.setTextColor(sessionChatAutoPaste ? BLUE : SECONDARY);
            GradientDrawable cBg = ui.background(sessionChatAutoPaste ? MobileUi.BLUE_SOFT : MobileUi.SURFACE_SUBTLE, 12);
            cBg.setStroke(Math.max(1, dp(0.75f)), sessionChatAutoPaste ? MobileUi.BLUE_BORDER : LINE);
            pasteChip.setBackground(cBg);
        };
        styleChip.run();
        pasteChip.setOnClickListener(v -> {
            sessionChatAutoPaste = !sessionChatAutoPaste;
            styleChip.run();
        });
        LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(-2, -2);
        chipLp.rightMargin = dp(8);
        header.addView(pasteChip, chipLp);

        View closeBtn = ui.iconButton("close", L10n.tr("关闭"), () -> { if (ref[0] != null) ref[0].dismiss(); });
        header.addView(closeBtn, ui.size(30, 30));
        card.addView(header, new LinearLayout.LayoutParams(-1, -2));

        View dividerTop = new View(this);
        dividerTop.setBackgroundColor(LINE);
        card.addView(dividerTop, new LinearLayout.LayoutParams(-1, Math.max(1, dp(0.75f))));

        // 2. Chat bubble stream (matching Desktop SessionChatWindow colors 1:1)
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.setBackgroundColor(MobileUi.BACKGROUND);
        scroll.setFillViewport(true);
        LinearLayout list = ui.column();
        list.setPadding(dp(14), dp(12), dp(14), dp(12));
        scroll.addView(list, new FrameLayout.LayoutParams(-1, -2));
        card.addView(scroll, new LinearLayout.LayoutParams(-1, dp(250)));

        Runnable renderBubbles = () -> {
            list.removeAllViews();
            if (sessionChatLines.isEmpty()) {
                TextView empty = ui.text(L10n.tr("暂无消息\n\n· 下方一键发手机剪贴板、选文件/图片或浏览电脑文件\n· 开启「自动直贴」可直接贴进电脑微信 / 飞书 / AI 对话框"), 12, false);
                empty.setTextColor(0xFF94A3B8);
                empty.setLineSpacing(0, 1.3f);
                empty.setGravity(Gravity.CENTER);
                empty.setPadding(dp(14), dp(52), dp(14), dp(52));
                list.addView(empty, new LinearLayout.LayoutParams(-1, -2));
                return;
            }
            for (String raw : sessionChatLines) {
                boolean mine = raw.startsWith("我:") || raw.startsWith("我：");
                String body = raw.replaceFirst("^(我|对方)[:：]\\s*", "");
                LinearLayout row = ui.row();
                row.setGravity(mine ? Gravity.END : Gravity.START);
                TextView bubble = ui.text(body, 13, false);
                bubble.setTextColor(INK);
                bubble.setLineSpacing(0, 1.2f);
                bubble.setPadding(dp(13), dp(9), dp(13), dp(9));
                GradientDrawable bBg = ui.background(mine ? MobileUi.BLUE_SOFT : Color.WHITE, 15);
                bBg.setStroke(Math.max(1, dp(0.75f)), mine ? MobileUi.BLUE_BORDER : LINE);
                bubble.setBackground(bBg);
                bubble.setMaxWidth(dp(258));
                bubble.setOnClickListener(v -> {
                    ClipboardManager cm = getSystemService(ClipboardManager.class);
                    if (cm != null) {
                        cm.setPrimaryClip(ClipData.newPlainText("YunDesk", body));
                        toast(L10n.tr("已复制到剪贴板"));
                    }
                });
                row.addView(bubble, new LinearLayout.LayoutParams(-2, -2));
                LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(-1, -2);
                rlp.bottomMargin = dp(8);
                list.addView(row, rlp);
            }
            scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN));
        };
        renderBubbles.run();

        View dividerBottom = new View(this);
        dividerBottom.setBackgroundColor(LINE);
        card.addView(dividerBottom, new LinearLayout.LayoutParams(-1, Math.max(1, dp(0.75f))));

        // 3. Quick-action pill toolbar (1:1 functional parity with Desktop SessionChatWindow!)
        LinearLayout quickStrip = ui.row();
        quickStrip.setPadding(dp(12), dp(10), dp(12), dp(4));
        TextView sendClipPill = ui.pillChip(L10n.tr("发剪贴板"), "clipboard", INK, MobileUi.SURFACE_CARD_ALT, LINE, () -> {
            ClipboardManager cm = getSystemService(ClipboardManager.class);
            ClipData cd = null;
            try { cd = cm != null ? cm.getPrimaryClip() : null; } catch (Exception ignored) {}
            java.util.List<Uri> clipUris = extractClipboardUris(cd);
            String preferredTxt = extractPreferredClipboardText(cd, clipUris);
            String clipTxt = preferredTxt.trim();
            if (!clipTxt.isEmpty()) {
                lastAutoSyncedLocalClip = preferredTxt;
                byte[] utf8 = preferredTxt.getBytes(java.nio.charset.StandardCharsets.UTF_8);
                if (utf8.length <= NativeSession.MAX_CLIPBOARD_BYTES && preferredTxt.indexOf('\0') < 0) {
                    target.sendClipboardSilent(utf8);
                }
                target.sendSessionChat("text", clipTxt, "", 0, sessionChatAutoPaste);
                sessionChatLines.add("我: " + clipTxt);
                if (sessionChatLines.size() > 80) sessionChatLines.remove(0);
                renderBubbles.run();
                toast(sessionChatAutoPaste ? L10n.tr("已发送并直贴电脑对话框") : L10n.tr("已发送剪贴板文本"));
                return;
            }
            if (!clipUris.isEmpty()) {
                target.sendFiles(clipUris);
                for (Uri u : clipUris) {
                    String fname = queryUriDisplayName(u);
                    long fsize = queryUriSize(u);
                    String mime = getContentResolver().getType(u);
                    String kind = (mime != null && mime.startsWith("image/")) ? "image" : "file";
                    target.sendSessionChat(kind, "", fname, fsize, sessionChatAutoPaste);
                    sessionChatLines.add("我: [" + ("image".equals(kind) ? L10n.tr("图片") : L10n.tr("文件")) + "] " + fname);
                    if (sessionChatLines.size() > 80) sessionChatLines.remove(0);
                }
                renderBubbles.run();
                toast(sessionChatAutoPaste ? L10n.tr("已发送剪贴板图片并直贴电脑") : L10n.tr("已发送剪贴板图片"));
                return;
            }
            toast(L10n.tr("手机剪贴板暂无文本或图片"));
        });
        quickStrip.addView(sendClipPill, new LinearLayout.LayoutParams(-2, -2));

        TextView pickMediaPill = ui.pillChip(L10n.tr("选文件/图片"), "upload", INK, MobileUi.SURFACE_CARD_ALT, LINE, () -> {
            if (ref[0] != null) ref[0].dismiss();
            sessionChatPickingFile = true;
            pickLocalFilesToUpload();
        });
        LinearLayout.LayoutParams pmpLp = new LinearLayout.LayoutParams(-2, -2);
        pmpLp.leftMargin = dp(6);
        quickStrip.addView(pickMediaPill, pmpLp);

        TextView remoteDirPill = ui.pillChip(L10n.tr("远端文件"), "folder", BLUE, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, () -> {
            if (ref[0] != null) ref[0].dismiss();
            openRemoteFileBrowser();
        });
        LinearLayout.LayoutParams rdpLp = new LinearLayout.LayoutParams(-2, -2);
        rdpLp.leftMargin = dp(6);
        quickStrip.addView(remoteDirPill, rdpLp);
        card.addView(quickStrip, new LinearLayout.LayoutParams(-1, -2));

        // 4. Bottom composer bar: [upload icon] [Rounded Input] [Gradient 发送]
        LinearLayout composer = ui.row();
        composer.setGravity(Gravity.CENTER_VERTICAL);
        composer.setPadding(dp(12), dp(6), dp(12), dp(12));

        View attachBtn = ui.iconButton("upload", L10n.tr("发送文件或图片"), () -> {
            if (ref[0] != null) ref[0].dismiss();
            sessionChatPickingFile = true;
            pickLocalFilesToUpload();
        });
        LinearLayout.LayoutParams attachLp = ui.size(38, 38);
        attachLp.rightMargin = dp(8);
        composer.addView(attachBtn, attachLp);

        EditText input = new EditText(this);
        input.setHint(L10n.tr("输入文字或粘贴链接…"));
        input.setHintTextColor(0xFF94A3B8);
        input.setTextColor(INK);
        input.setTextSize(14f);
        input.setMaxLines(3);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setPadding(dp(13), dp(9), dp(13), dp(9));
        GradientDrawable inBg = ui.background(MobileUi.SURFACE_SUBTLE, 14);
        inBg.setStroke(Math.max(1, dp(0.75f)), LINE);
        input.setBackground(inBg);
        LinearLayout.LayoutParams inputLp = new LinearLayout.LayoutParams(0, -2, 1f);
        inputLp.rightMargin = dp(8);
        composer.addView(input, inputLp);

        TextView sendBtn = ui.primary(L10n.tr("发送"), () -> {
            String text = input.getText().toString().trim();
            if (text.isEmpty()) return;
            target.sendSessionChat("text", text, "", 0, sessionChatAutoPaste);
            sessionChatLines.add("我: " + text);
            if (sessionChatLines.size() > 80) sessionChatLines.remove(0);
            input.setText("");
            renderBubbles.run();
        });
        sendBtn.setMinHeight(dp(38));
        sendBtn.setTextSize(13);
        sendBtn.setPadding(dp(15), 0, dp(15), 0);
        composer.addView(sendBtn, new LinearLayout.LayoutParams(-2, dp(38)));
        card.addView(composer, new LinearLayout.LayoutParams(-1, -2));

        ref[0] = ui.showCardDialog(this, card, true);
        if (ref[0].getWindow() != null) {
            ref[0].getWindow().setSoftInputMode(
                    WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE
                            | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        }
        input.postDelayed(() -> {
            input.requestFocus();
            InputMethodManager imm = getSystemService(InputMethodManager.class);
            if (imm != null) imm.showSoftInput(input, InputMethodManager.SHOW_IMPLICIT);
        }, 50);
    }
    private void clipboard() {
        NativeSession target = session;
        if (!ready || target == null) return;

        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];

        // 1. Unified Header with vector clipboard badge
        card.addView(ui.dialogHeader(
                ui.iconBadge("clipboard", 40, 13, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                40, L10n.tr("剪贴板双向同步"),
                L10n.tr("手机 ↔ 电脑同步文本，支持一键直贴电脑输入框"),
                () -> { if (ref[0] != null) ref[0].dismiss(); }));
        ui.gap(card, 14);

        // 2. Remote clipboard preview card
        ClipboardManager clipboard = getSystemService(ClipboardManager.class);
        LinearLayout remoteCard = ui.row();
        remoteCard.setGravity(Gravity.CENTER_VERTICAL);
        remoteCard.setPadding(dp(13), dp(11), dp(11), dp(11));
        GradientDrawable remoteBg = ui.background(MobileUi.SURFACE_CARD_ALT, 14);
        remoteBg.setStroke(Math.max(1, dp(0.75f)), LINE);
        remoteCard.setBackground(remoteBg);

        LinearLayout remoteTextCol = ui.column();
        TextView remoteLabel = ui.text(L10n.tr("电脑端当前剪贴板"), 11, true);
        remoteLabel.setTextColor(SECONDARY);
        ui.gap(remoteTextCol, 3);
        TextView remotePreview = ui.text(
                remoteClipboard.isEmpty() ? L10n.tr("暂无远端文本，在电脑上复制后将自动同步至此处") : remoteClipboard,
                13, false);
        remotePreview.setTextColor(remoteClipboard.isEmpty() ? 0xFF94A3B8 : INK);
        remotePreview.setMaxLines(3);
        remotePreview.setEllipsize(TextUtils.TruncateAt.END);
        remoteTextCol.addView(remoteLabel, 0);
        remoteTextCol.addView(remotePreview);
        remoteCard.addView(remoteTextCol, new LinearLayout.LayoutParams(0, -2, 1f));

        TextView copyRemoteBtn = ui.pillChip(L10n.tr("复制"), null,
                remoteClipboard.isEmpty() ? 0xFF94A3B8 : BLUE,
                remoteClipboard.isEmpty() ? MobileUi.SURFACE_SUBTLE : MobileUi.BLUE_SOFT,
                remoteClipboard.isEmpty() ? LINE : MobileUi.BLUE_BORDER, () -> {
                    if (!remoteClipboard.isEmpty() && clipboard != null) {
                        clipboard.setPrimaryClip(ClipSync.fromSession(ClipData.newPlainText("YunDesk", remoteClipboard)));
                        toast(L10n.tr("已复制电脑端文本"));
                    }
                });
        copyRemoteBtn.setEnabled(!remoteClipboard.isEmpty());
        LinearLayout.LayoutParams copyLp = new LinearLayout.LayoutParams(-2, -2);
        copyLp.leftMargin = dp(8);
        remoteCard.addView(copyRemoteBtn, copyLp);
        card.addView(remoteCard, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(card, 14);

        // 3. Local -> Remote input box
        TextView localLabel = ui.text(L10n.tr("发送手机文本到电脑"), 12, true);
        localLabel.setTextColor(0xFF334155);
        card.addView(localLabel);
        ui.gap(card, 6);

        EditText input = new EditText(this);
        input.setHint(L10n.tr("输入或粘贴要发给电脑的文本 / 链接…"));
        input.setHintTextColor(0xFF94A3B8);
        input.setTextColor(INK);
        input.setTextSize(14f);
        input.setSingleLine(false);
        input.setMinLines(3);
        input.setMaxLines(6);
        input.setGravity(Gravity.TOP | Gravity.START);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setPadding(dp(13), dp(10), dp(13), dp(10));
        GradientDrawable editBg = ui.background(MobileUi.SURFACE_SUBTLE, 14);
        editBg.setStroke(Math.max(1, dp(0.75f)), LINE);
        input.setBackground(editBg);
        final java.util.List<Uri> clipUris = new java.util.ArrayList<>();
        try {
            ClipData clip = clipboard != null ? clipboard.getPrimaryClip() : null;
            if (clip != null) {
                clipUris.addAll(extractClipboardUris(clip));
                for (int i = 0; i < clip.getItemCount(); i++) {
                    CharSequence text = clip.getItemAt(i).getText();
                    if (!TextUtils.isEmpty(text)) {
                        String str = text.toString();
                        if (!clipUris.isEmpty() && isClipboardImagePlaceholder(str)) {
                            continue;
                        }
                        input.setText(str);
                        break;
                    }
                }
            }
        } catch (SecurityException denied) {
            input.setError(L10n.tr("无法访问剪贴板，请重试。"));
        }
        if (!clipUris.isEmpty()) {
            TextView imgHint = ui.text(
                    L10n.format("已检测到手机剪贴板图片/文件（{0} 项），点击下方按钮直接发送原图到电脑", clipUris.size()),
                    12, true);
            imgHint.setTextColor(0xFF0284C7);
            imgHint.setPadding(dp(10), dp(8), dp(10), dp(8));
            GradientDrawable hintBg = ui.background(0xFFE0F2FE, 10);
            imgHint.setBackground(hintBg);
            card.addView(imgHint, new LinearLayout.LayoutParams(-1, -2));
            ui.gap(card, 8);
        }
        card.addView(input, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(card, 14);

        // 4. Unified Dual Actions: [仅同步剪贴板] + [发送并直贴电脑框]
        final java.util.function.Consumer<Boolean> submitClipboard = (autoPaste) -> {
            if (!ready || session != target || target.isClosed()) {
                input.setError(L10n.tr("指令发送失败，请重试"));
                return;
            }
            String text = input.getText().toString();
            if (!clipUris.isEmpty() && (text.trim().isEmpty() || isClipboardImagePlaceholder(text))) {
                target.sendFiles(clipUris);
                for (Uri u : clipUris) {
                    String fname = queryUriDisplayName(u);
                    long fsize = queryUriSize(u);
                    String mime = getContentResolver().getType(u);
                    String kind = (mime != null && mime.startsWith("image/")) ? "image" : "drop_paste";
                    target.sendSessionChat(kind, "", fname, fsize, autoPaste);
                    sessionChatLines.add("我: [" + L10n.tr("图片") + "] " + fname);
                    if (sessionChatLines.size() > 80) sessionChatLines.remove(0);
                }
                toast(autoPaste ? L10n.tr("已发送剪贴板图片并直贴电脑") : L10n.tr("已同步剪贴板图片到电脑"));
                if (ref[0] != null) ref[0].dismiss();
                return;
            }
            if (text.isEmpty()) {
                input.setError(L10n.tr("请输入要发送的文本"));
                return;
            }
            byte[] bytes = text.getBytes(java.nio.charset.StandardCharsets.UTF_8);
            if (bytes.length > NativeSession.MAX_CLIPBOARD_BYTES) {
                input.setError(L10n.tr("文本超过 2 MB"));
                return;
            }
            if (text.indexOf('\0') >= 0) {
                input.setError(L10n.tr("指令发送失败，请重试"));
                return;
            }
            lastAutoSyncedLocalClip = text;
            target.sendClipboard(bytes);
            if (autoPaste) {
                target.sendSessionChat("text", text, "", 0, true);
                sessionChatLines.add("我: " + text);
                if (sessionChatLines.size() > 80) sessionChatLines.remove(0);
                toast(L10n.tr("已同步剪贴板并直贴电脑输入框"));
            } else {
                toast(L10n.tr("已同步到电脑剪贴板"));
            }
            if (ref[0] != null) ref[0].dismiss();
        };

        LinearLayout actionRow = ui.row();
        TextView syncOnlyBtn = ui.secondaryButton(L10n.tr("仅同步剪贴板"), INK, () -> submitClipboard.accept(false));
        syncOnlyBtn.setMinHeight(dp(44));
        syncOnlyBtn.setTextSize(13);
        actionRow.addView(syncOnlyBtn, new LinearLayout.LayoutParams(0, dp(44), 1f));
        actionRow.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));

        TextView pasteDirectBtn = ui.primary(L10n.tr("发送并直贴电脑框"), () -> submitClipboard.accept(true));
        pasteDirectBtn.setMinHeight(dp(44));
        pasteDirectBtn.setTextSize(13);
        actionRow.addView(pasteDirectBtn, new LinearLayout.LayoutParams(0, dp(44), 1.3f));
        card.addView(actionRow, new LinearLayout.LayoutParams(-1, -2));

        ref[0] = ui.showCardDialog(this, card, true);
        if (ref[0].getWindow() != null) {
            ref[0].getWindow().setSoftInputMode(
                    WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE
                            | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        }
        input.postDelayed(() -> {
            input.requestFocus();
            InputMethodManager imm = getSystemService(InputMethodManager.class);
            if (imm != null) imm.showSoftInput(input, InputMethodManager.SHOW_IMPLICIT);
        }, 50);
    }
    void licenseDocument(String title,String value,Runnable back){
        installRoot("document:"+title,false);navigation(title,back);
        // Bound each selectable accessibility node while keeping every character of long notices.
        java.util.List<String> chunks=new java.util.ArrayList<>();
        for(int start=0;start<value.length();){int end=Math.min(start+4000,value.length());if(end<value.length()){int newline=value.lastIndexOf('\n',end-1);if(newline>start)end=newline+1;else if(Character.isHighSurrogate(value.charAt(end-1)))end--;}chunks.add(value.substring(start,end));start=end;}
        ListView paragraphs=new ListView(this);paragraphs.setBackgroundColor(Color.WHITE);paragraphs.setDivider(null);paragraphs.setClipToPadding(false);paragraphs.setPadding(0,dp(8),0,dp(8));
        paragraphs.setAdapter(new ArrayAdapter<String>(this,android.R.layout.simple_list_item_1,chunks){
            @Override public View getView(int position,View reuse,ViewGroup parent){
                TextView item=(TextView)super.getView(position,reuse,parent);item.setTextColor(INK);item.setTextSize(16);item.setAutoLinkMask(android.text.util.Linkify.WEB_URLS);item.setText(getItem(position));item.setTextIsSelectable(true);item.setLinksClickable(true);item.setLinkTextColor(BLUE);item.setPadding(dp(16),dp(8),dp(16),dp(8));return item;
            }
        });root.addView(paragraphs,new LinearLayout.LayoutParams(-1,0,1));
    }
    private boolean isUsingOfficialPublicService() {
        return host == null || host.isEmpty() || "signal.example.com".equals(host)
                || PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(host);
    }

    private void syncHistoryToCloudDevices() {
        if (publicAccount == null || !publicAccount.isSignedIn()) return;
        JSONArray records = history.listAllServers(serverKey());
        for (int i = 0; i < records.length(); i++) {
            JSONObject rec = records.optJSONObject(i);
            if (rec == null || !rec.optBoolean("remember", false)) continue;
            String rid = rec.optString("id", "").replaceAll("[^0-9]", "");
            if (rid.length() != 9) continue;
            String recHost = rec.optString("_signalHost", isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_HOST : host);
            int recPort = rec.optInt("_signalPort", isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_PORT : port);
            String alias = rec.optString("alias", "").trim();
            String name = !alias.isEmpty() ? alias : rec.optString("name", rid);
            String plat = rec.optString("platform", "");
            boolean isLast = (i == records.length() - 1);
            publicAccount.registerSavedDevice(rid, recHost, recPort, name, plat,
                    isLast ? () -> { if ("home".equals(page)) renderCloudDevices(); } : null);
        }
    }

    private static final String SERVER_VAULT_KEY = "server-endpoint-vault:v1";

    private void loadEncryptedServerConfig() {
        String loadedHost = "";
        int loadedPort = 0;
        String loadedSelfHost = "";
        int loadedSelfPort = 9099;
        try {
            SecretStore vault = new SecretStore(this);
            String rawJson = vault.get(SERVER_VAULT_KEY);
            if (rawJson != null && !rawJson.isEmpty()) {
                JSONObject j = new JSONObject(rawJson);
                loadedHost = j.optString("h", "");
                loadedPort = j.optInt("p", 0);
                loadedSelfHost = j.optString("sh", "");
                loadedSelfPort = j.optInt("sp", 9099);
            }
        } catch (Exception ignored) {}

        if (loadedHost.isEmpty()) {
            String shieldToken = preferences.getString("endpoint_shield_cur", "");
            ServerEndpointShield.Endpoint ep = ServerEndpointShield.decrypt(shieldToken);
            if (ep != null) {
                loadedHost = ep.host;
                loadedPort = ep.port;
            }
            String shieldSaved = preferences.getString("endpoint_shield_self", "");
            ServerEndpointShield.Endpoint sep = ServerEndpointShield.decrypt(shieldSaved);
            if (sep != null) {
                loadedSelfHost = sep.host;
                loadedSelfPort = sep.port;
            }
        }

        // Seamless one-time migration from legacy plaintext preferences (and scrub plaintext!)
        boolean migratedPlaintext = false;
        if (loadedHost.isEmpty() && preferences.contains("host")) {
            loadedHost = preferences.getString("host", "");
            loadedPort = preferences.getInt("port", 9099);
            migratedPlaintext = true;
        }
        if (loadedSelfHost.isEmpty() && preferences.contains("lastSelfHostedHost")) {
            loadedSelfHost = preferences.getString("lastSelfHostedHost", "");
            loadedSelfPort = preferences.getInt("lastSelfHostedPort", 9099);
            migratedPlaintext = true;
        }
        if (loadedHost == null || loadedHost.isEmpty() || "signal.example.com".equals(loadedHost)) {
            loadedHost = PublicAccountManager.OFFICIAL_HOST;
            loadedPort = PublicAccountManager.OFFICIAL_PORT;
        }
        if (loadedPort < 1 || loadedPort > 65535) {
            loadedPort = PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(loadedHost)
                    ? PublicAccountManager.OFFICIAL_PORT : 9099;
        }
        if (!PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(loadedHost)
                && (loadedSelfHost == null || loadedSelfHost.isEmpty())) {
            loadedSelfHost = loadedHost;
            loadedSelfPort = loadedPort;
        }
        host = loadedHost;
        port = loadedPort;
        savedSelfHost = (loadedSelfHost == null || PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(loadedSelfHost))
                ? "" : loadedSelfHost;
        savedSelfPort = (loadedSelfPort > 0 && loadedSelfPort <= 65535) ? loadedSelfPort : 9099;
        if (migratedPlaintext || preferences.contains("host") || preferences.contains("lastSelfHostedHost")) {
            persistEncryptedServerConfig();
        }
        NativeSession.prewarmDns(host);
    }

    private void persistEncryptedServerConfig() {
        try {
            JSONObject j = new JSONObject();
            j.put("h", host == null ? "" : host);
            j.put("p", port);
            j.put("sh", savedSelfHost == null ? "" : savedSelfHost);
            j.put("sp", savedSelfPort);
            new SecretStore(this).put(SERVER_VAULT_KEY, j.toString());
        } catch (Exception ignored) {}
        SharedPreferences.Editor ed = preferences.edit();
        ed.remove("host").remove("port").remove("lastSelfHostedHost").remove("lastSelfHostedPort");
        String curToken = (host != null && !host.isEmpty()) ? ServerEndpointShield.encrypt(host, port) : "";
        String selfToken = (savedSelfHost != null && !savedSelfHost.isEmpty())
                ? ServerEndpointShield.encrypt(savedSelfHost, savedSelfPort) : "";
        ed.putString("endpoint_shield_cur", curToken);
        ed.putString("endpoint_shield_self", selfToken);
        ed.apply();
    }

    private void applyServiceEndpoint(String nextHost, int nextPort) {
        if (host != null && !host.isEmpty() && !PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(host)
                && !"signal.example.com".equals(host)) {
            savedSelfHost = host;
            savedSelfPort = port;
        }
        if (nextHost != null && !nextHost.isEmpty() && !PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(nextHost)
                && !"signal.example.com".equals(nextHost)) {
            savedSelfHost = nextHost;
            savedSelfPort = nextPort;
        }
        host = nextHost;
        port = nextPort;
        persistEncryptedServerConfig();
        NativeSession.prewarmDns(host);
        stopSignaling();
        ensureSignaling();
        if (hostModeActive && AndroidScreenHostService.isRunning()) {
            String devName = (android.os.Build.MANUFACTURER + " " + android.os.Build.MODEL).trim();
            AndroidScreenHostService.bindHostSession(signaling, publicAccount, host, port, devName);
            if (signaling != null) {
                signaling.setHostMode(true, AndroidScreenHostService.captureWidth(),
                        AndroidScreenHostService.captureHeight(), devName);
            }
        }
    }

    private void addHomeAccountModeBar(LinearLayout parent) {
        LinearLayout bar = row();
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(12), dp(8), dp(12), dp(8));
        boolean usingPub = isUsingOfficialPublicService();
        boolean signedIn = publicAccount != null && publicAccount.isSignedIn();
        GradientDrawable bg = ui.background(usingPub && !signedIn ? 0xFFFFF7ED : MobileUi.SURFACE_SUBTLE, 12);
        bg.setStroke(Math.max(1, dp(0.75f)), usingPub && !signedIn ? 0xFFFED7AA : LINE);
        bar.setBackground(bg);
        bar.setClickable(true);
        bar.setFocusable(true);
        ui.attachSpringTouch(bar);

        String statusStr;
        if (usingPub) {
            statusStr = signedIn ? (L10n.tr("官方公共 · ") + publicAccount.signedInEmail())
                                 : L10n.tr("官方公共服务 · 未登录");
        } else {
            statusStr = signedIn ? (L10n.tr("自有部署 · ") + publicAccount.signedInEmail())
                                 : L10n.tr("自有服务器部署 · 免登录直连");
        }
        TextView left = text(statusStr, 12, true);
        left.setTextColor(usingPub && !signedIn ? 0xFF9A3412 : INK);
        left.setSingleLine(true);
        left.setEllipsize(TextUtils.TruncateAt.END);
        bar.addView(left, new LinearLayout.LayoutParams(0, -2, 1));

        TextView right = text(signedIn ? L10n.tr("账号/切换 ›") : L10n.tr("统一账户/切换 ›"), 12, true);
        right.setTextColor(BLUE);
        right.setPadding(dp(8), 0, 0, 0);
        bar.addView(right);

        bar.setOnClickListener(v -> showAccountAndModeDialog(() -> home("")));
        parent.addView(bar, ui.size(-1, -2));
    }

    private void buildInlineDeploymentAuthCard(LinearLayout container) {
        buildAccountModeBody(container, () -> home(""), null);
    }

    private void showAccountAndModeDialog() {
        showAccountAndModeDialog(() -> {
            if ("settings".equals(page)) settings();
            else if ("home".equals(page)) home("");
        });
    }

    private void showAccountAndModeDialog(Runnable onUpdated) {
        if (accountModeDialog != null && accountModeDialog.isShowing()) {
            accountModeDialog.dismiss();
        }
        if (publicAccount != null && !publicAccount.isSignedIn()) {
            publicAccount.probeCrossAppSso();
        }
        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];
        card.addView(ui.dialogHeader(
                ui.iconBadge("key", 38, 12, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                38, L10n.tr("云磁统一账户与服务模式"),
                L10n.tr("统一账户跨应用一键免登 / 自有服务器免登录"),
                () -> {
                    accountDialogRefresh = null;
                    if (ref[0] != null) ref[0].dismiss();
                }));
        ui.gap(card, 12);
        LinearLayout body = column();
        ScrollView scroll = new ScrollView(this);
        scroll.addView(body);
        card.addView(scroll, new LinearLayout.LayoutParams(-1, -2));

        buildAccountModeBody(body, () -> {
            accountDialogRefresh = null;
            if (ref[0] != null) ref[0].dismiss();
            if (onUpdated != null) onUpdated.run();
        }, ref);

        AlertDialog dlg = ui.showCardDialog(this, card, true);
        dlg.setOnDismissListener(d -> {
            if (accountModeDialog == dlg) {
                accountModeDialog = null;
                accountDialogRefresh = null;
            }
        });
        ref[0] = dlg;
        accountModeDialog = dlg;
    }

    private void buildAccountModeBody(LinearLayout rootBox, Runnable afterApply, AlertDialog[] dialogRef) {
        final int[] activeTab = { isUsingOfficialPublicService() ? 0 : 1 };
        LinearLayout modeSlot = column();
        SegmentedControl seg = segments(
                new String[]{ L10n.tr("云磁统一账户"), L10n.tr("自有服务器部署") },
                activeTab[0], true, idx -> {
                    activeTab[0] = idx;
                    renderAccountTab(modeSlot, idx, afterApply, dialogRef);
                });
        rootBox.addView(seg, ui.size(-1, -2));
        ui.gap(rootBox, 12);
        rootBox.addView(modeSlot, ui.size(-1, -2));
        renderAccountTab(modeSlot, activeTab[0], afterApply, dialogRef);
    }

    private void renderAccountTab(LinearLayout slot, int tab, Runnable afterApply, AlertDialog[] dialogRef) {
        slot.removeAllViews();
        accountDialogRefresh = null;
        if (tab == 0) {
            LinearLayout warn = column();
            warn.setPadding(dp(12), dp(10), dp(12), dp(10));
            GradientDrawable warnBg = ui.background(0xFFF0F7FF, 12);
            warnBg.setStroke(Math.max(1, dp(0.75f)), 0xFFBFDBFE);
            warn.setBackground(warnBg);
            TextView warnTxt = text(L10n.tr("支持官方公共服务与自有服务器共用；若已配置自有服务器，登录后会自动保留配置并同步本机至「我的设备」。"), 12, false);
            warnTxt.setTextColor(0xFF1E40AF);
            warnTxt.setLineSpacing(dp(2), 1f);
            warn.addView(warnTxt);
            slot.addView(warn, ui.size(-1, -2));
            ui.gap(slot, 12);

            TextView feedback = text("", 12, false);
            feedback.setVisibility(View.GONE);

            if (!publicAccount.isSignedIn()) {
                LinearLayout ssoSlot = column();
                slot.addView(ssoSlot, ui.size(-1, -2));

                TextView ssoHint = text(L10n.tr("使用邮箱验证码登录"), 12, true);
                ssoHint.setTextColor(SECONDARY);
                slot.addView(ssoHint, ui.size(-1, -2));
                ui.gap(slot, 8);

                LinearLayout emailRow = row();
                emailRow.setGravity(Gravity.CENTER_VERTICAL);
                EditText emailInput = field(L10n.tr("输入常用邮箱"),
                        InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS);
                String rememberedEmail = publicAccount != null ? publicAccount.lastEmail() : "";
                if (rememberedEmail != null && !rememberedEmail.isEmpty()) {
                    emailInput.setText(rememberedEmail);
                    emailInput.setSelection(rememberedEmail.length());
                }
                GradientDrawable efBg = ui.background(MobileUi.SURFACE_SUBTLE, 12);
                efBg.setStroke(dp(1), LINE);
                emailInput.setBackground(efBg);
                emailRow.addView(emailInput, new LinearLayout.LayoutParams(0, dp(46), 1f));

                TextView sendBtn = ui.secondaryButton(L10n.tr("获取验证码"), BLUE, () -> {});
                LinearLayout.LayoutParams sbp = ui.size(-2, 46);
                sbp.leftMargin = dp(8);
                sendBtn.setPadding(dp(12), 0, dp(12), 0);
                emailRow.addView(sendBtn, sbp);
                slot.addView(emailRow, ui.size(-1, -2));
                ui.gap(slot, 10);

                LinearLayout codeRow = row();
                codeRow.setGravity(Gravity.CENTER_VERTICAL);
                EditText codeInput = field(L10n.tr("6 位数字验证码"), InputType.TYPE_CLASS_NUMBER);
                GradientDrawable cfBg = ui.background(MobileUi.SURFACE_SUBTLE, 12);
                cfBg.setStroke(dp(1), LINE);
                codeInput.setBackground(cfBg);
                codeRow.addView(codeInput, new LinearLayout.LayoutParams(0, dp(46), 1f));

                TextView loginBtn = ui.primary(L10n.tr("验证码登录"), () -> {});
                LinearLayout.LayoutParams lbp = ui.size(-2, 46);
                lbp.leftMargin = dp(8);
                loginBtn.setPadding(dp(16), 0, dp(16), 0);
                codeRow.addView(loginBtn, lbp);
                slot.addView(codeRow, ui.size(-1, -2));

                Runnable refreshControls = () -> {
                    int cd = publicAccount.cooldownSeconds();
                    boolean busy = publicAccount.isBusy();
                    ssoSlot.removeAllViews();
                    if (publicAccount.hasSsoCandidate()) {
                        String btnLabel = L10n.tr("以 ") + publicAccount.ssoCandidateLabel() + L10n.tr(" 继续（本机免验证码）");
                        TextView ssoBtn = ui.primary(busy ? L10n.tr("请稍候…") : btnLabel, () -> {
                            hideKeyboard();
                            feedback.setVisibility(View.GONE);
                            publicAccount.loginWithSso(err -> {
                                if (err == null) {
                                    if (isUsingOfficialPublicService()) {
                                        applyServiceEndpoint(PublicAccountManager.OFFICIAL_HOST, PublicAccountManager.OFFICIAL_PORT);
                                        toast(L10n.tr("已通过云磁统一账户一键登录"));
                                    } else {
                                        toast(L10n.tr("云磁统一账户登录成功（已保留自有服务器）"));
                                    }
                                    if (afterApply != null) afterApply.run();
                                } else {
                                    feedback.setVisibility(View.VISIBLE);
                                    feedback.setTextColor(RED);
                                    feedback.setText(err);
                                }
                            });
                        });
                        ssoBtn.setMinHeight(dp(46));
                        ssoBtn.setEnabled(!busy);
                        ssoBtn.setAlpha(!busy ? 1f : 0.5f);
                        ssoSlot.addView(ssoBtn, ui.size(-1, 46));
                        ui.gap(ssoSlot, 12);
                    }
                    sendBtn.setText(cd > 0 ? (cd + "s") : L10n.tr("获取验证码"));
                    boolean canSend = !busy && cd <= 0;
                    sendBtn.setEnabled(canSend);
                    sendBtn.setAlpha(canSend ? 1f : 0.5f);
                    loginBtn.setText(busy ? L10n.tr("请稍候…") : L10n.tr("验证码登录"));
                    loginBtn.setEnabled(!busy);
                    loginBtn.setAlpha(!busy ? 1f : 0.5f);
                };
                accountDialogRefresh = refreshControls;
                refreshControls.run();

                sendBtn.setOnClickListener(v -> {
                    hideKeyboard();
                    feedback.setVisibility(View.GONE);
                    publicAccount.sendCode(emailInput.getText().toString(), err -> {
                        feedback.setVisibility(View.VISIBLE);
                        if (err == null) {
                            feedback.setTextColor(GREEN);
                            feedback.setText(publicAccount.lastSendWasPhone()
                                    ? L10n.tr("短信验证码已发送，请注意查收")
                                    : L10n.tr("验证码已发送至邮箱，请查收"));
                        } else {
                            feedback.setTextColor(RED);
                            feedback.setText(err);
                        }
                    });
                });

                loginBtn.setOnClickListener(v -> {
                    hideKeyboard();
                    feedback.setVisibility(View.GONE);
                    publicAccount.verifyCode(emailInput.getText().toString(), codeInput.getText().toString(), err -> {
                        if (err == null) {
                            if (isUsingOfficialPublicService()) {
                                applyServiceEndpoint(PublicAccountManager.OFFICIAL_HOST, PublicAccountManager.OFFICIAL_PORT);
                                toast(L10n.tr("云磁统一账户登录成功，已启用官方公共服务"));
                            } else {
                                toast(L10n.tr("云磁统一账户登录成功（已保留自有服务器）"));
                            }
                            if (afterApply != null) afterApply.run();
                        } else {
                            feedback.setVisibility(View.VISIBLE);
                            feedback.setTextColor(RED);
                            feedback.setText(err);
                        }
                    });
                });
            } else {
                LinearLayout infoBox = column();
                infoBox.setPadding(dp(14), dp(12), dp(14), dp(12));
                GradientDrawable ibBg = ui.background(MobileUi.BLUE_SOFT, 12);
                ibBg.setStroke(Math.max(1, dp(0.75f)), MobileUi.BLUE_BORDER);
                infoBox.setBackground(ibBg);
                TextView emTitle = text(L10n.tr("云磁统一账户：") + publicAccount.signedInEmail(), 14, true);
                emTitle.setTextColor(INK);
                infoBox.addView(emTitle);
                ui.gap(infoBox, 4);
                TextView emState = text(isUsingOfficialPublicService()
                        ? L10n.tr("当前状态：正在使用官方公共服务")
                        : L10n.tr("当前状态：已登录（当前正在使用自有服务器）"), 12, false);
                emState.setTextColor(BLUE);
                infoBox.addView(emState);
                slot.addView(infoBox, ui.size(-1, -2));

                if (!isUsingOfficialPublicService()) {
                    ui.gap(slot, 10);
                    TextView switchPub = ui.primary(L10n.tr("切换并使用官方公共服务"), () -> {
                        applyServiceEndpoint(PublicAccountManager.OFFICIAL_HOST, PublicAccountManager.OFFICIAL_PORT);
                        toast(L10n.tr("已切换至官方公共服务"));
                        if (afterApply != null) afterApply.run();
                    });
                    switchPub.setMinHeight(dp(44));
                    slot.addView(switchPub, ui.size(-1, 44));
                }

                ui.gap(slot, 10);
                TextView manageBtn = ui.secondaryButton(L10n.tr("管理统一账户（绑定手机/邮箱/完整注销）"), BLUE, () -> {
                    try {
                        startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(publicAccount.buildManageAccountUrl())));
                    } catch (Exception ignored) {
                    }
                });
                slot.addView(manageBtn, ui.size(-1, 42));

                ui.gap(slot, 10);
                LinearLayout actRow = row();
                TextView outBtn = ui.secondaryButton(L10n.tr("退出登录"), INK, () -> {
                    publicAccount.signOut(() -> {
                        if (isUsingOfficialPublicService()) stopSignaling();
                        toast(L10n.tr("已退出登录"));
                        if (afterApply != null) afterApply.run();
                    });
                });
                actRow.addView(outBtn, new LinearLayout.LayoutParams(0, dp(42), 1f));
                actRow.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
                TextView delBtn = ui.secondaryButton(L10n.tr("移除本应用授权"), RED, () -> {
                    ui.showConfirmCard(this, "close", true, L10n.tr("移除 YunDesk 应用授权？"),
                            L10n.tr("移除后将立即清除您在 YunDesk 公共节点的所有会话与 IP 授权记录。如需注销整个云磁统一账户，请点击「管理统一账户」。"),
                            null, null, L10n.tr("取消"), null, L10n.tr("确认移除"), () -> {
                                publicAccount.deleteAccount(ok -> {
                                    if (ok) {
                                        if (isUsingOfficialPublicService()) stopSignaling();
                                        toast(L10n.tr("已移除 YunDesk 应用授权"));
                                        if (afterApply != null) afterApply.run();
                                    } else {
                                        toast(L10n.tr("请求失败，请检查网络后重试"));
                                    }
                                });
                            });
                });
                actRow.addView(delBtn, new LinearLayout.LayoutParams(0, dp(42), 1.15f));
                slot.addView(actRow, ui.size(-1, -2));
            }
            ui.gap(slot, 8);
            slot.addView(feedback, ui.size(-1, -2));
        } else {
            if (dialogRef != null && dialogRef[0] != null && dialogRef[0].getWindow() != null) {
                dialogRef[0].getWindow().clearFlags(
                        WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
                dialogRef[0].getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
            }
            TextView desc = text(L10n.tr("使用您自行部署的信令与中转服务器，保存后自动加密隐藏域名与端口，支持生成加密接入码跨端导入。"), 12, false);
            desc.setTextColor(SECONDARY);
            desc.setLineSpacing(dp(2), 1f);
            slot.addView(desc, ui.size(-1, -2));
            ui.gap(slot, 10);

            String activeOrSavedHost = !isUsingOfficialPublicService() ? host : savedSelfHost;
            int activeOrSavedPort = !isUsingOfficialPublicService() ? port : savedSelfPort;
            boolean hasProtectedServer = activeOrSavedHost != null && !activeOrSavedHost.isEmpty()
                    && !PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(activeOrSavedHost);

            LinearLayout shieldCard = column();
            LinearLayout editForm = column();

            if (hasProtectedServer) {
                shieldCard.setPadding(dp(14), dp(13), dp(14), dp(13));
                GradientDrawable scBg = ui.background(0xFFECFDF5, 14);
                scBg.setStroke(Math.max(1, dp(1)), 0xFFA7F3D0);
                shieldCard.setBackground(scBg);

                TextView scTitle = text(L10n.tr("服务器域名与端口已加密保护"), 14, true);
                scTitle.setTextColor(0xFF065F46);
                shieldCard.addView(scTitle);
                ui.gap(shieldCard, 4);
                TextView scMask = text(!isUsingOfficialPublicService()
                        ? L10n.tr("当前已加密连接自有服务器（••••••.••• : ••••）")
                        : L10n.tr("已加密保存自有服务器（••••••.••• : ••••），不回显明文"), 12, false);
                scMask.setTextColor(0xFF047857);
                shieldCard.addView(scMask);

                if (isUsingOfficialPublicService()) {
                    ui.gap(shieldCard, 12);
                    TextView quickRestore = ui.primary(L10n.tr("一键切回已加密保存的自有服务器"), () -> {
                        applyServiceEndpoint(activeOrSavedHost, activeOrSavedPort);
                        toast(L10n.tr("已切换至自有服务器（地址已加密保护）"));
                        if (afterApply != null) afterApply.run();
                    });
                    quickRestore.setMinHeight(dp(44));
                    shieldCard.addView(quickRestore, ui.size(-1, 44));
                }

                ui.gap(shieldCard, 10);
                LinearLayout shieldBtns = row();
                TextView copyShieldBtn = ui.secondaryButton(L10n.tr("复制加密接入码"), 0xFF047857, () -> {
                    String code = ServerEndpointShield.encrypt(activeOrSavedHost, activeOrSavedPort);
                    if (code.isEmpty()) {
                        toast(L10n.tr("生成加密接入码失败"));
                        return;
                    }
                    ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                    if (cm != null) {
                        cm.setPrimaryClip(ClipData.newPlainText("YunDesk", code));
                    }
                    toast(L10n.tr("已复制加密接入码（粘贴至其他设备服务器地址框即可免暴露域名连接）"));
                });
                shieldBtns.addView(copyShieldBtn, new LinearLayout.LayoutParams(0, dp(40), 1.1f));
                shieldBtns.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
                TextView resetBtn = ui.secondaryButton(L10n.tr("重新配置地址"), BLUE, () -> {
                    shieldCard.setVisibility(View.GONE);
                    editForm.setVisibility(View.VISIBLE);
                });
                shieldBtns.addView(resetBtn, new LinearLayout.LayoutParams(0, dp(40), 0.9f));
                shieldCard.addView(shieldBtns, ui.size(-1, 40));

                slot.addView(shieldCard, ui.size(-1, -2));
                editForm.setVisibility(View.GONE);
            }

            int addrType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI;
            EditText hostField = serverField(editForm, L10n.tr("服务器地址或加密接入码"),
                    L10n.tr("填写域名 / IP，或粘贴 YDS- 加密接入码"), addrType);
            hostField.setFocusable(true);
            hostField.setFocusableInTouchMode(true);
            // Never echo saved server host in plaintext so bystanders cannot reveal it
            hostField.setText("");
            ui.gap(editForm, 10);
            EditText portField = serverField(editForm, L10n.tr("服务器端口（粘贴加密码时免填）"), "9099", InputType.TYPE_CLASS_NUMBER);
            portField.setFocusable(true);
            portField.setFocusableInTouchMode(true);
            portField.setText("9099");
            ui.gap(editForm, 14);

            TextView saveSelf = ui.primary(L10n.tr("加密保存并连接"), () -> {
                String rawInput = hostField.getText().toString().trim();
                ServerEndpointShield.Endpoint dec = ServerEndpointShield.decrypt(rawInput);
                String h;
                int p;
                if (dec != null) {
                    h = dec.host;
                    p = dec.port;
                } else if (ServerEndpointShield.containsToken(rawInput) || rawInput.startsWith("YDS-")) {
                    hostField.setError(L10n.tr("加密接入码无效或已损坏，请重新复制"));
                    return;
                } else {
                    h = rawInput;
                    if (h.isEmpty() || h.length() > 253 || !h.matches("[A-Za-z0-9.-]+") || h.startsWith(".") || h.endsWith(".")) {
                        hostField.setError(L10n.tr("填写主机名、IPv4 地址或粘贴 YDS- 加密接入码"));
                        return;
                    }
                    try { p = Integer.parseInt(portField.getText().toString().trim()); }
                    catch (NumberFormatException e) { portField.setError(L10n.tr("请输入 1–65535 范围内的端口")); return; }
                    if (p < 1 || p > 65535) { portField.setError(L10n.tr("端口范围为 1–65535")); return; }
                }
                if (PublicAccountManager.OFFICIAL_HOST.equalsIgnoreCase(h)) {
                    hostField.setError(L10n.tr("官方公共服务请切回左侧通过统一账户登录"));
                    return;
                }
                hideKeyboard();
                hostField.setText("");
                applyServiceEndpoint(h, p);
                toast(L10n.tr("已加密保存并切换至自有服务器"));
                if (afterApply != null) afterApply.run();
            });
            saveSelf.setMinHeight(dp(46));
            editForm.addView(saveSelf, ui.size(-1, 46));
            slot.addView(editForm, ui.size(-1, -2));
        }
    }

    private void ensureSignaling(){
        mainHandler.removeCallbacks(publicHeartbeatTick);
        boolean keepForHost = hostModeActive || AndroidScreenHostService.isRunning();
        if((!foreground && !keepForHost)||!preferences.getBoolean("networkConsent",false))return;
        if(isUsingOfficialPublicService() && (publicAccount == null || !publicAccount.isSignedIn())){
            stopSignaling();
            return;
        }
        if(signaling!=null&&!signaling.isClosed()&&signalingServer.equals(serverKey())
                && signaling.signalingProxy.equals(preferences.getString(NativeSession.PROXY_PREFERENCE, ""))) {
            if (isUsingOfficialPublicService()) mainHandler.postDelayed(publicHeartbeatTick, 240_000L);
            return;
        }
        if (isUsingOfficialPublicService()) {
            // Start WebSocket signaling in parallel with the IP-grant heartbeat instead of blocking
            // for an extra 300-800ms HTTPS round-trip when already signed in; if the IP grant
            // wasn't warm yet, heartbeat completion immediately verifies/resumes the signaling socket.
            startSignalingSession();
            publicAccount.heartbeat(ok -> {
                boolean stillKeepForHost = hostModeActive || AndroidScreenHostService.isRunning();
                if (!ok || (!foreground && !stillKeepForHost) || !isUsingOfficialPublicService() || !publicAccount.isSignedIn()) {
                    if (!ok || !publicAccount.isSignedIn()) {
                        stopSignaling();
                        if ("home".equals(page)) home("");
                    }
                    return;
                }
                if (signaling != null && !signaling.isClosed() && signalState != 1) {
                    signaling.verifySignaling(true);
                }
                mainHandler.removeCallbacks(publicHeartbeatTick);
                mainHandler.postDelayed(publicHeartbeatTick, 240_000L);
            });
            return;
        }
        startSignalingSession();
    }
    private void startSignalingSession(){
        if(!announcementServer.equals(serverKey())){announcementInbox.reset();announcementServer=serverKey();}
        stopSignaling();signalState=0;signalError="";signalingServer=serverKey();
        signaling=new NativeSession(this,host,port,"","",this);
        if (hostModeActive || AndroidScreenHostService.isRunning()) {
            bindActiveHostToSignaling(signaling);
        }
        renderSignaling();signaling.start();
    }
    private void stopSignaling(){
        mainHandler.removeCallbacks(publicHeartbeatTick);
        mainHandler.removeCallbacks(presenceTick);recentPresence.setConnected(false,android.os.SystemClock.elapsedRealtime());
        announcementInbox.setConnected(false);
        if(signaling!=null)signaling.close();
        signaling=null;signalingServer="";localIdentity="";signalState=-1;signalError="";renderSignaling();
    }
    private void renderSignaling(){
        boolean consent=preferences.getBoolean("networkConsent",false);
        boolean needLogin=consent&&isUsingOfficialPublicService()&&(publicAccount==null||!publicAccount.isSignedIn());
        boolean connected=consent&&!needLogin&&signalError.isEmpty()&&signalState==1;
        String label;int tint,background;
        if(!consent){label=L10n.tr("等待隐私授权");tint=0xFFB76A00;background=0xFFFFEBD2;}
        else if(needLogin){label=L10n.tr("请先邮箱登录或配置自有部署");tint=BLUE;background=MobileUi.BLUE_SOFT;}
        else if(!signalError.isEmpty()){label=signalError.contains("TLS")?L10n.tr("证书校验失败 · 点击重试"):L10n.tr("连接失败 · 点击重试");tint=RED;background=0xFFFFE8E6;}
        else if(connected){label=isUsingOfficialPublicService()?L10n.tr("已连接 · 官方公共"):L10n.tr("已连接 · 自有部署");tint=GREEN;background=0xFFE5F4E8;}
        else{label=signalState==0?L10n.tr("正在连接服务器…"):signalState==4?L10n.tr("正在重连服务器…"):L10n.tr("未连接服务器 · 点击重试");tint=0xFFB76A00;background=0xFFFFEBD2;}
        if(signalBadge!=null){
            android.graphics.drawable.Drawable icon=connected?getDrawable(R.drawable.ic_check_circle):null;
            if(icon!=null){int size=dp(14);icon.setBounds(0,0,size,size);}
            signalBadge.setCompoundDrawablesRelative(icon,null,null,null);signalBadge.setCompoundDrawablePadding(dp(6));
            signalBadge.setText(label);signalBadge.setTextColor(tint);signalBadge.setBackground(ui.background(background,20));signalBadge.setContentDescription(signalError.isEmpty()?label:signalError+L10n.tr("，点击重试"));
        }
        if(identitySummary!=null)identitySummary.setText(!consent?L10n.tr("完成隐私授权后登记本机身份"):needLogin?L10n.tr("请先登录官方公共服务或配置自有服务器"):!localIdentity.isEmpty()?L10n.format("本机 ID  {0}",localIdentity):!signalError.isEmpty()?signalError:L10n.tr("正在获取本机 ID…"));
        refreshHomeHostBar();
    }
    @Override public void signaling(int state,String deviceId){
        int prevState=signalState;
        signalState=state;localIdentity=deviceId;signalError="";renderSignaling();
        ClipSync.get(this).setOwnId(deviceId);
        if(state==1&&inPlaceReconnecting&&waitingForNetworkReconnect){
            waitingForNetworkReconnect=false;
            reconnectAttempts=0;
            attemptInPlaceReconnect();
        } else if(state==1&&session!=null&&!ready){
            session.connectAs(deviceId);
        } else if(state==1&&prevState!=1&&ready&&"session".equals(page)&&!connectedRemote.contains(":")){
            // Network/signaling just recovered while ICE still thinks it is ready;
            // verify live frames advance within 3s or trigger immediate silent reconnect.
            final NativeSession checked = session;
            final long beforeMs = lastLiveFrameMs;
            mainHandler.postDelayed(() -> {
                if (ready && session == checked && "session".equals(page) && lastLiveFrameMs <= beforeMs) {
                    startInPlaceReconnect(L10n.tr("网络已恢复，正在重连…"), L10n.tr("画面已保留，正在恢复连接"));
                }
            }, 3000L);
        }
        if(state==1&&headlessTerminalSession!=null)headlessTerminalSession.connectAs(deviceId);
        long now=android.os.SystemClock.elapsedRealtime();updatePresenceWatchList(now);
        recentPresence.setConnected(foreground&&preferences.getBoolean("networkConsent",false)&&state==1&&!deviceId.isEmpty(),now);
        if (state == 1 && !deviceId.isEmpty() && publicAccount != null && publicAccount.isSignedIn()) {
            if (AndroidScreenHostService.isRunning()) {
                bindActiveHostToSignaling(signaling);
                String devName = (Build.MANUFACTURER + " " + Build.MODEL).trim();
                if (devName.isEmpty()) devName = "Android";
                String effHost = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_HOST : host;
                int effPort = isUsingOfficialPublicService() ? PublicAccountManager.OFFICIAL_PORT : port;
                String hostPwd = signaling != null ? signaling.hostPassword() : "";
                lastAndroidHostReportMs = now;
                publicAccount.registerLocalHostDevice(deviceId, effHost, effPort, devName, hostPwd, null);
            } else {
                publicAccount.unregisterLocalHostDevice(deviceId);
            }
        }
        mainHandler.removeCallbacks(presenceTick);if(recentPresence.isConnected())mainHandler.postDelayed(presenceTick,1000);
        if(preferences.getBoolean("networkConsent",false)){announcementInbox.configure(host,port,deviceId);announcementInbox.setConnected(state==1);}
    }
    @Override public void presence(JSONObject message){recentPresence.receive(message,android.os.SystemClock.elapsedRealtime());}
    @Override public void status(String value){
        if(session!=null&&controls!=null)controls.setConnectStatus(value);
    }
    @Override public void firstFrame() {
        if (session != null && controls != null) controls.onFirstFrame(video);
    }
    @Override public void connected(){
        // Transport readiness can be reported again after ICE changes its selected path.
        // The first success consumes pendingPassword; a duplicate must not save it again.
        if(session==null||ready)return;
        final boolean wasInPlaceReconnect = inPlaceReconnecting;
        cancelInPlaceReconnect();
        ready=true;if(progressDialog!=null){progressDialog.dismiss();progressDialog=null;}
        if (!sessionEphemeralPass) {
            try{history.save(effectiveSessionServerKey(),connectedRemote,connectedRemote,hostPlatform,rememberPassword,pendingPassword,session.verifiedKey);}catch(Exception error){toast(L10n.tr("密码保存失败，本次连接仍可使用"));}
            if (rememberPassword && publicAccount != null && publicAccount.isSignedIn()) {
                publicAccount.registerSavedDevice(connectedRemote, effectiveSessionHost(), effectiveSessionPort(), connectedRemote, hostPlatform,
                        () -> { if ("home".equals(page)) renderCloudDevices(); });
            }
        }
        pendingPassword="";
        if (controls == null || video == null || !"session".equals(page)) {
            sessionScreen();
        }
        if (controls != null) {
            controls.setWaitingForFrame();
        }
        pictureInPicture.connected();updatePictureInPicture();
        if(!canUsePictureInPicture())prepareBackgroundSession(true);
        if(videoSettings.supported&&videoSettings.requestId==0)updateVideoSettings(videoSettings.selection, 0);
        if(foreground&&preferences.getBoolean("networkConsent",false))remoteVersionCheck.connected();
        if (!wasInPlaceReconnect && !session.isViewOnly() && !connectedRemote.isEmpty()) {
            try {
                String saved = new SecretStore(this).get(unlockKey());
                if (saved != null && !saved.isEmpty()) {
                    session.autoUnlock(saved, true);
                }
            } catch (Exception ignored) {}
        }
    }
    @Override public void connectionLost(int status, String reason) {
        if (session == null && !inPlaceReconnecting) return;
        startInPlaceReconnect(L10n.tr("网络波动，正在重新连接…"), L10n.tr("画面已保留，正在尝试恢复连接…"));
    }
    @Override public void ended(String reason){
        if (inPlaceReconnecting && "session".equals(page) && video != null && controls != null) {
            if (session != null) { session.close(); session = null; }
            ready = false;
            if (!connectedRemote.contains(":") && signalState != 1) {
                waitingForNetworkReconnect = true;
                reconnectAttempts = 0;
                ensureSignaling();
            } else {
                reconnectAttempts++;
                long delay = RECONNECT_BACKOFF_MS[Math.min(reconnectAttempts, RECONNECT_BACKOFF_MS.length - 1)];
                scheduleInPlaceReconnect(delay);
            }
            return;
        }
        if(session!=null){
            if(!ready&&!connectedRemote.isEmpty()&&!connectedRemote.contains(":")){
                long now=android.os.SystemClock.elapsedRealtime();
                recentPresence.markOffline(connectedRemote,now);
                recentPresence.refreshNow(now);
            }
            end(reason);
        }
    }
    @Override public void signalingEnded(String reason){
        stopSignaling();signalError=reason;renderSignaling();
        if (inPlaceReconnecting && "session".equals(page) && video != null && controls != null) {
            waitingForNetworkReconnect = true;
            reconnectAttempts = 0;
            mainHandler.postDelayed(() -> {
                if (inPlaceReconnecting && foreground && signalState != 1) ensureSignaling();
            }, 250);
            return;
        }
        if(session!=null&&!ready&&!connectedRemote.contains(":"))end(reason);
    }
    @Override public void hostKeyChanged(String oldKey,String newKey){
        String id=connectedRemote;
        end("");
        if(!foreground || !newKey.matches("[0-9a-f]{64}"))return;
        String keys=oldKey+"\n↓\n"+newKey;
        ui.showConfirmCard(this,"warning",false,
            L10n.tr("设备身份已变化"),
            L10n.tr("设备身份已变化。核对以下公钥指纹后，重新输入密码。")+"\n\n"+keys,
            L10n.tr("复制指纹"),()->{
                getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("YunDesk",keys));
                toast(L10n.tr("配对信息已复制。"));
            },
            L10n.tr("取消"),null,
            L10n.tr("连接新设备"),()->{expectedHostKey=newKey;passwordSheet(id,"",true);});
    }
    @Override public void passwordRejected(){
        if(session==null)return;
        String id=connectedRemote;boolean remember=rememberPassword;
        end("");
        // Let the user replace an expired credential; never retry it automatically.
        if(foreground)passwordSheet(id,L10n.tr("访问密码错误，请重新输入"),remember);
    }
    private void cancelVideoSettingsTimeout(){if(videoSettingsTimeout!=null)mainHandler.removeCallbacks(videoSettingsTimeout);videoSettingsTimeout=null;}
    private void showRemoteUpdate(){
        if(!ready||session==null||!foreground||pictureInPictureUi||isInPictureInPictureMode()||isFinishing()||!preferences.getBoolean("networkConsent",false))return;
        remoteUpdateDialog=ui.showConfirmCard(this,"upgrade",false,
            L10n.tr("升级提示"),L10n.tr(RemoteVersionCheck.NOTICE),
            null,null,null,null,L10n.tr("知道了"),null);
        remoteUpdateDialog.setOnDismissListener(dialog->remoteUpdateDialog=null);
        remoteUpdateDialog.setCanceledOnTouchOutside(false);
    }
    private void resetRemoteVersionCheck(){
        remoteVersionCheck.reset();
        if(remoteUpdateDialog!=null){remoteUpdateDialog.dismiss();remoteUpdateDialog=null;}
    }
    private void cancelDisplayResolutionTimeout(){if(displayResolutionTimeout!=null)mainHandler.removeCallbacks(displayResolutionTimeout);displayResolutionTimeout=null;}
    private void updateDisplayResolution(RemoteDisplayResolutions.Mode mode){
        if(!ready||session==null||!hasNetworkConsent()||session.phone.on())return;
        RemoteDisplayResolutions.Display display=displayResolutions.display(selectedDisplay);
        if(!displayResolutions.pending&&display!=null&&display.supports(mode)&&display.current.same(mode)){
            session.rememberDisplayResolution(display);return;
        }
        RemoteDisplayResolutions.Request request=displayResolutions.begin(selectedDisplay,mode);if(request==null)return;
        cancelDisplayResolutionTimeout();session.displayResolution(request);
        if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);
        displayResolutionTimeout=()->{displayResolutions.expire(request.id);if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);};
        mainHandler.postDelayed(displayResolutionTimeout,10000);
    }
    @Override public void displayResolutionFailed(long requestId){
        displayResolutions.expire(requestId);
        if(!displayResolutions.pending)cancelDisplayResolutionTimeout();
        if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);
    }
    private RemoteVideoSettings loadVideoDefaults(SharedPreferences defaults) {
        android.util.DisplayMetrics metrics = getResources().getDisplayMetrics();
        return new RemoteVideoSettings(defaults, Math.max(metrics.widthPixels, metrics.heightPixels));
    }
    private void resetVideoSettings(){
        cancelDisplayResolutionTimeout();displayResolutions=new RemoteDisplayResolutions();
        cancelVideoSettingsTimeout();
        videoSettings = loadVideoDefaults(sessionDefaults);
    }
    private void updateVideoSettings(RemoteVideoSettings.Values value, int saveFields){
        if(!ready||session==null||!hasNetworkConsent())return;
        long request=videoSettings.begin(value, saveFields);if(request<0)return;
        cancelVideoSettingsTimeout();if(controls!=null)controls.videoSettings(videoSettings);session.videoSettings(value,request);
        videoSettingsTimeout=()->{videoSettings.expire(request);if(controls!=null)controls.videoSettings(videoSettings);};mainHandler.postDelayed(videoSettingsTimeout,5000);
    }
    private String remoteHostAppVersion = "";
    @Override public void cursorChanged(int shape, RemoteCursorBitmap bitmap) {
        if (video != null) video.setCursor(shape, bitmap);
        if (shape == 7 && android.os.SystemClock.elapsedRealtime() - lastRemoteTapMs <= 900) {
            maybeAutoOpenKeyboard();
        }
    }
    @Override public void data(JSONObject message){
        if(session==null)return;
        if ("yundesk_display_orientation_status".equals(message.opt("type"))) {
            receiveRemoteOrientation(message);
            return;
        }
        if ("yundesk_ime_status".equals(message.opt("type"))) {
            String imeName = message.optString("name", "");
            if (!imeName.isEmpty()) {
                toast(L10n.tr("远端输入法：") + imeName);
            }
            return;
        }
        if ("yundesk_text_focus".equals(message.opt("type"))) {
            if (message.optBoolean("focused", false)
                    && controls != null && ready && !session.isViewOnly()
                    && (video == null || !video.selectingText())
                    && android.os.SystemClock.elapsedRealtime() - lastRemoteTapMs <= 1500) {
                controls.openSystemKeyboard();
            }
            return;
        }
        if ("yundesk_lock_state".equals(message.opt("type"))) {
            if (message.optBoolean("locked", false)
                    && !message.optBoolean("proactive_challenge", false)
                    && ready && session != null && !session.isViewOnly()
                    && !connectedRemote.isEmpty() && !inPlaceReconnecting) {
                try {
                    String saved = new SecretStore(this).get(unlockKey());
                    if (saved != null && !saved.isEmpty()) {
                        session.autoUnlock(saved, true);
                    }
                } catch (Exception ignored) {}
            }
            return;
        }
        if ("yundesk_boot_status".equals(message.opt("type"))) {
            remoteHostAutostart = message.optBoolean("autostart", remoteHostAutostart);
            remoteHostAutologin = message.optBoolean("autologin", remoteHostAutologin);
            remoteHostAutoUser = message.optString("username", remoteHostAutoUser);
            String msg = message.optString("message", "");
            if (!msg.isEmpty()) toast(msg);
            if (remoteBootDialogRefresh != null) remoteBootDialogRefresh.run();
            return;
        }
        if ("yundesk_net_info".equals(message.opt("type"))) {
            String mac = normalizeWolMac(message.optString("mac", ""));
            String digits = compactPeerDigits(connectedRemote);
            if (!mac.isEmpty() && !digits.isEmpty()) {
                getSharedPreferences("yundesk_wol", MODE_PRIVATE).edit()
                        .putString("mac_" + digits, mac)
                        .putString("ip_" + digits, message.optString("lan_ip", ""))
                        .putString("bcast_" + digits, message.optString("broadcast", ""))
                        .apply();
            }
            return;
        }
        if ("yundesk_wol_status".equals(message.opt("type"))) {
            if (message.optBoolean("ok", false)) {
                toast(L10n.tr("已通过在线设备中继局域网唤醒指令"));
            }
            return;
        }
        if(message.optInt("type",-1)==3||message.optInt("type",-1)==16){
            RemoteDisplayResolutions.Display confirmed=displayResolutions.receive(message);
            if(confirmed!=null&&session!=null)session.rememberDisplayResolution(confirmed);
            if(!displayResolutions.pending)cancelDisplayResolutionTimeout();
            if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);
            if (message.optInt("type", -1) == 16) {
                syncRemoteOrientationFromDisplay();
                return;
            }
        }
        if(message.optInt("type",-1)==22){
            JSONObject chat=message.optJSONObject("session_chat");
            if(chat!=null){
                String kind=chat.optString("kind","text");
                if("transfer_pause".equals(kind)){
                    transferPaused="1".equals(chat.optString("text",""));
                    if(session!=null)session.setTransferPaused(transferPaused);
                    if(controls!=null&&!transferActiveName.isEmpty()){
                        String prefix=transferPaused?L10n.tr("已暂停 · "):"";
                        controls.updateTransferBar(true,transferLastProgress,
                                prefix+transferActiveName+" · "+(int)(transferLastProgress*100)+"%",
                                transferPaused,false);
                    }
                    return;
                }
                if("transfer_cancel".equals(kind)){
                    if(session!=null)session.cancelTransfers();
                    transferPaused=false;
                    transferActiveName="";
                    transferLastProgress=0;
                    if(controls!=null)controls.updateTransferBar(false,0,"",false,false);
                    return;
                }
                if(!"drop_paste".equals(kind)){
                    String body="text".equals(kind)?chat.optString("text",""):("["+kind+"] "+chat.optString("file_name",""));
                    sessionChatLines.add("对方: "+body);
                    if(sessionChatLines.size()>80)sessionChatLines.remove(0);
                    if(chat.optBoolean("auto_paste",false)&&"text".equals(kind)&&!body.isEmpty()){
                        remoteClipboard=body;
                        lastAutoSyncedLocalClip=body;
                        ClipboardManager cm=getSystemService(ClipboardManager.class);
                        if(cm!=null){
                            try{cm.setPrimaryClip(ClipSync.fromSession(ClipData.newPlainText("YunDesk",body)));}catch(Exception ignored){}
                        }
                    }
                    toast("收到消息: "+body);
                }
            }
            return;
        }
        if(message.optInt("type",-1)==5){JSONObject service=message.optJSONObject("service_status");remoteServiceAvailable=service!=null&&service.optBoolean("available",false);return;}
        if(message.optInt("type",-1)==12){if(!ready)return;videoSettings.receive(message);if(!videoSettings.pending)cancelVideoSettingsTimeout();if(controls!=null)controls.videoSettings(videoSettings);return;}
        JSONObject info=message.optJSONObject("host_info");
        if(info!=null){
            hostPlatform=info.optString("platform","");JSONArray list=info.optJSONArray("displays");if(list!=null){displays=list;updateCursorDesktopSize();}history.metadata(effectiveSessionServerKey(),connectedRemote,info.optString("host_name"),hostPlatform);
            syncRemoteOrientationFromDisplay();
            if(controls!=null)controls.setHostPlatform(hostPlatform);
            syncKeyboardCapture();
            if(video!=null)video.refreshCursorVisibility();
            if(controls!=null)controls.refreshTouchCapability();
            boolean wasSupported=videoSettings.supported;videoSettings.setSupported(info.optBoolean("supports_video_settings", false), info.optBoolean("supports_high_frame_rate", false));
            if(!videoSettings.supported)cancelVideoSettingsTimeout();
            if(controls!=null)controls.videoSettings(videoSettings);
            if(videoSettings.supported&&!wasSupported)updateVideoSettings(videoSettings.selection, 0);
            remoteHostAppVersion = info.optString("app_version", "");
            String lowerPlat = hostPlatform != null ? hostPlatform.toLowerCase(java.util.Locale.ROOT) : "";
            if (session != null && !lowerPlat.contains("android") && !lowerPlat.contains("ios")) {
                session.terminalSend("{\"type\":\"yundesk_net_info_req\"}");
            }
            if(foreground&&preferences.getBoolean("networkConsent",false))remoteVersionCheck.hostInfo(info);
        }
    }
    private TextView privacyUnlockBody;
    private TextView privacyUnlockLockBtn;
    private void dismissPrivacyUnlockDialog() {
        if (privacyUnlockDialog != null) { privacyUnlockDialog.dismiss(); privacyUnlockDialog = null; }
        privacyUnlockBody = null;
        privacyUnlockLockBtn = null;
    }
    @Override public void privacyChanged() {
        if (controls != null && session != null) controls.privacyScreen(session.privacyScreen);
        if (!ready || session == null || !session.privacyScreen.unlockNotice) {
            dismissPrivacyUnlockDialog(); return;
        }
        if (!foreground || pictureInPictureUi || isInPictureInPictureMode() || isFinishing()) return;
        if (privacyUnlockDialog == null) {
            releaseKeys();
            if (controls != null) { controls.closeKeyboard(); controls.cancelMouseInput(); }
            if (video != null) video.releaseMouse();
            LinearLayout card = ui.dialogCard();
            card.addView(ui.dialogHeader(
                    ui.iconBadge("eye_off", 40, 13, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
                    40, L10n.tr("隐私屏已被解锁"), null, null));
            ui.gap(card, 12);
            privacyUnlockBody = ui.text("", 14, false);
            privacyUnlockBody.setTextColor(SECONDARY);
            privacyUnlockBody.setLineSpacing(0, 1.25f);
            card.addView(privacyUnlockBody);
            ui.gap(card, 16);
            LinearLayout btns = row();
            TextView ackBtn = ui.secondaryButton(L10n.tr("确认"), INK, () -> {
                if (session != null) session.privacyScreen.unlockNotice = false;
                dismissPrivacyUnlockDialog();
            });
            btns.addView(ackBtn, new LinearLayout.LayoutParams(0, dp(44), 1));
            btns.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
            privacyUnlockLockBtn = ui.primary(L10n.tr("锁定"), () -> {
                if (session != null) session.lockPrivacy();
            });
            privacyUnlockLockBtn.setMinHeight(dp(44));
            btns.addView(privacyUnlockLockBtn, new LinearLayout.LayoutParams(0, dp(44), 1.15f));
            card.addView(btns);
            privacyUnlockDialog = ui.showCardDialog(this, card, false);
        }
        String feedback = session.privacyScreen.feedback(android.os.SystemClock.elapsedRealtime());
        if (privacyUnlockBody != null) {
            privacyUnlockBody.setText(L10n.tr("被控端已通过组合键解除隐私屏。点击“锁定”将重新开启隐私屏，并禁止本机使用组合键解锁。")
                    + (feedback.isEmpty() ? "" : "\n\n" + feedback));
        }
        if (privacyUnlockLockBtn != null) {
            boolean canLock = !session.isViewOnly() && session.privacyScreen.canLock(android.os.SystemClock.elapsedRealtime());
            privacyUnlockLockBtn.setEnabled(canLock);
            privacyUnlockLockBtn.setAlpha(canLock ? 1f : 0.45f);
        }
    }
    @Override public void videoSize(int width, int height, int displayId) {
        if (displayId != selectedDisplay) return;
        videoDisplayId = displayId;
        if (width > 0 && height > 0) {
            boolean portrait = height > width;
            if (remoteFramePortrait == null || remoteFramePortrait != portrait) {
                remoteFramePortrait = portrait;
                setRemoteMacPortrait(portrait);
            }
        }
        videoWidth = width;
        videoHeight = height;
        if (video != null) video.videoSize(width, height);
        if (controls != null) controls.videoSize(width, height);
        pictureInPicture.videoSize(width, height);
        updatePictureInPicture();
    }
    @Override public void clipboard(String value){
        if (value == null || value.startsWith("\u0001YUNDESK_IMG_PNG:")) return;
        remoteClipboard = value;
        lastAutoSyncedLocalClip = value;
        if (session != null && !session.isViewOnly()) {
            ClipboardManager cm = getSystemService(ClipboardManager.class);
            if (cm != null) {
                try {
                    cm.setPrimaryClip(ClipSync.fromSession(ClipData.newPlainText("YunDesk", value)));
                    if (controls != null) controls.clipboardReceived();
                } catch (Exception ignored) {}
            }
        }
    }
    @Override public void statistics(RemoteNetworkStatistics.Snapshot value){
        latestNetSnapshot = value;
        if(value.fps>0){
            lastLiveFrameMs = android.os.SystemClock.elapsedRealtime();
            capturePreviewIfNeeded();
        }
        if(controls!=null)controls.statistics(value);
    }
    @Override public boolean onGenericMotionEvent(MotionEvent event) {
        // Position-class touchpad wheels follow keyboard focus. Give local controls first refusal.
        if (resumed && "session".equals(page) && video != null && controls != null && controls.acceptsTouchpadScroll()
                && video.forwardRawTouchpadScroll(event)) return true;
        return super.onGenericMotionEvent(event);
    }

    private boolean acceptsRemoteKeys() {
        return foreground && resumed && ready && session != null && !session.isClosed() &&
                !session.isViewOnly() && "session".equals(page) && !pictureInPictureUi &&
                !isInPictureInPictureMode() && privacyUnlockDialog == null && hasWindowFocus();
    }

    private void syncKeyboardCapture() {
        if (Build.VERSION.SDK_INT < 36 || Build.VERSION.SDK_INT_FULL < Build.VERSION_CODES_FULL.BAKLAVA_1) return;
        View focus = getCurrentFocus();
        boolean capture = acceptsRemoteKeys() && "windows".equals(hostPlatform) &&
                controls != null && !controls.menuOpen() &&
                (!(focus instanceof EditText) || focus instanceof RemoteKeyboardInput);
        if (keyboardCaptureRequested == capture) return;
        keyboardCaptureRequested = capture;
        if (!capture) releaseKeys();
        Window window = getWindow();
        WindowManager.LayoutParams attrs = window.getAttributes();
        attrs.setKeyboardCaptureEnabled(capture);
        window.setAttributes(attrs);
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        int keyCode = event.getKeyCode(), deviceId = event.getDeviceId();
        if (event.getAction() == KeyEvent.ACTION_UP) {
            // Release the original route even if the modifier state or focused view changed.
            if (keyCode == KeyEvent.KEYCODE_BACK && !RemotePhysicalKeyboard.isEscBack(event) &&
                    video != null && video.mouseInput.backButtonUp(deviceId)) return true;
            return physicalKeyboard.up(deviceId, keyCode) || super.dispatchKeyEvent(event);
        }
        if (event.getAction() != KeyEvent.ACTION_DOWN || !acceptsRemoteKeys() ||
                (controls != null && controls.menuOpen())) {
            return super.dispatchKeyEvent(event);
        }
        InputDevice device = event.getDevice();
        boolean hardware = device != null && !device.isVirtual() && (event.getFlags() & KeyEvent.FLAG_SOFT_KEYBOARD) == 0
                && event.isFromSource(InputDevice.SOURCE_KEYBOARD);
        View focus = getCurrentFocus();
        boolean remoteEditor = focus instanceof RemoteKeyboardInput;
        if (keyCode == KeyEvent.KEYCODE_BACK) {
            if (controls == null || controls.menuOpen() || (focus instanceof EditText && !remoteEditor))
                return super.dispatchKeyEvent(event);
            if (video != null && controls.acceptsRemappedMouseButton() && RemoteMouseInput.isRightButtonBack(event)) {
                video.mouseInput.backButtonDown(deviceId, event.getRepeatCount());
                return true;
            }
            if (!RemotePhysicalKeyboard.isEscBack(event)) return super.dispatchKeyEvent(event);
        }
        boolean shortcut = event.isCtrlPressed() || event.isAltPressed() || event.isMetaPressed() ||
                (hardware && physicalKeyboard.hasShortcutModifier());
        boolean forwarded = physicalKeyboard.down(event, hardware, code -> {
            if (!(focus instanceof EditText)) return true;
            if (!remoteEditor) return false;
            return !((RemoteKeyboardInput) focus).isAcceptingInput() || shortcut ||
                    code == 17 || code == 18 || code == 91 || code == 27 || code == 9 ||
                    (code >= 33 && code <= 40) || code == 45 || code == 46 || (code >= 112 && code <= 123);
        });
        if (!forwarded) return super.dispatchKeyEvent(event);
        if (remoteEditor && controls != null) controls.resetKeyboardContext();
        return true;
    }

    private void releaseKeys() { physicalKeyboard.releaseAll(); }
    private void navigateBack(){if(backAction==null)return;navigatingBack=true;try{backAction.run();}finally{navigatingBack=false;}}
    private void back() {
        if (session != null && ready) {
            if (controls != null) controls.dismissPanelOnBack();
            return;
        }
        pageHost.finish();
        if (session != null) end("");
        else if (backAction != null) navigateBack();
        else finish();
    }
    // One clip is offered to each computer once. Otherwise an old phone clip
    // replaces newer computer contents on every reconnect or focus change.
    private static final java.util.Map<String, Long> syncedLocalClipTimes = new java.util.HashMap<>();
    private void autoSyncLocalClipboardOnFocus() {
        final NativeSession target = session;
        if (!foreground || !resumed || !ready || target == null || target.isClosed() ||
                target.isViewOnly() || !"session".equals(page)) {
            return;
        }
        try {
            ClipboardManager cm = getSystemService(ClipboardManager.class);
            ClipData clip = cm != null ? cm.getPrimaryClip() : null;
            if (clip == null) return;
            long copiedAt = clip.getDescription() == null ? 0 : clip.getDescription().getTimestamp();
            Long syncedAt = syncedLocalClipTimes.get(connectedRemote);
            if (copiedAt > 0 && syncedAt != null && copiedAt <= syncedAt) return;
            java.util.List<Uri> uris = extractClipboardUris(clip);
            String str = extractPreferredClipboardText(clip, uris);
            if (copiedAt > 0) syncedLocalClipTimes.put(connectedRemote, copiedAt);
            if (str.isEmpty() || str.equals(lastAutoSyncedLocalClip) || str.equals(remoteClipboard) || str.indexOf('\0') >= 0) {
                return;
            }
            byte[] utf8 = str.getBytes(java.nio.charset.StandardCharsets.UTF_8);
            if (utf8.length == 0 || utf8.length > NativeSession.MAX_CLIPBOARD_BYTES) return;
            lastAutoSyncedLocalClip = str;
            target.sendClipboardSilent(utf8);
        } catch (Exception ignored) {}
    }
    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        ClipSync.get(this).setFocused(focus);
        syncKeyboardCapture();
        if (focus) {
            applySystemBars();
            if (ready && session != null && !session.isClosed() && !session.isViewOnly() && "session".equals(page)) {
                getWindow().getDecorView().postDelayed(this::autoSyncLocalClipboardOnFocus, 120);
            }
        } else {
            releaseKeys();
            if (video != null) video.releaseMouse();
        }
    }
    @Override public void onMultiWindowModeChanged(boolean multiWindow, Configuration config) {
        super.onMultiWindowModeChanged(multiWindow, config);
        applySystemBars();
        if(controls!=null)controls.refreshOrientationControl();
    }
    // The manifest keeps key dispatch enabled so hardware Back events retain their source.
    @SuppressWarnings("deprecation")
    @android.annotation.SuppressLint("GestureBackNavigation") @Override public void onBackPressed(){back();}
    @Override public void onConfigurationChanged(Configuration config){
        super.onConfigurationChanged(config);
        releaseKeys();
        if(!page.equals("session"))updateHomeOrientation();
        else if(!isInPictureInPictureMode())applySessionOrientation();
        sizePasswordDialog();
        if(privacyDialog instanceof PrivacyConsentDialog)((PrivacyConsentDialog)privacyDialog).updateSize();
        if(controls!=null&&!pictureInPictureUi)controls.post(controls::constrainPanels);
        if(controls!=null)controls.refreshOrientationControl();
        if(video!=null)video.post(this::updatePictureInPicture);
    }
    private boolean supportsPictureInPicture(){return getPackageManager().hasSystemFeature(android.content.pm.PackageManager.FEATURE_PICTURE_IN_PICTURE);}
    private boolean canUsePictureInPicture(){
        if(!supportsPictureInPicture())return false;
        android.app.AppOpsManager ops=getSystemService(android.app.AppOpsManager.class);
        int mode=ops.checkOpNoThrow(android.app.AppOpsManager.OPSTR_PICTURE_IN_PICTURE,android.os.Process.myUid(),getPackageName());
        return mode==android.app.AppOpsManager.MODE_ALLOWED||mode==android.app.AppOpsManager.MODE_DEFAULT;
    }
    private void captureBackgroundSession(){
        BackgroundSession retained=backgroundSession;if(retained==null)return;
        retained.identity=localIdentity;retained.signalState=signalState;retained.platform=hostPlatform;retained.displays=displays;
        retained.muted=muted;retained.selectedDisplay=selectedDisplay;retained.remoteServiceAvailable=remoteServiceAvailable;
        retained.clipboard=remoteClipboard;retained.videoSettings=videoSettings;retained.displayResolutions=displayResolutions;retained.receivedFile=receivedFile;
        retained.width=videoWidth;retained.height=videoHeight;retained.videoDisplayId=videoDisplayId;
    }
    private boolean prepareBackgroundSession(boolean inform){
        if(!ready||session==null||session.isClosed()||isFinishing()||!hasNetworkConsent())return false;
        if(backgroundSession!=null&&!backgroundSession.ended)return RemoteSessionService.current()==backgroundSession;
        BackgroundSession retained=new BackgroundSession(this,session,host,port,connectedRemote);
        backgroundSession=retained;captureBackgroundSession();retained.attach(this);session.setListener(retained);
        if(!RemoteSessionService.retain(this,retained)){
            session.setListener(this);retained.detach(this);backgroundSession=null;
            if(inform)toast(L10n.tr("后台保活未能启动，请保持应用在前台"));return false;
        }
        if(inform){
            toast(L10n.tr("已启用后台保活，可从连接通知返回或断开"));
            requestBackgroundNotifications();
        }
        return true;
    }
    private void requestBackgroundNotifications(){
        if(android.os.Build.VERSION.SDK_INT>=33&&checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)!=android.content.pm.PackageManager.PERMISSION_GRANTED&&!preferences.getBoolean("notificationPermissionAsked",false)){
            preferences.edit().putBoolean("notificationPermissionAsked",true).apply();
            requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS},43);
        }
    }
    private boolean restoreBackgroundSession(){
        BackgroundSession retained=backgroundSession!=null?backgroundSession:RemoteSessionService.current();
        if(retained==null)return false;
        if(retained.ended||retained.session.isClosed()||!hasNetworkConsent()||!host.equals(retained.host)||port!=retained.port){
            retained.detach(this);retained.finish(L10n.tr("后台连接已结束，请重新连接"));backgroundSession=null;
            if(session==retained.session)end(retained.endReason);return false;
        }
        boolean rebuild=session!=retained.session||video==null||!page.equals("session");
        backgroundSession=retained;session=retained.session;
        if(retained.signaling!=null){
            signaling=retained.signaling;retained.signaling=null;signaling.setListener(this);
            signalingServer=serverKey();localIdentity=retained.identity;signalState=retained.signalState;
        }
        connectedRemote=retained.remote;
        sessionDefaults = defaultsForDevice(connectedRemote);
        hostPlatform=retained.platform;displays=retained.displays;muted=retained.muted;selectedDisplay=retained.selectedDisplay;
        remoteServiceAvailable=retained.remoteServiceAvailable;remoteClipboard=retained.clipboard;receivedFile=retained.receivedFile;
        videoSettings=retained.videoSettings;displayResolutions=retained.displayResolutions;ready=true;retained.attach(this);
        if (rebuild) {
            remoteFramePortrait = null;
            syncRemoteOrientationFromDisplay();
            sessionScreen();
        } else updateCursorDesktopSize();
        if(videoSettings.supported && videoSettings.requestId == 0) updateVideoSettings(videoSettings.selection, 0);
        if(retained.width>0&&retained.height>0)videoSize(retained.width,retained.height,retained.videoDisplayId);
        if(controls!=null){controls.setHostPlatform(hostPlatform);controls.setMuted(muted);controls.videoSettings(videoSettings);controls.displayResolutions(displayResolutions,selectedDisplay);controls.fileStatus(retained.fileStatus,receivedFile!=null);}
        retained.setBackground(false);signaling(signalState,localIdentity);
        return true;
    }
    private android.app.PictureInPictureParams pictureInPictureParams(){
        return pictureInPicture.parameters(video==null||pictureInPictureUi||isInPictureInPictureMode()?null:video.pictureInPictureBounds());
    }
    private void updatePictureInPicture(){
        if(!supportsPictureInPicture()||isDestroyed())return;
        try{setPictureInPictureParams(pictureInPictureParams());}
        catch(IllegalArgumentException|IllegalStateException error){android.util.Log.w("CrossDesk","Picture in Picture parameters unavailable",error);}
    }
    private void enterRemotePictureInPicture(){
        if(isInPictureInPictureMode())return;
        if(!canUsePictureInPicture()){
            prepareBackgroundSession(false);return;
        }
        if(!pictureInPicture.canEnter()||session==null||session.isClosed()||isFinishing())return;
        android.app.PictureInPictureParams params=pictureInPictureParams();
        setPictureInPictureUi(true);
        boolean entered=false;
        try{entered=enterPictureInPictureMode(params);}
        catch(IllegalArgumentException|IllegalStateException error){android.util.Log.w("CrossDesk","Picture in Picture could not start",error);}
        if(!entered){setPictureInPictureUi(false);prepareBackgroundSession(false);}
    }
    private void setPictureInPictureUi(boolean value){
        pictureInPictureUi=value;
        syncKeyboardCapture();
        if(value){releaseKeys();hideKeyboard();pageHost.finish();if(disconnectDialog!=null)disconnectDialog.dismiss();if(remoteUpdateDialog!=null)remoteUpdateDialog.dismiss();}
        if(controls!=null)controls.setPictureInPicture(value);
        if(video!=null)video.setPictureInPicture(value);
        // Leaving can lay out the full-size picture before this flag changes back.
        if(!value&&video!=null)video.post(this::measurePhoneScreen);
        if(safeArea!=null)safeArea.requestApplyInsets();
    }
    @Override protected void onUserLeaveHint(){
        super.onUserLeaveHint();
        if(documentSession!=null)return;
        if(!canUsePictureInPicture()||!pictureInPicture.canEnter())prepareBackgroundSession(false);
        else if(android.os.Build.VERSION.SDK_INT<31)enterRemotePictureInPicture();
    }
    @Override public void onPictureInPictureModeChanged(boolean active,Configuration config){
        super.onPictureInPictureModeChanged(active,config);
        if(active){enteredPictureInPicture=true;markSignalingBackgrounded();}
        else if(resumed)verifySignaling();
        setPictureInPictureUi(active);
        if(!active&&video!=null)video.post(this::updatePictureInPicture);
    }
    @android.annotation.TargetApi(31)
    @Override public void onPictureInPictureUiStateChanged(android.app.PictureInPictureUiState state){
        super.onPictureInPictureUiStateChanged(state);
        if(android.os.Build.VERSION.SDK_INT>=35&&state.isTransitioningToPip())setPictureInPictureUi(true);
    }
    private void scheduleResumeHealthCheck() {
        if (resumeWatchdog != null) {
            mainHandler.removeCallbacks(resumeWatchdog);
            resumeWatchdog = null;
        }
        if (!sessionBackgrounded || !ready || session == null || connectedRemote.isEmpty()) return;
        sessionBackgrounded = false;
        if (controls != null) controls.cancelMouseInput();
        if (video != null) video.releaseMouse();
        final NativeSession checkedSession = session;
        final String targetRemote = connectedRemote;
        final String targetSecret = lastSessionSecret;
        final boolean targetSaved = lastSessionSaved;
        final long beforeLiveMs = lastLiveFrameMs;
        resumeWatchdog = () -> {
            resumeWatchdog = null;
            if (!resumed || !ready || session != checkedSession || !targetRemote.equals(connectedRemote)) return;
            if (lastLiveFrameMs <= beforeLiveMs && !targetSecret.isEmpty()) {
                startInPlaceReconnect(L10n.tr("后台连接已休眠，正在重连…"), L10n.tr("画面已保留，恢复后将自动继续"));
            }
        };
        mainHandler.postDelayed(resumeWatchdog, 2500);
    }

    @Override protected void onResume(){super.onResume();resumed=true;if(clipSyncPage!=null)clipSyncPage.resumed();verifySignaling();recentPresence.refreshNow(android.os.SystemClock.elapsedRealtime());privacyChanged();if(!isInPictureInPictureMode())enteredPictureInPicture=false;setPictureInPictureUi(isInPictureInPictureMode());updatePictureInPicture();if(ready&&!canUsePictureInPicture())prepareBackgroundSession(true);if(backgroundSession!=null)requestBackgroundNotifications();scheduleResumeHealthCheck();}
    // onStart marks a new visit; focus/resume callbacks must not reopen a refused notice.
    @Override protected void onPause(){resumed=false;if(resumeWatchdog!=null){mainHandler.removeCallbacks(resumeWatchdog);resumeWatchdog=null;}if(ready&&session!=null)sessionBackgrounded=true;syncKeyboardCapture();releaseKeys();if(controls!=null)controls.cancelMouseInput();if(video!=null)video.releaseMouse();super.onPause();}
    @Override protected void onStart(){super.onStart();foreground=true;
        if (signaling == null && AndroidScreenHostService.isRunning()) {
            NativeSession hostRetained = AndroidScreenHostService.getRetainedHostSession();
            if (hostRetained != null) {
                signaling = hostRetained;
                signaling.setListener(this);
                signalingServer = serverKey();
                localIdentity = signaling.currentDeviceId();
                signalState = signaling.currentSignalState();
                hostModeActive = true;
                renderSignaling();
            }
        }
        restoreBackgroundSession();appUpdates.setEnabled(preferences.getBoolean("networkConsent",false));if(!preferences.getBoolean("networkConsent",false))consent(this::renderSignaling);ensureSignaling();showConnectionMessage();}
    @Override protected void onStop(){dismissPrivacyUnlockDialog();if(controls!=null){controls.closeKeyboard();controls.closePhoneApps();}foreground=false;appUpdates.setEnabled(false);if(privacyDialog!=null)privacyDialog.dismiss();pageHost.finish();
        markSignalingBackgrounded();
        if(connectionDialog!=null)connectionDialog.dismiss();
        if(activeShareDialog!=null){try{activeShareDialog.dismiss();}catch(Exception ignored){}activeShareDialog=null;}
        boolean keepHostAlive = !isFinishing() && (hostModeActive || AndroidScreenHostService.isRunning());
        // Closing native PiP is an explicit end, not a request for invisible
        // fallback. An unavailable/failed PiP can hand its live session off.
        if(!isFinishing()&&!enteredPictureInPicture&&ready&&(backgroundSession!=null||documentSession==null)&&prepareBackgroundSession(false)){
            captureBackgroundSession();backgroundSession.detach(this);backgroundSession.setBackground(true);
            backgroundSession.signaling=signaling;
            if(signaling!=null){signaling.setListener(backgroundSession);signaling=null;}
            mainHandler.removeCallbacks(presenceTick);recentPresence.setConnected(false,android.os.SystemClock.elapsedRealtime());announcementInbox.setConnected(false);
            cancelDisplayResolutionTimeout();if(displayResolutions.pending)displayResolutions.expire(displayResolutions.requested.id);
            cancelVideoSettingsTimeout();if(videoSettings.pending)videoSettings.expire(videoSettings.requestId);
            resetRemoteVersionCheck();if(disconnectDialog!=null)disconnectDialog.dismiss();
        }else if(documentSession==null||documentSession!=session||isFinishing()){
            if(session!=null)end(isFinishing()?"":L10n.tr("远程窗口已关闭，或后台保活未能启动，会话已结束"));
            if(keepHostAlive){
                mainHandler.removeCallbacks(presenceTick);
                recentPresence.setConnected(false,android.os.SystemClock.elapsedRealtime());
                announcementInbox.setConnected(false);
            }else{
                stopSignaling();
            }
        }
        super.onStop();}
    @Override protected void onDestroy(){
        releaseKeys();
        getSystemService(InputManager.class).unregisterInputDeviceListener(inputDevices);
        getSystemService(android.net.ConnectivityManager.class).unregisterNetworkCallback(signalingNetwork);dismissPrivacyUnlockDialog();mainHandler.removeCallbacks(documentTimeout);documentSession=null;documentToSave=null;appUpdates.setEnabled(false);pageHost.finish();resetRemoteVersionCheck();cancelVideoSettingsTimeout();cancelDisplayResolutionTimeout();publicAccount.removeOnChange(accountChanged);if(clipSyncPage!=null)clipSyncPage.close();if(clipSyncOffer!=null){clipSyncOffer.setOnDismissListener(null);clipSyncOffer.dismiss();}previews.removeListener(previewChanged);if(privacyDialog!=null)privacyDialog.dismiss();if(previewDialog!=null)previewDialog.dismiss();announcementInbox.close();if(disconnectDialog!=null)disconnectDialog.dismiss();if(passwordDialog!=null)passwordDialog.dismiss();if(progressDialog!=null)progressDialog.dismiss();
        if(connectionDialog!=null)connectionDialog.dismiss();
        if(activeShareDialog!=null){try{activeShareDialog.dismiss();}catch(Exception ignored){}activeShareDialog=null;}
        boolean retained=!isFinishing()&&backgroundSession!=null&&!backgroundSession.ended&&RemoteSessionService.current()==backgroundSession;
        boolean hostRetained=!isFinishing()&&AndroidScreenHostService.isRunning()&&AndroidScreenHostService.getRetainedHostSession()!=null;
        if(backgroundSession!=null){
            backgroundSession.detach(this);
            if(!retained)backgroundSession.finish("");
        }
        if(!retained){
            if(session!=null)session.close();
            if(hostRetained){mainHandler.removeCallbacks(presenceTick);signaling=null;}
            else stopSignaling();
        }else{mainHandler.removeCallbacks(presenceTick);session=signaling=null;}
        closeHeadlessTerminalSession();
        super.onDestroy();}

    // ===== Headless & In-Session Remote Terminal =====
    private NativeSession headlessTerminalSession;
    private AlertDialog activeTerminalDialog;
    private java.util.function.Consumer<JSONObject> activeTerminalReceiver;

    private void closeHeadlessTerminalSession() {
        activeTerminalReceiver = null;
        if (headlessTerminalSession != null) {
            try { headlessTerminalSession.close(); } catch (Exception ignored) {}
            headlessTerminalSession = null;
        }
        if (activeTerminalDialog != null) {
            AlertDialog d = activeTerminalDialog;
            activeTerminalDialog = null;
            try { if (d.isShowing()) d.dismiss(); } catch (Exception ignored) {}
        }
    }

    @Override public void remoteTerminal(JSONObject message) {
        if (activeTerminalReceiver != null && message != null) {
            activeTerminalReceiver.accept(message);
        }
    }

    private void openInSessionTerminal() {
        if (!ready || session == null) return;
        showRemoteTerminalDialog(connectedRemote, session, false);
    }

    private void promptTerminalConnection(String rawId) {
        if (session != null && ready) {
            openInSessionTerminal();
            return;
        }
        hideKeyboard();
        if (PublicAccountManager.isCrossServerPassCode(rawId)) {
            toast(L10n.tr("正在兑换一次性跨服凭证…"));
            publicAccount.resolveCrossServerPass(rawId, parsed -> {
                if (parsed == null || !parsed.valid) {
                    toast(L10n.tr("一次性跨服凭证已失效或已被使用"));
                    return;
                }
                sessionEphemeralPass = true;
                sessionTargetHost = parsed.signalHost;
                sessionTargetPort = parsed.signalPort;
                if (!preferences.getBoolean("networkConsent", false)) {
                    consent(() -> startOrPromptHeadlessTerminal(parsed.peerId));
                    return;
                }
                startOrPromptHeadlessTerminal(parsed.peerId);
            });
            return;
        }
        sessionEphemeralPass = false;
        PublicAccountManager.ParsedTarget parsed = PublicAccountManager.parseConnectTarget(rawId);
        if (!parsed.valid) {
            if (remote != null) { remote.setError(L10n.tr("请输入 9 位设备 ID 或跨服口令")); remote.requestFocus(); }
            else toast(L10n.tr("请输入 9 位设备 ID 或跨服口令"));
            return;
        }
        sessionTargetHost = parsed.hasOverride ? parsed.signalHost : "";
        sessionTargetPort = parsed.hasOverride ? parsed.signalPort : 0;
        final String target = parsed.peerId;
        if (!preferences.getBoolean("networkConsent", false)) {
            consent(() -> startOrPromptHeadlessTerminal(target));
            return;
        }
        startOrPromptHeadlessTerminal(target);
    }

    private void startOrPromptHeadlessTerminal(String targetId) {
        String stored = "";
        try { stored = history.password(effectiveSessionServerKey(), targetId); } catch (Exception ignored) {}
        if (stored != null && !stored.isEmpty()) {
            launchHeadlessTerminal(targetId, stored, true);
            return;
        }
        promptHeadlessTerminalPassword(targetId, "");
    }

    private void promptHeadlessTerminalPassword(String targetId, String errMsg) {
        LinearLayout card = ui.dialogCard();
        final AlertDialog[] ref = new AlertDialog[1];
        card.addView(ui.dialogHeader(
            ui.iconBadge("terminal", 38, 12, MobileUi.BLUE_SOFT, MobileUi.BLUE_BORDER, BLUE),
            38, L10n.tr("直连远程终端"), "ID " + formatId(targetId) + " · " + L10n.tr("免进远控桌面"),
            () -> { if (ref[0] != null) ref[0].dismiss(); }));
        if (errMsg != null && !errMsg.isEmpty()) {
            ui.gap(card, 8);
            TextView errTv = text(errMsg, 12, true);
            errTv.setTextColor(RED);
            card.addView(errTv);
        }
        ui.gap(card, 12);
        EditText pwd = field(L10n.tr("输入设备访问密码"), InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        card.addView(pwd, ui.size(-1, 48));
        ui.gap(card, 14);
        LinearLayout btns = row();
        btns.addView(ui.secondaryButton(L10n.tr("取消"), INK, () -> { if (ref[0] != null) ref[0].dismiss(); }),
            new LinearLayout.LayoutParams(0, dp(44), 1));
        btns.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
        btns.addView(ui.primary(L10n.tr("进入终端"), () -> {
            String s = pwd.getText().toString().trim();
            if (s.isEmpty()) { pwd.setError(L10n.tr("请输入访问密码")); return; }
            if (ref[0] != null) ref[0].dismiss();
            launchHeadlessTerminal(targetId, s, true);
        }), new LinearLayout.LayoutParams(0, dp(44), 1));
        card.addView(btns);
        ref[0] = ui.showCardDialog(this, card, true);
        if (ref[0].getWindow() != null) {
            ref[0].getWindow().setSoftInputMode(
                    WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE
                            | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        }
        pwd.postDelayed(() -> {
            pwd.requestFocus();
            InputMethodManager imm = getSystemService(InputMethodManager.class);
            if (imm != null) imm.showSoftInput(pwd, InputMethodManager.SHOW_IMPLICIT);
        }, 50);
    }

    private void launchHeadlessTerminal(String targetId, String secret, boolean remember) {
        closeHeadlessTerminalSession();
        String sk = effectiveSessionServerKey();
        preferences.edit().putString("lastRemote:" + sk, targetId).apply();
        boolean crossServer = isCrossServerSession();
        if (!crossServer) {
            ensureSignaling();
            if (signaling == null) {
                toast(L10n.tr("请先完成联网授权"));
                return;
            }
        }
        final String[] statusHolder = {L10n.tr("正在建立加密终端通道…")};
        final Runnable[] uiSyncRef = new Runnable[1];
        final boolean[] readyRef = {false};

        NativeSession.Listener listener = new NativeSession.Listener() {
            @Override public void status(String message) {
                statusHolder[0] = message;
                if (uiSyncRef[0] != null) uiSyncRef[0].run();
            }
            @Override public void connected() {
                if (headlessTerminalSession == null || readyRef[0]) return;
                readyRef[0] = true;
                try {
                    history.save(sk, targetId, targetId, "", remember, remember ? secret : "", headlessTerminalSession.verifiedKey);
                } catch (Exception ignored) {}
                headlessTerminalSession.pauseMediaForHeadless();
                try {
                    JSONObject openReq = new JSONObject();
                    openReq.put("type", "yundesk_terminal");
                    openReq.put("v", 1);
                    openReq.put("op", "open");
                    openReq.put("headless", true);
                    headlessTerminalSession.terminalSend(openReq.toString());
                } catch (Exception ignored) {}
                statusHolder[0] = L10n.tr("● 终端在线 · 免画面直连");
                if (uiSyncRef[0] != null) uiSyncRef[0].run();
            }
            @Override public void ended(String reason) {
                statusHolder[0] = (reason == null || reason.isEmpty()) ? L10n.tr("终端连接已断开") : reason;
                if (uiSyncRef[0] != null) uiSyncRef[0].run();
            }
            @Override public void passwordRejected() {
                closeHeadlessTerminalSession();
                promptHeadlessTerminalPassword(targetId, L10n.tr("访问密码错误，请重新输入"));
            }
            @Override public void data(JSONObject message) {}
            @Override public void clipboard(String text) {}
            @Override public void statistics(RemoteNetworkStatistics.Snapshot value) {}
            @Override public void remoteTerminal(JSONObject message) {
                if (activeTerminalReceiver != null) activeTerminalReceiver.accept(message);
            }
        };

        headlessTerminalSession = new NativeSession(this, effectiveSessionHost(), effectiveSessionPort(), targetId, secret, listener);
        headlessTerminalSession.expectedKey = history.fingerprint(sk, targetId);
        headlessTerminalSession.savedCredential = remember;
        showRemoteTerminalDialog(targetId, headlessTerminalSession, true, statusHolder, uiSyncRef);
        headlessTerminalSession.start();
        if (signalState == 1 || crossServer) {
            headlessTerminalSession.connectAs(effectiveControllerIdentity());
        }
    }

    private void showRemoteTerminalDialog(String targetId, NativeSession targetSession, boolean ownsSession) {
        showRemoteTerminalDialog(targetId, targetSession, ownsSession,
            new String[]{L10n.tr("● 终端在线")}, new Runnable[1]);
    }

    private void showRemoteTerminalDialog(String targetId, NativeSession targetSession, boolean ownsSession,
                                          String[] statusHolder, Runnable[] uiSyncRef) {
        LinearLayout card = ui.dialogCard();
        card.setPadding(0, 0, 0, 0);
        GradientDrawable darkCard = ui.background(0xFF0B1120, 22);
        darkCard.setStroke(Math.max(1, dp(1)), 0xFF1E293B);
        card.setBackground(darkCard);

        final AlertDialog[] ref = new AlertDialog[1];
        final StringBuilder consoleLog = new StringBuilder();
        final String[] remoteOs = {""};
        final String[] cwd = {"~"};
        final boolean[] cmdRunning = {false};
        final int[] cmdSeq = {1};

        // Top Dark Header
        LinearLayout header = row();
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(14), dp(12), dp(12), dp(10));
        header.setBackground(ui.background(0xFF0F172A, 0));

        FrameLayout badge = ui.iconBadge("terminal", 34, 10, 0xFF1E293B, 0xFF334155, 0xFF38BDF8);
        header.addView(badge, ui.size(34, 34));

        LinearLayout titleCol = column();
        titleCol.setPadding(dp(10), 0, dp(8), 0);
        TextView titleTv = text(L10n.tr("远程终端") + " · " + formatId(targetId), 14, true);
        titleTv.setTextColor(0xFFF8FAFC);
        TextView subTv = text(statusHolder[0], 11, false);
        subTv.setTextColor(0xFF6EE7B7);
        subTv.setSingleLine(true);
        subTv.setEllipsize(TextUtils.TruncateAt.END);
        titleCol.addView(titleTv);
        titleCol.addView(subTv);
        header.addView(titleCol, new LinearLayout.LayoutParams(0, -2, 1f));

        if (ownsSession) {
            TextView goDesktop = text(L10n.tr("进桌面"), 11, true);
            goDesktop.setTextColor(Color.WHITE);
            goDesktop.setPadding(dp(10), dp(5), dp(10), dp(5));
            goDesktop.setBackground(ui.background(BLUE, 10));
            goDesktop.setOnClickListener(v -> {
                closeHeadlessTerminalSession();
                promptConnection(targetId);
            });
            LinearLayout.LayoutParams gdLp = ui.size(-2, -2);
            gdLp.rightMargin = dp(8);
            header.addView(goDesktop, gdLp);
        }

        View closeBtn = ui.iconButton("close", L10n.tr("关闭"), () -> {
            if (ref[0] != null) ref[0].dismiss();
        });
        header.addView(closeBtn, ui.size(34, 34));
        card.addView(header, new LinearLayout.LayoutParams(-1, -2));

        // Quick command horizontal scroll chips
        android.widget.HorizontalScrollView chipScroll = new android.widget.HorizontalScrollView(this);
        chipScroll.setHorizontalScrollBarEnabled(false);
        chipScroll.setBackgroundColor(0xFF0D1424);
        LinearLayout chipRow = row();
        chipRow.setPadding(dp(12), dp(7), dp(12), dp(7));

        // Output ScrollView
        final ScrollView outScroll = new ScrollView(this);
        outScroll.setBackgroundColor(0xFF0B1120);
        final TextView outTv = new TextView(this);
        outTv.setTypeface(Typeface.MONOSPACE);
        outTv.setTextSize(11.5f);
        outTv.setTextColor(0xFFE2E8F0);
        outTv.setTextIsSelectable(true);
        outTv.setPadding(dp(14), dp(10), dp(14), dp(12));
        consoleLog.append(L10n.tr("正在连接端到端加密远程终端（零视频编码负载）…")).append("\n");
        outTv.setText(consoleLog.toString());
        outScroll.addView(outTv, new FrameLayout.LayoutParams(-1, -2));

        final Runnable scrollToBottom = () -> outScroll.post(() -> outScroll.fullScroll(View.FOCUS_DOWN));

        final java.util.function.Consumer<String> execCmd = rawCmd -> {
            if (rawCmd == null || rawCmd.trim().isEmpty()) return;
            String trimmed = rawCmd.trim();
            if ("clear".equals(trimmed) || "cls".equals(trimmed)) {
                consoleLog.setLength(0);
                outTv.setText("");
                return;
            }
            consoleLog.append("\n").append(cwd[0]).append(" % ").append(trimmed).append("\n");
            if (consoleLog.length() > 36000) consoleLog.delete(0, consoleLog.length() - 28000);
            outTv.setText(consoleLog.toString());
            scrollToBottom.run();
            cmdRunning[0] = true;
            try {
                JSONObject req = new JSONObject();
                req.put("type", "yundesk_terminal");
                req.put("v", 1);
                req.put("op", "exec");
                req.put("id", cmdSeq[0]++);
                req.put("cmd", trimmed);
                targetSession.terminalSend(req.toString());
            } catch (Exception ignored) {}
        };

        String[][] quickSpecs = {
            {L10n.tr("系统概览"), "SYS"},
            {L10n.tr("目录文件"), "LS"},
            {L10n.tr("磁盘空间"), "DF"},
            {L10n.tr("网络/IP"), "IP"},
            {L10n.tr("高占用进程"), "PS"},
            {L10n.tr("中断 Ctrl+C"), "INT"},
            {L10n.tr("复制输出"), "COPY"},
            {L10n.tr("清屏"), "CLR"}
        };
        for (int i = 0; i < quickSpecs.length; i++) {
            final String tag = quickSpecs[i][1];
            boolean danger = "INT".equals(tag);
            TextView chip = text(quickSpecs[i][0], 11, true);
            chip.setTextColor(danger ? 0xFFFECACA : 0xFFCBD5E1);
            chip.setPadding(dp(10), dp(5), dp(10), dp(5));
            GradientDrawable cBg = ui.background(danger ? 0xFF450A0A : 0xFF131C2E, 99);
            cBg.setStroke(Math.max(1, dp(0.75f)), danger ? 0xFF991B1B : 0xFF1E293B);
            chip.setBackground(cBg);
            chip.setOnClickListener(v -> {
                boolean win = "Windows".equalsIgnoreCase(remoteOs[0]);
                boolean mac = "macOS".equalsIgnoreCase(remoteOs[0]);
                switch (tag) {
                    case "SYS": execCmd.accept(win ? "systeminfo | Select-Object -First 16" : "uname -a && uptime"); break;
                    case "LS": execCmd.accept(win ? "Get-ChildItem -Force" : "ls -la"); break;
                    case "DF": execCmd.accept(win ? "Get-PSDrive -PSProvider FileSystem" : "df -h"); break;
                    case "IP": execCmd.accept(win ? "ipconfig" : (mac ? "ifconfig | grep -E 'inet |flags='" : "ip -br addr || ifconfig")); break;
                    case "PS": execCmd.accept(win ? "Get-Process | Sort-Object CPU -Descending | Select-Object -First 12 Name,Id,CPU" : (mac ? "ps aux -r | head -n 14" : "ps aux --sort=-%cpu | head -n 14")); break;
                    case "INT":
                        consoleLog.append("^C\n");
                        outTv.setText(consoleLog.toString());
                        try {
                            JSONObject sig = new JSONObject();
                            sig.put("type", "yundesk_terminal");
                            sig.put("v", 1);
                            sig.put("op", "signal");
                            sig.put("sig", "INT");
                            targetSession.terminalSend(sig.toString());
                        } catch (Exception ignored) {}
                        break;
                    case "COPY":
                        ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                        if (cm != null) {
                            cm.setPrimaryClip(ClipData.newPlainText("YunDesk Terminal", consoleLog.toString()));
                            toast(L10n.tr("已复制终端输出"));
                        }
                        break;
                    case "CLR":
                        consoleLog.setLength(0);
                        outTv.setText("");
                        break;
                }
            });
            LinearLayout.LayoutParams clp = ui.size(-2, -2);
            if (i > 0) clp.leftMargin = dp(6);
            chipRow.addView(chip, clp);
        }
        chipScroll.addView(chipRow);
        card.addView(chipScroll, new LinearLayout.LayoutParams(-1, -2));

        int consoleHeightDp = Math.max(240, Math.min(390, getResources().getConfiguration().screenHeightDp - 290));
        card.addView(outScroll, new LinearLayout.LayoutParams(-1, dp(consoleHeightDp)));

        // Command Input Footer
        LinearLayout footer = row();
        footer.setGravity(Gravity.CENTER_VERTICAL);
        footer.setBackgroundColor(0xFF0F172A);
        footer.setPadding(dp(12), dp(10), dp(12), dp(12));

        final TextView promptTv = text("~ %", 12, true);
        promptTv.setTypeface(Typeface.MONOSPACE);
        promptTv.setTextColor(0xFF38BDF8);
        promptTv.setPadding(0, 0, dp(8), 0);
        footer.addView(promptTv);

        final EditText cmdInput = new EditText(this);
        cmdInput.setHint(L10n.tr("输入命令…"));
        cmdInput.setHintTextColor(0xFF64748B);
        cmdInput.setTextColor(0xFFF8FAFC);
        cmdInput.setTextSize(13f);
        cmdInput.setTypeface(Typeface.MONOSPACE);
        cmdInput.setSingleLine(true);
        cmdInput.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEND);
        cmdInput.setPadding(dp(10), dp(8), dp(10), dp(8));
        GradientDrawable inBg = ui.background(0xFF1E293B, 10);
        inBg.setStroke(Math.max(1, dp(0.75f)), 0xFF334155);
        cmdInput.setBackground(inBg);
        footer.addView(cmdInput, new LinearLayout.LayoutParams(0, dp(40), 1f));

        TextView runBtn = ui.primary(L10n.tr("执行"), () -> {
            String c = cmdInput.getText().toString();
            if (!c.trim().isEmpty()) {
                cmdInput.setText("");
                execCmd.accept(c);
            }
        });
        runBtn.setTextSize(13f);
        LinearLayout.LayoutParams rbLp = ui.size(66, 40);
        rbLp.leftMargin = dp(8);
        footer.addView(runBtn, rbLp);
        card.addView(footer, new LinearLayout.LayoutParams(-1, -2));

        cmdInput.setOnEditorActionListener((v, actionId, ev) -> {
            String c = cmdInput.getText().toString();
            if (!c.trim().isEmpty()) {
                cmdInput.setText("");
                execCmd.accept(c);
                return true;
            }
            return false;
        });

        uiSyncRef[0] = () -> subTv.setText(statusHolder[0]);

        activeTerminalReceiver = msg -> {
            String op = msg.optString("op", "");
            if ("ready".equals(op)) {
                remoteOs[0] = msg.optString("os", "");
                String rHost = msg.optString("host", "");
                String rUser = msg.optString("user", "");
                String rShell = msg.optString("shell", "");
                cwd[0] = msg.optString("cwd", "~");
                String shortCwd = cwd[0];
                int slash = Math.max(shortCwd.lastIndexOf('/'), shortCwd.lastIndexOf('\\'));
                if (slash >= 0 && slash + 1 < shortCwd.length()) shortCwd = shortCwd.substring(slash + 1);
                promptTv.setText(shortCwd + " %");
                subTv.setText(rUser + "@" + rHost + " · " + remoteOs[0] + " (" + rShell + ")");
                consoleLog.append("✓ 已直连 ").append(rUser).append("@").append(rHost)
                          .append(" · ").append(remoteOs[0]).append(" (").append(rShell).append(")\n")
                          .append("当前目录: ").append(cwd[0]).append("\n");
                outTv.setText(consoleLog.toString());
                scrollToBottom.run();
            } else if ("output".equals(op)) {
                String chunk = msg.optString("data", "");
                if (!chunk.isEmpty()) {
                    consoleLog.append(chunk);
                    if (consoleLog.length() > 36000) consoleLog.delete(0, consoleLog.length() - 28000);
                    outTv.setText(consoleLog.toString());
                    scrollToBottom.run();
                }
            } else if ("exit".equals(op)) {
                cmdRunning[0] = false;
                int code = msg.optInt("code", 0);
                String newCwd = msg.optString("cwd", "");
                if (!newCwd.isEmpty()) {
                    cwd[0] = newCwd;
                    String shortCwd = newCwd;
                    int slash = Math.max(shortCwd.lastIndexOf('/'), shortCwd.lastIndexOf('\\'));
                    if (slash >= 0 && slash + 1 < shortCwd.length()) shortCwd = shortCwd.substring(slash + 1);
                    promptTv.setText((shortCwd.isEmpty() ? "/" : shortCwd) + " %");
                }
                if (code != 0) {
                    consoleLog.append("[退出码: ").append(code).append("]\n");
                    outTv.setText(consoleLog.toString());
                    scrollToBottom.run();
                }
            }
        };

        if (!ownsSession) {
            try {
                JSONObject openReq = new JSONObject();
                openReq.put("type", "yundesk_terminal");
                openReq.put("v", 1);
                openReq.put("op", "open");
                openReq.put("headless", false);
                targetSession.terminalSend(openReq.toString());
            } catch (Exception ignored) {}
        }

        ref[0] = ui.showCardDialog(this, card, true);
        activeTerminalDialog = ref[0];
        ref[0].setOnDismissListener(d -> {
            activeTerminalReceiver = null;
            if (activeTerminalDialog == ref[0]) activeTerminalDialog = null;
            if (ownsSession) closeHeadlessTerminalSession();
        });
    }
}

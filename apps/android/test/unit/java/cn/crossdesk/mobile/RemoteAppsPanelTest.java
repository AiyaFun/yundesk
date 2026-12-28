package cn.crossdesk.mobile;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.TextView;

import org.json.JSONObject;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.shadows.ShadowAlertDialog;

import java.time.Duration;
import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, qualifiers = "w400dp-h800dp-port", application = android.app.Application.class)
public class RemoteAppsPanelTest {
    private static final String LIST = "\"ok\":true,\"apps\":[{\"app_id\":\"wx\",\"name\":\"微信\",\"windows\":["
            + "{\"window_id\":\"1\",\"title\":\"聊天\",\"placed\":true,\"zoom\":true},{\"window_id\":\"2\",\"title\":\"图片\",\"minimized\":true}]},"
            + "{\"app_id\":\"term\",\"name\":\"终端\"}]";
    private final List<JSONObject> sent = new ArrayList<>();
    private RemoteApps model;
    private RemoteAppsPanel panel;
    private AlertDialog dialog;
    private Activity activity;

    @Before public void setUp() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        model = new RemoteApps((op, fields) -> {
            try { sent.add(new JSONObject(fields.toString()).put("op", op.name())); }
            catch (Exception impossible) { throw new AssertionError(impossible); }
            return sent.size();
        }, android.os.SystemClock::elapsedRealtime);
        panel = new RemoteAppsPanel(new MobileUi(activity), model);
        panel.show(activity);
        dialog = ShadowAlertDialog.getLatestAlertDialog();
        answer("list", LIST);
    }
    private void idle(int ms) { shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(ms)); }
    private int count(String op) { return (int) sent.stream().filter(m -> m.optString("op").equals(op)).count(); }
    private void answer(String op, String body) throws Exception {
        int id = sent.size();
        while (!sent.get(id - 1).getString("op").equals(op)) id--;
        model.receive(PhoneMessages.apps(new JSONObject("{\"type\":\"yundesk_apps_status\",\"op\":\"" + op
                + "\",\"request_id\":" + id + "," + body + "}")));
        idle(1);
    }
    private static View find(View view, String label) {
        if (view.getVisibility() != View.VISIBLE) return null;
        if (label.contentEquals(view.getContentDescription() == null ? "" : view.getContentDescription())) return view;
        if (view instanceof TextView text && label.contentEquals(text.getText())) return view;
        if (view instanceof ViewGroup group) for (int i = 0; i < group.getChildCount(); i++) {
            View found = find(group.getChildAt(i), label);
            if (found != null) return found;
        }
        return null;
    }
    private View shown(String label) { return find(dialog.getWindow().getDecorView(), label); }
    private void press(View view) {
        assertNotNull(view);
        while (!view.hasOnClickListeners()) view = (View) view.getParent();
        assertTrue(view.performClick());
        idle(1);
    }

    @Test public void listsWindowsAndClosesWhenOneIsPlaced() throws Exception {
        assertNotNull(shown("微信"));
        assertNotNull(shown("2 个窗口"));
        assertNotNull(shown("已最小化"));
        assertNotNull(shown("还原窗口"));
        assertTrue(((View) shown("聊天").getParent()).isSelected());
        press(shown("增大字号"));
        assertEquals(1, sent.get(sent.size() - 1).getInt("steps"));
        answer("zoom", "\"ok\":true");
        assertTrue(dialog.isShowing());
        press(shown("图片"));
        assertNotNull(shown("正在处理…"));
        assertEquals("2", sent.get(sent.size() - 1).getString("window_id"));
        answer("open", "\"ok\":true");
        assertFalse(dialog.isShowing());
        int requests = sent.size();
        idle(10000);
        assertEquals(requests, sent.size());
    }
    @Test public void unchangedRefreshKeepsTheRowsAndButtonsAreLargeEnough() throws Exception {
        View row = shown("图片");
        idle(3500);
        assertTrue(count("list") >= 2);
        answer("list", LIST);
        assertSame(row, shown("图片"));
        int least = Math.round(48 * activity.getResources().getDisplayMetrics().density);
        for (String label : new String[]{"完成", "运行中", "全部", "减小字号", "增大字号", "还原窗口", "新窗口", "退出 微信", "关闭窗口 图片"}) {
            View view = shown(label);
            assertTrue(label + " " + view.getWidth() + "x" + view.getHeight(), view.getWidth() >= least && view.getHeight() >= least);
        }
    }
    @Test public void quittingAndClosingNeedASecondTap() {
        press(shown("退出 微信"));
        assertEquals(0, count("quit"));
        AlertDialog confirm = ShadowAlertDialog.getLatestAlertDialog();
        assertNotSame(dialog, confirm);
        // 标题和确认按钮同名，按钮在后面。
        List<View> buttons = new ArrayList<>();
        confirm.getWindow().getDecorView().findViewsWithText((ArrayList<View>) buttons, "退出", View.FIND_VIEWS_WITH_TEXT);
        press(buttons.get(buttons.size() - 1));
        assertEquals(1, count("quit"));
        assertEquals("wx", sent.get(sent.size() - 1).optString("app_id"));
    }
    @Test public void searchFiltersAndAllAppsAreRequestedOnce() throws Exception {
        List<EditText> fields = new ArrayList<>();
        collect(dialog.getWindow().getDecorView(), fields);
        fields.get(0).setText("图");
        idle(1);
        assertNotNull(shown("微信"));
        assertNull(shown("终端"));
        fields.get(0).setText("");
        press(shown("全部"));
        assertEquals(1, count("installed"));
        answer("installed", "\"ok\":true,\"truncated\":true,\"apps\":[{\"app_id\":\"n\",\"name\":\"备忘录\",\"running\":false}]");
        idle(50);
        assertNotNull(shown("备忘录"));
        assertNotNull(shown("列表过长，仅显示部分结果"));
        press(shown("备忘录"));
        assertEquals("n", sent.get(sent.size() - 1).getString("app_id"));
        model.reset(); // 连接断开。
        assertFalse(dialog.isShowing());
    }
    private static void collect(View view, List<EditText> fields) {
        if (view instanceof EditText field) fields.add(field);
        if (view instanceof ViewGroup group) for (int i = 0; i < group.getChildCount(); i++) collect(group.getChildAt(i), fields);
    }
}

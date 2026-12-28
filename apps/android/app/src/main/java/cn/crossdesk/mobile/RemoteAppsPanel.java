package cn.crossdesk.mobile;

import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.drawable.GradientDrawable;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.GridView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import cn.crossdesk.mobile.PhoneMessages.App;
import cn.crossdesk.mobile.PhoneMessages.Op;
import cn.crossdesk.mobile.PhoneMessages.Window;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import static cn.crossdesk.mobile.MobileUi.*;

/** 列出 Mac 上的 App 和窗口，点一个就铺满手机屏。 */
final class RemoteAppsPanel {
    private static final int TOUCH = 48;
    private final MobileUi ui;
    private final RemoteApps model;
    private AlertDialog dialog, confirmation;
    private Context context;
    private boolean all;
    private String search = "";
    private TextView runningTab, allTab, busy, error, truncated;
    private LinearLayout tools, groups;
    private ScrollView running;
    private GridView grid;
    private List<App> shownApps = new ArrayList<>();
    // 只在内容真的变了时重建，免得每次刷新都打断按到一半的手指和读屏焦点。
    private Object shownState;
    private final Map<String, ImageView> icons = new HashMap<>();
    private final Runnable ticker = new Runnable() {
        @Override public void run() {
            if (dialog == null) return;
            model.tick();
            if (dialog != null) busy.postDelayed(this, 500);
        }
    };

    RemoteAppsPanel(MobileUi ui, RemoteApps model) { this.ui = ui; this.model = model; }

    void show(Context host) {
        context = host;
        LinearLayout card = ui.dialogCard();
        int height = context.getResources().getDisplayMetrics().heightPixels;
        LinearLayout header = ui.row(), tabs = ui.row();
        // 横屏太矮，分段和「完成」放一行，把高度留给列表。
        boolean compact = height < ui.dp(480);
        header.addView(compact ? tabs : ui.text(L10n.tr("App"), 17, true), new LinearLayout.LayoutParams(0, -2, 1));
        header.addView(button(L10n.tr("完成"), BLUE, this::dismiss));
        card.addView(header);

        runningTab = tab(L10n.tr("运行中"), false);
        allTab = tab(L10n.tr("全部"), true);
        tabs.addView(runningTab, new LinearLayout.LayoutParams(0, -2, 1));
        tabs.addView(new View(context), ui.size(8, 1));
        tabs.addView(allTab, new LinearLayout.LayoutParams(0, -2, 1));
        if (!compact) card.addView(tabs);
        ui.gap(card, 8);

        EditText field = new EditText(context);
        field.setHint(L10n.tr("搜索 App 或窗口"));
        field.setTextSize(15);
        field.setTextColor(INK);
        field.setHintTextColor(SECONDARY);
        field.setSingleLine();
        field.setInputType(android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        field.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH);
        field.setMinHeight(ui.dp(TOUCH));
        field.setPadding(ui.dp(14), 0, ui.dp(14), 0);
        GradientDrawable box = ui.background(SURFACE_SUBTLE, 14);
        box.setStroke(Math.max(1, ui.dp(.75f)), LINE);
        field.setBackground(box);
        field.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence text, int start, int count, int after) { }
            @Override public void onTextChanged(CharSequence text, int start, int before, int count) { }
            @Override public void afterTextChanged(Editable text) {
                search = text.toString().trim().toLowerCase(Locale.ROOT);
                render();
            }
        });
        card.addView(field, new LinearLayout.LayoutParams(-1, -2));

        busy = notice(L10n.tr("正在处理…"), SECONDARY);
        error = notice("", RED);
        truncated = notice(L10n.tr("列表过长，仅显示部分结果"), SECONDARY);
        tools = ui.row();
        card.addView(busy);
        card.addView(error);
        card.addView(tools);
        card.addView(truncated);
        ui.gap(card, 8);

        FrameLayout lists = new FrameLayout(context);
        running = new ScrollView(context);
        groups = ui.column();
        running.addView(groups);
        lists.addView(running, new FrameLayout.LayoutParams(-1, -1));
        grid = new GridView(context);
        grid.setNumColumns(GridView.AUTO_FIT);
        grid.setColumnWidth(ui.dp(88));
        grid.setStretchMode(GridView.STRETCH_COLUMN_WIDTH);
        grid.setVerticalSpacing(ui.dp(12));
        grid.setAdapter(adapter);
        lists.addView(grid, new FrameLayout.LayoutParams(-1, -1));
        // 高度固定，刷新时面板不会跳；键盘弹出或横屏放不下时由权重收缩。
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(-1, Math.min(ui.dp(440), height / 2), 1);
        card.addView(lists, size);

        dialog = ui.showCardDialog(context, card, true);
        // 打开时不要自动弹出键盘。
        dialog.getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                | android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_HIDDEN);
        AlertDialog own = dialog;
        dialog.setOnDismissListener(ignored -> { if (dialog == own) dismiss(); });
        model.changed = this::render;
        model.start();
        if (dialog != null) busy.postDelayed(ticker, 500);
    }

    void dismiss() {
        AlertDialog closing = dialog;
        if (closing == null) return;
        dialog = null;
        busy.removeCallbacks(ticker);
        model.changed = () -> {};
        model.stop();
        if (confirmation != null) confirmation.dismiss();
        confirmation = null;
        closing.dismiss();
    }

    private void render() {
        if (dialog == null) return;
        if (!model.active() || model.finished()) { dismiss(); return; }
        select(runningTab, !all);
        select(allTab, all);
        busy.setVisibility(model.busy() ? View.VISIBLE : View.GONE);
        if (!model.error().contentEquals(error.getText())) error.setText(model.error());
        error.setVisibility(model.error().isEmpty() ? View.GONE : View.VISIBLE);
        truncated.setVisibility(model.truncated(all ? Op.installed : Op.list) ? View.VISIBLE : View.GONE);
        running.setVisibility(all ? View.GONE : View.VISIBLE);
        grid.setVisibility(all ? View.VISIBLE : View.GONE);

        List<App> apps = new ArrayList<>();
        List<Boolean> force = new ArrayList<>();
        for (App app : all ? model.installed() : model.running()) {
            boolean match = matches(app.name());
            for (Window window : app.windows()) match |= matches(window.title());
            if (!match) continue;
            apps.add(app);
            force.add(model.forceable(app.id()));
        }
        Window placed = placedWindow();
        Object state = java.util.Arrays.asList(all, model.busy(), apps, force, placed);
        if (!state.equals(shownState)) {
            shownState = state;
            shownApps = apps;
            icons.clear();
            showTools(placed);
            groups.removeAllViews();
            if (all) adapter.notifyDataSetChanged();
            else for (App app : apps) group(app);
        }
        for (Map.Entry<String, ImageView> entry : icons.entrySet()) showIcon(entry.getValue(), entry.getKey());
    }
    private boolean matches(String text) { return search.isEmpty() || text.toLowerCase(Locale.ROOT).contains(search); }
    private Window placedWindow() {
        for (App app : model.running()) for (Window window : app.windows()) if (window.placed()) return window;
        return null;
    }

    private void showTools(Window placed) {
        tools.removeAllViews();
        if (placed == null) return;
        if (placed.zoom()) {
            TextView smaller = button("A−", BLUE, () -> model.zoom(-1)), larger = button("A+", BLUE, () -> model.zoom(1));
            smaller.setContentDescription(L10n.tr("减小字号"));
            larger.setContentDescription(L10n.tr("增大字号"));
            tools.addView(smaller);
            tools.addView(larger);
        }
        tools.addView(button(L10n.tr("还原窗口"), BLUE, model::restore));
    }

    private void group(App app) {
        LinearLayout box = ui.column();
        box.setPadding(ui.dp(12), ui.dp(4), ui.dp(4), ui.dp(4));
        GradientDrawable background = ui.background(SURFACE_CARD_ALT, 14);
        background.setStroke(Math.max(1, ui.dp(.75f)), LINE);
        box.setBackground(background);

        LinearLayout head = pressable(() -> model.open(app.id(), null));
        head.addView(icon(app), ui.size(36, 36));
        TextView name = ui.text(app.label(), 15, true);
        name.setPadding(ui.dp(10), ui.dp(6), ui.dp(8), ui.dp(6));
        head.addView(name, new LinearLayout.LayoutParams(0, -2, 1));
        TextView count = ui.text(L10n.format("{0} 个窗口", app.windows().size()), 12, false);
        count.setTextColor(SECONDARY);
        count.setPadding(0, 0, ui.dp(8), 0);
        head.addView(count);
        box.addView(head);

        LinearLayout actions = ui.row();
        actions.addView(button(L10n.tr("新窗口"), BLUE, () -> model.newWindow(app.id())));
        actions.addView(quit(app, false));
        box.addView(actions);
        // 单独一行：大字号或长译文下三个按钮并排会挤出屏幕。
        if (model.forceable(app.id())) box.addView(quit(app, true), new LinearLayout.LayoutParams(-2, -2));
        for (Window window : app.windows()) {
            ui.divider(box);
            box.addView(window(app, window));
        }
        groups.addView(box, new LinearLayout.LayoutParams(-1, -2));
        ui.gap(groups, 10);
    }
    private View window(App app, Window window) {
        String title = window.title().isEmpty() ? app.label() : window.title();
        LinearLayout row = ui.row();
        LinearLayout open = pressable(() -> model.open(app.id(), window.id()));
        open.setSelected(window.placed());
        if (window.placed()) open.addView(ui.icon("check", BLUE), ui.size(18, 18));
        TextView label = ui.text(title, 14, window.placed());
        label.setPadding(window.placed() ? ui.dp(8) : 0, ui.dp(6), ui.dp(8), ui.dp(6));
        open.addView(label, new LinearLayout.LayoutParams(0, -2, 1));
        if (window.minimized()) {
            TextView minimized = ui.text(L10n.tr("已最小化"), 12, false);
            minimized.setTextColor(SECONDARY);
            open.addView(minimized);
        }
        row.addView(open, new LinearLayout.LayoutParams(0, -2, 1));
        String close = L10n.tr("关闭窗口");
        FrameLayout remove = new FrameLayout(context);
        remove.addView(ui.icon("close", SECONDARY), new FrameLayout.LayoutParams(ui.dp(18), ui.dp(18), Gravity.CENTER));
        remove.setContentDescription(close + " " + title);
        remove.setFocusable(true);
        remove.setOnClickListener(view -> confirm(close, title, () -> model.closeWindow(app.id(), window.id())));
        enable(remove);
        row.addView(remove, ui.size(TOUCH, TOUCH));
        return row;
    }
    private TextView quit(App app, boolean force) {
        String label = L10n.tr(force ? "强制退出" : "退出");
        TextView view = button(label, RED, () -> confirm(label, app.label(), () -> model.quit(app.id(), force)));
        view.setContentDescription(label + " " + app.label());
        return view;
    }
    private void confirm(String action, String target, Runnable run) {
        confirmation = ui.showConfirmCard(context, "close", true, action, target, null, null,
                L10n.tr("取消"), null, action, run);
    }

    private final BaseAdapter adapter = new BaseAdapter() {
        @Override public int getCount() { return all ? shownApps.size() : 0; }
        @Override public Object getItem(int position) { return shownApps.get(position); }
        @Override public long getItemId(int position) { return position; }
        @Override public View getView(int position, View old, ViewGroup parent) {
            App app = shownApps.get(position);
            LinearLayout cell = pressable(() -> model.open(app.id(), null));
            cell.setOrientation(LinearLayout.VERTICAL);
            cell.setGravity(Gravity.CENTER);
            cell.addView(icon(app), ui.size(44, 44));
            TextView name = ui.text(app.label(), 12, false);
            name.setGravity(Gravity.CENTER);
            name.setMaxLines(2);
            name.setEllipsize(android.text.TextUtils.TruncateAt.END);
            name.setPadding(ui.dp(2), ui.dp(5), ui.dp(2), 0);
            cell.addView(name, new LinearLayout.LayoutParams(-1, -2));
            return cell;
        }
    };

    private ImageView icon(App app) {
        ImageView view = new ImageView(context);
        view.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        showIcon(view, app.id());
        icons.put(app.id(), view);
        if (model.icon(app.id()) == null) model.wantIcon(app.id());
        return view;
    }
    private void showIcon(ImageView view, String app) {
        Bitmap image = model.icon(app);
        if (image == view.getTag() && image != null) return;
        view.setTag(image);
        if (image == null) view.setBackground(ui.background(LINE, 10));
        else { view.setBackground(null); view.setImageBitmap(image); }
    }
    private TextView tab(String title, boolean value) {
        TextView view = ui.secondaryButton(title, INK, () -> {
            if (all == value) return;
            all = value;
            if (all) model.load(Op.installed);
            render();
        });
        view.setMinHeight(ui.dp(TOUCH));
        return view;
    }
    private void select(TextView view, boolean selected) {
        if (view.isSelected() == selected && view.getTag() != null) return;
        view.setTag(selected);
        view.setSelected(selected);
        view.setTextColor(selected ? BLUE : SECONDARY);
        GradientDrawable background = ui.background(selected ? BLUE_SOFT : SURFACE_SUBTLE, 14);
        background.setStroke(Math.max(1, ui.dp(.75f)), selected ? BLUE_BORDER : LINE);
        view.setBackground(background);
    }
    private TextView notice(String text, int color) {
        TextView view = ui.text(text, 13, false);
        view.setTextColor(color);
        view.setPadding(0, ui.dp(8), 0, 0);
        view.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        view.setVisibility(View.GONE);
        return view;
    }
    private TextView button(String title, int color, Runnable click) {
        TextView view = ui.action(title, color, click);
        view.setTextSize(14);
        view.setMinWidth(ui.dp(TOUCH));
        view.setMinHeight(ui.dp(TOUCH));
        view.setPadding(ui.dp(10), 0, ui.dp(10), 0);
        enable(view);
        return view;
    }
    private LinearLayout pressable(Runnable click) {
        LinearLayout row = ui.row();
        row.setMinimumHeight(ui.dp(TOUCH));
        row.setFocusable(true);
        row.setOnClickListener(view -> click.run());
        enable(row);
        return row;
    }
    /** 上一个操作没完成时不接受新的，和模型里的判断一致。 */
    private void enable(View view) {
        if (!model.busy()) return;
        view.setEnabled(false);
        view.setAlpha(.45f);
    }
}

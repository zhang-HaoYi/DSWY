// ============================================================================
// @file views.cpp
// @brief 灵枢 · 视图层实现
// ----------------------------------------------------------------------------
// 布局参数对齐设计稿（code.html）：导航 52px、侧栏 260px、工作区 360px。
// 交互反应：按钮 hover/按下配色、Tab 切换、树展开折叠、输入聚焦、发送反馈。
// ============================================================================

#include "views.h"
#include "theme.h"

#include "UI/Window/control/model/panel.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/scroll_list.h"
#include "UI/Window/control/model/tree_view.h"
#include "UI/Window/control/text_input.h"

#include <algorithm>

namespace ling_shu {

using ui::color;
using ui::control::button;
using ui::control::label;
using ui::control::list_item;
using ui::control::panel;
using ui::control::scroll_list;
using ui::control::text_input;
using ui::control::text_input_style;
using ui::control::tree_view;
using ui::control::tree_node;

namespace {

// ---- 布局常量（对齐设计稿 --nav-h / --sidebar-w）----
constexpr int kTitlebarH = 32;  // 自绘标题栏高（与 app.cpp 保持一致）
constexpr int kNavH      = 52;   // 顶部导航高度
constexpr int kSidebarW  = 260;  // 会话/任务侧栏宽
constexpr int kWsW       = 360;  // 任务工作区面板宽
constexpr int kInputH    = 118;  // 输入区总高
constexpr int kContentTop = kTitlebarH + kNavH; // 视图内容区起始 y

// ---- 常用配色 ----
inline color c(std::uint32_t hex) { return color::from_hex(hex); }

// 统一按钮样式：文字按钮（米色底融入面板）→ hover 米灰 → 按下更深
// 注意：不可用 color::transparent() —— 库会将其回退为主题强调色（棕黄），
// 导致按钮空闲时呈现高对比"黄色高亮"。
void style_text_button(button* b, int font_size = 13) {
    b->set_font_size(font_size);
    b->set_normal_bg(c(theme::surface));
    b->set_hover_bg(c(theme::bg_alt));
    b->set_press_bg(c(theme::border_light));
    b->set_text_color(c(theme::text_2));
}

// 实心强调按钮（发送）
void style_accent_button(button* b) {
    b->set_normal_bg(c(theme::accent));
    b->set_hover_bg(c(theme::accent_hover));
    b->set_press_bg(c(theme::accent_hover));
    b->set_text_color(c(0xFFFFFF));
    b->set_font_size(14);
}

// Tab 按钮（导航 / 工作区共用）：active 强调底色，inactive 融入面板
void sync_tab_style(button* b, bool active) {
    if (active) {
        b->set_normal_bg(c(theme::accent_bg));
        b->set_hover_bg(c(theme::accent_bg));
        b->set_press_bg(c(theme::accent_bg));
        b->set_text_color(c(theme::accent));
    } else {
        b->set_normal_bg(c(theme::surface));
        b->set_hover_bg(c(theme::bg_alt));
        b->set_press_bg(c(theme::border_light));
        b->set_text_color(c(theme::text_2));
    }
}

// 输入框米色样式
text_input_style ling_shu_input_style() {
    text_input_style s;
    s.bg_color           = c(theme::surface_2);
    s.text_color         = c(theme::text);
    s.placeholder_color  = c(theme::text_3);
    s.border_color       = c(theme::border_c);
    s.focus_border_color = c(theme::accent_light);
    s.selection_color    = color(0xBF, 0x8B, 0x5E, 0x28);
    s.cursor_color       = c(theme::accent);
    s.border_radius      = 10;
    s.font_size          = 14;
    s.padding_x          = 12;
    s.padding_y          = 8;
    return s;
}

// 空态提示 label
label* make_empty_label(ui::scene& sc, const std::string& text, int font_size = 14) {
    auto* l = sc.add_control_model<label>();
    l->set_text(text);
    l->set_font_size(font_size);
    l->set_color(c(theme::text_4));
    return l;
}

} // namespace

// ============================================================================
// view_host
// ============================================================================

void view_host::set_visible(bool visible) {
    for (auto* ctrl : controls) ctrl->set_visible(visible);
}

// ============================================================================
// chat_area（对话 / 任务 / Claw 共用聊天区）
// ============================================================================

void chat_area::build(ui::scene& sc,
                      const std::vector<std::string>& toolbar_texts,
                      const std::string& placeholder,
                      const std::string& model_name,
                      std::function<bool(const std::string&)> send_handler) {
    scene_ref = &sc;
    // 消息区背景（surface 白，与页面米色区分）
    auto* bg_p = sc.add_control_model<panel>();
    bg_p->set_background_color(c(theme::surface));
    msg_bg = bg_p;

    empty_label = make_empty_label(sc, "暂无消息，输入内容开始对话");

    // 工具栏按钮
    for (const auto& text : toolbar_texts) {
        auto* tb = sc.add_control_model<button>();
        tb->set_text(text);
        style_text_button(tb, 12);
        toolbar_btns.push_back(tb);
    }

    // 输入区背景
    auto* in_bg = sc.add_control_model<panel>();
    in_bg->set_background_color(c(theme::surface));
    input_bg = in_bg;

    // 输入框
    auto* ti = sc.add_control_model<text_input>();
    ti->set_style(ling_shu_input_style());
    ti->set_placeholder(placeholder);
    input = ti;

    // 模型选择器（点击仅切换文案高亮，模型列表等待接入点提供）
    auto* mb = sc.add_control_model<button>();
    mb->set_text("· " + model_name);
    mb->set_font_size(12);
    mb->set_normal_bg(c(theme::surface_2));
    mb->set_hover_bg(c(theme::accent_bg));
    mb->set_press_bg(c(theme::accent_bg));
    mb->set_border_color(c(theme::border_c));
    mb->set_border_width(1);
    mb->set_text_color(c(theme::text_2));
    model_btn = mb;

    // 发送按钮
    auto* sb = sc.add_control_model<button>();
    sb->set_text("发送");
    style_accent_button(sb);
    send_btn = sb;

    // 【AI 接入点】提示条：stub 未接入推理服务时展示
    auto* nl = sc.add_control_model<label>();
    nl->set_text("【AI 接入点】消息已提交至 stub 接口，等待接入推理服务");
    nl->set_font_size(12);
    nl->set_color(c(theme::accent_hover));
    nl->set_visible(false);
    notice_label = nl;

    // 发送 → 回显用户气泡 → 调服务接口（stub 返回 false 则显示接入点提示）
    on_send = std::move(send_handler);
    sb->on_click([this] {
        const std::string text = input->get_text();
        if (text.empty()) return;
        chat_message_info echo;
        echo.from_user  = true;
        echo.sender     = "你";
        echo.content    = text;
        echo.time_label = "刚刚";
        append_message(echo);
        input->set_text("");
        if (!on_send || !on_send(text)) {
            notice_label->set_visible(true);   // stub 未接入 → 提示
        } else {
            notice_label->set_visible(false);
        }
    });
    // 重新输入时隐藏提示条
    ti->set_on_change([this](const std::string&) {
        if (notice_label) notice_label->set_visible(false);
    });
}

void chat_area::append_message(const chat_message_info& msg) {
    // 气泡控件由外部（build 时保存的 scene 引用不可得）——改由 app 层注入？
    // 简化：气泡控件在 relayout 可见区域内由调用方创建。
    // 这里只登记数据；控件创建委托给 ui_scene_getter（见下）。
    // 为保持 views 自洽，bubble 控件创建需要 scene —— build 时已捕获。
    if (!scene_ref) return;
    auto& sc = *scene_ref;

    bubble b;
    b.from_user = msg.from_user;

    // 气泡底板
    auto* pm = new ui::control::model();
    pm->load(ui::control_type::panel);
    auto* p = pm->get<panel>();
    p->set_border_radius(14);
    if (msg.from_user) {
        p->set_background_color(c(theme::accent));
    } else {
        p->set_background_color(c(theme::surface_2));
        p->set_border_color(c(theme::border_light));
        p->set_border_width(1);
    }
    sc.add_control_model_ptr(std::unique_ptr<ui::control::model>(pm));
    b.panel_m = pm;

    // 发送者名
    auto* sm = new ui::control::model();
    sm->load(ui::control_type::label);
    auto* s_label = sm->get<label>();
    s_label->set_text(msg.sender);
    s_label->set_font_size(12);
    s_label->set_color(c(msg.from_user ? 0xFFFFFF : theme::text_3));
    sc.add_control_model_ptr(std::unique_ptr<ui::control::model>(sm));
    b.sender_m = sm;

    // 正文
    auto* bm = new ui::control::model();
    bm->load(ui::control_type::label);
    auto* b_label = bm->get<label>();
    b_label->set_text(msg.content);
    b_label->set_font_size(14);
    b_label->set_color(c(msg.from_user ? 0xFFFFFF : theme::text));
    sc.add_control_model_ptr(std::unique_ptr<ui::control::model>(bm));
    b.body_m = bm;

    // 时间
    auto* tm2 = new ui::control::model();
    tm2->load(ui::control_type::label);
    auto* t_label = tm2->get<label>();
    t_label->set_text(msg.time_label);
    t_label->set_font_size(11);
    t_label->set_color(msg.from_user ? color(0xFF, 0xFF, 0xFF, 0xB0)
                                     : c(theme::text_4));
    sc.add_control_model_ptr(std::unique_ptr<ui::control::model>(tm2));
    b.time_m = tm2;

    bubbles.push_back(b);
    empty_label->set_visible(false);
    layout_bubbles();
    trim_bubbles(sc);
}

void chat_area::layout_bubbles() {
    // 简化流式布局：单列，固定条高；气泡最宽 780（对齐设计稿 max-width）
    constexpr int kBubbleMaxW = 780;
    constexpr int kRowH = 74;      // 单条占高（名 18 + 正文 22 + 时间 16 + 间距 18）
    int x0 = area_x, y0 = area_y;
    int w = area_w, h = area_h;
    float cursor = static_cast<float>(y0) + 16.f;
    for (auto& b : bubbles) {
        auto* p = b.panel_m->get<panel>();
        auto* sender = b.sender_m->get<label>();
        auto* body = b.body_m->get<label>();
        auto* time = b.time_m->get<label>();
        if (!p || !sender || !body || !time) continue;

        int bw = std::min(kBubbleMaxW, w - 120);
        if (b.from_user) {
            // 用户消息靠右
            int bx = x0 + w - 44 - bw;
            p->set_bounds(ui::rect(bx, static_cast<int>(cursor), bw, 58));
            sender->set_bounds(ui::rect(bx + 12, static_cast<int>(cursor) + 6, bw - 24, 16));
            body->set_bounds(ui::rect(bx + 12, static_cast<int>(cursor) + 24, bw - 24, 20));
            time->set_bounds(ui::rect(bx + 12, static_cast<int>(cursor) + 44, bw - 24, 12));
        } else {
            // 助手消息靠左
            p->set_bounds(ui::rect(x0 + 44, static_cast<int>(cursor), bw, 58));
            sender->set_bounds(ui::rect(x0 + 56, static_cast<int>(cursor) + 6, bw - 24, 16));
            body->set_bounds(ui::rect(x0 + 56, static_cast<int>(cursor) + 24, bw - 24, 20));
            time->set_bounds(ui::rect(x0 + 56, static_cast<int>(cursor) + 44, bw - 24, 12));
        }
        cursor += kRowH;
    }
    // 空态提示居中
    if (empty_label) {
        int lw = 320, lh = 22;
        empty_label->set_bounds(ui::rect(x0 + (w - lw) / 2, y0 + (h - lh) / 2, lw, lh));
    }
}

void chat_area::trim_bubbles(ui::scene& sc) {
    // 只保留最近 12 条，避免溢出消息区（滚动接入待后续里程碑）
    constexpr size_t kMaxBubbles = 12;
    while (bubbles.size() > kMaxBubbles) {
        auto& b = bubbles.front();
        auto drop = [&](ui::control::model* m) {
            if (m) sc.remove_control(m);
        };
        drop(b.panel_m);
        drop(b.sender_m);
        drop(b.body_m);
        drop(b.time_m);
        bubbles.erase(bubbles.begin());
    }
    layout_bubbles();
}

void chat_area::relayout(int x, int y, int w, int h) {
    area_x = x; area_y = y; area_w = w; area_h = h;
    if (msg_bg) msg_bg->set_bounds(ui::rect(x, y, w, h));

    // 工具栏行：y + h - kInputH 起
    int input_top = y + h - kInputH;
    int tb_x = x + 24;
    for (auto* tb : toolbar_btns) {
        tb->set_bounds(ui::rect(tb_x, input_top + 10, 64, 26));
        tb_x += 68;
    }

    // 输入区背景：工具栏行下
    if (input_bg) input_bg->set_bounds(ui::rect(x, input_top + 38, w, kInputH - 38));

    // 输入行：输入框自适应，模型选择器 + 发送固定宽
    int row_y = input_top + 52;
    int model_w = 110, send_w = 72, gap = 10;
    int in_w = w - 24 * 2 - model_w - send_w - gap * 2;
    if (input)   input->set_bounds(ui::rect(x + 24, row_y, in_w, 42));
    if (model_btn) model_btn->set_bounds(ui::rect(x + 24 + in_w + gap, row_y + 5, model_w, 32));
    if (send_btn)  send_btn->set_bounds(ui::rect(x + 24 + in_w + gap + model_w + gap, row_y + 5, send_w, 32));
    // 【AI 接入点】提示条：置于消息区顶部（避免贴底被窗口边缘裁剪）
    if (notice_label) notice_label->set_bounds(ui::rect(x + 24, y + 8, w - 48, 18));

    layout_bubbles();
}

// ============================================================================
// 对话视图
// ============================================================================

view_host build_chat_view(ui::scene& sc, const services& svc, chat_area& area) {
    view_host host;

    // ---- 左侧栏：搜索框 + 新建对话 + 会话列表（空占位）----
    auto* search = sc.add_control_model<text_input>();
    auto st = ling_shu_input_style();
    st.bg_color = c(theme::surface_2);
    search->set_style(st);
    search->set_placeholder("搜索对话…");

    auto* new_btn = sc.add_control_model<button>();
    new_btn->set_text("＋ 新建对话");
    style_text_button(new_btn, 13);
    new_btn->set_hover_bg(c(theme::accent_bg));
    new_btn->set_text_color(c(theme::accent_hover));
    // 【AI 接入点】新建会话走 stub，成功后刷新列表（当前为空）
    new_btn->on_click([&svc, search] {
        auto s = svc.chat->create_session();
        (void)s; // 列表刷新待会话持久化接入；当前列表保持空态
    });

    auto* list = sc.add_control_model<scroll_list>();
    list->set_item_height(56);
    // 数据来自服务接口（stub 空 → 空列表占位）
    for (const auto& s : svc.chat->list_sessions()) {
        list_item it;
        it.text = s.title;
        it.subtitle = s.subtitle;
        it.text_color = c(theme::text);
        list->add_item(it);
    }
    list->set_on_select([](int) { /* 会话切换：待会话数据接入 */ });

    // ---- 右侧聊天区 ----
    area.build(sc,
               {"附件", "代码", "搜索"},
               "输入消息…",
               svc.chat->default_model(),
               [&svc](const std::string& content) {
                   // 【AI 接入点】send_message；stub 返回 nullopt → false
                   return svc.chat->send_message(0, content).has_value();
               });

    // 收集控件（notice_label 不入列：其显隐由发送逻辑独占控制，
    // 若入列会被 switch_view 的批量 set_visible(true) 误重开）
    host.controls = {search, new_btn, list, area.msg_bg, area.empty_label,
                     area.input_bg, area.input, area.model_btn, area.send_btn};
    for (auto* tb : area.toolbar_btns) host.controls.push_back(tb);

    // 布局：侧栏 260 + 聊天区自适应（y 从导航下开始，由 app 传入 offset）
    const int top = kContentTop;
    host.relayout = [&sc_host = host, search, new_btn, list, &area](int w, int h) {
        int ch = h - top;
        search->set_bounds(ui::rect(10, top + 12, kSidebarW - 20, 34));
        new_btn->set_bounds(ui::rect(10, top + 54, kSidebarW - 20, 32));
        list->set_bounds(ui::rect(8, top + 96, kSidebarW - 16, ch - 106));
        area.relayout(kSidebarW, top, w - kSidebarW, ch);
        (void)sc_host;
    };
    return host;
}

// ============================================================================
// 任务视图
// ============================================================================

void switch_ws_tab(task_view_extras& extras, int index) {
    // Tab 高亮 + 页面显隐
    for (int i = 0; i < static_cast<int>(extras.ws_tabs.size()); ++i) {
        sync_tab_style(extras.ws_tabs[i], i == index);
    }
    for (auto* c : extras.page_changes) c->set_visible(index == 0);
    for (auto* c : extras.page_context) c->set_visible(index == 1);
    for (auto* c : extras.page_tasks)   c->set_visible(index == 2);
}

view_host build_task_view(ui::scene& sc, const services& svc, chat_area& area,
                          task_view_extras& ex) {
    view_host host;
    auto& task = *svc.task; // 非.const：服务接口未提供 const 限定

    // ---- 左侧任务树（空占位；内建搜索）----
    auto* tree = sc.add_control_model<tree_view>();
    tree->set_show_search(true);
    tree->set_search_placeholder("搜索任务…");
    tree->set_item_height(30);
    // 数据来自服务接口（stub 空 → 空树占位）
    for (const auto& n : task.list_task_tree()) {
        tree_node node;
        node.text = n.text;
        node.id = n.id;
        node.parent_id = n.parent_id;
        node.expanded = !n.is_task; // 文件夹默认展开
        tree->add_node(node);
    }
    tree->set_on_node_select([](int) { /* 任务切换：待任务数据接入 */ });
    tree->set_on_node_toggle([](int, bool) { /* 展开/折叠：控件内部已处理 */ });

    // ---- 中间任务聊天区 ----
    area.build(sc,
               {"附件", "代码"},
               "描述任务需求…",
               svc.chat->default_model(),
               [&svc](const std::string& content) {
                   // 【AI 接入点】任务消息提交；stub 返回 nullopt → false
                   return svc.task->send_message(0, content).has_value();
               });

    // ---- 右侧工作区面板 ----
    auto* ws = sc.add_control_model<panel>();
    ws->set_background_color(c(theme::surface));
    ex.ws_panel = ws;

    const char* tab_names[3] = {"变更", "上下文", "任务"};
    for (int i = 0; i < 3; ++i) {
        auto* tb = sc.add_control_model<button>();
        tb->set_text(tab_names[i]);
        tb->set_font_size(12);
        sync_tab_style(tb, i == 0);
        tb->on_click([&ex, i] { switch_ws_tab(ex, i); });
        ex.ws_tabs.push_back(tb);
    }

    // 页 1：变更（空列表 + 空态）
    auto* change_list = sc.add_control_model<scroll_list>();
    change_list->set_item_height(40);
    for (const auto& f : task.list_file_changes(0)) {
        list_item it;
        it.text = std::string("[") + f.type + "] " + f.file;
        it.subtitle = f.time_label;
        it.text_color = c(theme::text);
        change_list->add_item(it);
    }
    ex.empty_changes = make_empty_label(sc, "暂无文件变更");
    ex.empty_changes->set_font_size(13);
    ex.page_changes = {change_list, ex.empty_changes};

    // 页 2：上下文（用量 + 已加载/已引用，stub 空 → 空态）
    auto* ctx_title = sc.add_control_model<label>();
    ctx_title->set_text("Token 用量");
    ctx_title->set_font_size(13);
    ctx_title->set_color(c(theme::text_2));
    ex.stat_labels.push_back(ctx_title);
    for (const auto& s : task.context_stats(0)) {
        auto* l = sc.add_control_model<label>();
        l->set_text(s.label + "  " + s.value);
        l->set_font_size(12);
        l->set_color(c(theme::text_3));
        ex.stat_labels.push_back(l);
    }
    auto* ctx_empty = make_empty_label(sc, "暂无上下文统计", 13);
    ex.stat_labels.push_back(ctx_empty);
    auto* loaded = sc.add_control_model<label>();
    loaded->set_text("已加载上下文：无");
    loaded->set_font_size(12);
    loaded->set_color(c(theme::text_3));
    auto* referenced = sc.add_control_model<label>();
    referenced->set_text("已引用：无");
    referenced->set_font_size(12);
    referenced->set_color(c(theme::text_3));
    (void)task.loaded_context_files(0);
    (void)task.referenced_files(0);
    ex.page_context = {ctx_title, ctx_empty, loaded, referenced};

    // 页 3：任务清单（空列表 + 空态）
    auto* check_list = sc.add_control_model<scroll_list>();
    check_list->set_item_height(48);
    for (const auto& t : task.list_checklist(0)) {
        list_item it;
        it.text = (t.done ? "✓ " : "○ ") + t.title;
        it.subtitle = t.desc + (t.priority.empty() ? "" : " · " + t.priority);
        it.text_color = c(theme::text);
        check_list->add_item(it);
    }
    ex.empty_tasks = make_empty_label(sc, "暂无任务清单", 13);
    ex.page_tasks = {check_list, ex.empty_tasks};

    // 收集控件
    host.controls = {tree, area.msg_bg, area.empty_label, area.input_bg,
                     area.input, area.model_btn, area.send_btn,
                     ws};
    for (auto* tb : area.toolbar_btns) host.controls.push_back(tb);
    for (auto* tb : ex.ws_tabs) host.controls.push_back(tb);
    for (auto* c : ex.page_changes) host.controls.push_back(c);
    for (auto* c : ex.page_context) host.controls.push_back(c);
    for (auto* c : ex.page_tasks) host.controls.push_back(c);

    // 布局
    const int top = kContentTop;
    host.relayout = [tree, &area, &ex, ws](int w, int h) {
        int ch = h - top;
        int mid_x = kSidebarW;
        int mid_w = w - kSidebarW - kWsW;
        tree->set_bounds(ui::rect(8, top + 8, kSidebarW - 16, ch - 16));
        area.relayout(mid_x, top, mid_w, ch);
        ws->set_bounds(ui::rect(w - kWsW, top, kWsW, ch));
        // 工作区 Tab 行
        int tb_x = w - kWsW + 12;
        for (auto* tb : ex.ws_tabs) {
            tb->set_bounds(ui::rect(tb_x, top + 10, 64, 28));
            tb_x += 68;
        }
        int content_y = top + 48;
        int content_h = ch - 58;
        int cw = kWsW - 24;
        int cx = w - kWsW + 12;
        // 页 1 变更
        if (!ex.page_changes.empty()) {
            ex.page_changes[0]->set_bounds(ui::rect(cx, content_y, cw, content_h));
            ex.empty_changes->set_bounds(
                ui::rect(cx, content_y + content_h / 2 - 10, cw, 20));
        }
        // 页 2 上下文（stat_labels 之后接 已加载/已引用 两行，
        // 二者必须在此定位——否则 bounds 保持默认值，显示在窗口左上角与标题栏重叠）
        int ly = content_y + 6;
        for (auto* l : ex.stat_labels) {
            l->set_bounds(ui::rect(cx, ly, cw, 20));
            ly += 26;
        }
        if (!ex.page_context.empty()) {
            for (size_t i = 2; i < ex.page_context.size(); ++i) {
                ex.page_context[i]->set_bounds(ui::rect(cx, ly, cw, 20));
                ly += 24;
            }
        }
        // 页 3 任务清单
        if (!ex.page_tasks.empty()) {
            ex.page_tasks[0]->set_bounds(ui::rect(cx, content_y, cw, content_h));
            ex.empty_tasks->set_bounds(
                ui::rect(cx, content_y + content_h / 2 - 10, cw, 20));
        }
    };
    return host;
}

// ============================================================================
// Claw 视图
// ============================================================================

view_host build_claw_view(ui::scene& sc, const services& svc, chat_area& area) {
    view_host host;

    // 顶部状态栏：徽标 + 状态点
    auto* badge = sc.add_control_model<panel>();
    badge->set_background_color(c(theme::surface));

    auto* badge_text = sc.add_control_model<label>();
    badge_text->set_text("Claw Agent");
    badge_text->set_font_size(14);
    badge_text->set_color(c(theme::text));

    auto* status = sc.add_control_model<label>();
    status->set_text("· " + svc.claw->status_text());
    status->set_font_size(13);
    status->set_color(c(theme::ok_green));

    // 全宽聊天区
    area.build(sc,
               {"附件", "终端", "工作区"},
               "描述需要 Claw 执行的任务…",
               svc.chat->default_model(),
               [&svc](const std::string& content) {
                   // 【AI 接入点】Claw 自主任务提交；stub 返回 nullopt → false
                   return svc.claw->submit(content).has_value();
               });

    host.controls = {badge, badge_text, status, area.msg_bg, area.empty_label,
                     area.input_bg, area.input, area.model_btn, area.send_btn};
    for (auto* tb : area.toolbar_btns) host.controls.push_back(tb);

    const int top = kContentTop;
    host.relayout = [badge, badge_text, status, &area](int w, int h) {
        int ch = h - top;
        badge->set_bounds(ui::rect(0, top, w, 40));
        badge_text->set_bounds(ui::rect(20, top + 10, 200, 20));
        status->set_bounds(ui::rect(w - 240, top + 11, 220, 18));
        area.relayout(0, top + 40, w, ch - 40);
    };
    return host;
}

// ============================================================================
// 技能视图
// ============================================================================

view_host build_skills_view(ui::scene& sc, const services& svc) {
    view_host host;
    const auto cats = svc.skill->categories();

    // 标题区
    auto* title = sc.add_control_model<label>();
    title->set_text("技能市场");
    title->set_font_size(24);
    title->set_color(c(theme::text));

    auto* subtitle = sc.add_control_model<label>();
    subtitle->set_text("浏览和管理可用的技能，扩展灵枢的能力边界");
    subtitle->set_font_size(13);
    subtitle->set_color(c(theme::text_3));

    // 筛选行（点击切换高亮；卡片过滤待数据接入）
    std::vector<button*> filter_btns;
    for (size_t i = 0; i < cats.size(); ++i) {
        auto* fb = sc.add_control_model<button>();
        fb->set_text(cats[i]);
        fb->set_font_size(12);
        sync_tab_style(fb, i == 0);
        fb->on_click([fb, &sc_btns = filter_btns] {
            for (auto* b : sc_btns) sync_tab_style(b, b == fb);
        });
        filter_btns.push_back(fb);
        host.controls.push_back(fb);
    }

    // 卡片网格（数据驱动；stub 空 → 空态）
    auto* empty = make_empty_label(sc, "暂无技能 —— 技能仓库待接入【AI 接入点】");
    host.controls.push_back(empty);

    host.controls.push_back(title);
    host.controls.push_back(subtitle);

    const int top = kContentTop;
    host.relayout = [title, subtitle, filter_btns, empty](int w, int h) {
        int cw = std::min(880, w - 80);
        int x0 = (w - cw) / 2;
        title->set_bounds(ui::rect(x0, top + 24, cw, 30));
        subtitle->set_bounds(ui::rect(x0, top + 60, cw, 20));
        int fb_x = x0;
        for (auto* fb : filter_btns) {
            fb->set_bounds(ui::rect(fb_x, top + 96, 76, 28));
            fb_x += 80;
        }
        int lw = 420;
        empty->set_bounds(ui::rect((w - lw) / 2, top + (h - top) / 2 - 10, lw, 22));
        // 卡片网格：待技能数据接入后按 4 列布局（每卡 w=(cw-3*12)/4, h=150）
    };
    return host;
}

// ============================================================================
// 知识库视图
// ============================================================================

view_host build_kb_view(ui::scene& sc, const services& svc) {
    view_host host;
    auto& kb = *svc.kb;

    // 左侧分类导航（scroll_list；含条目数）
    auto* cats = sc.add_control_model<scroll_list>();
    cats->set_item_height(40);
    for (const auto& cinfo : kb.categories()) {
        list_item it;
        it.text = cinfo.name + (cinfo.count > 0
                                    ? "  (" + std::to_string(cinfo.count) + ")"
                                    : "");
        it.text_color = c(theme::text_2);
        cats->add_item(it);
    }
    if (!kb.categories().empty()) cats->set_item_selected(0, true);
    cats->set_on_select([&svc](int) {
        // 分类切换：重新拉取条目列表（当前空数据）
        svc.kb->list_entries("");
    });

    // 右侧：标题行 + 添加按钮
    auto* title = sc.add_control_model<label>();
    title->set_text("全部知识");
    title->set_font_size(20);
    title->set_color(c(theme::text));

    auto* add_btn = sc.add_control_model<button>();
    add_btn->set_text("＋ 添加知识");
    style_text_button(add_btn, 13);
    add_btn->set_normal_bg(c(theme::accent_bg));
    add_btn->set_hover_bg(c(theme::accent_light));
    add_btn->set_text_color(c(theme::accent_hover));
    // 【AI 接入点】知识入库走 stub（返回 false）
    add_btn->on_click([&svc] {
        svc.kb->add_entry("未命名", "");
    });

    // 条目列表（空占位）
    auto* entries = sc.add_control_model<scroll_list>();
    entries->set_item_height(64);
    for (const auto& e : kb.list_entries("全部")) {
        list_item it;
        it.text = e.title;
        it.subtitle = e.summary;
        it.text_color = c(theme::text);
        entries->add_item(it);
    }

    auto* empty = make_empty_label(sc, "暂无知识条目，点击「添加知识」开始积累");
    host.controls = {cats, title, add_btn, entries, empty};

    const int top = kContentTop;
    host.relayout = [cats, title, add_btn, entries, empty](int w, int h) {
        int ch = h - top;
        cats->set_bounds(ui::rect(8, top + 8, 220, ch - 16));
        title->set_bounds(ui::rect(256, top + 16, 300, 26));
        add_btn->set_bounds(ui::rect(w - 140, top + 14, 120, 32));
        entries->set_bounds(ui::rect(248, top + 56, w - 264, ch - 66));
        int lw = 340;
        empty->set_bounds(ui::rect(248 + (w - 264 - lw) / 2,
                                   top + 56 + (ch - 66) / 2 - 10, lw, 22));
    };
    return host;
}

} // namespace ling_shu


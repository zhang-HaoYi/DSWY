// ============================================================================
// @file model_selector.cpp
// @brief 灵枢 · 模型选择器实现（scroll_list 滚动列表 + API 配置持久化）
// ----------------------------------------------------------------------------
// 下拉列表改用 UI 库 scroll_list 控件：
//   * 原生支持滚轮滚动与滚动条（超长模型列表不再挤成一屏）
//   * 渲染时 scissor 裁剪，超长模型名不会溢出面板
//   * "+ 连接新 API" 按钮固定在面板底部，不再被列表项挤掉
// ============================================================================

#include "model_selector.h"
#include "theme.h"

#include "UI/Window/control/model/panel.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/scroll_list.h"
#include "UI/Window/control/text_input.h"

#include <algorithm>

namespace ling_shu {

using ui::color;
using ui::control::button;
using ui::control::label;
using ui::control::panel;
using ui::control::scroll_list;
using ui::control::text_input;
using ui::control::text_input_style;

namespace {

inline color c(std::uint32_t hex) { return color::from_hex(hex); }

text_input_style popup_input_style() {
    text_input_style s;
    s.bg_color           = c(theme::surface_2);
    s.text_color         = c(theme::text);
    s.placeholder_color  = c(theme::text_3);
    s.border_color       = c(theme::border_c);
    s.focus_border_color = c(theme::accent_light);
    s.selection_color    = color(0xBF, 0x8B, 0x5E, 0x28);
    s.cursor_color       = c(theme::accent);
    s.border_radius      = 8;
    s.font_size          = 13;
    s.padding_x          = 10;
    s.padding_y          = 6;
    return s;
}

constexpr int kItemH      = 32; // 列表项高度
constexpr int kAddBtnH    = 32; // "连接新 API" 按钮高度
constexpr int kPanelPad   = 8;  // 面板内边距

} // namespace

// ============================================================================
// build
// ============================================================================

void model_selector::build(ui::scene& sc, const std::string& initial_model) {
    scene_ = &sc;
    current_model = initial_model;

    // ---- 触发按钮 ----
    auto* tb = sc.add_control_model<button>();
    tb->set_text("· " + initial_model);
    tb->set_font_size(12);
    tb->set_normal_bg(c(theme::surface_2));
    tb->set_hover_bg(c(theme::accent_bg));
    tb->set_press_bg(c(theme::accent_bg));
    tb->set_border_color(c(theme::border_c));
    tb->set_border_width(1);
    tb->set_border_radius(8);
    tb->set_text_color(c(theme::text_2));
    tb->on_click([this] { toggle_dropdown(); });
    trigger_btn = tb;

    // ---- 下拉面板（背景）----
    auto* dp = sc.add_control_model<panel>();
    dp->set_background_color(c(theme::surface_2));
    dp->set_border_color(c(theme::border_c));
    dp->set_border_width(1);
    dp->set_border_radius(8);
    dp->set_visible(false);
    dropdown_bg = dp;

    // ---- 模型滚动列表（UI 库控件：滚轮 + 滚动条 + 点击选择）----
    auto* sl = sc.add_control_model<scroll_list>();
    sl->set_item_height(kItemH);
    sl->set_visible(false);
    sl->set_on_select([this](int idx) {
        if (idx < 0 || idx >= static_cast<int>(available_models.size())) return;
        current_model = available_models[idx];
        if (trigger_btn) trigger_btn->set_text("· " + current_model);
        if (on_model_selected) on_model_selected(current_model);
        // 选中后收起下拉
        dropdown_open = false;
        if (dropdown_bg) dropdown_bg->set_visible(false);
        if (dropdown_list) dropdown_list->set_visible(false);
        if (add_model_btn) add_model_btn->set_visible(false);
    });
    dropdown_list = sl;

    // ---- "连接新 API" 按钮（固定在面板底部，不随列表滚动）----
    auto* ab = sc.add_control_model<button>();
    ab->set_text("+ 连接新 API");
    ab->set_font_size(12);
    ab->set_normal_bg(c(theme::accent));
    ab->set_hover_bg(c(theme::accent_hover));
    ab->set_press_bg(c(theme::accent_hover));
    ab->set_text_color(color(0xFF, 0xFF, 0xFF));
    ab->set_border_radius(6);
    ab->on_click([this] { show_add_popup(); });
    ab->set_visible(false);
    add_model_btn = ab;

    // ---- API 配置弹窗 ----
    auto* pp = sc.add_control_model<panel>();
    pp->set_background_color(c(theme::surface));
    pp->set_border_color(c(theme::border_c));
    pp->set_border_width(1);
    pp->set_border_radius(12);
    pp->set_visible(false);
    popup_bg = pp;

    auto* pt = sc.add_control_model<label>();
    pt->set_text("连接 API");
    pt->set_font_size(16);
    pt->set_color(c(theme::text));
    pt->set_background_color(color(0,0,0,1));
    pt->set_visible(false);
    popup_title = pt;

    auto* url_in = sc.add_control_model<text_input>();
    url_in->set_style(popup_input_style());
    url_in->set_placeholder("API 地址（如 http://localhost:1234/v1）");
    url_in->set_visible(false);
    api_url_input = url_in;

    auto* key_in = sc.add_control_model<text_input>();
    key_in->set_style(popup_input_style());
    key_in->set_placeholder("API Key");
    key_in->set_password_mode(true);
    key_in->set_visible(false);
    api_key_input = key_in;

    auto* fetch_btn = sc.add_control_model<button>();
    fetch_btn->set_text("连接并获取模型列表");
    fetch_btn->set_font_size(13);
    fetch_btn->set_normal_bg(c(theme::accent));
    fetch_btn->set_hover_bg(c(theme::accent_hover));
    fetch_btn->set_press_bg(c(theme::accent_hover));
    fetch_btn->set_text_color(color(0xFF, 0xFF, 0xFF));
    fetch_btn->set_border_radius(8);
    fetch_btn->on_click([this] {
        if (!api_url_input || !api_key_input) return;
        std::string url = api_url_input->get_text();
        std::string key = api_key_input->get_text();
        if (url.empty()) {
            if (popup_status) popup_status->set_text("请输入 API 地址");
            return;
        }
        if (popup_status) popup_status->set_text("正在连接...");
        if (on_connect) {
            auto models = on_connect(url, key);
            if (!models.empty()) {
                available_models = models;
                models_cached = true; // 新 API 的列表即最新缓存
                current_model = models.front();
                if (trigger_btn) trigger_btn->set_text("· " + current_model);
                if (on_model_selected) on_model_selected(current_model);
                hide_add_popup();
            } else {
                if (popup_status) popup_status->set_text("未获取到模型，请检查地址和 Key");
            }
        }
    });
    fetch_btn->set_visible(false);
    popup_fetch = fetch_btn;

    auto* cancel = sc.add_control_model<button>();
    cancel->set_text("取消");
    cancel->set_font_size(13);
    cancel->set_normal_bg(c(theme::surface));
    cancel->set_hover_bg(c(theme::bg_alt));
    cancel->set_press_bg(c(theme::border_light));
    cancel->set_text_color(c(theme::text_2));
    cancel->set_border_radius(8);
    cancel->on_click([this] { hide_add_popup(); });
    cancel->set_visible(false);
    popup_cancel = cancel;

    auto* ps = sc.add_control_model<label>();
    ps->set_text("");
    ps->set_font_size(12);
    ps->set_color(c(theme::accent_hover));
    ps->set_background_color(color(0,0,0,1));
    ps->set_visible(false);
    popup_status = ps;
}

// ============================================================================
// fill_list：把 available_models 填充进 scroll_list 并同步选中态
// ============================================================================

void model_selector::fill_list() {
    if (!dropdown_list) return;
    dropdown_list->clear_items();
    for (const auto& m : available_models) {
        ui::control::list_item it;
        it.text = m;
        it.text_color = c(theme::text_2);
        dropdown_list->add_item(it);
    }
    // 同步当前选中项高亮
    for (int i = 0; i < static_cast<int>(available_models.size()); ++i) {
        if (available_models[i] == current_model) {
            dropdown_list->set_item_selected(i, true);
            dropdown_list->scroll_to_item(i);
            break;
        }
    }
}

// ============================================================================
// refresh_models
// ============================================================================

void model_selector::refresh_models(const std::vector<std::string>& models) {
    available_models = models;
    models_cached = true; // 外部注入即视为最新列表
    fill_list();
}

// ============================================================================
// toggle_dropdown
// ============================================================================

void model_selector::toggle_dropdown() {
    dropdown_open = !dropdown_open;
    // 展开时按需拉取模型列表（有缓存则直接复用，避免每次展开重新请求造成卡顿；
    // API 配置变更经 invalidate_models 失效后重新拉取）
    if (dropdown_open && on_fetch_models && !models_cached) {
        auto models = on_fetch_models();
        models_cached = true; // 即使为空也缓存（未配置 API 时不反复请求）
        if (!models.empty()) {
            available_models = std::move(models);
        }
    }
    if (dropdown_open) {
        fill_list();
        relayout(btn_x, btn_y, btn_w, btn_h);
    }
    if (dropdown_bg) dropdown_bg->set_visible(dropdown_open);
    if (dropdown_list) dropdown_list->set_visible(dropdown_open);
    if (add_model_btn) add_model_btn->set_visible(dropdown_open);
}

// ============================================================================
// show_add_popup / hide_add_popup
// ============================================================================

void model_selector::show_add_popup() {
    dropdown_open = false;
    if (dropdown_bg) dropdown_bg->set_visible(false);
    if (dropdown_list) dropdown_list->set_visible(false);
    if (add_model_btn) add_model_btn->set_visible(false);

    popup_open = true;

    // 立即定位弹窗
    if (popup_bg) {
        int pop_w = 400, pop_h = 220;
        int cx = parent_x + parent_w / 2;
        int cy = parent_y + parent_h / 2;
        int pop_x = cx - pop_w / 2;
        int pop_y = cy - pop_h / 2;
        if (pop_x < parent_x + 10) pop_x = parent_x + 10;
        if (pop_y < parent_y + 10) pop_y = parent_y + 10;
        if (pop_x + pop_w > parent_x + parent_w - 10)
            pop_x = parent_x + parent_w - pop_w - 10;
        if (pop_y + pop_h > parent_y + parent_h - 10)
            pop_y = parent_y + parent_h - pop_h - 10;
        popup_bg->set_bounds(ui::rect(pop_x, pop_y, pop_w, pop_h));
        int iw = pop_w - 48;
        if (popup_title)   popup_title->set_bounds(ui::rect(pop_x + 24, pop_y + 16, iw, 24));
        if (api_url_input) api_url_input->set_bounds(ui::rect(pop_x + 24, pop_y + 50, iw, 34));
        if (api_key_input) api_key_input->set_bounds(ui::rect(pop_x + 24, pop_y + 92, iw, 34));
        if (popup_status)  popup_status->set_bounds(ui::rect(pop_x + 24, pop_y + 134, iw, 18));
        if (popup_fetch)   popup_fetch->set_bounds(ui::rect(pop_x + 24, pop_y + 160, iw, 36));
        if (popup_cancel)  popup_cancel->set_bounds(ui::rect(pop_x + 24, pop_y + 160 + 42, iw, 32));
    }

    if (popup_bg) popup_bg->set_visible(true);
    if (popup_title) popup_title->set_visible(true);
    if (api_url_input)  { api_url_input->set_visible(true);  api_url_input->set_text(""); }
    if (api_key_input)  { api_key_input->set_visible(true);  api_key_input->set_text(""); }
    if (popup_fetch) popup_fetch->set_visible(true);
    if (popup_cancel) popup_cancel->set_visible(true);
    if (popup_status) {
        popup_status->set_text("");
        popup_status->set_visible(true);
    }
}

void model_selector::hide_add_popup() {
    popup_open = false;
    if (popup_bg) popup_bg->set_visible(false);
    if (popup_title) popup_title->set_visible(false);
    if (api_url_input) api_url_input->set_visible(false);
    if (api_key_input) api_key_input->set_visible(false);
    if (popup_fetch) popup_fetch->set_visible(false);
    if (popup_cancel) popup_cancel->set_visible(false);
    if (popup_status) popup_status->set_visible(false);
}

// ============================================================================
// relayout
// ============================================================================

void model_selector::relayout(int x, int y, int w, int h) {
    btn_x = x; btn_y = y; btn_w = w; btn_h = h;

    if (trigger_btn) trigger_btn->set_bounds(ui::rect(x, y, w, h));

    // ---- 下拉面板尺寸：可视列表高度 + 底部固定按钮 ----
    int items_count = static_cast<int>(available_models.size());
    int visible_count = std::max(1, std::min(items_count, dropdown_max_visible));
    int list_h = visible_count * kItemH;
    int dd_h = list_h + kAddBtnH + kPanelPad * 3; // 上下 padding + 按钮上下间隙

    // 下拉面板：紧贴按钮上方弹出
    int dd_x = x - 20;
    int dd_y = y - dd_h - 4;
    int dd_w = w + 40;
    if (dropdown_bg) dropdown_bg->set_bounds(ui::rect(dd_x, dd_y, dd_w, dd_h));

    // 模型滚动列表：面板上部区域（scroll_list 自行处理滚动与裁剪）
    if (dropdown_list) {
        dropdown_list->set_bounds(ui::rect(dd_x + kPanelPad, dd_y + kPanelPad,
                                           dd_w - kPanelPad * 2, list_h));
    }

    // "连接新 API" 按钮：固定在面板底部，不随列表滚动
    if (add_model_btn) {
        add_model_btn->set_bounds(ui::rect(dd_x + kPanelPad, dd_y + kPanelPad + list_h + kPanelPad,
                                           dd_w - kPanelPad * 2, kAddBtnH));
    }

    // API 配置弹窗居中
    if (popup_bg && popup_open) {
        int pop_w = 400, pop_h = 220;
        int cx = parent_x + parent_w / 2;
        int cy = parent_y + parent_h / 2;
        int pop_x = cx - pop_w / 2;
        int pop_y = cy - pop_h / 2;
        if (pop_x < parent_x + 10) pop_x = parent_x + 10;
        if (pop_y < parent_y + 10) pop_y = parent_y + 10;
        if (pop_x + pop_w > parent_x + parent_w - 10)
            pop_x = parent_x + parent_w - pop_w - 10;
        if (pop_y + pop_h > parent_y + parent_h - 10)
            pop_y = parent_y + parent_h - pop_h - 10;
        popup_bg->set_bounds(ui::rect(pop_x, pop_y, pop_w, pop_h));
        int iw = pop_w - 48;
        if (popup_title)   popup_title->set_bounds(ui::rect(pop_x + 24, pop_y + 16, iw, 24));
        if (api_url_input) api_url_input->set_bounds(ui::rect(pop_x + 24, pop_y + 50, iw, 34));
        if (api_key_input) api_key_input->set_bounds(ui::rect(pop_x + 24, pop_y + 92, iw, 34));
        if (popup_status)  popup_status->set_bounds(ui::rect(pop_x + 24, pop_y + 134, iw, 18));
        if (popup_fetch)   popup_fetch->set_bounds(ui::rect(pop_x + 24, pop_y + 160, iw, 36));
        if (popup_cancel)  popup_cancel->set_bounds(ui::rect(pop_x + 24, pop_y + 160 + 42, iw, 32));
    }
}

} // namespace ling_shu

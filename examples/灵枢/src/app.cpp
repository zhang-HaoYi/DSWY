// ============================================================================
// @file app.cpp
// @brief 灵枢 · 应用组装层实现
// ----------------------------------------------------------------------------
// 窗口走 declarative::create_frameless_window（无边框 + 自绘标题栏，项目约定）。
// 标题栏米色；导航 Tab 切换视图；resize 全量重排。
// ============================================================================

#include "app.h"
#include "theme.h"

#include <SDL2/SDL.h>

#include "UI/Window/window_manager.h"
#include "UI/Window/window_context.h"
#include "UI/declarative/frameless_window.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/panel.h"

#include <chrono>

namespace ling_shu {

using ui::color;
using ui::control::button;
using ui::control::label;
using ui::control::panel;

namespace {
constexpr int kTitlebarH = 32; // 自绘标题栏高（内容区从该 y 起）
constexpr int kNavH      = 52; // 顶部导航高
} // namespace

bool app::initialize() {
    // 1. 主题：注册并激活「灵枢 Light」米色主题（原生控件统一视觉）
    theme::register_ling_shu_theme();

    // 2. 服务集合（stub；接入真实后端时替换 assemble_services 实现）
    svc_ = stub::assemble_services();

    // 3. 窗口：无边框 + 自绘标题栏（项目约定：UI 窗口必须自绘标题栏）
    auto& wm = ui::window_manager::get();
    ui::declarative::frameless_spec spec;
    spec.title  = "灵枢";
    spec.width  = width_;
    spec.height = height_;
    spec.resizable = true;
    spec.titlebar.height     = kTitlebarH;
    spec.titlebar.background = color::from_hex(theme::surface);
    spec.titlebar.text_color = color::from_hex(theme::text);

    wid_ = ui::declarative::create_frameless_window(spec);
    if (!wid_.is_valid()) {
        SDL_Log("灵枢：窗口创建失败");
        return false;
    }
    auto& ctx = wm.get_window(wid_);
    auto& sc  = ctx.get_scene();

    // 激活场景：scene 默认 inactive，render/handle_event 均要求 active 状态，
    // 忘记调用 on_enter() 会导致窗口空白（同 大庚剑阵 sword_formation.cpp:1367）
    sc.on_enter();

    // 内容区背景：页面米色
    if (auto* uictx = ctx.adapter()->get_ui_context()) {
        uictx->set_clear_color(color::from_hex(theme::bg));
    }

    // 4. 视图构建（顺序即挂载顺序：后挂载绘制在上层）
    views_.push_back(std::make_unique<view_host>(build_chat_view(sc, svc_, chat_area_)));
    views_.push_back(std::make_unique<view_host>(build_task_view(sc, svc_, task_area_, task_extras_)));
    views_.push_back(std::make_unique<view_host>(build_claw_view(sc, svc_, claw_area_)));
    views_.push_back(std::make_unique<view_host>(build_skills_view(sc, svc_)));
    views_.push_back(std::make_unique<view_host>(build_kb_view(sc, svc_)));

    // 5. 导航（挂载于视图之上，保证绘制在最上层）
    build_nav();

    // 6. 默认显示对话视图 + 首次布局
    switch_view(0);
    relayout_all(width_, height_);

    // 7. resize 事件 → 全量重排
    if (auto* uictx = ctx.adapter()->get_ui_context()) {
        uictx->add_event_listener(ui::ui_event_type::window_resize,
            [this](const ui::ui_event& e) {
                if (auto* wd = e.window()) {
                    width_  = wd->width;
                    height_ = wd->height;
                    relayout_all(width_, height_);
                }
                return false; // 不吞事件，窗口壳继续处理
            });
    }
    return true;
}

void app::build_nav() {
    auto& wm = ui::window_manager::get();
    auto& sc = wm.get_window(wid_).get_scene();

    // 导航底板（顶栏不放 Logo：标题栏已显示「灵枢」，避免重复）
    nav_bg_ = sc.add_control_model<panel>();
    nav_bg_->set_background_color(color::from_hex(theme::surface));

    // 5 个视图 Tab
    const char* tab_names[5] = {"对话", "任务", "Claw", "技能", "知识库"};
    for (int i = 0; i < 5; ++i) {
        auto* tb = sc.add_control_model<button>();
        tb->set_text(tab_names[i]);
        tb->set_font_size(14);
        tb->on_click([this, i] { switch_view(i); });
        nav_tabs_.push_back(tb);
    }

    // 右侧动作区：通知 / 设置 / 头像
    for (const char* name : {"通知", "设置"}) {
        auto* ab = sc.add_control_model<button>();
        ab->set_text(name);
        ab->set_font_size(12);
        ab->set_normal_bg(color::from_hex(theme::surface));
        ab->set_hover_bg(color::from_hex(theme::bg_alt));
        ab->set_press_bg(color::from_hex(theme::border_light));
        ab->set_text_color(color::from_hex(theme::text_2));
        nav_actions_.push_back(ab);
    }
    avatar_btn_ = sc.add_control_model<button>();
    avatar_btn_->set_text("灵");
    avatar_btn_->set_font_size(14);
    avatar_btn_->set_normal_bg(color::from_hex(theme::accent_light));
    avatar_btn_->set_hover_bg(color::from_hex(theme::accent));
    avatar_btn_->set_press_bg(color::from_hex(theme::accent));
    avatar_btn_->set_text_color(color::from_hex(0xFFFFFF));

    // 导航控件加入所有视图？不 —— 导航常驻，不属于任何视图。
    // 但 relayout 需要摆放它们 → 由 relayout_all 直接处理。
    // 视图切换时导航不受影响（未加入视图 controls 列表）。
}

void app::switch_view(int index) {
    active_view_ = index;
    for (int i = 0; i < static_cast<int>(views_.size()); ++i) {
        views_[i]->set_visible(i == index);
    }
    // Tab 高亮同步
    for (int i = 0; i < static_cast<int>(nav_tabs_.size()); ++i) {
        auto* tb = nav_tabs_[i];
        if (i == index) {
            tb->set_normal_bg(color::from_hex(theme::accent_bg));
            tb->set_hover_bg(color::from_hex(theme::accent_bg));
            tb->set_press_bg(color::from_hex(theme::accent_bg));
            tb->set_text_color(color::from_hex(theme::accent));
        } else {
            tb->set_normal_bg(color::from_hex(theme::surface));
            tb->set_hover_bg(color::from_hex(theme::bg_alt));
            tb->set_press_bg(color::from_hex(theme::border_light));
            tb->set_text_color(color::from_hex(theme::text_2));
        }
    }
}

void app::relayout_all(int w, int h) {
    // ---- 导航栏（标题栏下方）----
    int nav_y = kTitlebarH;
    if (nav_bg_) nav_bg_->set_bounds(ui::rect(0, nav_y, w, kNavH));

    // Tab 居中排布（对齐设计稿 .nav-tabs 居中）
    const int tab_w = 96, tab_gap = 4;
    int total = static_cast<int>(nav_tabs_.size()) * (tab_w + tab_gap) - tab_gap;
    int tx = (w - total) / 2;
    for (auto* tb : nav_tabs_) {
        tb->set_bounds(ui::rect(tx, nav_y + 9, tab_w, 34));
        tx += tab_w + tab_gap;
    }

    // 右侧动作区
    int ax = w - 40 - static_cast<int>(nav_actions_.size()) * 68 - 40;
    for (auto* ab : nav_actions_) {
        ab->set_bounds(ui::rect(ax, nav_y + 10, 64, 32));
        ax += 68;
    }
    if (avatar_btn_) avatar_btn_->set_bounds(ui::rect(w - 44, nav_y + 10, 32, 32));

    // ---- 视图 ----
    for (auto& v : views_) v->relayout(w, h);
}

void app::run() {
    auto& wm = ui::window_manager::get();
    auto last = std::chrono::high_resolution_clock::now();
    while (true) {
        wm.process_events();
        if (wm.window_count() == 0) break;

        auto now = std::chrono::high_resolution_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        wm.update(dt);
        wm.render_all();
        SDL_Delay(1);
    }
    wm.shutdown_all();
}

} // namespace ling_shu

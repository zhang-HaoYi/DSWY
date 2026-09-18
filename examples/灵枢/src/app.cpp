// ============================================================================
// @file app.cpp
// @brief 灵枢 · 应用组装层实现
// ----------------------------------------------------------------------------
// 窗口走 declarative::create_frameless_window（无边框 + 自绘标题栏，项目约定）。
// 标题栏米色；导航 Tab 切换视图；resize 全量重排。
// ============================================================================

#include "app.h"
#include "theme.h"
#include "llm_chat_service.h"

#include <SDL2/SDL.h>

#include "UI/Window/window_manager.h"
#include "UI/Window/window_context.h"
#include "UI/declarative/frameless_window.h"
#include "runtime/thread_pool.hpp"
#include "network/network.hpp"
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

    // 1. 基础子系统：线程池（declarative::async 后台发送依赖，未初始化会
    //    同步降级阻塞 UI 主循环）+ 网络子系统（LLM HTTP 依赖）
    runtime::get_pool().init();
    network::init();

    // 2. 服务集合：对话服务始终使用真实 LLM 服务（后端惰性构建：
    //    无 api.config 时服务照常启动，仅发送消息时报未配置）；
    //    其余服务暂无真实实现，stub 占位
    auto stub_svc = stub::assemble_services();
    svc_ = stub_svc;
    auto chat_svc = llm_chat_service::create();
    if (chat_svc) {
        svc_.chat = chat_svc;
        SDL_Log("灵枢：对话服务就绪（后端 %s，未配置时发送消息会提示）",
                chat_svc->current_backend().c_str());
    } else {
        SDL_Log("灵枢：对话服务创建失败，对话视图回退 stub 模式");
    }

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

    // 滚轮兜底：控件层无人消费时交给当前视图的聊天区滚动消息
    sc.on_wheel = [this](ui::ui_event& e) -> bool {
        auto* m = e.mouse();
        if (!m) return false;
        if (active_view_ == 0) return chat_area_.scroll_wheel(m->wheel_y);
        if (active_view_ == 1) return task_area_.scroll_wheel(m->wheel_y);
        if (active_view_ == 2) return claw_area_.scroll_wheel(m->wheel_y);
        return false;
    };

    // 启用 SDL 文本输入（IME 支持，中文输入必需）
    SDL_StartTextInput();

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

    // 7. 窗口尺寸变化 → 全量重排
    //    采用 scene 的声明式重排钩子（同 大庚剑阵）：框架在窗口 resize 时自动调用，
    //    比 ui_context 的 window_resize 事件监听可靠（该事件不保证携带窗口尺寸数据）
    sc.add_declarative_relayout(this, [this](int w, int h) {
        width_  = w;
        height_ = h;
        relayout_all(width_, height_);
    });

    // 8. IME 候选窗跟随输入框（首次设置；窗口尺寸变化时在 relayout_all 中更新）
    update_ime_rect();
    return true;
}

void app::update_ime_rect() {
    // 中文输入法候选窗位置 = 输入框 bounds（SDL 坐标系与控件 bounds 一致）
    if (chat_area_.input) {
        auto b = chat_area_.input->get_bounds();
        SDL_Rect ime_rect = {b.x, b.y, b.width, b.height};
        SDL_SetTextInputRect(&ime_rect);
    }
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
    // 先隐藏所有视图的控件
    for (int i = 0; i < static_cast<int>(views_.size()); ++i) {
        views_[i]->set_visible(false);
    }
    // 聊天区：离开时隐藏所有控件（含气泡），回到时显示
    chat_area_.set_all_visible(index == 0);
    task_area_.set_all_visible(index == 1);
    claw_area_.set_all_visible(index == 2);
    // 显示当前视图
    views_[index]->set_visible(true);

    active_view_ = index;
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

    // 更新 IME 候选窗位置（跟随输入框，SDL 以 rect 顶部显示候选窗）
    update_ime_rect();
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

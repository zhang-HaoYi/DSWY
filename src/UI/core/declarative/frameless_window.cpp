// ============================================================================
// 无边框（无标题栏）窗口 · 声明式外壳 —— 实现（S4.5 阶段）
// ----------------------------------------------------------------------------
// 见 frameless_window.h 设计约定。仅做「声明 → 配置/主题」的收口映射与工厂接线，
// 标题栏的按钮/拖拽/边缘缩放下沉到既有 window_titlebar + window_context + scene。
// ============================================================================

#include "UI/declarative/frameless_window.h"
#include "UI/Window/window_manager.h"
#include "UI/Window/theme.h"          // ui::theme_manager

namespace ui {
namespace declarative {

    // ========================================================================
    // ① frameless_spec → ui_config（纯函数，可单测）
    // ========================================================================
    ui::ui_config make_ui_config(const frameless_spec& spec) {
        ui::ui_config cfg;

        // 基础：标题 / 尺寸 / 位置（x/y 为 -1 时 window_manager 内会居中）
        cfg.title  = spec.title;
        // S2：宽/高 ≤ 0 视为非法，兜底为默认 800×600，避免 0/负尺寸流入下游窗口创建逻辑
        cfg.width  = spec.width  > 0 ? spec.width  : 800;
        cfg.height = spec.height > 0 ? spec.height : 600;
        cfg.x      = spec.x;
        cfg.y      = spec.y;

        // 无边框核心语义：borderless 恒为 true
        cfg.borderless = true;
        // 自绘标题栏跟随 spec
        cfg.custom_titlebar = spec.titlebar.enabled;

        // 窗口壳
        cfg.resizable  = spec.resizable;
        cfg.fullscreen = spec.fullscreen;
        // W4：opacity 夹取到 [0,1]（与 setter 保持一致），避免越界值损坏窗口
        cfg.opacity    = spec.opacity < 0.0f ? 0.0f : (spec.opacity > 1.0f ? 1.0f : spec.opacity);

        // 渲染后端：直映（sdl2/opengl/...，由 window_manager::create_window 分发）
        cfg.render_backend = spec.render_backend;

        return cfg;
    }

    // ========================================================================
    // ② frameless_spec → window_theme（纯函数，可单测）
    //    以 base（通常为活动窗口壳主题）为基准，仅覆盖 spec 暴露的字段。
    // ========================================================================
    ui::window_theme make_window_theme(const frameless_spec& spec,
                                       const ui::window_theme& base) {
        ui::window_theme t = base;

        // 无边框核心语义
        t.borderless = true;
        // 窗口壳：透明度 / 阴影
        t.opacity        = spec.opacity < 0.0f ? 0.0f : (spec.opacity > 1.0f ? 1.0f : spec.opacity); // W4：[0,1] 夹取一致
        t.shadow_enabled = spec.shadow_enabled;
        t.shadow_radius  = spec.shadow_radius;

        // 自绘标题栏
        t.titlebar.enabled              = spec.titlebar.enabled;
        t.titlebar.height               = spec.titlebar.height;
        t.titlebar.draggable            = spec.titlebar.draggable;
        t.titlebar.double_click_maximize= spec.titlebar.double_click_maximize;
        t.titlebar.background           = spec.titlebar.background;
        t.titlebar.text_color           = spec.titlebar.text_color;

        return t;
    }

    // ========================================================================
    // RAII scope guard：临时切换活动窗口壳主题，作用域结束（含异常路径）无条件还原
    // ========================================================================
    // 目的：create_frameless_window 需在建窗期间临时把 spec 推导的主题设为活动窗口壳主题，
    // 使 create_window 内部 init_titlebar 按本 spec 建标题栏；若 create_window 抛异常，
    // 传统「set→建→还原」写法会跳过还原、污染后续窗口主题。构造时记录 prev 并 set 临时，
    // 析构时无条件还原（RAII），保证异常安全。不可拷贝。
    class window_theme_guard {
    public:
        window_theme_guard(ui::theme_manager& tm, const ui::window_theme& temp)
            : m_tm(tm), m_prev(tm.active_window_theme()) {
            m_tm.set_window_theme(temp);   // 构造时即写入临时主题
        }
        ~window_theme_guard() {
            m_tm.set_window_theme(m_prev); // 析构时无条件还原（含异常路径）
        }
        window_theme_guard(const window_theme_guard&) = delete;
        window_theme_guard& operator=(const window_theme_guard&) = delete;
    private:
        ui::theme_manager& m_tm;
        ui::window_theme m_prev;
    };

    // ========================================================================
    // 非纯工厂：声明式创建无边框窗口
    // ========================================================================
    ui::window_id create_frameless_window(const frameless_spec& spec) {
        auto& mgr = window_manager::get();

        // 确保主题已初始化（与 window_manager::create_window 内部行为一致）
        auto& tm = theme_manager::get();
        if (tm.themes().empty()) {
            tm.init();
        }

        // ① spec → ui_config（borderless/custom_titlebar/opacity/...）
        auto cfg = make_ui_config(spec);

        // ② spec → window_theme：用 RAII scope guard 在建窗前临时设为活动窗口壳主题，
        //    使 create_window 内部的 scene::init_titlebar 按本 spec 建标题栏；作用域结束
        //    （含异常）无条件还原，避免污染后续窗口。此全局活动主题是建窗期间的临时临界态。
        window_theme_guard guard(tm, make_window_theme(spec, tm.active_window_theme()));
        auto id = mgr.create_window(cfg);

        return id;
    }

} // namespace declarative
} // namespace ui
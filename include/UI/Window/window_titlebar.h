#pragma once

#include "window_id.h"
#include "window_theme.h"
#include "control/base.h"
#include "core/ui_types.h"
#include "core/font_manager.h"
#include <string>

namespace ui {

class window_context;

/**
 * @brief 跨平台自绘标题栏控件
 *
 * 模拟操作系统标题栏行为：窗口拖拽、双击最大化、
 * 最小化/最大化/关闭按钮的悬停与按下状态渲染。
 */
class window_titlebar : public control::control_base {
public:
    control_type get_type() const override { return control_type::custom; }
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& e) override;
    ui_font* get_font() const override { return font_manager::instance().get_default_font(); }

    void set_theme(const window_titlebar_theme& theme);
    void set_title(const std::string& title);
    const std::string& get_title() const { return m_title; }

    // 标题文本可用矩形与截断判定（供悬浮气泡显示全文）
    rect get_title_text_rect() const;
    bool is_title_truncated() const;

    // 自绘标题栏的占用高度（自窗口画布顶部向下的像素数），由主题 height 决定。
    // 供声明式布局计算“标题栏之下”的可用视口（避免顶层内容被标题栏遮挡）。
    int height() const { return m_theme.height; }
    void set_window_id(window_id id);
    void set_window_context(window_context* ctx) { m_window_context = ctx; }
    void set_icon(void* surface) { m_icon_surface = surface; }

private:
    window_titlebar_theme m_theme;
    window_id m_window_id;
    std::string m_title;

    // 按钮区域（在 update_button_rects 中计算）
    rect m_icon_rect;
    rect m_minimize_rect;
    rect m_maximize_rect;
    rect m_close_rect;

    // 状态
    bool m_maximized = false;
    // 最大化前保存的窗口 rect（位置+尺寸），用于还原时恢复原窗口大小
    int m_restore_x = 0;
    int m_restore_y = 0;
    int m_restore_w = 0;
    int m_restore_h = 0;
    bool m_hover_minimize = false;
    bool m_hover_maximize = false;
    bool m_hover_close = false;
    bool m_hover_titlebar = false;
    bool m_pressed_minimize = false;
    bool m_pressed_maximize = false;
    bool m_pressed_close = false;

    // 拖拽
    bool m_dragging = false;
    int m_drag_offset_x = 0;
    int m_drag_offset_y = 0;

    // 图标 surface（SDL_Surface*，通过 void* 避免 SDL2 依赖）
    void* m_icon_surface = nullptr;

    // 窗口上下文指针
    window_context* m_window_context = nullptr;

    // 缩放状态
    bool m_resizing = false;
    int m_resize_edge = 0;
    int m_resize_origin_x = 0;
    int m_resize_origin_y = 0;
    int m_resize_origin_w = 0;
    int m_resize_origin_h = 0;
    int m_resize_mouse_x = 0;
    int m_resize_mouse_y = 0;

    // 渲染辅助
    int hit_test_resize(int mx, int my) const;

    // 渲染辅助
    void render_background(ui_renderer* r);
    void render_icon(ui_renderer* r);
    void render_title(ui_renderer* r);
    void render_minimize_button(ui_renderer* r);
    void render_maximize_button(ui_renderer* r);
    void render_close_button(ui_renderer* r);

    // 交互辅助
    void update_button_rects();
    void start_drag(int mouse_x, int mouse_y);
    void on_minimize();
    void on_maximize_toggle();
    void on_close();
    void show_system_menu(int x, int y);
};

} // namespace ui
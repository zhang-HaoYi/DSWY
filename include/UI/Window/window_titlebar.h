#pragma once

#include "window_id.h"
#include "window_theme.h"
#include "control/base.h"
#include "core/ui_types.h"
#include <string>

namespace ui {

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

    void set_theme(const window_titlebar_theme& theme);
    void set_title(const std::string& title);
    void set_window_id(window_id id);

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

    // 渲染辅助
    void render_background(ui_renderer* r);
    void render_icon(ui_renderer* r);
    void render_title(ui_renderer* r);
    void render_minimize_button(ui_renderer* r);
    void render_maximize_button(ui_renderer* r);
    void render_close_button(ui_renderer* r);

    // 交互辅助
    void update_button_rects();
    void on_minimize();
    void on_maximize_toggle();
    void on_close();
    void start_drag(int mouse_x, int mouse_y);
};

} // namespace ui
#include "ui/window/window_titlebar.h"
#include "ui/window/window_manager.h"
#include "ui/window/core/text_metrics.h"
#include "message/print.hpp"

namespace ui {

void window_titlebar::set_theme(const window_titlebar_theme& theme) {
    m_theme = theme;
}

void window_titlebar::set_title(const std::string& title) {
    m_title = title;
}

void window_titlebar::set_window_id(window_id id) {
    m_window_id = id;
}

void window_titlebar::update_button_rects() {
    int right = bounds_.x + bounds_.width;
    int top = bounds_.y;
    int bw = m_theme.button_width;
    int h = bounds_.height;

    m_close_rect = rect(right - bw, top, bw, h);
    m_maximize_rect = rect(right - bw * 2, top, bw, h);
    m_minimize_rect = rect(right - bw * 3, top, bw, h);

    int icon_x = bounds_.x + 8;
    int icon_y = top + (h - m_theme.icon_size) / 2;
    m_icon_rect = rect(icon_x, icon_y, m_theme.icon_size, m_theme.icon_size);
}

void window_titlebar::render(ui_renderer* r) {
    if (!r || !visible_) return;

    // 更新按钮区域
    update_button_rects();

    render_background(r);
    if (m_theme.show_icon) render_icon(r);
    render_title(r);
    render_minimize_button(r);
    render_maximize_button(r);
    render_close_button(r);
}

void window_titlebar::render_background(ui_renderer* r) {
    r->draw_rect(bounds_, m_theme.background);
}

void window_titlebar::render_icon(ui_renderer* r) {
    // 绘制一个简单的图标占位（实心方块）
    r->draw_rect(m_icon_rect, m_theme.text_color);
}

void window_titlebar::render_title(ui_renderer* r) {
    int text_x = m_theme.show_icon
        ? m_icon_rect.x + m_icon_rect.width + 8
        : bounds_.x + 8;
    int text_y = bounds_.y + (bounds_.height - text_metrics::line_height(get_font())) / 2;

    // 标题文字不超出按钮区域
    int max_text_width = m_minimize_rect.x - text_x - 8;
    if (max_text_width > 0 && !m_title.empty()) {
        // draw_text 需要 point、font 和 color
        // 使用基类的 get_font() 获取字体（可能为 nullptr）
        r->draw_text(m_title, point(text_x, text_y),
                     get_font(), m_theme.text_color);
    }
}

void window_titlebar::render_minimize_button(ui_renderer* r) {
    color bg = color::transparent();
    if (m_pressed_minimize) bg = m_theme.pressed_color;
    else if (m_hover_minimize) bg = m_theme.hover_color;
    if (bg.a > 0) r->draw_rect(m_minimize_rect, bg);

    // 绘制 — 符号（简化：画一条线）
    int cx = m_minimize_rect.x + m_minimize_rect.width / 2;
    int cy = m_minimize_rect.y + m_minimize_rect.height / 2;
    r->draw_line(point(cx - 6, cy), point(cx + 6, cy), m_theme.text_color, 2);
}

void window_titlebar::render_maximize_button(ui_renderer* r) {
    color bg = color::transparent();
    if (m_pressed_maximize) bg = m_theme.pressed_color;
    else if (m_hover_maximize) bg = m_theme.hover_color;
    if (bg.a > 0) r->draw_rect(m_maximize_rect, bg);

    // 绘制 □ 符号（使用 draw_rect 画空心矩形）
    int cx = m_maximize_rect.x + m_maximize_rect.width / 2;
    int cy = m_maximize_rect.y + m_maximize_rect.height / 2;
    int s = 8;
    // 使用透明填充 + 边框色模拟空心矩形
    r->draw_rect(rect(cx - s, cy - s, s * 2, s * 2),
                 color::transparent(), m_theme.text_color, 1);
}

void window_titlebar::render_close_button(ui_renderer* r) {
    color bg = color::transparent();
    if (m_hover_close) bg = m_theme.close_hover;
    if (m_pressed_close) bg = m_theme.close_pressed;
    if (bg.a > 0) r->draw_rect(m_close_rect, bg);

    // 绘制 X 符号（两条交叉线）
    int cx = m_close_rect.x + m_close_rect.width / 2;
    int cy = m_close_rect.y + m_close_rect.height / 2;
    int s = 6;
    r->draw_line(point(cx - s, cy - s), point(cx + s, cy + s),
                 m_theme.close_text, 2);
    r->draw_line(point(cx + s, cy - s), point(cx - s, cy + s),
                 m_theme.close_text, 2);
}

bool window_titlebar::handle_event(ui_event& e) {
    if (!visible_ || !enabled_) return false;

    auto* mouse = e.mouse();
    if (!mouse) return false;

    int mx = mouse->x;
    int my = mouse->y;

    switch (e.type) {
    case ui_event_type::mouse_motion: {
        bool prev_hover_close = m_hover_close;
        m_hover_minimize = m_minimize_rect.contains(mx, my);
        m_hover_maximize = m_maximize_rect.contains(mx, my);
        m_hover_close = m_close_rect.contains(mx, my);
        m_hover_titlebar = bounds_.contains(mx, my) &&
            !m_hover_minimize && !m_hover_maximize && !m_hover_close;

        // 拖拽逻辑
        if (m_dragging) {
            auto& wm = window_manager::get();
            auto* ctx = wm.get_window_ptr(m_window_id);
            if (ctx && ctx->adapter() && ctx->adapter()->get_ui_context()) {
                int wx, wy;
                ctx->adapter()->get_ui_context()->get_position(wx, wy);
                ctx->adapter()->get_ui_context()->set_position(
                    wx + mx - m_drag_offset_x,
                    wy + my - m_drag_offset_y);
            }
            return true;
        }
        // 悬停状态变化时可能需要重绘
        if (prev_hover_close != m_hover_close) return true;
        return false;
    }

    case ui_event_type::mouse_button_down: {
        if (mouse->button == 1) { // 左键
            if (m_hover_close) { m_pressed_close = true; return true; }
            if (m_hover_minimize) { m_pressed_minimize = true; return true; }
            if (m_hover_maximize) { m_pressed_maximize = true; return true; }
            if (m_hover_titlebar && m_theme.draggable) {
                start_drag(mx, my);
                return true;
            }
        }
        return false;
    }

    case ui_event_type::mouse_button_up: {
        if (mouse->button == 1) {
            if (m_pressed_close && m_hover_close) { on_close(); }
            else if (m_pressed_minimize && m_hover_minimize) { on_minimize(); }
            else if (m_pressed_maximize && m_hover_maximize) { on_maximize_toggle(); }
            m_pressed_close = false;
            m_pressed_minimize = false;
            m_pressed_maximize = false;
            m_dragging = false;
            return true;
        }
        return false;
    }

    default:
        return false;
    }

    return false;
}

void window_titlebar::on_minimize() {
    // 最小化窗口依赖后端实现
    print(MES::_log, "<Titlebar> 最小化窗口");
    auto& wm = window_manager::get();
    auto* ctx = wm.get_window_ptr(m_window_id);
    if (ctx && ctx->adapter() && ctx->adapter()->get_ui_context()) {
        // 上下文不直接暴露 SDL API，此处通过事件通知
        ui_event minimize_evt(ui_event_type::custom);
        minimize_evt.user_data = reinterpret_cast<void*>(1); // 自定义信号
        ctx->push_event(minimize_evt);
    }
}

void window_titlebar::on_maximize_toggle() {
    m_maximized = !m_maximized;
    print(MES::_log, "<Titlebar> 切换最大化: " + std::string(m_maximized ? "是" : "否"));
    auto& wm = window_manager::get();
    auto* ctx = wm.get_window_ptr(m_window_id);
    if (ctx) {
        ctx->set_fullscreen(m_maximized);
    }
}

void window_titlebar::on_close() {
    print(MES::_log, "<Titlebar> 关闭窗口");
    auto& wm = window_manager::get();
    auto* ctx = wm.get_window_ptr(m_window_id);
    if (ctx) {
        ctx->on_close();
        wm.close_window(m_window_id);
    }
}

void window_titlebar::start_drag(int mouse_x, int mouse_y) {
    m_dragging = true;
    m_drag_offset_x = mouse_x;
    m_drag_offset_y = mouse_y;
    print(MES::_log, "<Titlebar> 开始拖拽窗口");
}

} // namespace ui
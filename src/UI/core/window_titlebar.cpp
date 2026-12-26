#include "ui/window/window_titlebar.h"
#include "ui/window/window_context.h"
#include "ui/window/window_manager.h"
#include "ui/window/core/text_metrics.h"
#include "ui/Widget/text_policy.h"
#include "message/print.hpp"
#include <algorithm>
#include <chrono>

// SDL_GetMouseState 用于获取屏幕绝对坐标（缩放时避免坐标反馈循环）
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL2/SDL.h>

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
    if (!m_icon_surface || !r) return;
    r->draw_icon(m_icon_rect, m_icon_surface);
}

rect window_titlebar::get_title_text_rect() const {
    const int text_x = m_theme.show_icon
        ? bounds_.x + 8 + m_theme.icon_size + 8
        : bounds_.x + 8;
    const int right_limit = bounds_.x + bounds_.width - m_theme.button_width * 3;
    return rect(text_x, bounds_.y, (std::max)(0, right_limit - text_x - 8),
                bounds_.height);
}

bool window_titlebar::is_title_truncated() const {
    if (m_title.empty()) return false;
    const rect tr = get_title_text_rect();
    ui_font* font = get_font();
    const auto width_of = [font](const std::string& s) {
        return text_metrics::text_width(font, s);
    };
    return ui::widget::is_text_truncated(m_title, tr.width, text_policy_, width_of);
}

void window_titlebar::render_title(ui_renderer* r) {
    const rect tr = get_title_text_rect();
    const int text_y = bounds_.y + (bounds_.height - text_metrics::line_height(get_font())) / 2;

    if (tr.width > 0 && !m_title.empty()) {
        ui_font* font = get_font();
        const auto width_of = [font](const std::string& s) {
            return text_metrics::text_width(font, s);
        };
        const std::string display_title = ui::widget::truncate_with_ellipsis(
            m_title, tr.width, text_policy_, width_of);
        r->draw_text(display_title, point(tr.x, text_y), font, m_theme.text_color);
    }
}

void window_titlebar::render_minimize_button(ui_renderer* r) {
    color bg = color::transparent();
    if (m_pressed_minimize) bg = m_theme.pressed_color;
    else if (m_hover_minimize) bg = m_theme.hover_color;
    if (bg.a > 0) r->draw_rect(m_minimize_rect, bg);

    // 绘制 — 符号（简化：画一条线；线宽 3 保证 GL 等后端下清晰可见）
    int cx = m_minimize_rect.x + m_minimize_rect.width / 2;
    int cy = m_minimize_rect.y + m_minimize_rect.height / 2;
    r->draw_line(point(cx - 7, cy), point(cx + 7, cy), m_theme.text_color, 3);
}

void window_titlebar::render_maximize_button(ui_renderer* r) {
    color bg = color::transparent();
    if (m_pressed_maximize) bg = m_theme.pressed_color;
    else if (m_hover_maximize) bg = m_theme.hover_color;
    if (bg.a > 0) r->draw_rect(m_maximize_rect, bg);

    // 根据窗口状态切换图标：未最大化显示单个正方形（点击进入最大化），
    // 已最大化显示两个重叠正方形（点击还原）。
    int cx = m_maximize_rect.x + m_maximize_rect.width / 2;
    int cy = m_maximize_rect.y + m_maximize_rect.height / 2;

    if (m_maximized) {
        // 还原图标：偏左上的大方框 + 偏右下的前景方框（两个重叠正方形）
        int s1 = 7;
        int s2 = 5;
        r->draw_rect(rect(cx - s1, cy - s1, s1 * 2, s1 * 2),
                     color::transparent(), m_theme.text_color, 2);
        r->draw_rect(rect(cx - s2 + 2, cy - s2 + 2, s2 * 2, s2 * 2),
                     color::transparent(), m_theme.text_color, 2);
    } else {
        // 最大化图标：单个正方形
        int s = 8;
        r->draw_rect(rect(cx - s, cy - s, s * 2, s * 2),
                     color::transparent(), m_theme.text_color, 2);
    }
}

void window_titlebar::render_close_button(ui_renderer* r) {
    color bg = color::transparent();
    if (m_hover_close) bg = m_theme.close_hover;
    if (m_pressed_close) bg = m_theme.close_pressed;
    if (bg.a > 0) r->draw_rect(m_close_rect, bg);

    // 绘制 X 符号（两条交叉线；线宽 3 保证 GL 等后端下清晰可见）
    int cx = m_close_rect.x + m_close_rect.width / 2;
    int cy = m_close_rect.y + m_close_rect.height / 2;
    int s = 7;
    r->draw_line(point(cx - s, cy - s), point(cx + s, cy + s),
                 m_theme.close_text, 3);
    r->draw_line(point(cx + s, cy - s), point(cx - s, cy + s),
                 m_theme.close_text, 3);
}

bool window_titlebar::handle_event(ui_event& e) {
    if (!visible_ || !enabled_) return false;

    auto* mouse = e.mouse();
    if (!mouse) return false;

    int mx = mouse->x;
    int my = mouse->y;

    // 持续缩放中：只处理 mouse_motion 和 mouse_button_up
    if (m_resizing) {
        if (e.type == ui_event_type::mouse_motion && m_window_context) {
            auto* uictx = m_window_context->adapter()->get_ui_context();
            if (uictx) {
                // 使用屏幕绝对坐标（避免窗口移动导致的坐标反馈循环）
                int screen_mx, screen_my;
                SDL_GetGlobalMouseState(&screen_mx, &screen_my);

                int dx = screen_mx - m_resize_mouse_x;
                int dy = screen_my - m_resize_mouse_y;
                int nx = m_resize_origin_x;
                int ny = m_resize_origin_y;
                int nw = m_resize_origin_w;
                int nh = m_resize_origin_h;
                if (m_resize_edge & 1) { nx += dx; nw -= dx; }
                if (m_resize_edge & 2) { nw += dx; }
                if (m_resize_edge & 4) { ny += dy; nh -= dy; }
                if (m_resize_edge & 8) { nh += dy; }
                if (nw > 100 && nh > 100) {
                    // 问题1修复：保持原 set_position/set_size（窗口尺寸更新行为不变），
                    // 额外触发 scene 重排使内部控件跟随缩放。
                    m_window_context->set_position(nx, ny);
                    m_window_context->set_size(nw, nh);
                    m_window_context->get_scene().on_resize(nw, nh);
                }
            }
            return true;
        }
        if (e.type == ui_event_type::mouse_button_up) {
            m_resizing = false;
            return true;
        }
        return false;
    }

    switch (e.type) {
    case ui_event_type::mouse_motion: {
        bool prev_hover_close = m_hover_close;
        m_hover_minimize = m_minimize_rect.contains(mx, my);
        m_hover_maximize = m_maximize_rect.contains(mx, my);
        m_hover_close = m_close_rect.contains(mx, my);
        m_hover_titlebar = bounds_.contains(mx, my) &&
            !m_hover_minimize && !m_hover_maximize && !m_hover_close;

        // 拖拽逻辑
        if (m_dragging && m_window_context && m_window_context->adapter() && m_window_context->adapter()->get_ui_context()) {
            int wx, wy;
            m_window_context->adapter()->get_ui_context()->get_position(wx, wy);
            m_window_context->adapter()->get_ui_context()->set_position(
                wx + mx - m_drag_offset_x,
                wy + my - m_drag_offset_y);
        }
        if (prev_hover_close != m_hover_close) return true;
        return false;
    }

    case ui_event_type::mouse_button_down: {
        if (mouse->button == 1) {
            // 标题栏区域内：按钮 → 拖拽（不检测边缘）
            if (bounds_.contains(mx, my)) {
                if (m_hover_close) { m_pressed_close = true; return true; }
                if (m_hover_minimize) { m_pressed_minimize = true; return true; }
                if (m_hover_maximize) { m_pressed_maximize = true; return true; }
                if (m_hover_titlebar && m_theme.draggable) {
                    static auto last_click_time = std::chrono::steady_clock::time_point{};
                    auto now = std::chrono::steady_clock::now();
                    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_click_time).count();
                    last_click_time = now;
                    if (duration > 0 && duration < 300) {
                        on_maximize_toggle();
                        return true;
                    }
                    start_drag(mx, my);
                    return true;
                }
            }
            // 标题栏区域外：检测窗口边缘 → 启动缩放（仅无边框模式）
            else if (m_window_context && m_window_context->adapter() && m_window_context->adapter()->get_ui_context()) {
                auto* uictx = m_window_context->adapter()->get_ui_context();
                if (uictx->get_config().borderless) {
                    int wx, wy;
                    uictx->get_position(wx, wy);
                    int ww = uictx->get_width();
                    int wh = uictx->get_height();
                    const int hs = 10;
                    // mx/my 是窗口相对坐标，边缘检测也用窗口相对坐标
                    int edge = 0;
                    if (mx < hs) edge |= 1;              // 左边缘
                    if (mx >= ww - hs) edge |= 2;        // 右边缘
                    if (my >= wh - hs) edge |= 8;        // 下边缘
                    // 上边缘不在标题栏区域内检测（标题栏自身处理拖拽）
                    if (edge) {
                        m_resizing = true;
                        m_resize_edge = edge;
                        m_resize_origin_x = wx;
                        m_resize_origin_y = wy;
                        m_resize_origin_w = ww;
                        m_resize_origin_h = wh;
                        // 使用屏幕绝对坐标
                        SDL_GetGlobalMouseState(&m_resize_mouse_x, &m_resize_mouse_y);
                        return true;
                    }
                }
            }
        }
        else if (mouse->button == 3) {
            if (m_hover_titlebar) {
                show_system_menu(mx, my);
                return true;
            }
        }
        return false;
    }

    case ui_event_type::mouse_button_up: {
        if (mouse->button == 1) {
            // 仅在标题栏实际参与交互（窗口拖拽/自身按钮按下）时消费抬起事件；
            // 否则放行给控件层——否则内容区所有按钮永远收不到 mouse_button_up，
            // on_click 永远无法触发（滑块等纯 down/move 驱动的控件不受影响）
            bool was_active = m_dragging || m_pressed_close ||
                              m_pressed_minimize || m_pressed_maximize;
            if (m_pressed_close && m_hover_close) { on_close(); }
            else if (m_pressed_minimize && m_hover_minimize) { on_minimize(); }
            else if (m_pressed_maximize && m_hover_maximize) { on_maximize_toggle(); }
            m_pressed_close = false;
            m_pressed_minimize = false;
            m_pressed_maximize = false;
            m_dragging = false;
            return was_active;
        }
        return false;
    }

    default:
        return false;
    }

    return false;
}

void window_titlebar::on_minimize() {
    print(MES::_log, "<Titlebar> 最小化窗口");
    if (m_window_context) {
        m_window_context->minimize();
    }
}

void window_titlebar::on_maximize_toggle() {
    if (!m_window_context) {
        m_maximized = !m_maximized;
        return;
    }

    // 进入最大化前保存当前窗口 rect，还原时显式恢复，不依赖 SDL FULLSCREEN_DESKTOP 内部行为
    auto* uictx = m_window_context->adapter()
        ? m_window_context->adapter()->get_ui_context() : nullptr;
    if (!m_maximized && uictx) {
        uictx->get_position(m_restore_x, m_restore_y);
        m_restore_w = uictx->get_width();
        m_restore_h = uictx->get_height();
    }

    m_maximized = !m_maximized;
    print(MES::_log, "<Titlebar> 切换最大化: " + std::string(m_maximized ? "是" : "否"));
    m_window_context->set_fullscreen(m_maximized);

    // 还原：显式恢复保存的原位置与尺寸，并触发 scene 重排
    if (!m_maximized && m_restore_w > 0 && m_restore_h > 0) {
        m_window_context->set_position(m_restore_x, m_restore_y);
        m_window_context->on_resize(m_restore_w, m_restore_h);
    }
}

void window_titlebar::on_close() {
    print(MES::_log, "<Titlebar> 关闭窗口");
    if (m_window_context) {
        m_window_context->on_close();
        window_manager::get().close_window(m_window_id);
    }
}

void window_titlebar::show_system_menu(int x, int y) {
    print(MES::_log, "<Titlebar> 显示系统菜单 at (" + std::to_string(x) + ", " + std::to_string(y) + ")");
    // TODO: 实现实际的系统菜单 popup
    // 菜单项：还原(R)、移动(M)、大小(S)、最小化(N)、最大化(X)、关闭(C)
}

void window_titlebar::start_drag(int mouse_x, int mouse_y) {
    m_dragging = true;
    m_drag_offset_x = mouse_x;
    m_drag_offset_y = mouse_y;
    print(MES::_log, "<Titlebar> 开始拖拽窗口");
}

int window_titlebar::hit_test_resize(int mx, int my) const {
    const int handle_size = 6;
    int edge = 0;

    if (mx < bounds_.x + handle_size) edge |= 1;
    if (mx >= bounds_.x + bounds_.width - handle_size) edge |= 2;
    if (my < bounds_.y + handle_size) edge |= 4;
    if (my >= bounds_.y + bounds_.height - handle_size) edge |= 8;

    return edge;
}

} // namespace ui
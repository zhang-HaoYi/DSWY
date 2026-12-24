#pragma once

/**
 * @file container.h
 * @brief 通用容器控件 - 无标题栏，支持滚动裁剪
 *
 * terminal_container：继承 terminal_widget 基类，提供滚动偏移、
 * 自定义背景色、子控件滚动渲染（带边界裁剪）和滚动条显示。
 * 与 terminal_panel 不同：无边框/标题栏，专注内容滚动容器场景。
 */

#include "widget.h"
#include "../primitives.h"
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 通用容器控件（无标题栏，支持滚动裁剪）
class terminal_container : public terminal_widget {
public:
    terminal_container() = default;
    explicit terminal_container(const rect& r) { set_bounds(r); }

    // ===== 滚动支持 =====
    void set_scroll_offset(int y) {
        scroll_y_ = (std::max)(0, y);
        clamp_scroll();
    }
    int scroll_offset() const { return scroll_y_; }
    void scroll_up(int delta = 1) {
        scroll_y_ = (std::max)(0, scroll_y_ - delta);
    }
    void scroll_down(int delta = 1) {
        scroll_y_ += delta;
        clamp_scroll();
    }
    void scroll_to_top() { scroll_y_ = 0; }
    void scroll_to_bottom() { scroll_y_ = (std::max)(0, content_height_ - visible_height()); }
    void set_content_height(int h) { content_height_ = h; clamp_scroll(); }
    int content_height() const { return content_height_; }
    bool needs_scrollbar() const { return content_height_ > visible_height(); }

    // ===== 背景色 =====
    void set_bg_color(terminal_color c) { bg_color_ = c; has_custom_bg_ = true; }
    void reset_bg_color() { has_custom_bg_ = false; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        for (auto& c : children())
            if (c) c->update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        terminal_color bg = has_custom_bg_ ? bg_color_ : pal.bg;

        // 填充背景
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, bg});

        // 渲染子控件（带滚动偏移和边界裁剪）
        content_height_ = 0;
        int child_y = b.y - scroll_y_;
        for (auto& c : children()) {
            if (!c || !c->is_visible()) continue;
            rect cb = c->get_bounds();
            if (cb.is_empty()) continue;

            // 计算渲染位置：水平固定于容器左侧，垂直应用滚动偏移
            int render_x = b.x + cb.x;
            int render_y = child_y + cb.y;
            int render_w = cb.width;
            int render_h = cb.height;

            // 保存原始 bounds 以便恢复
            rect original_bounds = c->get_bounds();

            // 边界裁剪：将子控件裁剪到容器可视区域内
            if (render_y < b.y) {
                int clipped = b.y - render_y;
                render_y = b.y;
                render_h -= clipped;
            }
            if (render_y + render_h > b.y + b.height) {
                render_h = b.y + b.height - render_y;
            }

            // 水平裁剪：确保不超出容器右边界（滚动条预留宽度）
            int max_x = needs_scrollbar() ? b.x + b.width - 1 : b.x + b.width;
            if (render_x + render_w > max_x) {
                render_w = max_x - render_x;
            }
            if (render_x < b.x) {
                int clipped = b.x - render_x;
                render_x = b.x;
                render_w -= clipped;
            }

            // 仅当裁剪后仍有可见区域时才渲染
            if (render_w > 0 && render_h > 0) {
                rect render_rect = {render_x, render_y, render_w, render_h};
                c->set_bounds(render_rect);
                c->render(cvs);
            }

            // 恢复子控件原始 bounds（避免修改外部状态）
            c->set_bounds(original_bounds);

            child_y += cb.height;
            content_height_ += cb.height;
        }

        // 绘制滚动条（如果需要）
        if (needs_scrollbar()) {
            render_scrollbar(cvs, b);
        }
    }

    // ===== 鼠标事件（基类无 handle_mouse 虚函数，此处为本控件自有接口） =====
    bool handle_mouse(int x, int y, bool pressed) {
        if (!is_enabled() || !is_visible()) return false;
        const rect& b = get_bounds();
        if (!b.contains(x, y)) return false;

        if (pressed) {
            // 简单的点击滚动
            scroll_down(3);
            return true;
        }
        return false;
    }

    // ===== 键盘事件 =====
    bool handle_key(int key) override {
        if (!is_enabled()) return false;
        // Page Up / Page Down 滚动
        const rect& b = get_bounds();
        int page = (std::max)(1, b.height - 1);
        if (key == 0x0107) { scroll_up(page); return true; }   // PAGE_UP
        if (key == 0x0108) { scroll_down(page); return true; } // PAGE_DOWN
        if (key == 0x0105) { scroll_to_top(); return true; }   // HOME
        if (key == 0x0106) { scroll_to_bottom(); return true; } // END
        if (key == terminal_ui_manager::kMouseWheelUpKey) { scroll_up(3); return true; }
        if (key == terminal_ui_manager::kMouseWheelDownKey) { scroll_down(3); return true; }
        return false;
    }

    /// @brief 统一鼠标入口：滚轮滚动、点击滚动、move 驱动悬浮态
    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible() || !bounds.contains(m.x, m.y)) {
            set_hovered(false);
            return false;
        }
        if (m.type == terminal_mouse_event::kind::move) {
            set_hovered(true);
            return true;
        }
        if (m.type == terminal_mouse_event::kind::wheel) {
            if (m.wheel_delta >= 0) scroll_up(3);
            else scroll_down(3);
            return true;
        }
        const bool pressed = (m.type == terminal_mouse_event::kind::press ||
                              m.type == terminal_mouse_event::kind::double_click);
        return handle_mouse(m.x, m.y, pressed);
    }

private:
    int scroll_y_ = 0;
    int content_height_ = 0;
    bool has_custom_bg_ = false;
    terminal_color bg_color_{};

    int visible_height() const {
        return get_bounds().height;
    }

    void clamp_scroll() {
        int max_scroll = (std::max)(0, content_height_ - visible_height());
        scroll_y_ = (std::min)(scroll_y_, max_scroll);
    }

    void render_scrollbar(canvas& cvs, const rect& b) {
        const auto& pal = palette();
        int scrollbar_x = b.x + b.width - 1;
        int scrollbar_h = b.height;
        int max_scroll = content_height_ - b.height;
        if (max_scroll <= 0) return;

        int thumb_h = (std::max)(1, scrollbar_h * b.height / content_height_);
        int thumb_y = b.y + (scrollbar_h - thumb_h) * scroll_y_ / max_scroll;

        // 轨道
        for (int y = b.y; y < b.y + scrollbar_h; ++y)
            cvs.set_cell(scrollbar_x, y, cell{U'\u2502', pal.dim, pal.bg});

        // 滑块
        for (int y = thumb_y; y < thumb_y + thumb_h && y < b.y + scrollbar_h; ++y)
            cvs.set_cell(scrollbar_x, y, cell{U'\u2588', pal.accent, pal.bg});
    }
};

} // namespace terminal
} // namespace ui
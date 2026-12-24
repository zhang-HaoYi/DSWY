#pragma once

/**
 * @file scroll_view.h
 * @brief 滚动视图控件 - 支持内容滚动和视口裁剪
 *
 * 继承 terminal_widget 基类，提供可滚动的内容容器。
 * 支持键盘滚动（Page Up/Down、Home/End、Up/Down）、
 * 鼠标点击滚动条定位、滚动条显示与样式自定义。
 *
 * 视口裁剪通过填充背景 + 条件渲染实现（canvas 无原生 clip）。
 */

#include "widget.h"
#include "../primitives.h"
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 滚动视图控件
class terminal_scroll_view : public terminal_widget {
public:
    terminal_scroll_view() = default;
    explicit terminal_scroll_view(const rect& r) { set_bounds(r); }

    // ===== 滚动控制 =====

    void set_content_height(int h) { content_height_ = h; }
    int content_height() const { return content_height_; }

    void set_scroll_y(int y) {
        scroll_y_ = std::clamp(y, 0, (std::max)(0, content_height_ - get_bounds().height));
    }
    int scroll_y() const { return scroll_y_; }

    void scroll_to_top() { scroll_y_ = 0; }
    void scroll_to_bottom() { scroll_y_ = (std::max)(0, content_height_ - get_bounds().height); }
    void scroll_up(int delta = 1) { set_scroll_y(scroll_y_ - delta); }
    void scroll_down(int delta = 1) { set_scroll_y(scroll_y_ + delta); }
    void scroll_page_up() { scroll_up(get_bounds().height); }
    void scroll_page_down() { scroll_down(get_bounds().height); }

    // ===== 滚动条样式 =====

    void set_show_scrollbar(bool show) { show_scrollbar_ = show; }
    bool show_scrollbar() const { return show_scrollbar_; }

    void set_scrollbar_width(int w) { scrollbar_width_ = std::clamp(w, 1, 3); }
    int scrollbar_width() const { return scrollbar_width_; }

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
        int content_w = b.width - (show_scrollbar_ ? scrollbar_width_ : 0);
        if (content_w <= 0) return;

        // 内容视口区域
        rect viewport{b.x, b.y, content_w, b.height};

        // 1. 用背景色填充视口，覆盖上一帧可能残留的内容
        for (int y = viewport.y; y < viewport.y + viewport.height; ++y)
            for (int x = viewport.x; x < viewport.x + viewport.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, pal.bg});

        // 2. 渲染子控件（带滚动偏移，跳过视口外的控件）
        for (auto& c : children()) {
            if (!c || !c->is_visible()) continue;
            rect cb = c->get_bounds();
            int render_y = cb.y - scroll_y_;

            // 跳过完全在视口上方或下方的子控件
            if (render_y + cb.height <= viewport.y) continue;
            if (render_y >= viewport.y + viewport.height) continue;

            rect render_rect = {viewport.x + cb.x, render_y, cb.width, cb.height};
            c->set_bounds(render_rect);
            c->render(cvs);
        }

        // 3. 渲染滚动条
        if (show_scrollbar_ && content_height_ > b.height) {
            render_scrollbar(cvs, b);
        }
    }

    // ===== 键盘事件 =====

    // 键码常量（与 key:: 命名空间 / terminal_ui_manager 一致）
    static constexpr int KEY_UP        = 0x0100;
    static constexpr int KEY_DOWN      = 0x0101;
    static constexpr int KEY_PAGE_UP   = 0x0107;
    static constexpr int KEY_PAGE_DOWN = 0x0108;
    static constexpr int KEY_HOME      = 0x0105;
    static constexpr int KEY_END       = 0x0106;

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;

        switch (key_code) {
            case KEY_PAGE_UP:   scroll_page_up();    return true;
            case KEY_PAGE_DOWN: scroll_page_down();  return true;
            case KEY_HOME:      scroll_to_top();     return true;
            case KEY_END:       scroll_to_bottom();  return true;
            case KEY_UP:        scroll_up(3);        return true;
            case KEY_DOWN:      scroll_down(3);      return true;
            case terminal_ui_manager::kMouseWheelUpKey:
                scroll_up(3); return true;
            case terminal_ui_manager::kMouseWheelDownKey:
                scroll_down(3); return true;
        }
        return false;
    }

    // ===== 鼠标事件 =====

    /// @brief 处理鼠标事件（外部调用，非 virtual override）
    /// @param x 屏幕字符格 x 坐标
    /// @param y 屏幕字符格 y 坐标
    /// @param pressed 是否为按下事件
    /// @return true 表示消费了该事件
    bool handle_mouse(int x, int y, bool pressed) {
        if (!is_enabled() || !is_visible()) return false;
        const rect& b = get_bounds();
        if (!b.contains(x, y)) return false;

        if (pressed) {
            // 点击滚动条区域直接定位
            if (show_scrollbar_ && content_height_ > b.height
                && x >= b.x + b.width - scrollbar_width_) {
                float ratio = static_cast<float>(y - b.y) / b.height;
                set_scroll_y(static_cast<int>(ratio * content_height_));
                return true;
            }
        }
        return false;
    }

    /// @brief 统一鼠标入口：滚轮滚动、点击滚动条定位、move 驱动悬浮态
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
    int content_height_ = 0;
    int scroll_y_ = 0;
    bool show_scrollbar_ = true;
    int scrollbar_width_ = 1;

    /// @brief 绘制滚动条轨道与滑块
    void render_scrollbar(canvas& cvs, const rect& b) {
        const auto& pal = palette();
        int scrollbar_x = b.x + b.width - scrollbar_width_;
        int scrollbar_h = b.height;

        // 计算滑块大小和位置
        int thumb_h = (std::max)(1, scrollbar_h * b.height / content_height_);
        int max_scroll = (std::max)(1, content_height_ - b.height);
        int thumb_y = b.y + static_cast<int>(
            static_cast<float>(scroll_y_) / max_scroll * (scrollbar_h - thumb_h));

        // 绘制轨道
        for (int y = b.y; y < b.y + scrollbar_h; ++y)
            for (int x = scrollbar_x; x < scrollbar_x + scrollbar_width_; ++x)
                cvs.set_cell(x, y, cell{U'\u2502', pal.dim, pal.bg});

        // 绘制滑块
        for (int y = thumb_y; y < thumb_y + thumb_h && y < b.y + scrollbar_h; ++y)
            for (int x = scrollbar_x; x < scrollbar_x + scrollbar_width_; ++x)
                cvs.set_cell(x, y, cell{U'\u2588', pal.accent, pal.bg});
    }
};

} // namespace terminal
} // namespace ui
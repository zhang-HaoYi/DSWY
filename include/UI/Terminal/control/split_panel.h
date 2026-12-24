#pragma once

/**
 * @file split_panel.h
 * @brief 分割面板控件 - 支持左右/上下分割，可拖拽分割条
 */

#include "widget.h"
#include "../primitives.h"

namespace ui {
namespace terminal {

/// @brief 分割面板控件
class terminal_split_panel : public terminal_widget {
public:
    enum class split_direction { horizontal, vertical };

    terminal_split_panel() = default;
    explicit terminal_split_panel(const rect& r) { set_bounds(r); }

    // ===== 方向与比例 =====
    void set_direction(split_direction d) { direction_ = d; }
    split_direction direction() const { return direction_; }

    void set_split_ratio(float ratio) { split_ratio_ = std::clamp(ratio, 0.1f, 0.9f); }
    float split_ratio() const { return split_ratio_; }

    // ===== 子面板访问 =====
    void set_first_panel(terminal_widget* p) { first_ = p; }
    void set_second_panel(terminal_widget* p) { second_ = p; }
    terminal_widget* first_panel() const { return first_; }
    terminal_widget* second_panel() const { return second_; }

    // ===== 分割条样式 =====
    void set_splitter_char(char32_t ch) { splitter_char_ = ch; }
    void set_splitter_color(terminal_color c) { splitter_color_ = c; has_custom_color_ = true; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        if (first_) first_->update(delta_ms);
        if (second_) second_->update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        terminal_color sp_color = has_custom_color_ ? splitter_color_ : pal.accent;

        rect first_rect, second_rect, splitter_rect;
        calculate_rects(b, first_rect, second_rect, splitter_rect);

        // 渲染分割条
        render_splitter(cvs, splitter_rect, sp_color);

        // 渲染两个面板
        if (first_) {
            first_->set_bounds(first_rect);
            first_->render(cvs);
        }
        if (second_) {
            second_->set_bounds(second_rect);
            second_->render(cvs);
        }
    }

    // ===== 鼠标事件（拖拽分割条）=====
    // 注意：terminal_widget 基类无 handle_mouse 虚函数，此处为本控件自有接口
    bool handle_mouse(int x, int y, bool pressed) {
        if (!is_enabled() || !is_visible()) return false;
        const rect& b = get_bounds();
        if (!b.contains(x, y)) return false;

        if (pressed && !dragging_) {
            // 检查是否点击了分割条区域
            rect splitter_rect;
            rect first_rect, second_rect;
            calculate_rects(b, first_rect, second_rect, splitter_rect);
            
            if (splitter_rect.contains(x, y)) {
                dragging_ = true;
                drag_start_ = (direction_ == split_direction::horizontal) ? x : y;
                drag_ratio_start_ = split_ratio_;
                return true;
            }
        } else if (!pressed) {
            dragging_ = false;
        } else if (dragging_) {
            // 拖拽中
            int delta = (direction_ == split_direction::horizontal) ? 
                       (x - drag_start_) : (y - drag_start_);
            int total = (direction_ == split_direction::horizontal) ? b.width : b.height;
            if (total > 0) {
                split_ratio_ = std::clamp(drag_ratio_start_ + (float)delta / total, 0.1f, 0.9f);
            }
            return true;
        }
        return false;
    }

    /// @brief 统一鼠标入口：分割条拖拽与子面板鼠标分发
    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible() || !bounds.contains(m.x, m.y)) {
            set_hovered(false);
            return false;
        }
        const bool pressed = (m.type == terminal_mouse_event::kind::press ||
                              m.type == terminal_mouse_event::kind::double_click);
        if (m.type == terminal_mouse_event::kind::move) {
            set_hovered(true);
        }
        rect first_rect, second_rect, splitter_rect;
        calculate_rects(bounds, first_rect, second_rect, splitter_rect);
        if (splitter_rect.contains(m.x, m.y) || dragging_) {
            return handle_mouse(m.x, m.y, pressed);
        }
        if (first_ && first_rect.contains(m.x, m.y)) {
            return first_->handle_mouse(m, first_rect);
        }
        if (second_ && second_rect.contains(m.x, m.y)) {
            return second_->handle_mouse(m, second_rect);
        }
        return false;
    }

private:
    split_direction direction_ = split_direction::vertical;
    float split_ratio_ = 0.5f;
    terminal_widget* first_ = nullptr;
    terminal_widget* second_ = nullptr;
    char32_t splitter_char_ = U'│';
    terminal_color splitter_color_{};
    bool has_custom_color_ = false;

    bool dragging_ = false;
    int drag_start_ = 0;
    float drag_ratio_start_ = 0.5f;

    void calculate_rects(const rect& b, rect& first, rect& second, rect& splitter) {
        if (direction_ == split_direction::vertical) {
            int split_x = b.x + (int)(b.width * split_ratio_);
            first = {b.x, b.y, split_x - b.x, b.height};
            splitter = {split_x, b.y, 1, b.height};
            second = {split_x + 1, b.y, b.x + b.width - split_x - 1, b.height};
        } else {
            int split_y = b.y + (int)(b.height * split_ratio_);
            first = {b.x, b.y, b.width, split_y - b.y};
            splitter = {b.x, split_y, b.width, 1};
            second = {b.x, split_y + 1, b.width, b.y + b.height - split_y - 1};
        }
    }

    void render_splitter(canvas& cvs, const rect& r, terminal_color color) {
        const auto& pal = palette();
        if (direction_ == split_direction::vertical) {
            for (int y = r.y; y < r.y + r.height; ++y)
                cvs.set_cell(r.x, y, cell{splitter_char_, color, pal.bg});
        } else {
            char32_t h_char = U'─';
            for (int x = r.x; x < r.x + r.width; ++x)
                cvs.set_cell(x, r.y, cell{h_char, color, pal.bg});
        }
    }
};

} // namespace terminal
} // namespace ui
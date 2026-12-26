#pragma once

/**
 * @file tooltip.h
 * @brief 独立悬浮气泡提示控件（Terminal UI）
 *
 * 与 Window UI 的 control::tooltip 属性与行为对称：
 * 悬浮静止达到延时阈值后显示全文；鼠标移动即隐藏；
 * 按窗口左右（含上下）边界钳制，避免气泡被窗口截断。
 */

#include "widget.h"
#include "../text_utils.h"
#include "../../Widget/text_policy.h"
#include <algorithm>
#include <string>

namespace ui {
namespace terminal {

class Tooltip : public terminal_widget {
public:
    void set_text(const std::string& text) override { text_ = text; }
    const std::string& get_text() const override { return text_; }

    void set_delay_ms(int delay_ms) { delay_ms_ = (std::max)(0, delay_ms); }
    int get_delay_ms() const { return delay_ms_; }

    void set_text_policy(const ui::widget::TextPolicy& policy) {
        text_policy_ = policy;
        delay_ms_ = (std::max)(0, policy.tooltip_delay_ms);
    }
    const ui::widget::TextPolicy& get_text_policy() const { return text_policy_; }

    void set_window_bounds(const rect& r) { window_bounds_ = r; }
    const rect& get_window_bounds() const { return window_bounds_; }

    void set_anchor(const point& p) { anchor_ = p; }
    const point& get_anchor() const { return anchor_; }

    void set_padding(int padding) { padding_ = (std::max)(0, padding); }
    int get_padding() const { return padding_; }

    void set_hovered(bool hovered) override {
        if (hovered == hovered_) return;
        terminal_widget::set_hovered(hovered);
        shown_ = false;
        elapsed_ms_ = 0;
    }

    void hide() {
        shown_ = false;
        elapsed_ms_ = 0;
    }

    void on_mouse_motion(int /*x*/, int /*y*/) {
        shown_ = false;
        elapsed_ms_ = 0;
    }

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        if (!is_hovered() || !is_enabled()) {
            shown_ = false;
            elapsed_ms_ = 0;
            return;
        }
        if (shown_) return;
        elapsed_ms_ += (std::max)(0, delta_ms);
        if (elapsed_ms_ >= delay_ms_) shown_ = true;
    }

    bool is_shown() const { return shown_ && is_enabled(); }

    rect get_bubble_rect() const {
        int w = text_utils::string_width(text_) + 2 + padding_ * 2;
        int h = 1 + padding_ * 2;
        int x = anchor_.x;
        int y = anchor_.y + 1;

        if (!window_bounds_.is_empty()) {
            w = (std::min)(w, window_bounds_.width);
            h = (std::min)(h, window_bounds_.height);
            if (y + h > window_bounds_.bottom() + 1) {
                y = anchor_.y - h - 1;
            }
            x = (std::max)(window_bounds_.left(),
                           (std::min)(x, window_bounds_.right() - w + 1));
            y = (std::max)(window_bounds_.top(),
                           (std::min)(y, window_bounds_.bottom() - h + 1));
        }
        return rect{x, y, (std::max)(0, w), (std::max)(0, h)};
    }

    void render(canvas& cvs) override {
        if (!is_shown() || !is_visible()) return;
        const rect b = get_bubble_rect();
        if (b.is_empty()) return;

        const auto& pal = palette();
        cvs.draw_border(b, border_style::rounded, pal.border, pal.bg);
        const int inner_w = (std::max)(0, b.width - 2 - padding_ * 2);
        const auto width_of = [](const std::string& s) {
            return text_utils::string_width(s);
        };
        const std::string display = ui::widget::truncate_with_ellipsis(
            text_, inner_w, text_policy_, width_of);
        cvs.draw_text_bounded(b.x + 1 + padding_, b.y + padding_, inner_w,
                              display, pal.fg, pal.bg);
    }

    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (m.type == terminal_mouse_event::kind::move)
            on_mouse_motion(m.x, m.y);
        return terminal_widget::handle_mouse(m, bounds);
    }

private:
    ui::widget::TextPolicy text_policy_;
    std::string text_;
    int delay_ms_ = ui::widget::kDefaultTooltipDelayMs;
    rect window_bounds_{};
    point anchor_{0, 0};
    int padding_ = 1;
    int elapsed_ms_ = 0;
    bool shown_ = false;
};

/// @brief 终端悬浮气泡调度器：把一个气泡复用到整棵终端控件树
class TooltipManager {
public:
    Tooltip& bubble() { return bubble_; }
    const Tooltip& bubble() const { return bubble_; }

    void set_window_bounds(const rect& r) { bubble_.set_window_bounds(r); }
    const rect& get_window_bounds() const { return bubble_.get_window_bounds(); }

    void handle_mouse(const terminal_mouse_event& m, terminal_widget* root) {
        if (m.type == terminal_mouse_event::kind::move) {
            bubble_.on_mouse_motion(m.x, m.y);
            terminal_widget* target = nullptr;
            rect target_bounds{};
            const std::string full_text = find_hover_target(root, m.x, m.y,
                                                            target, target_bounds);
            if (!full_text.empty()) {
                bubble_.set_text(full_text);
                bubble_.set_anchor(point(target_bounds.x, target_bounds.bottom()));
                bubble_.set_delay_ms(target->get_tooltip_delay_ms());
                bubble_.set_enabled(true);
                bubble_.set_hovered(true);
            } else {
                bubble_.set_hovered(false);
            }
        } else {
            bubble_.hide();
        }
    }

    void update(int delta_ms) { bubble_.update(delta_ms); }
    void render(canvas& cvs) { bubble_.render(cvs); }

private:
    Tooltip bubble_;

    static std::string find_hover_target(terminal_widget* root, int x, int y,
                                         terminal_widget*& target, rect& bounds) {
        target = nullptr;
        bounds = rect{};
        if (!root) return std::string();
        root->for_each([&](terminal_widget& w) {
            if (target || !w.is_enabled() || !w.is_visible() ||
                !w.get_tooltip_enabled()) return;
            const rect b = w.get_bounds();
            if (!b.contains(x, y)) return;
            const std::string text = w.effective_tooltip_text();
            if (!text.empty()) {
                target = &w;
                bounds = b;
            }
        });
        return target ? target->effective_tooltip_text() : std::string();
    }
};

} // namespace terminal
} // namespace ui

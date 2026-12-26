#pragma once

// 独立悬浮气泡提示控件（Window UI）
// 悬浮静止达到延时阈值后显示全文；鼠标移动即隐藏；按窗口左右边界钳制避免被截断。

#include "../base.h"
#include "../../core/text_metrics.h"
#include "../../core/font_manager.h"
#include "../../theme.h"
#include "../../../Widget/text_policy.h"
#include <algorithm>
#include <string>

namespace ui {
namespace control {

class Tooltip : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::tooltip;
    }

    static control_base* create() { return new Tooltip(); }

    control_type get_type() const override { return control_type::tooltip; }

    // 气泡显示的完整文本（与控件截断后的显示文本分离）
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

    void set_hovered(bool hovered) {
        if (hovered == hovered_) return;
        hovered_ = hovered;
        shown_ = false;
        elapsed_ms_ = 0;
    }
    bool is_hovered() const { return hovered_; }

    void hide() {
        shown_ = false;
        elapsed_ms_ = 0;
    }

    // 鼠标只要移动即隐藏气泡并重置静止计时
    void on_mouse_motion(int /*x*/, int /*y*/) {
        shown_ = false;
        elapsed_ms_ = 0;
    }

    void update(float delta_time) override {
        update_ms(static_cast<int>(delta_time * 1000.0f + 0.5f));
    }

    void update_ms(int delta_ms) {
        if (!hovered_ || !enabled_) {
            shown_ = false;
            elapsed_ms_ = 0;
            return;
        }
        if (shown_) return;
        elapsed_ms_ += (std::max)(0, delta_ms);
        if (elapsed_ms_ >= delay_ms_) shown_ = true;
    }

    bool is_shown() const { return shown_ && enabled_; }

    rect get_bubble_rect() const {
        ui_font* font = font_manager::instance().get_default_font();
        const int content_w = text_metrics::text_width(font, text_);
        const int content_h = text_metrics::line_height(font);
        int w = content_w + padding_ * 2;
        int h = content_h + padding_ * 2;
        int x = anchor_.x;
        int y = anchor_.y + 4;   // 默认位于锚点下方

        if (window_bounds_.width > 0 && window_bounds_.height > 0) {
            w = (std::min)(w, window_bounds_.width);
            h = (std::min)(h, window_bounds_.height);
            const int max_x = window_bounds_.get_right() - w;
            const int max_y = window_bounds_.get_bottom() - h;
            if (y + h > window_bounds_.get_bottom()) {
                y = anchor_.y - h - 4;   // 下方空间不足时翻到上方
            }
            x = (std::max)(window_bounds_.x, (std::min)(x, max_x));
            y = (std::max)(window_bounds_.y, (std::min)(y, max_y));
        }
        return rect(x, y, (std::max)(0, w), (std::max)(0, h));
    }

    void render(ui_renderer* renderer) override {
        if (!is_shown() || !renderer) return;
        const rect b = get_bubble_rect();
        if (b.width <= 0 || b.height <= 0) return;

        auto& pal = theme_manager::get().palette();
        renderer->draw_rounded_rect(b, 4, pal.surface_variant, pal.outline, 1);

        ui_font* font = font_manager::instance().get_default_font();
        const int inner_w = (std::max)(0, b.width - padding_ * 2);
        const auto width_of = [font](const std::string& s) {
            return text_metrics::text_width(font, s);
        };
        const std::string display = ui::widget::truncate_with_ellipsis(
            text_, inner_w, text_policy_, width_of);
        renderer->draw_text(display, point(b.x + padding_, b.y + padding_),
                            font, pal.on_surface);
    }

private:
    ui::widget::TextPolicy text_policy_;
    std::string text_;
    int delay_ms_ = ui::widget::kDefaultTooltipDelayMs;
    rect window_bounds_{};
    point anchor_{0, 0};
    int padding_ = 6;
    int elapsed_ms_ = 0;
    bool hovered_ = false;
    bool shown_ = false;
};

// 悬浮气泡调度器：把一个 tooltip 实例复用到整棵控件树，无需各控件各自持有气泡。
class TooltipManager {
public:
    Tooltip& bubble() { return bubble_; }
    const Tooltip& bubble() const { return bubble_; }

    void set_window_bounds(const rect& r) { bubble_.set_window_bounds(r); }
    const rect& get_window_bounds() const { return bubble_.get_window_bounds(); }
    void set_delay_ms(int delay_ms) { bubble_delay_ms_ = (std::max)(0, delay_ms); }
    int get_delay_ms() const { return bubble_delay_ms_; }

    void set_external_hover(const rect& r, const std::string& text) {
        external_hover_active_ = true;
        external_hover_bounds_ = r;
        external_hover_text_ = text;
    }
    void clear_external_hover() { external_hover_active_ = false; }

    void handle_event(ui_event& e, control_base* root) {
        std::vector<control_base*> roots;
        if (root) roots.push_back(root);
        handle_event(e, roots);
    }

    template<typename RootContainer>
    void handle_event(ui_event& e, const RootContainer& roots) {
        auto* m = e.mouse();
        if (!m) return;
        if (e.type == ui_event_type::mouse_motion) {
            bubble_.on_mouse_motion(m->x, m->y);
            rect target_bounds{};
            std::string full_text;
            if (external_hover_active_ && external_hover_bounds_.contains(m->x, m->y)) {
                full_text = external_hover_text_;
                target_bounds = external_hover_bounds_;
                bubble_delay_ms_ = ui::widget::kDefaultTooltipDelayMs;
            } else {
                control_base* target = nullptr;
                full_text = find_hover_target(roots, m->x, m->y, target, target_bounds);
            }
            if (!full_text.empty()) {
                bubble_.set_text(full_text);
                bubble_.set_anchor(point(target_bounds.x, target_bounds.get_bottom()));
                bubble_.set_delay_ms(bubble_delay_ms_);
                bubble_.set_enabled(true);
                bubble_.set_hovered(true);
            } else {
                bubble_.set_hovered(false);
            }
        } else if (e.type == ui_event_type::mouse_button_down ||
                   e.type == ui_event_type::mouse_button_up ||
                   e.type == ui_event_type::mouse_wheel) {
            bubble_.hide();
        }
    }

    void update(float delta_time) { bubble_.update(delta_time); }
    void render(ui_renderer* renderer) { bubble_.render(renderer); }

private:
    Tooltip bubble_;
    int bubble_delay_ms_ = ui::widget::kDefaultTooltipDelayMs;
    bool external_hover_active_ = false;
    rect external_hover_bounds_{};
    std::string external_hover_text_;

    template<typename RootContainer>
    std::string find_hover_target(const RootContainer& roots, int x, int y,
                                  control_base*& target, rect& bounds) {
        target = nullptr;
        bounds = rect{};
        const auto inspect = [&](control_base* c) {
            if (target || !c || !c->is_enabled() || !c->is_visible()) return;
            if (!c->get_tooltip_enabled()) return;
            const rect b = c->get_bounds();
            if (!b.contains(x, y)) return;
            const std::string text = c->effective_tooltip_text();
            if (!text.empty()) {
                target = c;
                bounds = b;
                bubble_delay_ms_ = c->get_tooltip_delay_ms();
            }
        };
        for (auto* root : roots) {
            if (!root) continue;
            inspect(root);
            root->for_each_child([&](control_base* c, int) { inspect(c); });
        }
        return target ? target->effective_tooltip_text() : std::string();
    }
};

} // namespace control
} // namespace ui

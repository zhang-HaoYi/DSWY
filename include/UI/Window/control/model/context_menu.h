#pragma once

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../theme.h"
#include "../../core/text_metrics.h"
#include <functional>
#include <string>
#include <vector>

namespace ui {
namespace control {

struct menu_item {
    std::string text;
    std::function<void()> callback;
    color text_color = color::transparent();  // 运行时取 theme.on_surface
    color icon_color = color::transparent();
    int icon_id = -1;
    int user_param = 0;
    bool enabled = true;
    bool is_separator = false;
    std::string shortcut;
};

class context_menu : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::context_menu;
    }
    
    static control_base* create() { return new context_menu(); }

    context_menu() {
        visible_ = false;
        bounds_ = rect(0, 0, 200, 0);
    }

    control_type get_type() const override {
        return control_type::context_menu;
    }

    // 完整配置添加菜单项
    void add_item(const menu_item& item) {
        items_.push_back(item);
        update_size();
    }

    // 快捷模式：文本+回调+快捷键
    void add_item(const std::string& text, std::function<void()> callback, const std::string& shortcut = "") {
        menu_item item;
        item.text = text;
        item.callback = std::move(callback);
        item.shortcut = shortcut;
        items_.push_back(item);
        update_size();
    }

    // 通用添加（快捷模式的别名，向后兼容）
    void add_action(const std::string& text, std::function<void()> callback, const std::string& shortcut = "") {
        add_item(text, std::move(callback), shortcut);
    }

    void add_separator() {
        menu_item sep;
        sep.is_separator = true;
        items_.push_back(sep);
        update_size();
    }

    void clear_items() {
        items_.clear();
        item_rects_.clear();
        scroll_offset_ = 0;
    }

    void show_at(int x, int y) {
        position_x_ = x;
        position_y_ = y;
        visible_ = true;
        update_position();
    }

    void hide() {
        visible_ = false;
        scroll_offset_ = 0;
    }

    bool is_visible() const { return visible_; }

    void set_max_visible_items(int count) { max_visible_items_ = count; }
    void set_window_bounds(int width, int height) {
        window_width_ = width;
        window_height_ = height;
    }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        update_position();

        auto& pal = theme_manager::get().palette();
        renderer->set_blend_mode(blend_mode::alpha);
        renderer->draw_rounded_rect(bounds_, 4, pal.surface, pal.outline, 1);

        int visible_count = (std::min)(static_cast<int>(items_.size()), max_visible_items_);
        int start_idx = scroll_offset_;
        int end_idx = (std::min)(start_idx + visible_count, static_cast<int>(items_.size()));

        int y = bounds_.y + 2;
        for (int i = start_idx; i < end_idx; ++i) {
            const auto& item = items_[i];
            rect item_rect(bounds_.x + 2, y, bounds_.width - 4, item_height_);

            if (item.is_separator) {
                renderer->draw_line(point(bounds_.x + 8, y + item_height_ / 2),
                                   point(bounds_.x + bounds_.width - 8, y + item_height_ / 2),
                                   pal.outline, 1);
            } else {
                bool is_hovered = (i == hovered_index_);

                if (is_hovered && item.enabled) {
                    renderer->draw_rounded_rect(item_rect, 2, pal.surface_variant, color::transparent(), 0);
                }

                if (item.icon_id >= 0 && item.icon_color != color::transparent()) {
                    rect icon_rect(item_rect.x + 8, item_rect.y + 4, 14, 14);
                    renderer->draw_rect(icon_rect, item.icon_color, color::transparent(), 0);
                }

                int text_x = item_rect.x + (item.icon_id >= 0 ? 28 : 10);
                color text_clr = item.enabled ? (item.text_color.a > 0 ? item.text_color : pal.on_surface) : pal.on_surface_variant;
                int text_baseline_y = item_rect.y + item_height_ / 2;
                auto* fnt = font_manager::instance().get_default_font();
                if (fnt) {
                    text_baseline_y = item_rect.y + (item_height_ + fnt->get_ascent() - fnt->get_descent()) / 2;
                }
                renderer->draw_text(item.text, point(text_x, text_baseline_y), fnt, text_clr);

                if (!item.shortcut.empty()) {
                    int shortcut_x = bounds_.x + bounds_.width - text_metrics::text_width(fnt, item.shortcut) - 10;
                    renderer->draw_text(item.shortcut, point(shortcut_x, text_baseline_y), fnt, pal.on_surface_variant);
                }
            }

            y += item_height_;
        }

        if (static_cast<int>(items_.size()) > max_visible_items_) {
            render_scrollbar(renderer);
        }
    }

    bool handle_event(ui_event& e) override {
        if (!visible_) return false;

        if (e.type == ui_event_type::mouse_wheel) {
            auto* m = e.mouse();
            if (m) {
                scroll_offset_ -= m->wheel_y;
                int max_scroll = (std::max)(0, static_cast<int>(items_.size()) - max_visible_items_);
                scroll_offset_ = std::clamp(scroll_offset_, 0, max_scroll);
            }
            return true;
        }

        if (e.type == ui_event_type::mouse_motion) {
            auto* m = e.mouse();
            if (m) update_hovered_item(m->x, m->y);
            return true;
        }

        if (e.type == ui_event_type::mouse_button_down) {
            auto* m = e.mouse();
            if (!m) return false;
            if (!bounds_.contains(m->x, m->y)) {
                hide();
                return true;
            }

            int clicked_idx = get_item_at_position(m->x, m->y);
            if (clicked_idx >= 0 && clicked_idx < static_cast<int>(items_.size())) {
                const auto& item = items_[clicked_idx];
                if (!item.is_separator && item.enabled && item.callback) {
                    item.callback();
                }
                hide();
            }
            return true;
        }

        if (e.type == ui_event_type::key_down) {
            auto* k = e.key();
            if (!k) return false;
            auto key = static_cast<ui_key_code>(k->key_code);
            if (key == ui_key_code::escape) {
                hide();
                return true;
            }
            if (key == ui_key_code::up) {
                navigate_up();
                return true;
            }
            if (key == ui_key_code::down) {
                navigate_down();
                return true;
            }
            if (key == ui_key_code::enter) {
                if (hovered_index_ >= 0 && hovered_index_ < static_cast<int>(items_.size())) {
                    const auto& item = items_[hovered_index_];
                    if (!item.is_separator && item.enabled && item.callback) {
                        item.callback();
                    }
                    hide();
                }
                return true;
            }
        }

        return true;
    }

    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font("default", 16, font);
    }
    ui_font* get_font() const { return font_manager::instance().get_default_font(); }

private:
    std::vector<menu_item> items_;
    std::vector<rect> item_rects_;
    int item_height_ = 26;
    int max_visible_items_ = 10;
    int scroll_offset_ = 0;
    int hovered_index_ = -1;
    int position_x_ = 0;
    int position_y_ = 0;
    int window_width_ = 800;
    int window_height_ = 600;

    void update_size() {
        auto* fnt = font_manager::instance().get_default_font();
        int max_text_width = 0;
        for (const auto& item : items_) {
            int w = text_metrics::text_width(fnt, item.text) + 20;
            if (!item.shortcut.empty()) {
                w += text_metrics::text_width(fnt, item.shortcut) + 20;
            }
            max_text_width = (std::max)(max_text_width, w);
        }
        bounds_.width = (std::max)(150, max_text_width);

        int visible_count = (std::min)(static_cast<int>(items_.size()), max_visible_items_);
        bounds_.height = visible_count * item_height_ + 4;
    }

    void update_position() {
        int x = position_x_;
        int y = position_y_;

        if (x + bounds_.width > window_width_) {
            x = window_width_ - bounds_.width - 4;
        }
        if (y + bounds_.height > window_height_) {
            y = window_height_ - bounds_.height - 4;
        }
        if (x < 4) x = 4;
        if (y < 4) y = 4;

        bounds_.x = x;
        bounds_.y = y;
    }

    void update_hovered_item(int mx, int my) {
        hovered_index_ = get_item_at_position(mx, my);
    }

    int get_item_at_position(int mx, int my) const {
        if (!bounds_.contains(mx, my)) return -1;

        int relative_y = my - bounds_.y - 2;
        int idx = relative_y / item_height_ + scroll_offset_;

        if (idx >= 0 && idx < static_cast<int>(items_.size())) {
            return idx;
        }
        return -1;
    }

    void navigate_up() {
        int start = hovered_index_ > 0 ? hovered_index_ - 1 : static_cast<int>(items_.size()) - 1;
        for (int i = start; i >= 0; --i) {
            if (!items_[i].is_separator && items_[i].enabled) {
                hovered_index_ = i;
                ensure_visible(i);
                return;
            }
        }
    }

    void navigate_down() {
        int start = hovered_index_ >= 0 && hovered_index_ < static_cast<int>(items_.size()) - 1 ? hovered_index_ + 1 : 0;
        for (int i = start; i < static_cast<int>(items_.size()); ++i) {
            if (!items_[i].is_separator && items_[i].enabled) {
                hovered_index_ = i;
                ensure_visible(i);
                return;
            }
        }
    }

    void ensure_visible(int idx) {
        if (idx < scroll_offset_) {
            scroll_offset_ = idx;
        } else if (idx >= scroll_offset_ + max_visible_items_) {
            scroll_offset_ = idx - max_visible_items_ + 1;
        }
    }

    void render_scrollbar(ui_renderer* renderer) {
        auto& pal = theme_manager::get().palette();
        int total_items = static_cast<int>(items_.size());
        int track_h = bounds_.height - 4;
        int thumb_h = (std::max)(16, track_h * max_visible_items_ / total_items);
        int max_scroll = total_items - max_visible_items_;
        int thumb_y = bounds_.y + 2 + (track_h - thumb_h) * scroll_offset_ / (std::max)(1, max_scroll);

        rect track_rect(bounds_.x + bounds_.width - 6, bounds_.y + 2, 4, track_h);
        renderer->draw_rect(track_rect, pal.outline_variant, color::transparent(), 0);

        rect thumb_rect(bounds_.x + bounds_.width - 6, thumb_y, 4, thumb_h);
        renderer->draw_rect(thumb_rect, pal.outline, color::transparent(), 0);
    }
};

}
}

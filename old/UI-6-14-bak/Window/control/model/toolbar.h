#pragma once

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../theme.h"
#include <functional>
#include <string>
#include <vector>

namespace ui {
namespace control {

struct toolbar_item {
    std::string text;
    std::function<void()> callback;
    int width = 0;
    bool is_active = false;
    bool enabled = true;
    color bg_color = color::transparent();        // 从主题取 surface_variant
    color active_color = color::transparent();    // 从主题取 primary
    color text_color = color::transparent();      // 从主题取 on_surface
    color disabled_color = color::transparent();  // 从主题取 on_surface_variant
    std::string tooltip;
};

class toolbar : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::toolbar;
    }
    
    static control_base* create() { return new toolbar(); }

    toolbar() {
        bounds_ = rect(0, 0, 800, 40);
    }

    control_type get_type() const override {
        return control_type::toolbar;
    }

    void add_item(const toolbar_item& item) {
        toolbar_item adjusted = item;
        if (adjusted.width <= 0) {
            adjusted.width = static_cast<int>(item.text.size() * 10 + 20);
        }
        items_.push_back(adjusted);
        update_layout();
    }

    void add_separator(int width = 8) {
        toolbar_item sep;
        sep.text = "";
        sep.width = width;
        sep.enabled = false;
        items_.push_back(sep);
        update_layout();
    }

    void clear_items() {
        items_.clear();
        item_rects_.clear();
    }

    void set_item_active(size_t index, bool active) {
        if (index < items_.size()) {
            items_[index].is_active = active;
        }
    }

    void set_item_enabled(size_t index, bool enabled) {
        if (index < items_.size()) {
            items_[index].enabled = enabled;
        }
    }

    void set_item_text(size_t index, const std::string& text) {
        if (index < items_.size()) {
            items_[index].text = text;
            items_[index].width = static_cast<int>(text.size() * 10 + 20);
            update_layout();
        }
    }

    size_t get_item_count() const { return items_.size(); }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        auto& pal = theme_manager::get().palette();
        renderer->draw_rect(bounds_, pal.surface_variant, pal.outline_variant, 1);

        for (size_t i = 0; i < items_.size() && i < item_rects_.size(); ++i) {
            const auto& item = items_[i];
            const auto& rect = item_rects_[i];

            if (item.text.empty()) {
                int sep_x = rect.x + rect.width / 2;
                renderer->draw_line(point(sep_x, rect.y + 6), point(sep_x, rect.y + rect.height - 6), pal.outline, 1);
                continue;
            }

            // 颜色解析：用户显式设置则优先，否则从主题取
            color bg;
            if (item.is_active)
                bg = item.active_color.a > 0 ? item.active_color : pal.primary;
            else if (!item.enabled)
                bg = pal.surface;
            else
                bg = item.bg_color.a > 0 ? item.bg_color : pal.surface_variant;

            color border = item.is_active ? pal.primary.lighter(0.3f) : pal.outline;
            color text_clr = item.enabled
                ? (item.text_color.a > 0 ? item.text_color : pal.on_surface)
                : (item.disabled_color.a > 0 ? item.disabled_color : pal.on_surface_variant);

            renderer->draw_rect(rect, bg, border, 1);

            int text_x = rect.x + (rect.width - static_cast<int>(item.text.size() * 9)) / 2;
            renderer->draw_text(item.text, point(text_x, rect.y + 6), font_manager::instance().get_default_font(), text_clr);
        }
    }

    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        auto* m = e.mouse();
        if (!m) return false;

        if (e.type == ui_event_type::mouse_button_down) {
            if (!bounds_.contains(m->x, m->y)) return false;

            for (size_t i = 0; i < items_.size() && i < item_rects_.size(); ++i) {
                const auto& item = items_[i];
                const auto& rect = item_rects_[i];

                if (rect.contains(m->x, m->y) && item.enabled && item.callback) {
                    item.callback();
                    return true;
                }
            }
        }

        if (e.type == ui_event_type::mouse_motion) {
            hovered_index_ = -1;
            for (size_t i = 0; i < items_.size() && i < item_rects_.size(); ++i) {
                if (item_rects_[i].contains(m->x, m->y)) {
                    hovered_index_ = static_cast<int>(i);
                    break;
                }
            }
        }

        return false;
    }

    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font("default", 16, font);
    }
    ui_font* get_font() const { return font_manager::instance().get_default_font(); }

private:
    std::vector<toolbar_item> items_;
    std::vector<rect> item_rects_;
    int hovered_index_ = -1;

    void update_layout() {
        item_rects_.clear();
        int x = bounds_.x + 8;
        int y = bounds_.y + 5;
        int h = bounds_.height - 10;

        for (const auto& item : items_) {
            item_rects_.push_back(ui::rect(x, y, item.width, h));
            x += item.width + 4;
        }
    }
};

struct status_section {
    std::string text;
    int width = 0;
    color text_color = color::transparent();  // 从主题取 on_surface_variant
    color bg_color = color::transparent();    // 从主题取 surface_variant
    bool auto_size = true;
};

class status_bar : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::status_bar;
    }
    
    static control_base* create() { return new status_bar(); }

    status_bar() {
        bounds_ = rect(0, 0, 800, 28);
    }

    control_type get_type() const override {
        return control_type::status_bar;
    }

    void add_section(const status_section& section) {
        sections_.push_back(section);
        update_layout();
    }

    void set_section_text(size_t index, const std::string& text) {
        if (index < sections_.size()) {
            sections_[index].text = text;
            if (sections_[index].auto_size) {
                sections_[index].width = static_cast<int>(text.size() * 9 + 16);
            }
            update_layout();
        }
    }

    void clear_sections() {
        sections_.clear();
        section_rects_.clear();
    }

    size_t get_section_count() const { return sections_.size(); }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        auto& pal = theme_manager::get().palette();
        renderer->draw_rect(bounds_, pal.surface_variant, pal.outline_variant, 1);

        for (size_t i = 0; i < sections_.size() && i < section_rects_.size(); ++i) {
            const auto& section = sections_[i];
            const auto& rect = section_rects_[i];

            if (section.bg_color.a > 0) {
                renderer->draw_rect(rect, section.bg_color, color::transparent(), 0);
            }

            color text_clr = section.text_color.a > 0 ? section.text_color : pal.on_surface_variant;
            renderer->draw_text(section.text, point(rect.x + 8, rect.y + 5), font_manager::instance().get_default_font(), text_clr);
        }
    }

    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        return m && bounds_.contains(m->x, m->y);
    }

    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font("default", 16, font);
    }
    ui_font* get_font() const { return font_manager::instance().get_default_font(); }

private:
    std::vector<status_section> sections_;
    std::vector<rect> section_rects_;

    void update_layout() {
        section_rects_.clear();
        int x = bounds_.x + 10;

        for (const auto& section : sections_) {
            int w = section.width;
            if (w <= 0) {
                w = static_cast<int>(section.text.size() * 9 + 16);
            }
            section_rects_.push_back(ui::rect(x, bounds_.y + 2, w, bounds_.height - 4));
            x += w + 8;
        }
    }
};

}
}

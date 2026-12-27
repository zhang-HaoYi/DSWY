#pragma once

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../core/text_metrics.h"
#include "../../../Widget/text_policy.h"
#include "../../theme.h"
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace ui {
namespace control {

struct list_item {
    std::string text;
    std::string subtitle;
    color text_color = color(180, 182, 190);
    color bg_color = color::transparent();
    color icon_color = color::transparent();
    int icon_id = -1;
    void* user_data = nullptr;
    bool selected = false;
    bool enabled = true;
};

class scroll_list : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::list_view;
    }
    
    static control_base* create() { return new scroll_list(); }

    scroll_list() {
        bounds_ = rect(0, 0, 200, 300);
    }

    control_type get_type() const override {
        return control_type::list_view;
    }

    void add_item(const list_item& item) {
        items_.push_back(item);
    }

    void insert_item(size_t index, const list_item& item) {
        if (index <= items_.size()) {
            items_.insert(items_.begin() + index, item);
        }
    }

    void remove_item(size_t index) {
        if (index < items_.size()) {
            items_.erase(items_.begin() + index);
            if (selected_index_ == static_cast<int>(index)) {
                selected_index_ = -1;
            } else if (selected_index_ > static_cast<int>(index)) {
                selected_index_--;
            }
        }
    }

    void clear_items() {
        items_.clear();
        selected_index_ = -1;
        scroll_offset_ = 0;
    }

    void set_item_text(size_t index, const std::string& text) {
        if (index < items_.size()) {
            items_[index].text = text;
        }
    }

    void set_item_selected(size_t index, bool selected) {
        if (index < items_.size()) {
            items_[index].selected = selected;
            if (selected) {
                selected_index_ = static_cast<int>(index);
            } else if (selected_index_ == static_cast<int>(index)) {
                selected_index_ = -1;
            }
        }
    }

    int get_selected_index() const { return selected_index_; }
    const list_item* get_selected_item() const {
        if (selected_index_ >= 0 && selected_index_ < static_cast<int>(items_.size())) {
            return &items_[selected_index_];
        }
        return nullptr;
    }

    size_t get_item_count() const { return items_.size(); }
    const list_item& get_item(size_t index) const { return items_[index]; }

    void set_item_height(int height) { item_height_ = height; }
    int get_item_height() const { return item_height_; }

    void set_scroll_offset(int offset) {
        int max_scroll = (std::max)(0, static_cast<int>(items_.size()) * item_height_ - bounds_.height);
        scroll_offset_ = std::clamp(offset, 0, max_scroll);
    }

    int get_scroll_offset() const { return scroll_offset_; }

    void scroll_to_item(size_t index) {
        if (index >= items_.size()) return;

        int item_top = static_cast<int>(index) * item_height_;
        int item_bottom = item_top + item_height_;

        if (item_top < scroll_offset_) {
            scroll_offset_ = item_top;
        } else if (item_bottom > scroll_offset_ + bounds_.height) {
            scroll_offset_ = item_bottom - bounds_.height;
        }
    }

    void set_on_select(std::function<void(int)> callback) { on_select_ = callback; }
    void set_on_double_click(std::function<void(int)> callback) { on_double_click_ = callback; }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        auto& pal = theme_manager::get().palette();
        renderer->draw_rect(bounds_, pal.surface_variant, pal.outline_variant, 1);

        int visible_items = bounds_.height / item_height_ + 1;
        int start_idx = scroll_offset_ / item_height_;
        int pixel_offset = scroll_offset_ % item_height_;

        renderer->push_scissor(bounds_);

        for (int vi = 0; vi < visible_items; ++vi) {
            int idx = start_idx + vi;
            if (idx < 0 || idx >= static_cast<int>(items_.size())) continue;

            int item_y = bounds_.y + vi * item_height_ - pixel_offset;
            if (item_y < bounds_.y - item_height_ || item_y > bounds_.y + bounds_.height) continue;

            const auto& item = items_[idx];
            rect item_rect(bounds_.x + 2, item_y, bounds_.width - 4, item_height_ - 2);

            color bg = item.bg_color;
            if (item.selected || idx == selected_index_) {
                bg = pal.primary_container.with_alpha(120);
            } else if (idx == hovered_index_) {
                bg = pal.surface_variant.with_alpha(80);
            }

            if (bg != color::transparent()) {
                renderer->draw_rect(item_rect, bg, color::transparent(), 0);
            }

            bool has_icon = item.icon_color.a > 0;
            if (has_icon) {
                rect icon_rect(item_rect.x + 6, item_rect.y + 5, 14, 14);
                renderer->draw_rect(icon_rect, item.icon_color, color::transparent(), 0);
            }

            int text_x = item_rect.x + (has_icon ? 26 : 8);
            color text_clr;
            if (!item.enabled) {
                text_clr = pal.on_surface_variant;
            } else if (item.selected || idx == selected_index_) {
                text_clr = pal.on_primary_container;
            } else if (idx == hovered_index_) {
                text_clr = pal.on_surface;
            } else {
                text_clr = item.text_color;
            }
            // draw_text 的点是文本顶部（SDL2/RHI 语义一致，见 rhi_ui_renderer.cpp），
            // 按文本高度垂直居中；不得按基线公式偏移，否则整行文字下沉约一个字高。
            // get_ascent() 返回正值、get_descent() 返回负值，ascent - descent 即文本高度。
            int text_top_y = item_rect.y + (item_height_ - 2) / 2;
            auto* fnt = font_manager::instance().get_default_font();
            if (fnt) {
                int text_height = fnt->get_ascent() - fnt->get_descent();
                text_top_y = item_rect.y + (std::max)(0, (item_height_ - 2 - text_height) / 2);
            }
            // 长文本不得盖住滚动条：按可用宽度做省略号截断（滚轮/滑块命中区不受影响）
            int avail_w = bounds_.width - (text_x - bounds_.x) - 10;
            if (static_cast<int>(items_.size()) * item_height_ > bounds_.height)
                avail_w -= kScrollbarWidth;
            if (avail_w < 0) avail_w = 0;
            std::string display_text = item.text;
            if (fnt) {
                ui::widget::TextPolicy policy;
                auto width_of = [fnt](const std::string& s) {
                    return text_metrics::text_width(fnt, s);
                };
                display_text = ui::widget::truncate_with_ellipsis(item.text, avail_w, policy, width_of);
            }
            renderer->draw_text(display_text, point(text_x, text_top_y), fnt, text_clr);

            if (!item.subtitle.empty()) {
                renderer->draw_text(item.subtitle, point(text_x, item_rect.y + item_height_ / 2 + 2), fnt, pal.on_surface_variant);
            }
        }

        renderer->pop_scissor();

        render_scrollbar(renderer);
    }

    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        auto* m = e.mouse();
        if (!m) return false;

        // 拖动优先（全局最高优先级，指针移出控件范围也应继续更新）
        if (e.type == ui_event_type::mouse_button_up && is_dragging_scrollbar_) {
            is_dragging_scrollbar_ = false;
            return true;
        }

        if (e.type == ui_event_type::mouse_motion && is_dragging_scrollbar_) {
            // 滑块跟手：指针位移按「滚动范围 / 滑块可移动行程」映射，
            // 不能 1:1 加到 scroll_offset，否则内容大于一屏时滑块只走一半不到。
            int delta = m->y - scrollbar_drag_start_y_;
            scroll_offset_ = std::clamp(
                scrollbar_drag_start_offset_ + scroll_delta_for_drag(delta),
                0, get_max_scroll());
            return true;
        }

        if (!bounds_.contains(m->x, m->y)) {
            hovered_index_ = -1;
            return false;
        }

        if (e.type == ui_event_type::mouse_wheel) {
            // 滚轮在标签/标注列表内始终由列表消费并夹取边界（内容不足一屏时保持 0）
            int delta = m->wheel_y * item_height_;
            scroll_offset_ = std::clamp(scroll_offset_ - delta, 0, get_max_scroll());
            return true;
        }

        if (e.type == ui_event_type::mouse_motion) {
            update_hovered_item(m->y);
            return true;
        }

        if (e.type == ui_event_type::mouse_button_down) {
            if (is_scrollbar_area(m->x, m->y)) {
                int thumb_y = 0;
                int thumb_h = 0;
                get_scrollbar_thumb(thumb_y, thumb_h);
                if (m->y < thumb_y || m->y >= thumb_y + thumb_h) {
                    page_jump_scrollbar(m->y < thumb_y ? -1 : 1);
                }
                is_dragging_scrollbar_ = true;
                scrollbar_drag_start_y_ = m->y;
                scrollbar_drag_start_offset_ = scroll_offset_;
                return true;
            }

            int clicked_idx = get_item_at_y(m->y);
            if (clicked_idx >= 0 && clicked_idx < static_cast<int>(items_.size())) {
                if (items_[clicked_idx].enabled) {
                    select_item(clicked_idx);
                    if (on_select_) on_select_(clicked_idx);
                }
                return true;
            }
            return true;
        }

        return false;
    }

    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font("default", 16, font);
    }
    ui_font* get_font() const { return font_manager::instance().get_default_font(); }
    void set_icon_color(const color& c) { icon_color_ = c; }

private:
    static constexpr int kScrollbarWidth = 10;
    static constexpr int kScrollbarMinThumbHeight = 20;

    std::vector<list_item> items_;
    int item_height_ = 28;
    int scroll_offset_ = 0;
    int selected_index_ = -1;
    int hovered_index_ = -1;
    bool is_dragging_scrollbar_ = false;
    int scrollbar_drag_start_y_ = 0;
    int scrollbar_drag_start_offset_ = 0;
    color icon_color_ = color::transparent();

    std::function<void(int)> on_select_;
    std::function<void(int)> on_double_click_;

    void select_item(int index) {
        if (selected_index_ >= 0 && selected_index_ < static_cast<int>(items_.size())) {
            items_[selected_index_].selected = false;
        }
        selected_index_ = index;
        if (index >= 0 && index < static_cast<int>(items_.size())) {
            items_[index].selected = true;
        }
    }

    void update_hovered_item(int mouse_y) {
        hovered_index_ = get_item_at_y(mouse_y);
    }

    int get_item_at_y(int mouse_y) const {
        int relative_y = mouse_y - bounds_.y + scroll_offset_;
        int idx = relative_y / item_height_;
        if (idx >= 0 && idx < static_cast<int>(items_.size())) {
            return idx;
        }
        return -1;
    }

    bool is_scrollbar_area(int mouse_x, int mouse_y) const {
        if (static_cast<int>(items_.size()) * item_height_ <= bounds_.height) {
            return false;
        }
        int scrollbar_x = bounds_.x + bounds_.width - kScrollbarWidth;
        return mouse_x >= scrollbar_x && mouse_x <= bounds_.x + bounds_.width
            && mouse_y >= bounds_.y && mouse_y <= bounds_.y + bounds_.height;
    }

    int get_max_scroll() const {
        return (std::max)(0, static_cast<int>(items_.size()) * item_height_ - bounds_.height);
    }

    // 指针在滚动条上移动 dy 像素对应的滚动偏移增量（与滑块行程等比）
    int scroll_delta_for_drag(int dy) const {
        int max_scroll = get_max_scroll();
        if (max_scroll <= 0 || bounds_.height <= 0) return 0;
        int content_height = static_cast<int>(items_.size()) * item_height_;
        int thumb_h = (std::max)(kScrollbarMinThumbHeight,
                                 bounds_.height * bounds_.height / (std::max)(1, content_height));
        int travel = bounds_.height - thumb_h;
        if (travel <= 0) return 0;
        return static_cast<int>(std::lround(static_cast<double>(dy) * max_scroll / travel));
    }

    void get_scrollbar_thumb(int& thumb_y, int& thumb_h) const {
        int content_height = static_cast<int>(items_.size()) * item_height_;
        int track_h = bounds_.height;
        thumb_h = (std::max)(kScrollbarMinThumbHeight, track_h * track_h / (std::max)(1, content_height));
        int max_scroll = get_max_scroll();
        thumb_y = bounds_.y + (max_scroll > 0
            ? (track_h - thumb_h) * scroll_offset_ / max_scroll
            : 0);
    }

    void page_jump_scrollbar(int direction) {
        scroll_offset_ = std::clamp(scroll_offset_ + direction * bounds_.height, 0, get_max_scroll());
    }

    void render_scrollbar(ui_renderer* renderer) {
        auto& pal = theme_manager::get().palette();
        int content_height = static_cast<int>(items_.size()) * item_height_;
        if (content_height <= bounds_.height) return;

        int scrollbar_x = bounds_.x + bounds_.width - kScrollbarWidth;
        int thumb_y = 0;
        int thumb_h = 0;
        get_scrollbar_thumb(thumb_y, thumb_h);

        rect track_rect(scrollbar_x, bounds_.y, kScrollbarWidth, bounds_.height);
        renderer->draw_rect(track_rect, pal.outline_variant, color::transparent(), 0);

        rect thumb_rect(scrollbar_x, thumb_y, kScrollbarWidth, thumb_h);
        renderer->draw_rect(thumb_rect, pal.outline, color::transparent(), 0);
    }
};

}
}

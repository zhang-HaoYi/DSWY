#pragma once

// sidebar — 现代化侧边栏控件
// 支持多级嵌套导航、Tab 栏、搜索过滤、双边缘拖拽、折叠为图标模式
// 类似 VS Code / JetBrains 风格

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../core/text_metrics.h"
#include "../../theme.h"
#include "dock_system.h"
#include <string>
#include <vector>
#include <functional>
#include <algorithm>
#include <cmath>

namespace ui {
namespace control {

// ===== 侧边栏导航项 =====
struct sidebar_item {
    std::string text;                       // 显示文本
    std::string tooltip;                    // 工具提示（可选）
    int id = -1;                            // 唯一标识
    bool enabled = true;
    bool selected = false;                  // 选中状态
    std::function<void(int)> on_click;      // 点击回调（参数=item id）
};

// ===== 侧边栏分区（支持递归嵌套） =====
struct sidebar_section {
    std::string title;                      // 分区标题
    bool expanded = true;                   // 展开/折叠状态
    int id = -1;                            // 唯一标识

    std::vector<sidebar_item> items;        // 直接子项
    std::vector<sidebar_section> children;  // 子分区（递归嵌套）

    sidebar_item* find_item(int item_id) {
        for (auto& item : items) {
            if (item.id == item_id) return &item;
        }
        for (auto& child : children) {
            auto* found = child.find_item(item_id);
            if (found) return found;
        }
        return nullptr;
    }

    sidebar_section* find_section(int section_id) {
        if (id == section_id) return this;
        for (auto& child : children) {
            auto* found = child.find_section(section_id);
            if (found) return found;
        }
        return nullptr;
    }

    // 递归统计可见项数（展开状态下）
    int total_visible_count() const {
        int count = static_cast<int>(items.size());
        if (expanded) {
            for (auto& child : children) {
                count += 1 + child.total_visible_count(); // +1 for section header
            }
        }
        return count;
    }
};

// ===== 侧边栏 Tab =====
struct sidebar_tab {
    std::string title;
    int id = -1;
    bool enabled = true;
};

// ===== 侧边栏控件 =====
class sidebar : public control_base {
public:
    // ===== 工厂注册 =====
    static constexpr control_type get_static_type() {
        return control_type::sidebar;
    }
    static control_base* create() { return new sidebar(); }
    control_type get_type() const override {
        return control_type::sidebar;
    }

    sidebar() {
        bounds_ = rect(0, 0, 260, 600);
    }

    // ===== 分区管理 =====
    void add_section(const sidebar_section& section) {
        sections_.push_back(section);
    }

    void remove_section(int section_id) {
        sections_.erase(
            std::remove_if(sections_.begin(), sections_.end(),
                [section_id](const sidebar_section& s) { return s.id == section_id; }),
            sections_.end());
    }

    void clear_sections() { sections_.clear(); }

    sidebar_section* find_section(int section_id) {
        for (auto& s : sections_) {
            auto* found = s.find_section(section_id);
            if (found) return found;
        }
        return nullptr;
    }

    const std::vector<sidebar_section>& get_sections() const { return sections_; }

    // ===== Tab 管理 =====
    void add_tab(const sidebar_tab& tab) { tabs_.push_back(tab); }
    void remove_tab(int tab_id) {
        tabs_.erase(
            std::remove_if(tabs_.begin(), tabs_.end(),
                [tab_id](const sidebar_tab& t) { return t.id == tab_id; }),
            tabs_.end());
    }
    void select_tab(int tab_id) { selected_tab_id_ = tab_id; }
    int get_selected_tab() const { return selected_tab_id_; }
    void set_show_tabs(bool show) { show_tabs_ = show; }
    bool get_show_tabs() const { return show_tabs_; }
    void set_tab_bar_height(int h) { tab_bar_height_ = h; }
    void set_on_tab_switch(std::function<void(int)> cb) { on_tab_switch_ = std::move(cb); }

    // ===== 选择管理 =====
    void select_item(int item_id) {
        // 取消旧选中
        clear_selection(sections_);
        // 设置新选中
        auto* item = find_item(item_id);
        if (item) item->selected = true;
        selected_item_id_ = item_id;
    }

    int get_selected_item() const { return selected_item_id_; }
    void set_on_item_select(std::function<void(int)> cb) { on_item_select_ = std::move(cb); }

    // ===== 搜索过滤 =====
    void set_show_search(bool show) { show_search_ = show; }
    bool get_show_search() const { return show_search_; }
    void set_search_placeholder(const std::string& text) { search_placeholder_ = text; }
    void set_on_search_changed(std::function<void(const std::string&)> cb) {
        on_search_changed_ = std::move(cb);
    }

    // ===== 尺寸配置 =====
    void set_width(int w) { width_ = std::clamp(w, min_width_, max_width_); }
    int get_width() const { return current_width(); }
    void set_min_width(int w) { min_width_ = w; }
    void set_max_width(int w) { max_width_ = w; }
    void set_item_height(int h) { item_height_ = h; }
    void set_section_header_height(int h) { section_header_height_ = h; }
    void set_indent_size(int px) { indent_size_ = px; }

    // ===== 双边缘拖拽 =====
    void set_resizable_left(bool r) { resizable_left_ = r; }
    void set_resizable_right(bool r) { resizable_right_ = r; }
    bool is_resizing() const {
        return is_dragging_left_ || is_dragging_right_;
    }

    // ===== 折叠为图标模式 =====
    void set_collapsible(bool enabled) { collapsible_ = enabled; }
    void collapse_to_icons(bool collapse) {
        if (collapsible_) collapsed_to_icons_ = collapse;
    }
    bool is_collapsed_to_icons() const { return collapsed_to_icons_; }
    void set_collapsed_icon_width(int w) { collapsed_icon_width_ = w; }

    // ===== 焦点 =====
    bool is_focusable() const override { return true; }
    void set_focused(bool focused) override { has_focus_ = focused; }
    bool is_focused() const override { return has_focus_; }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_theme();

        if (collapsed_to_icons_) {
            render_collapsed_icons(renderer);
            return;
        }

        int w = current_width();
        rect sidebar_rect(bounds_.x, bounds_.y, w, bounds_.height);

        // 背景
        renderer->draw_rect(sidebar_rect, style_.bg);

        // 右边框
        renderer->draw_line(
            point(sidebar_rect.get_right() - 1, sidebar_rect.y),
            point(sidebar_rect.get_right() - 1, sidebar_rect.get_bottom()),
            style_.border);

        int content_y = sidebar_rect.y;

        // Tab 栏
        if (show_tabs_ && !tabs_.empty()) {
            render_tab_bar(renderer, rect(sidebar_rect.x, content_y, w, tab_bar_height_));
            content_y += tab_bar_height_;
        }

        // 搜索栏
        if (show_search_) {
            render_search_bar(renderer, rect(sidebar_rect.x, content_y, w, search_bar_height_));
            content_y += search_bar_height_;
        }

        // 内容区域
        rect content_area(sidebar_rect.x, content_y, w, sidebar_rect.get_bottom() - content_y);
        renderer->push_scissor(content_area);

        int y = content_area.y - scroll_offset_;
        for (auto& section : sections_) {
            if (!matches_filter(section.title)) {
                // 检查子项是否有匹配
                bool has_match = false;
                for (auto& item : section.items) {
                    if (matches_filter(item.text)) { has_match = true; break; }
                }
                if (!has_match) continue;
            }

            render_section(renderer, section, y, 0, content_area);
            y += section_header_height_;

            if (section.expanded) {
                for (auto& item : section.items) {
                    if (!matches_filter(item.text)) continue;
                    if (y + item_height_ > content_area.y &&
                        y < content_area.get_bottom()) {
                        render_item(renderer, item,
                            rect(content_area.x, y, content_area.width, item_height_), 0);
                    }
                    y += item_height_;
                }

                // 递归渲染子 section
                for (auto& child : section.children) {
                    render_section(renderer, child, y, 1, content_area);
                    y += section_header_height_;

                    if (child.expanded) {
                        for (auto& item : child.items) {
                            if (!matches_filter(item.text)) continue;
                            if (y + item_height_ > content_area.y &&
                                y < content_area.get_bottom()) {
                                render_item(renderer, item,
                                    rect(content_area.x, y, content_area.width, item_height_), 1);
                            }
                            y += item_height_;
                        }
                    }
                }
            }
        }

        // 记录内容总高度
        int content_height = y + scroll_offset_ - content_area.y;
        renderer->pop_scissor();

        // 滚动条
        if (content_height > content_area.height) {
            render_scrollbar(renderer, content_area, content_height);
        }

        // 拖拽手柄
        render_resize_handles(renderer, sidebar_rect);
    }

    // ===== 事件处理 =====
    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        // 键盘导航（不需要鼠标数据）
        if (e.type == ui_event_type::key_down && has_focus_) {
            return handle_keyboard_nav(e);
        }

        // 文本输入（搜索过滤）
        if (e.type == ui_event_type::text_input && has_focus_ && show_search_) {
            if (e.text()) {
                search_text_ += e.text()->text;
                if (on_search_changed_) on_search_changed_(search_text_);
                return true;
            }
        }

        auto* m = e.mouse();
        if (!m) return false;

        int w = current_width();
        rect sidebar_rect(bounds_.x, bounds_.y, w, bounds_.height);

        // 拖拽优先（全局最高优先级）
        if (e.type == ui_event_type::mouse_button_up) {
            bool was_dragging = is_dragging_left_ || is_dragging_right_ || is_dragging_scrollbar_;
            is_dragging_left_ = false;
            is_dragging_right_ = false;
            is_dragging_scrollbar_ = false;
            if (was_dragging) return true;
        }

        if (e.type == ui_event_type::mouse_motion) {
            if (is_dragging_left_) {
                int delta = drag_start_x_ - m->x;
                width_ = std::clamp(drag_start_width_ + delta, min_width_, max_width_);
                return true;
            }
            if (is_dragging_right_) {
                int delta = m->x - drag_start_x_;
                width_ = std::clamp(drag_start_width_ + delta, min_width_, max_width_);
                return true;
            }
            if (is_dragging_scrollbar_) {
                int delta = m->y - scrollbar_drag_start_y_;
                scroll_offset_ = std::clamp(
                    scrollbar_drag_start_offset_ + delta,
                    0, std::max(0, content_height_ - bounds_.height));
                return true;
            }
            return false;
        }

        if (e.type == ui_event_type::mouse_button_down) {
            // 左拖拽手柄
            if (resizable_left_) {
                rect left_handle(bounds_.x - 2, bounds_.y, 6, bounds_.height);
                if (left_handle.contains(m->x, m->y)) {
                    is_dragging_left_ = true;
                    drag_start_x_ = m->x;
                    drag_start_width_ = current_width();
                    return true;
                }
            }

            // 右拖拽手柄
            if (resizable_right_) {
                rect right_handle(sidebar_rect.get_right() - 4, bounds_.y, 6, bounds_.height);
                if (right_handle.contains(m->x, m->y)) {
                    is_dragging_right_ = true;
                    drag_start_x_ = m->x;
                    drag_start_width_ = current_width();
                    return true;
                }
            }

            // 折叠图标模式不处理内部交互
            if (collapsed_to_icons_) {
                return sidebar_rect.contains(m->x, m->y);
            }

            // Tab 栏
            if (show_tabs_ && !tabs_.empty()) {
                rect tab_rect(bounds_.x, bounds_.y, w, tab_bar_height_);
                if (tab_rect.contains(m->x, m->y)) {
                    return handle_tab_click(m->x, m->y, tab_rect);
                }
            }

            // 搜索栏
            if (show_search_) {
                int search_y = bounds_.y + (show_tabs_ && !tabs_.empty() ? tab_bar_height_ : 0);
                rect search_rect(bounds_.x, search_y, w, search_bar_height_);
                if (search_rect.contains(m->x, m->y)) {
                    return true; // 搜索栏获得焦点
                }
            }

            // 内容区域
            rect content_area(bounds_.x,
                bounds_.y + (show_tabs_ && !tabs_.empty() ? tab_bar_height_ : 0)
                         + (show_search_ ? search_bar_height_ : 0),
                w,
                bounds_.height
                    - (show_tabs_ && !tabs_.empty() ? tab_bar_height_ : 0)
                    - (show_search_ ? search_bar_height_ : 0));

            if (content_area.contains(m->x, m->y)) {
                return handle_item_click(m->x, m->y, content_area);
            }

            return sidebar_rect.contains(m->x, m->y);
        }

        // 鼠标滚轮
        if (e.type == ui_event_type::mouse_wheel) {
            if (sidebar_rect.contains(m->x, m->y)) {
                scroll_offset_ -= m->wheel_y * item_height_;
                clamp_scroll();
                return true;
            }
        }

        return false;
    }

private:
    // ===== 渲染辅助 =====

    int current_width() const {
        return collapsed_to_icons_ ? collapsed_icon_width_ : width_;
    }

    void render_tab_bar(ui_renderer* renderer, const rect& tab_rect) {
        renderer->draw_rect(tab_rect, style_.tab_bg);

        int x = tab_rect.x;
        for (auto& tab : tabs_) {
            int tab_w = static_cast<int>(tab.title.size() * 8 + 20);
            rect item_rect(x, tab_rect.y, tab_w, tab_rect.height);

            bool is_active = (tab.id == selected_tab_id_);
            renderer->draw_rect(item_rect,
                is_active ? style_.tab_active_bg : color::transparent());

            auto* font = font_manager::instance().get_default_font();
            renderer->draw_text(tab.title,
                point(x + 10, tab_rect.y + (tab_rect.height - 14) / 2),
                font, is_active ? style_.tab_active_text : style_.tab_text);

            x += tab_w;
        }
    }

    void render_search_bar(ui_renderer* renderer, const rect& search_rect) {
        // 搜索框背景
        renderer->draw_rect(search_rect, style_.search_bg);
        renderer->draw_rect(search_rect, color::transparent(), style_.search_border);

        // 搜索图标（使用普通字符，避免 emoji 渲染问题）
        renderer->draw_text("[S]",
            point(search_rect.x + 8, search_rect.y + (search_rect.height - 14) / 2),
            font_manager::instance().get_default_font(), style_.search_text);

        // 输入文本或占位符
        auto* font = font_manager::instance().get_default_font();
        if (search_text_.empty()) {
            renderer->draw_text(search_placeholder_,
                point(search_rect.x + 30, search_rect.y + (search_rect.height - 14) / 2),
                font, style_.search_text.darker(0.3f));
        } else {
            renderer->draw_text(search_text_,
                point(search_rect.x + 30, search_rect.y + (search_rect.height - 14) / 2),
                font, style_.search_text);
        }
    }

    void render_section(ui_renderer* renderer, const sidebar_section& section,
                        int& y, int depth, const rect& content_area) {
        if (y + section_header_height_ <= content_area.y - section_header_height_) {
            y += section_header_height_;
            return; // 完全不可见，跳过
        }

        if (y >= content_area.get_bottom()) {
            return; // 已滚出视野
        }

        int x_offset = content_area.x + depth * indent_size_;

        // Section header 背景
        rect header_rect(x_offset, y, content_area.width - depth * indent_size_, section_header_height_);

        bool is_hovered = (hovered_section_id_ == section.id);
        if (is_hovered) {
            renderer->draw_rect(header_rect, style_.section_header.lighter());
        }

        // 折叠指示器
        auto* font = font_manager::instance().get_default_font();
        std::string arrow = section.expanded ? "\u25BC" : "\u25B6"; // ▼ / ▸
        renderer->draw_text(arrow,
            point(x_offset + 6, y + (section_header_height_ - 12) / 2),
            font, style_.section_text);

        // 标题文字
        renderer->draw_text(section.title,
            point(x_offset + 22, y + (section_header_height_ - 14) / 2),
            font, style_.section_text);
    }

    void render_item(ui_renderer* renderer, const sidebar_item& item,
                     const rect& item_rect, int depth) {
        auto* font = font_manager::instance().get_default_font();
        int x_offset = item_rect.x + (depth + 1) * indent_size_;

        if (item.id == selected_item_id_) {
            // 选中态：左侧指示条 + 背景
            renderer->draw_rect(
                rect(item_rect.x, item_rect.y, 3, item_rect.height),
                style_.item_active_indicator);
            renderer->draw_rect(
                rect(item_rect.x + 3, item_rect.y, item_rect.width - 3, item_rect.height),
                style_.item_active_bg);
            renderer->draw_text(item.text,
                point(x_offset, item_rect.y + (item_rect.height - 14) / 2),
                font, style_.item_active_text);
        } else if (item.id == hovered_item_id_) {
            // 悬停态
            renderer->draw_rect(item_rect, style_.item_hover_bg);
            renderer->draw_text(item.text,
                point(x_offset, item_rect.y + (item_rect.height - 14) / 2),
                font, style_.item_text);
        } else {
            // 普通态
            color text_color = item.enabled ? style_.item_text : style_.item_text.lighter();
            renderer->draw_text(item.text,
                point(x_offset, item_rect.y + (item_rect.height - 14) / 2),
                font, text_color);
        }
    }

    void render_resize_handles(ui_renderer* renderer, const rect& sidebar_rect) {
        if (resizable_right_) {
            // 右边缘 4px 拖拽区域指示
            rect right_handle(sidebar_rect.get_right() - 2, sidebar_rect.y,
                              4, sidebar_rect.height);
            renderer->draw_rect(right_handle, style_.resize_hover.with_alpha(80));
        }
    }

    void render_scrollbar(ui_renderer* renderer, const rect& content_area, int content_height) {
        int track_h = content_area.height;
        int thumb_h = std::max(20, track_h * track_h / content_height);
        int max_scroll = content_height - content_area.height;
        int thumb_y = content_area.y +
            (max_scroll > 0 ? (track_h - thumb_h) * scroll_offset_ / max_scroll : 0);

        // 滚动条轨道（透明）
        rect track(content_area.get_right() - 4, content_area.y, 4, track_h);

        // 滚动条滑块
        rect thumb(content_area.get_right() - 4, thumb_y, 4, thumb_h);
        renderer->draw_rect(thumb, style_.scrollbar_thumb);
    }

    void render_collapsed_icons(ui_renderer* renderer) {
        rect sidebar_rect(bounds_.x, bounds_.y, collapsed_icon_width_, bounds_.height);
        renderer->draw_rect(sidebar_rect, style_.collapsed_bg);
        renderer->draw_rect(sidebar_rect, color::transparent(), style_.border);

        auto* font = font_manager::instance().get_default_font();
        int y = sidebar_rect.y + 8;

        // 只渲染 section 的首项
        for (auto& section : sections_) {
            if (!section.items.empty()) {
                auto& first_item = section.items[0];
                bool is_active = (first_item.id == selected_item_id_);
                renderer->draw_text(section.title.substr(0, 1),
                    point(sidebar_rect.x + (collapsed_icon_width_ - 14) / 2, y),
                    font,
                    is_active ? style_.item_active_text : style_.item_text);
                y += 24;
            }
        }
    }

    // ===== 交互辅助 =====

    bool handle_tab_click(int mx, int my, const rect& tab_rect) {
        int x = tab_rect.x;
        for (auto& tab : tabs_) {
            int tab_w = static_cast<int>(tab.title.size() * 8 + 20);
            rect item_rect(x, tab_rect.y, tab_w, tab_rect.height);
            if (item_rect.contains(mx, my)) {
                selected_tab_id_ = tab.id;
                if (on_tab_switch_) on_tab_switch_(tab.id);
                return true;
            }
            x += tab_w;
        }
        return false;
    }

    bool handle_item_click(int mx, int my, const rect& content_area) {
        int y = content_area.y - scroll_offset_;

        for (auto& section : sections_) {
            // 检查是否点击了 section header（折叠/展开）
            rect header_rect(content_area.x, y, content_area.width, section_header_height_);
            if (header_rect.contains(mx, my)) {
                section.expanded = !section.expanded;
                return true;
            }
            y += section_header_height_;

            if (section.expanded) {
                for (auto& item : section.items) {
                    if (y + item_height_ > content_area.y && y < content_area.get_bottom()) {
                        rect item_rect(content_area.x, y, content_area.width, item_height_);
                        if (item_rect.contains(mx, my)) {
                            select_item(item.id);
                            if (item.on_click) item.on_click(item.id);
                            if (on_item_select_) on_item_select_(item.id);
                            return true;
                        }
                    }
                    y += item_height_;
                }

                for (auto& child : section.children) {
                    // 检查子 section header
                    rect child_header_rect(content_area.x, y, content_area.width, section_header_height_);
                    if (child_header_rect.contains(mx, my)) {
                        child.expanded = !child.expanded;
                        return true;
                    }
                    y += section_header_height_;

                    if (child.expanded) {
                        for (auto& item : child.items) {
                            if (y + item_height_ > content_area.y && y < content_area.get_bottom()) {
                                rect item_rect(content_area.x, y, content_area.width, item_height_);
                                if (item_rect.contains(mx, my)) {
                                    select_item(item.id);
                                    if (item.on_click) item.on_click(item.id);
                                    if (on_item_select_) on_item_select_(item.id);
                                    return true;
                                }
                            }
                            y += item_height_;
                        }
                    }
                }
            }
        }
        return false;
    }

    bool handle_keyboard_nav(ui_event& e) {
        auto* kd = e.key();
        if (!kd) return false;

        auto visible = get_visible_flat_items();
        if (visible.empty()) return false;

        // 找到当前选中项在列表中的位置
        int current_idx = -1;
        for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
            if (visible[i].id == selected_item_id_) {
                current_idx = i;
                break;
            }
        }

        switch (static_cast<ui_key_code>(kd->key_code)) {
        case ui_key_code::up:
            if (current_idx > 0) {
                select_item(visible[current_idx - 1].id);
                if (on_item_select_) on_item_select_(selected_item_id_);
            }
            return true;

        case ui_key_code::down:
            if (current_idx < static_cast<int>(visible.size()) - 1) {
                select_item(visible[current_idx + 1].id);
                if (on_item_select_) on_item_select_(selected_item_id_);
            }
            return true;

        case ui_key_code::home:
            if (!visible.empty()) {
                select_item(visible.front().id);
                if (on_item_select_) on_item_select_(selected_item_id_);
            }
            return true;

        case ui_key_code::end:
            if (!visible.empty()) {
                select_item(visible.back().id);
                if (on_item_select_) on_item_select_(selected_item_id_);
            }
            return true;

        case ui_key_code::enter: {
            auto* item = find_item(selected_item_id_);
            if (item && item->on_click) item->on_click(selected_item_id_);
            if (on_item_select_) on_item_select_(selected_item_id_);
            return true;
        }

        case ui_key_code::escape:
            has_focus_ = false;
            return true;

        case ui_key_code::left: {
            // 折叠当前 section
            auto* section = find_section_of_item(selected_item_id_);
            if (section && section->expanded) {
                section->expanded = false;
            }
            return true;
        }

        case ui_key_code::right: {
            // 展开当前 section
            auto* section = find_section_of_item(selected_item_id_);
            if (section && !section->expanded) {
                section->expanded = true;
            }
            return true;
        }

        default:
            break;
        }
        return false;
    }

    // ===== 数据辅助 =====

    sidebar_item* find_item(int id) {
        for (auto& s : sections_) {
            auto* found = s.find_item(id);
            if (found) return found;
        }
        return nullptr;
    }

    sidebar_section* find_section_of_item(int item_id) {
        for (auto& s : sections_) {
            auto* found = s.find_item(item_id);
            if (found) return &s;
            // 检查子 section
            for (auto& child : s.children) {
                auto* cf = child.find_item(item_id);
                if (cf) return &s;
            }
        }
        return nullptr;
    }

    void clear_selection(std::vector<sidebar_section>& sections) {
        for (auto& s : sections) {
            for (auto& item : s.items) item.selected = false;
            clear_selection(s.children);
        }
    }

    struct flat_nav_item {
        int id;
        std::string text;
    };

    std::vector<flat_nav_item> get_visible_flat_items() const {
        std::vector<flat_nav_item> result;
        for (auto& section : sections_) {
            if (!matches_filter(section.title)) continue;
            if (section.expanded) {
                for (auto& item : section.items) {
                    if (!matches_filter(item.text)) continue;
                    result.push_back({item.id, item.text});
                }
                for (auto& child : section.children) {
                    if (child.expanded) {
                        for (auto& item : child.items) {
                            if (!matches_filter(item.text)) continue;
                            result.push_back({item.id, item.text});
                        }
                    }
                }
            }
        }
        return result;
    }

    bool matches_filter(const std::string& text) const {
        if (search_text_.empty()) return true;
        // 简单的子串匹配（不区分大小写）
        std::string lower_text = text;
        std::string lower_search = search_text_;
        std::transform(lower_text.begin(), lower_text.end(), lower_text.begin(), ::tolower);
        std::transform(lower_search.begin(), lower_search.end(), lower_search.begin(), ::tolower);
        return lower_text.find(lower_search) != std::string::npos;
    }

    void clamp_scroll() {
        // 简单估算内容高度
        int estimated_height = 0;
        for (auto& s : sections_) {
            estimated_height += section_header_height_;
            if (s.expanded) {
                estimated_height += static_cast<int>(s.items.size()) * item_height_;
            }
        }
        content_height_ = estimated_height;
        int max_scroll = std::max(0, content_height_ - bounds_.height);
        scroll_offset_ = std::clamp(scroll_offset_, 0, max_scroll);
    }

    // ===== 数据 =====
    std::vector<sidebar_section> sections_;
    std::vector<sidebar_tab> tabs_;
    std::string search_text_;
    std::string search_placeholder_ = "搜索...";

    // 状态
    int selected_item_id_ = -1;
    int selected_tab_id_ = -1;
    int hovered_item_id_ = -1;
    int hovered_tab_id_ = -1;
    int hovered_section_id_ = -1;
    bool has_focus_ = false;
    bool show_tabs_ = true;
    bool show_search_ = true;

    // 布局参数
    int width_ = 260;
    int min_width_ = 120;
    int max_width_ = 500;
    int tab_bar_height_ = 36;
    int search_bar_height_ = 32;
    int section_header_height_ = 28;
    int item_height_ = 26;
    int indent_size_ = 16;
    int scroll_offset_ = 0;
    int content_height_ = 0;

    // 拖拽状态
    bool resizable_left_ = false;
    bool resizable_right_ = true;
    bool is_dragging_left_ = false;
    bool is_dragging_right_ = false;
    bool is_dragging_scrollbar_ = false;
    int drag_start_x_ = 0;
    int drag_start_width_ = 0;
    int scrollbar_drag_start_y_ = 0;
    int scrollbar_drag_start_offset_ = 0;

    // 折叠为图标模式
    bool collapsible_ = false;
    bool collapsed_to_icons_ = false;
    int collapsed_icon_width_ = 48;

    // 回调
    std::function<void(int)> on_item_select_;
    std::function<void(int)> on_tab_switch_;
    std::function<void(const std::string&)> on_search_changed_;

    // 样式
    struct sidebar_style {
        color bg              = color::transparent();
        color border          = color::transparent();
        color tab_bg          = color::transparent();
        color tab_active_bg   = color::transparent();
        color tab_text        = color::transparent();
        color tab_active_text = color::transparent();
        color section_header  = color::transparent();
        color section_text    = color::transparent();
        color item_text       = color::transparent();
        color item_hover_bg   = color::transparent();
        color item_active_bg  = color::transparent();
        color item_active_indicator = color::transparent();
        color item_active_text = color::transparent();
        color search_bg       = color::transparent();
        color search_border   = color::transparent();
        color search_text     = color::transparent();
        color scrollbar_thumb = color::transparent();
        color collapsed_bg    = color::transparent();
        color resize_hover    = color::transparent();

        void apply_theme() {
            auto& pal = theme_manager::get().palette();
            if (bg.a == 0)              bg = pal.surface;
            if (border.a == 0)          border = pal.outline_variant;
            if (tab_bg.a == 0)          tab_bg = pal.surface_variant;
            if (tab_active_bg.a == 0)   tab_active_bg = pal.primary_container;
            if (tab_text.a == 0)        tab_text = pal.on_surface;
            if (tab_active_text.a == 0) tab_active_text = pal.primary;
            if (section_header.a == 0)  section_header = pal.surface_variant;
            if (section_text.a == 0)    section_text = pal.on_surface_variant;
            if (item_text.a == 0)       item_text = pal.on_surface;
            if (item_hover_bg.a == 0)   item_hover_bg = pal.primary_container;
            if (item_active_bg.a == 0)  item_active_bg = pal.primary_container;
            if (item_active_indicator.a == 0) item_active_indicator = pal.primary;
            if (item_active_text.a == 0) item_active_text = pal.primary;
            if (search_bg.a == 0)       search_bg = pal.surface_variant;
            if (search_border.a == 0)   search_border = pal.outline;
            if (search_text.a == 0)     search_text = pal.on_surface;
            if (scrollbar_thumb.a == 0) scrollbar_thumb = pal.outline_variant;
            if (collapsed_bg.a == 0)    collapsed_bg = pal.surface_variant;
            if (resize_hover.a == 0)    resize_hover = pal.primary;
        }
    } style_;

    // ===== Dock 系统集成 =====
public:
    /// Dock 配置结构
    struct dock_config {
        std::string id = "sidebar";
        std::string title = "侧边栏";
        bool closable = true;
        bool floatable = true;
        int default_width = 260;
        int default_height = 400;
        std::string default_region = "left";
    };

    /// 创建 dock_panel_info 结构（需要包含 dock_system.h 才能使用）
    template<typename DockPanelInfo>
    static DockPanelInfo make_dock_panel_info(const std::string& id,
                                               const std::string& title) {
        DockPanelInfo info;
        info.id = id;
        info.title = title;
        info.closable = true;
        info.floatable = true;
        info.default_width = 260;
        info.default_height = 400;
        info.default_region = dock_region::left;
        info.factory = []() -> control_base* { return new sidebar(); };
        return info;
    }

    /// 设置 dock 配置
    void set_dock_config(const dock_config& config) { dock_config_ = config; }
    const dock_config& get_dock_config() const { return dock_config_; }

private:
    dock_config dock_config_;
};

} // namespace control
} // namespace ui

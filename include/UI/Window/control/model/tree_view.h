#pragma once

// tree_view — 通用树形控件
// 支持多级嵌套节点、展开/折叠动画、单选/多选、键盘导航、搜索过滤
// 类似 VS Code 文件资源管理器 / 操作系统目录树风格

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../core/text_metrics.h"
#include "../../theme.h"
#include <string>
#include <vector>
#include <functional>
#include <set>
#include <algorithm>
#include <cmath>

namespace ui {
namespace control {

// ===== 树节点数据 =====
struct tree_node {
    std::string text;                       // 显示文本
    std::string icon;                       // 图标文本（如 "[F]" 文件夹、"[f]" 文件）
    int id = -1;                            // 唯一标识
    int parent_id = -1;                     // 父节点 ID（-1 = 根节点）
    bool enabled = true;
    bool expanded = false;                  // 展开/折叠状态
    bool selected = false;                  // 选中状态
    void* user_data = nullptr;              // 用户自定义数据

    // 运行时状态（由 tree_view 维护）
    int depth = 0;                          // 层级深度
    int sort_order = 0;                     // 排序序号
};

// ===== 树视图控件 =====
class tree_view : public control_base {
public:
    // ===== 工厂注册 =====
    static constexpr control_type get_static_type() {
        return control_type::tree_view;
    }
    static control_base* create() { return new tree_view(); }
    control_type get_type() const override {
        return control_type::tree_view;
    }

    tree_view() {
        bounds_ = rect(0, 0, 240, 400);
    }

    // ===== 节点管理 =====

    /// 添加节点（自动根据 parent_id 构建层级）
    void add_node(const tree_node& node) {
        nodes_.push_back(node);
        rebuild_hierarchy();
    }

    /// 批量添加节点
    void add_nodes(const std::vector<tree_node>& nodes) {
        for (auto& n : nodes) {
            nodes_.push_back(n);
        }
        rebuild_hierarchy();
    }

    /// 移除节点（递归移除子节点）
    void remove_node(int node_id) {
        remove_node_recursive(node_id);
        rebuild_hierarchy();
    }

    /// 清空所有节点
    void clear_nodes() {
        nodes_.clear();
        selected_ids_.clear();
        hovered_id_ = -1;
        scroll_offset_ = 0;
    }

    /// 查找节点
    tree_node* find_node(int node_id) {
        for (auto& n : nodes_) {
            if (n.id == node_id) return &n;
        }
        return nullptr;
    }

    const tree_node* find_node(int node_id) const {
        for (auto& n : nodes_) {
            if (n.id == node_id) return &n;
        }
        return nullptr;
    }

    /// 获取节点数量
    size_t node_count() const { return nodes_.size(); }

    /// 获取所有节点
    const std::vector<tree_node>& get_nodes() const { return nodes_; }

    // ===== 展开/折叠 =====

    void expand_node(int node_id) {
        auto* node = find_node(node_id);
        if (node && has_children(node_id)) {
            node->expanded = true;
            rebuild_visible_list();
        }
    }

    void collapse_node(int node_id) {
        auto* node = find_node(node_id);
        if (node) {
            node->expanded = false;
            rebuild_visible_list();
        }
    }

    void toggle_node(int node_id) {
        auto* node = find_node(node_id);
        if (node && has_children(node_id)) {
            node->expanded = !node->expanded;
            rebuild_visible_list();
        }
    }

    void expand_all() {
        for (auto& n : nodes_) {
            if (has_children(n.id)) {
                n.expanded = true;
            }
        }
        rebuild_visible_list();
    }

    void collapse_all() {
        for (auto& n : nodes_) {
            n.expanded = false;
        }
        rebuild_visible_list();
    }

    // ===== 选择管理 =====

    void select_node(int node_id) {
        // 单选模式：清除旧选中
        for (auto& n : nodes_) n.selected = false;
        selected_ids_.clear();

        auto* node = find_node(node_id);
        if (node) {
            node->selected = true;
            selected_ids_.insert(node_id);
        }
        selected_id_ = node_id;
    }

    void toggle_select(int node_id) {
        auto* node = find_node(node_id);
        if (!node) return;

        if (multi_select_) {
            node->selected = !node->selected;
            if (node->selected) {
                selected_ids_.insert(node_id);
            } else {
                selected_ids_.erase(node_id);
            }
        } else {
            select_node(node_id);
        }
    }

    int get_selected_id() const { return selected_id_; }
    const std::set<int>& get_selected_ids() const { return selected_ids_; }
    void set_multi_select(bool multi) { multi_select_ = multi; }
    bool is_multi_select() const { return multi_select_; }

    // ===== 回调 =====

    void set_on_node_select(std::function<void(int)> cb) { on_node_select_ = std::move(cb); }
    void set_on_node_toggle(std::function<void(int, bool)> cb) { on_node_toggle_ = std::move(cb); }
    void set_on_node_dblclick(std::function<void(int)> cb) { on_node_dblclick_ = std::move(cb); }

    // ===== 搜索过滤 =====

    void set_show_search(bool show) { show_search_ = show; }
    bool get_show_search() const { return show_search_; }
    void set_search_placeholder(const std::string& text) { search_placeholder_ = text; }
    void set_on_search_changed(std::function<void(const std::string&)> cb) {
        on_search_changed_ = std::move(cb);
    }

    // ===== 外观配置 =====

    void set_item_height(int h) { item_height_ = h; }
    int get_item_height() const { return item_height_; }
    void set_indent_size(int px) { indent_size_ = px; }
    int get_indent_size() const { return indent_size_; }
    void set_show_icons(bool show) { show_icons_ = show; }
    bool get_show_icons() const { return show_icons_; }
    void set_show_lines(bool show) { show_lines_ = show; }
    bool get_show_lines() const { return show_lines_; }

    // ===== 焦点 =====

    bool is_focusable() const override { return true; }
    void set_focused(bool focused) override { has_focus_ = focused; }
    bool is_focused() const override { return has_focus_; }

    // ===== 渲染 =====

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_theme();

        int w = bounds_.width;
        rect tree_rect(bounds_.x, bounds_.y, w, bounds_.height);

        // 背景
        renderer->draw_rect(tree_rect, style_.bg);

        // 边框
        renderer->draw_rect(tree_rect, color::transparent(), style_.border);

        int content_y = tree_rect.y;

        // 搜索栏
        if (show_search_) {
            render_search_bar(renderer, rect(tree_rect.x, content_y, w, search_bar_height_));
            content_y += search_bar_height_;
        }

        // 内容区域
        rect content_area(tree_rect.x, content_y, w, tree_rect.get_bottom() - content_y);
        renderer->push_scissor(content_area);

        int y = content_area.y - scroll_offset_;
        for (int i = 0; i < static_cast<int>(visible_list_.size()); ++i) {
            const auto& vi = visible_list_[i];
            if (y + item_height_ > content_area.y - item_height_ &&
                y < content_area.get_bottom() + item_height_) {
                render_node(renderer, vi, rect(content_area.x, y, content_area.width, item_height_));
            }
            y += item_height_;
        }

        // 记录内容总高度
        int content_height = static_cast<int>(visible_list_.size()) * item_height_;
        renderer->pop_scissor();

        // 滚动条
        if (content_height > content_area.height) {
            render_scrollbar(renderer, content_area, content_height);
        }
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
                rebuild_visible_list();
                if (on_search_changed_) on_search_changed_(search_text_);
                return true;
            }
        }

        auto* m = e.mouse();
        if (!m) return false;

        int w = bounds_.width;
        rect tree_rect(bounds_.x, bounds_.y, w, bounds_.height);

        // 拖拽滚动条
        if (e.type == ui_event_type::mouse_button_up) {
            if (is_dragging_scrollbar_) {
                is_dragging_scrollbar_ = false;
                return true;
            }
        }

        if (e.type == ui_event_type::mouse_motion) {
            if (is_dragging_scrollbar_) {
                int delta = m->y - scrollbar_drag_start_y_;
                scroll_offset_ = std::clamp(
                    scrollbar_drag_start_offset_ + delta,
                    0, std::max(0, get_content_height() - bounds_.height));
                return true;
            }

            // 更新 hovered 状态
            int old_hovered = hovered_id_;
            hovered_id_ = hit_test_item(m->x, m->y);
            if (hovered_id_ != old_hovered) {
                // 标记需要重绘（由外部 update 驱动）
            }
            return false;
        }

        if (e.type == ui_event_type::mouse_button_down) {
            // 点击时获得焦点
            if (tree_rect.contains(m->x, m->y)) {
                has_focus_ = true;
                // 如果没有选中节点，自动选中第一个可见节点
                if (selected_id_ == -1 && !visible_list_.empty()) {
                    select_node(visible_list_.front().node_id);
                }
            }

            // 搜索栏
            if (show_search_) {
                int search_y = bounds_.y;
                rect search_rect(bounds_.x, search_y, w, search_bar_height_);
                if (search_rect.contains(m->x, m->y)) {
                    return true;
                }
            }

            // 内容区域
            int content_y = bounds_.y + (show_search_ ? search_bar_height_ : 0);
            rect content_area(bounds_.x, content_y, w, bounds_.height - (show_search_ ? search_bar_height_ : 0));

            if (content_area.contains(m->x, m->y)) {
                return handle_item_click(m->x, m->y, content_area);
            }

            return tree_rect.contains(m->x, m->y);
        }

        // 鼠标滚轮
        if (e.type == ui_event_type::mouse_wheel) {
            if (tree_rect.contains(m->x, m->y)) {
                scroll_offset_ -= m->wheel_y * item_height_ * 3;
                clamp_scroll();
                return true;
            }
        }

        return false;
    }

private:
    // ===== 可见节点信息 =====
    struct visible_item {
        int node_id;
        int depth;
        bool has_children;
        bool expanded;
        bool selected;
        bool hovered;
        std::string text;
        std::string icon;
    };

    // ===== 层级重建 =====

    void rebuild_hierarchy() {
        // 计算每个节点的深度
        for (auto& n : nodes_) {
            n.depth = 0;
            int parent = n.parent_id;
            while (parent != -1) {
                auto* pNode = find_node(parent);
                if (!pNode) break;
                n.depth++;
                parent = pNode->parent_id;
            }
        }
        rebuild_visible_list();
    }

    void rebuild_visible_list() {
        visible_list_.clear();

        // 收集根节点
        std::vector<int> root_ids;
        for (auto& n : nodes_) {
            if (n.parent_id == -1) {
                root_ids.push_back(n.id);
            }
        }

        // 排序根节点
        std::sort(root_ids.begin(), root_ids.end(), [this](int a, int b) {
            auto* na = find_node(a);
            auto* nb = find_node(b);
            if (!na || !nb) return false;
            return na->sort_order < nb->sort_order;
        });

        // 递归构建可见列表
        for (int root_id : root_ids) {
            build_visible_list_recursive(root_id);
        }
    }

    void build_visible_list_recursive(int node_id) {
        auto* node = find_node(node_id);
        if (!node) return;

        // 搜索过滤
        if (!search_text_.empty() && !matches_filter(node->text)) {
            // 检查是否有子节点匹配
            bool has_matching_child = false;
            for (auto& n : nodes_) {
                if (n.parent_id == node_id && matches_filter(n.text)) {
                    has_matching_child = true;
                    break;
                }
            }
            if (!has_matching_child) return;
        }

        visible_item vi;
        vi.node_id = node->id;
        vi.depth = node->depth;
        vi.has_children = has_children(node_id);
        vi.expanded = node->expanded;
        vi.selected = node->selected;
        vi.hovered = (node_id == hovered_id_);
        vi.text = node->text;
        vi.icon = node->icon;

        visible_list_.push_back(vi);

        // 如果展开，递归添加子节点
        if (node->expanded) {
            std::vector<int> child_ids;
            for (auto& n : nodes_) {
                if (n.parent_id == node_id) {
                    child_ids.push_back(n.id);
                }
            }
            std::sort(child_ids.begin(), child_ids.end(), [this](int a, int b) {
                auto* na = find_node(a);
                auto* nb = find_node(b);
                if (!na || !nb) return false;
                return na->sort_order < nb->sort_order;
            });
            for (int child_id : child_ids) {
                build_visible_list_recursive(child_id);
            }
        }
    }

    // ===== 渲染辅助 =====

    void render_search_bar(ui_renderer* renderer, const rect& search_rect) {
        renderer->draw_rect(search_rect, style_.search_bg);
        renderer->draw_rect(search_rect, color::transparent(), style_.search_border);

        auto* font = font_manager::instance().get_default_font();

        // 搜索图标
        renderer->draw_text("[S]",
            point(search_rect.x + 8, search_rect.y + (search_rect.height - 14) / 2),
            font, style_.search_text);

        // 输入文本或占位符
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

    void render_node(ui_renderer* renderer, const visible_item& vi, const rect& item_rect) {
        auto* font = font_manager::instance().get_default_font();
        int x_offset = item_rect.x + vi.depth * indent_size_;

        // 背景
        if (vi.selected) {
            renderer->draw_rect(item_rect, style_.item_active_bg);
            // 左侧指示条
            renderer->draw_rect(
                rect(item_rect.x, item_rect.y, 3, item_rect.height),
                style_.item_active_indicator);
        } else if (vi.hovered) {
            renderer->draw_rect(item_rect, style_.item_hover_bg);
        }

        int text_x = x_offset + 8;
        int text_y = item_rect.y + (item_height_ - 14) / 2;

        // 展开/折叠箭头
        if (vi.has_children) {
            std::string arrow = vi.expanded ? "\u25BC" : "\u25B6"; // ▼ / ▸
            renderer->draw_text(arrow,
                point(x_offset + 4, text_y),
                font, style_.arrow_color);

            text_x = x_offset + 20;
        } else {
            text_x = x_offset + 20;
        }

        // 图标
        if (show_icons_ && !vi.icon.empty()) {
            renderer->draw_text(vi.icon,
                point(text_x, text_y),
                font, style_.icon_color);
            text_x += 18;
        }

        // 连接线（树形线）
        if (show_lines_ && vi.depth > 0) {
            render_tree_lines(renderer, vi, item_rect, font);
        }

        // 文本
        color text_color = vi.selected ? style_.item_active_text : style_.item_text;
        renderer->draw_text(vi.text,
            point(text_x, text_y),
            font, text_color);
    }

    void render_tree_lines(ui_renderer* renderer, const visible_item& vi,
                           const rect& item_rect, ui_font* font) {
        int line_x = item_rect.x + (vi.depth - 1) * indent_size_ + indent_size_ / 2 + 4;
        int line_y = item_rect.y;

        // 竖线（从父节点延伸到当前节点）
        renderer->draw_line(
            point(line_x, line_y),
            point(line_x, line_y + item_height_),
            style_.line_color);

        // 横线（连接到当前节点）
        int horiz_end = item_rect.x + vi.depth * indent_size_ + 4;
        renderer->draw_line(
            point(line_x, line_y + item_height_ / 2),
            point(horiz_end, line_y + item_height_ / 2),
            style_.line_color);
    }

    void render_scrollbar(ui_renderer* renderer, const rect& content_area, int content_height) {
        int track_h = content_area.height;
        int thumb_h = std::max(20, track_h * track_h / content_height);
        int max_scroll = content_height - content_area.height;
        int thumb_y = content_area.y +
            (max_scroll > 0 ? (track_h - thumb_h) * scroll_offset_ / max_scroll : 0);

        // 滚动条滑块
        rect thumb(content_area.get_right() - 4, thumb_y, 4, thumb_h);
        renderer->draw_rect(thumb, style_.scrollbar_thumb);
    }

    // ===== 交互辅助 =====

    int hit_test_item(int mx, int my) const {
        int content_y = bounds_.y + (show_search_ ? search_bar_height_ : 0);
        rect content_area(bounds_.x, content_y, bounds_.width,
                          bounds_.height - (show_search_ ? search_bar_height_ : 0));

        if (!content_area.contains(mx, my)) return -1;

        int y = content_area.y - scroll_offset_;
        for (auto& vi : visible_list_) {
            if (y + item_height_ > content_area.y && y < content_area.get_bottom()) {
                rect item_rect(content_area.x, y, content_area.width, item_height_);
                if (item_rect.contains(mx, my)) {
                    return vi.node_id;
                }
            }
            y += item_height_;
        }
        return -1;
    }

    bool handle_item_click(int mx, int my, const rect& content_area) {
        int y = content_area.y - scroll_offset_;
        for (auto& vi : visible_list_) {
            if (y + item_height_ > content_area.y && y < content_area.get_bottom()) {
                rect item_rect(content_area.x, y, content_area.width, item_height_);
                if (item_rect.contains(mx, my)) {
                    // 检查是否点击了展开/折叠箭头区域
                    if (vi.has_children) {
                        int arrow_x = content_area.x + vi.depth * indent_size_ + 4;
                        rect arrow_rect(arrow_x, y, 16, item_height_);
                        if (arrow_rect.contains(mx, my)) {
                            toggle_node(vi.node_id);
                            if (on_node_toggle_) on_node_toggle_(vi.node_id, find_node(vi.node_id)->expanded);
                            return true;
                        }
                    }

                    // 选中节点
                    toggle_select(vi.node_id);
                    if (on_node_select_) on_node_select_(vi.node_id);
                    return true;
                }
            }
            y += item_height_;
        }
        return false;
    }

    bool handle_keyboard_nav(ui_event& e) {
        auto* kd = e.key();
        if (!kd) return false;

        // 获取当前选中节点在可见列表中的位置
        int current_idx = -1;
        for (int i = 0; i < static_cast<int>(visible_list_.size()); ++i) {
            if (visible_list_[i].node_id == selected_id_) {
                current_idx = i;
                break;
            }
        }

        switch (static_cast<ui_key_code>(kd->key_code)) {
        case ui_key_code::up:
            if (current_idx > 0) {
                select_node(visible_list_[current_idx - 1].node_id);
                ensure_visible(current_idx - 1);
            } else if (current_idx == -1 && !visible_list_.empty()) {
                // 无选中时，选中最后一个
                select_node(visible_list_.back().node_id);
                ensure_visible(static_cast<int>(visible_list_.size()) - 1);
            }
            if (on_node_select_ && selected_id_ != -1) on_node_select_(selected_id_);
            return true;

        case ui_key_code::down:
            if (current_idx >= 0 && current_idx < static_cast<int>(visible_list_.size()) - 1) {
                select_node(visible_list_[current_idx + 1].node_id);
                ensure_visible(current_idx + 1);
            } else if (current_idx == -1 && !visible_list_.empty()) {
                // 无选中时，选中第一个
                select_node(visible_list_.front().node_id);
                ensure_visible(0);
            }
            if (on_node_select_ && selected_id_ != -1) on_node_select_(selected_id_);
            return true;

        case ui_key_code::left: {
            auto* node = find_node(selected_id_);
            if (node && node->expanded && has_children(selected_id_)) {
                // 折叠当前节点
                collapse_node(selected_id_);
                if (on_node_toggle_) on_node_toggle_(selected_id_, false);
            } else if (node && node->parent_id != -1) {
                // 移动到父节点
                select_node(node->parent_id);
                ensure_visible_by_id(node->parent_id);
                if (on_node_select_) on_node_select_(selected_id_);
            }
            return true;
        }

        case ui_key_code::right: {
            auto* node = find_node(selected_id_);
            if (node && !node->expanded && has_children(selected_id_)) {
                // 展开当前节点
                expand_node(selected_id_);
                if (on_node_toggle_) on_node_toggle_(selected_id_, true);
            } else if (node && node->expanded && has_children(selected_id_)) {
                // 移动到第一个子节点
                int first_child = find_first_child(selected_id_);
                if (first_child != -1) {
                    select_node(first_child);
                    ensure_visible_by_id(first_child);
                    if (on_node_select_) on_node_select_(selected_id_);
                }
            }
            return true;
        }

        case ui_key_code::home:
            if (!visible_list_.empty()) {
                select_node(visible_list_.front().node_id);
                ensure_visible(0);
                if (on_node_select_) on_node_select_(selected_id_);
            }
            return true;

        case ui_key_code::end:
            if (!visible_list_.empty()) {
                select_node(visible_list_.back().node_id);
                ensure_visible(static_cast<int>(visible_list_.size()) - 1);
                if (on_node_select_) on_node_select_(selected_id_);
            }
            return true;

        case ui_key_code::enter:
            if (on_node_select_) on_node_select_(selected_id_);
            return true;

        case ui_key_code::space:
            if (has_children(selected_id_)) {
                toggle_node(selected_id_);
                auto* node = find_node(selected_id_);
                if (node && on_node_toggle_) on_node_toggle_(selected_id_, node->expanded);
            }
            return true;

        case ui_key_code::escape:
            has_focus_ = false;
            return true;

        default:
            break;
        }
        return false;
    }

    // ===== 数据辅助 =====

    bool has_children(int node_id) const {
        for (auto& n : nodes_) {
            if (n.parent_id == node_id) return true;
        }
        return false;
    }

    int find_first_child(int node_id) const {
        int best_id = -1;
        int best_order = INT_MAX;
        for (auto& n : nodes_) {
            if (n.parent_id == node_id && n.sort_order < best_order) {
                best_order = n.sort_order;
                best_id = n.id;
            }
        }
        return best_id;
    }

    void remove_node_recursive(int node_id) {
        // 先递归移除子节点
        std::vector<int> children;
        for (auto& n : nodes_) {
            if (n.parent_id == node_id) {
                children.push_back(n.id);
            }
        }
        for (int child_id : children) {
            remove_node_recursive(child_id);
        }

        // 移除自身
        nodes_.erase(
            std::remove_if(nodes_.begin(), nodes_.end(),
                [node_id](const tree_node& n) { return n.id == node_id; }),
            nodes_.end());

        selected_ids_.erase(node_id);
        if (selected_id_ == node_id) selected_id_ = -1;
    }

    bool matches_filter(const std::string& text) const {
        if (search_text_.empty()) return true;
        std::string lower_text = text;
        std::string lower_search = search_text_;
        std::transform(lower_text.begin(), lower_text.end(), lower_text.begin(), ::tolower);
        std::transform(lower_search.begin(), lower_search.end(), lower_search.begin(), ::tolower);
        return lower_text.find(lower_search) != std::string::npos;
    }

    void ensure_visible(int visible_index) {
        if (visible_index < 0 || visible_index >= static_cast<int>(visible_list_.size())) return;

        int content_area_height = bounds_.height - (show_search_ ? search_bar_height_ : 0);
        int item_top = visible_index * item_height_;
        int item_bottom = item_top + item_height_;

        if (item_top < scroll_offset_) {
            scroll_offset_ = item_top;
        } else if (item_bottom > scroll_offset_ + content_area_height) {
            scroll_offset_ = item_bottom - content_area_height;
        }
        clamp_scroll();
    }

    void ensure_visible_by_id(int node_id) {
        for (int i = 0; i < static_cast<int>(visible_list_.size()); ++i) {
            if (visible_list_[i].node_id == node_id) {
                ensure_visible(i);
                return;
            }
        }
    }

    int get_content_height() const {
        return static_cast<int>(visible_list_.size()) * item_height_;
    }

    void clamp_scroll() {
        int max_scroll = std::max(0, get_content_height() -
            (bounds_.height - (show_search_ ? search_bar_height_ : 0)));
        scroll_offset_ = std::clamp(scroll_offset_, 0, max_scroll);
    }

    // ===== 数据 =====
    std::vector<tree_node> nodes_;
    std::vector<visible_item> visible_list_;
    std::set<int> selected_ids_;
    std::string search_text_;
    std::string search_placeholder_ = "搜索...";

    // 状态
    int selected_id_ = -1;
    int hovered_id_ = -1;
    bool has_focus_ = false;
    bool multi_select_ = false;
    bool show_search_ = false;

    // 布局参数
    int item_height_ = 26;
    int indent_size_ = 20;
    int search_bar_height_ = 32;
    int scroll_offset_ = 0;
    bool show_icons_ = true;
    bool show_lines_ = false;

    // 滚动条拖拽
    bool is_dragging_scrollbar_ = false;
    int scrollbar_drag_start_y_ = 0;
    int scrollbar_drag_start_offset_ = 0;

    // 回调
    std::function<void(int)> on_node_select_;
    std::function<void(int, bool)> on_node_toggle_;
    std::function<void(int)> on_node_dblclick_;
    std::function<void(const std::string&)> on_search_changed_;

    // 样式
    struct tree_style {
        color bg              = color::transparent();
        color border          = color::transparent();
        color search_bg       = color::transparent();
        color search_border   = color::transparent();
        color search_text     = color::transparent();
        color item_text       = color::transparent();
        color item_hover_bg   = color::transparent();
        color item_active_bg  = color::transparent();
        color item_active_indicator = color::transparent();
        color item_active_text = color::transparent();
        color arrow_color     = color::transparent();
        color icon_color      = color::transparent();
        color line_color      = color::transparent();
        color scrollbar_thumb = color::transparent();

        void apply_theme() {
            auto& pal = theme_manager::get().palette();
            if (bg.a == 0)              bg = pal.surface;
            if (border.a == 0)          border = pal.outline_variant;
            if (search_bg.a == 0)       search_bg = pal.surface_variant;
            if (search_border.a == 0)   search_border = pal.outline;
            if (search_text.a == 0)     search_text = pal.on_surface;
            if (item_text.a == 0)       item_text = pal.on_surface;
            if (item_hover_bg.a == 0)   item_hover_bg = pal.primary_container.with_alpha(40);
            if (item_active_bg.a == 0)  item_active_bg = pal.primary_container;
            if (item_active_indicator.a == 0) item_active_indicator = pal.primary;
            if (item_active_text.a == 0) item_active_text = pal.primary;
            if (arrow_color.a == 0)     arrow_color = pal.on_surface_variant;
            if (icon_color.a == 0)      icon_color = pal.on_surface_variant;
            if (line_color.a == 0)      line_color = pal.outline_variant;
            if (scrollbar_thumb.a == 0) scrollbar_thumb = pal.outline_variant;
        }
    } style_;
};

} // namespace control
} // namespace ui

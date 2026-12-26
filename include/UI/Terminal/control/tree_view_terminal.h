#pragma once

/**
 * @file tree_view_terminal.h
 * @brief 终端树形视图控件
 *
 * 支持层级导航、节点展开/折叠、多级选择、键盘导航。
 * 缩进和连接线绘制，与 Window UI TreeView 保持设计一致性。
 */

#include "../terminal_ui.h"
#include "../text_utils.h"
#include <vector>
#include <string>
#include <functional>
#include <set>
#include <algorithm>
#include <stack>

namespace ui {
namespace terminal {

/**
 * @brief 树节点数据
 */
struct tree_view_node {
    int id = -1;
    int parent_id = -1;          ///< 父节点 ID（-1 = 根节点）
    std::string text;
    std::string icon;            ///< 可选图标
    bool enabled = true;
    bool expanded = false;       ///< 展开/折叠状态
    bool selected = false;       ///< 选中状态
    void* user_data = nullptr;   ///< 用户自定义数据

    // 运行时状态（由 tree_view_terminal 维护）
    int depth = 0;               ///< 层级深度
    int sort_order = 0;          ///< 排序序号
};

/**
 * @brief 树形视图配置
 */
struct tree_view_config {
    bool multi_select = false;
    bool show_icons = true;
    bool show_lines = true;                  ///< 是否显示连接线
    int indent_size = 2;                     ///< 每级缩进字符数
    terminal_color fg = colors::opencode::fg;
    terminal_color bg = colors::opencode::bg;
    terminal_color selected_fg = colors::opencode::bg;
    terminal_color selected_bg = colors::opencode::accent;
    terminal_color line_color = colors::opencode::dim;
    terminal_color arrow_color = colors::opencode::dim;
    terminal_color icon_color = colors::opencode::dim;
    ui::widget::TextPolicy text_policy;       ///< 省略号与悬浮气泡策略
};

/**
 * @brief 终端树形视图控件
 *
 * 多级层级树，支持展开/折叠、键盘导航、单选/多选。
 * 使用缩进和连接线显示层级关系。
 */
class tree_view_terminal {
public:
    /// 可见节点信息（渲染用）
    struct visible_item {
        int node_id = -1;
        int depth = 0;
        bool has_children = false;
        bool expanded = false;
        bool selected = false;
        bool is_last_child = false;           ///< 是否为父节点的最后一个子节点
        std::string text;
        std::string icon;
    };

    tree_view_terminal() = default;

    explicit tree_view_terminal(const tree_view_config& config)
        : config_(config) {}

    tree_view_terminal(const tree_view_terminal&) = delete;
    tree_view_terminal& operator=(const tree_view_terminal&) = delete;
    tree_view_terminal(tree_view_terminal&&) = default;
    tree_view_terminal& operator=(tree_view_terminal&&) = default;

    // ---- 配置 ----

    void set_config(const tree_view_config& config) { config_ = config; }
    tree_view_config& get_config() { return config_; }
    const tree_view_config& get_config() const { return config_; }

    void set_multi_select(bool multi) { config_.multi_select = multi; }
    bool is_multi_select() const { return config_.multi_select; }

    // ---- 回调 ----

    void set_on_select(std::function<void(int)> cb) { on_select_ = std::move(cb); }
    void set_on_toggle(std::function<void(int, bool)> cb) { on_toggle_ = std::move(cb); }

    // ---- 节点管理 ----

    void add_node(const tree_view_node& node) {
        nodes_.push_back(node);
        rebuild_hierarchy();
    }

    void add_nodes(const std::vector<tree_view_node>& nodes) {
        for (const auto& n : nodes)
            nodes_.push_back(n);
        rebuild_hierarchy();
    }

    void remove_node(int node_id) {
        remove_node_recursive(node_id);
        rebuild_hierarchy();
    }

    void clear_nodes() {
        nodes_.clear();
        visible_list_.clear();
        selected_ids_.clear();
        highlight_node_id_ = -1;
        scroll_offset_ = 0;
    }

    size_t node_count() const { return nodes_.size(); }

    tree_view_node* find_node(int node_id) {
        for (auto& n : nodes_)
            if (n.id == node_id) return &n;
        return nullptr;
    }

    const tree_view_node* find_node(int node_id) const {
        for (auto& n : nodes_)
            if (n.id == node_id) return &n;
        return nullptr;
    }

    // ---- 展开/折叠 ----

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
            if (has_children(n.id))
                n.expanded = true;
        }
        rebuild_visible_list();
    }

    void collapse_all() {
        for (auto& n : nodes_)
            n.expanded = false;
        rebuild_visible_list();
    }

    bool is_expanded(int node_id) const {
        auto* node = find_node(node_id);
        return node && node->expanded;
    }

    // ---- 选择 ----

    void select_node(int node_id) {
        if (!config_.multi_select) {
            for (auto& n : nodes_)
                n.selected = false;
            selected_ids_.clear();
        }

        auto* node = find_node(node_id);
        if (node && node->enabled) {
            node->selected = true;
            selected_ids_.insert(node_id);
        }
        highlight_node_id_ = node_id;
        ensure_visible_by_id(node_id);
    }

    void deselect_node(int node_id) {
        auto* node = find_node(node_id);
        if (node) {
            node->selected = false;
            selected_ids_.erase(node_id);
        }
    }

    void toggle_select(int node_id) {
        if (config_.multi_select) {
            if (selected_ids_.count(node_id))
                deselect_node(node_id);
            else
                select_node(node_id);
        } else {
            select_node(node_id);
        }
    }

    int get_selected_id() const { return highlight_node_id_; }
    std::vector<int> get_selected_ids() const {
        return std::vector<int>(selected_ids_.begin(), selected_ids_.end());
    }

    void set_highlight(int node_id) {
        if (find_node(node_id)) {
            highlight_node_id_ = node_id;
            ensure_visible_by_id(node_id);
        }
    }

    int get_highlight() const { return highlight_node_id_; }

    // ---- 键盘导航 ----

    void navigate_up() {
        rebuild_visible_list_if_needed();
        int idx = find_visible_index(highlight_node_id_);
        if (idx > 0) {
            highlight_node_id_ = visible_list_[idx - 1].node_id;
            ensure_visible(idx - 1);
        }
    }

    void navigate_down() {
        rebuild_visible_list_if_needed();
        int idx = find_visible_index(highlight_node_id_);
        if (idx >= 0 && idx < static_cast<int>(visible_list_.size()) - 1) {
            highlight_node_id_ = visible_list_[idx + 1].node_id;
            ensure_visible(idx + 1);
        }
    }

    void navigate_left() {
        auto* node = find_node(highlight_node_id_);
        if (!node) return;

        if (node->expanded && has_children(highlight_node_id_)) {
            // 折叠当前节点
            collapse_node(highlight_node_id_);
            if (on_toggle_) on_toggle_(highlight_node_id_, false);
        } else if (node->parent_id != -1) {
            // 移动到父节点
            highlight_node_id_ = node->parent_id;
            ensure_visible_by_id(highlight_node_id_);
        }
    }

    void navigate_right() {
        auto* node = find_node(highlight_node_id_);
        if (!node) return;

        if (!node->expanded && has_children(highlight_node_id_)) {
            // 展开当前节点
            expand_node(highlight_node_id_);
            if (on_toggle_) on_toggle_(highlight_node_id_, true);
        } else if (node->expanded && has_children(highlight_node_id_)) {
            // 移动到第一个子节点
            int first_child = find_first_child(highlight_node_id_);
            if (first_child != -1) {
                highlight_node_id_ = first_child;
                ensure_visible_by_id(first_child);
            }
        }
    }

    void navigate_home() {
        rebuild_visible_list_if_needed();
        if (!visible_list_.empty()) {
            highlight_node_id_ = visible_list_.front().node_id;
            ensure_visible(0);
        }
    }

    void navigate_end() {
        rebuild_visible_list_if_needed();
        if (!visible_list_.empty()) {
            highlight_node_id_ = visible_list_.back().node_id;
            ensure_visible(static_cast<int>(visible_list_.size()) - 1);
        }
    }

    // ---- 键盘事件 ----

    /**
     * @brief 处理键盘事件
     * @return 是否发生了选中操作
     */
    bool handle_key(int key) {
        rebuild_visible_list_if_needed();
        if (visible_list_.empty()) return false;

        switch (key) {
            case KEY_UP:
                navigate_up();
                return false;

            case KEY_DOWN:
                navigate_down();
                return false;

            case KEY_LEFT:
                navigate_left();
                return false;

            case KEY_RIGHT:
                navigate_right();
                return false;

            case KEY_HOME:
                navigate_home();
                return false;

            case KEY_END:
                navigate_end();
                return false;

            case KEY_ENTER:
                // Enter 展开/折叠或选中
                if (has_children(highlight_node_id_)) {
                    toggle_node(highlight_node_id_);
                    if (on_toggle_) {
                        auto* node = find_node(highlight_node_id_);
                        on_toggle_(highlight_node_id_, node && node->expanded);
                    }
                } else {
                    select_node(highlight_node_id_);
                    if (on_select_) on_select_(highlight_node_id_);
                    return true;
                }
                return false;

            case ' ':
                // 空格选中
                toggle_select(highlight_node_id_);
                if (on_select_) on_select_(highlight_node_id_);
                return true;

            default:
                return false;
        }
    }

    // ---- 渲染 ----

    /**
     * @brief 渲染树形视图
     * @param cvs 画布
     * @param area 渲染区域
     */
    void render(canvas& cvs, const rect& area) {
        if (area.is_empty()) return;

        rebuild_visible_list_if_needed();

        int total = static_cast<int>(visible_list_.size());
        if (total == 0) return;

        visible_lines_ = area.height;
        if (visible_lines_ <= 0) visible_lines_ = 1;

        ensure_visible_by_id(highlight_node_id_);

        int draw_count = std::min(visible_lines_, total - scroll_offset_);
        for (int i = 0; i < draw_count; ++i) {
            int vi_idx = scroll_offset_ + i;
            if (vi_idx >= total) break;

            const auto& vi = visible_list_[vi_idx];
            int y = area.y + i;

            bool is_highlighted = (vi.node_id == highlight_node_id_);
            render_node(cvs, area, vi, y, is_highlighted);
        }
    }

    // ---- 键码常量 ----
    static constexpr int KEY_UP        = 0x0100;
    static constexpr int KEY_DOWN      = 0x0101;
    static constexpr int KEY_LEFT      = 0x0102;
    static constexpr int KEY_RIGHT     = 0x0103;
    static constexpr int KEY_ENTER     = '\r';
    static constexpr int KEY_ESC       = '\x1b';
    static constexpr int KEY_PAGE_UP   = 0x0107;
    static constexpr int KEY_PAGE_DOWN = 0x0108;
    static constexpr int KEY_HOME      = 0x0105;
    static constexpr int KEY_END       = 0x0106;

private:
    tree_view_config config_;
    std::vector<tree_view_node> nodes_;
    std::vector<visible_item> visible_list_;
    std::set<int> selected_ids_;
    int highlight_node_id_ = -1;
    int scroll_offset_ = 0;
    int visible_lines_ = 10;
    bool visible_dirty_ = true;

    std::function<void(int)> on_select_;
    std::function<void(int, bool)> on_toggle_;

    // ---- 层级重建 ----

    void rebuild_hierarchy() {
        // 计算每个节点的深度
        for (auto& n : nodes_) {
            n.depth = 0;
            int parent = n.parent_id;
            while (parent != -1) {
                auto* p = find_node(parent);
                if (!p) break;
                n.depth++;
                parent = p->parent_id;
            }
        }

        // 标记最后一个子节点
        for (auto& n : nodes_) {
            if (n.parent_id != -1) {
                auto* parent = find_node(n.parent_id);
                if (parent) {
                    // 查找父节点的所有子节点中 sort_order 最大的
                    int max_order = -1;
                    for (auto& s : nodes_) {
                        if (s.parent_id == n.parent_id && s.sort_order > max_order)
                            max_order = s.sort_order;
                    }
                    n.sort_order = (n.sort_order == 0 && max_order < 0)
                        ? n.id : n.sort_order;
                }
            }
        }

        visible_dirty_ = true;
    }

    void rebuild_visible_list() {
        visible_list_.clear();
        visible_dirty_ = false;

        // 收集根节点并按 sort_order 排序
        std::vector<int> root_ids;
        for (auto& n : nodes_) {
            if (n.parent_id == -1)
                root_ids.push_back(n.id);
        }
        std::sort(root_ids.begin(), root_ids.end(), [this](int a, int b) {
            auto* na = find_node(a);
            auto* nb = find_node(b);
            if (!na || !nb) return false;
            return na->sort_order < nb->sort_order;
        });

        for (int root_id : root_ids)
            build_visible_recursive(root_id, true);
    }

    void build_visible_recursive(int node_id, bool is_last) {
        auto* node = find_node(node_id);
        if (!node) return;

        visible_item vi;
        vi.node_id = node->id;
        vi.depth = node->depth;
        vi.has_children = has_children(node_id);
        vi.expanded = node->expanded;
        vi.selected = node->selected;
        vi.is_last_child = is_last;
        vi.text = node->text;
        vi.icon = node->icon;
        visible_list_.push_back(vi);

        // 如果展开，递归添加子节点
        if (node->expanded) {
            std::vector<int> child_ids;
            for (auto& n : nodes_) {
                if (n.parent_id == node_id)
                    child_ids.push_back(n.id);
            }
            std::sort(child_ids.begin(), child_ids.end(), [this](int a, int b) {
                auto* na = find_node(a);
                auto* nb = find_node(b);
                if (!na || !nb) return false;
                return na->sort_order < nb->sort_order;
            });

            for (size_t i = 0; i < child_ids.size(); ++i) {
                build_visible_recursive(child_ids[i], i == child_ids.size() - 1);
            }
        }
    }

    void rebuild_visible_list_if_needed() {
        if (visible_dirty_)
            rebuild_visible_list();
    }

    // ---- 渲染辅助 ----

    void render_node(canvas& cvs, const rect& area,
                     const visible_item& vi, int y, bool is_highlighted) {
        int x = area.x;

        // 背景
        terminal_color fg = config_.fg;
        terminal_color bg = config_.bg;

        if (is_highlighted && find_node(vi.node_id) && find_node(vi.node_id)->enabled) {
            fg = config_.selected_fg;
            bg = config_.selected_bg;
        }

        // 填充高亮背景
        if (is_highlighted) {
            for (int cx = area.x; cx < area.x + area.width; ++cx) {
                cvs.set_cell(cx, y, cell{U' ', fg, bg});
            }
        }

        // 缩进
        int indent = vi.depth * config_.indent_size;
        x += indent;

        // 连接线
        if (config_.show_lines && vi.depth > 0) {
            // 绘制垂直线
            for (int d = 0; d < vi.depth; ++d) {
                int line_x = area.x + d * config_.indent_size + config_.indent_size / 2;
                cvs.set_cell(line_x, y, cell{U'│', config_.line_color, bg});
            }
        }

        // 展开/折叠箭头
        if (vi.has_children) {
            std::string arrow = vi.expanded ? "▼" : "▶";
            cvs.draw_text(x, y, arrow, is_highlighted ? fg : config_.arrow_color, bg);
            x += 2;
        } else {
            x += 2;
        }

        // 图标
        if (config_.show_icons && !vi.icon.empty()) {
            cvs.draw_text(x, y, vi.icon, config_.icon_color, bg);
            x += text_utils::string_width(vi.icon) + 1;
        }

        // 文本
        int max_width = area.x + area.width - x - 1;
        std::string display_text = text_utils::truncate_utf8_with_ellipsis(
            vi.text, max_width, config_.text_policy);
        cvs.draw_text(x, y, display_text, fg, bg);
    }

    // ---- 数据辅助 ----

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

    int find_visible_index(int node_id) const {
        for (int i = 0; i < static_cast<int>(visible_list_.size()); ++i) {
            if (visible_list_[i].node_id == node_id)
                return i;
        }
        return -1;
    }

    void ensure_visible(int visible_index) {
        if (visible_index < 0 || visible_index >= static_cast<int>(visible_list_.size()))
            return;

        if (visible_index < scroll_offset_) {
            scroll_offset_ = visible_index;
        } else if (visible_index >= scroll_offset_ + visible_lines_) {
            scroll_offset_ = visible_index - visible_lines_ + 1;
        }
        scroll_offset_ = std::clamp(scroll_offset_, 0, get_max_scroll());
    }

    void ensure_visible_by_id(int node_id) {
        rebuild_visible_list_if_needed();
        int idx = find_visible_index(node_id);
        if (idx >= 0) ensure_visible(idx);
    }

    int get_max_scroll() const {
        int total = static_cast<int>(visible_list_.size());
        return std::max(0, total - visible_lines_);
    }

    void remove_node_recursive(int node_id) {
        std::vector<int> children;
        for (auto& n : nodes_) {
            if (n.parent_id == node_id)
                children.push_back(n.id);
        }
        for (int child_id : children)
            remove_node_recursive(child_id);

        nodes_.erase(
            std::remove_if(nodes_.begin(), nodes_.end(),
                [node_id](const tree_view_node& n) { return n.id == node_id; }),
            nodes_.end());

        selected_ids_.erase(node_id);
        if (highlight_node_id_ == node_id)
            highlight_node_id_ = -1;
    }
};

} // namespace terminal
} // namespace ui
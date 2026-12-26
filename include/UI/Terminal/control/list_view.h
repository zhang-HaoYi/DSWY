#pragma once

/**
 * @file list_view.h
 * @brief 列表视图控件
 *
 * 提供终端列表视图，支持单选/多选、滚动、高亮和自定义项渲染。
 * 与 Window UI 的 TreeView 保持视觉和交互一致性。
 */

#include "../terminal_ui.h"
#include "../text_utils.h"
#include <vector>
#include <string>
#include <functional>
#include <set>
#include <algorithm>

namespace ui {
namespace terminal {

/**
 * @brief 列表项数据
 */
struct list_view_item {
    int id = -1;
    std::string text;
    std::string icon;                  ///< 可选图标文本
    bool enabled = true;
    bool selected = false;

    list_view_item() = default;
    list_view_item(int id, const std::string& text,
                   const std::string& icon = "")
        : id(id), text(text), icon(icon), enabled(true) {}
    list_view_item(int id, const std::string& text, bool enabled_val)
        : id(id), text(text), enabled(enabled_val) {}
};

/**
 * @brief 列表视图配置
 */
struct list_view_config {
    bool multi_select = false;                       ///< 是否允许多选
    bool show_icons = false;                         ///< 是否显示图标
    bool show_scrollbar = true;                      ///< 是否显示滚动条
    int item_height = 1;                             ///< 每项行高
    terminal_color fg = colors::opencode::fg;
    terminal_color bg = colors::opencode::bg;
    terminal_color selected_fg = colors::opencode::bg;
    terminal_color selected_bg = colors::opencode::accent;
    terminal_color disabled_fg = colors::opencode::dim;
    terminal_color highlight_fg = colors::opencode::accent;
    terminal_color hover_fg = colors::opencode::bg;
    terminal_color hover_bg = colors::opencode::input_bg;
    terminal_color scrollbar_fg = colors::opencode::dim;
    ui::widget::TextPolicy text_policy;       ///< 省略号与悬浮气泡策略
};

/**
 * @brief 列表视图控件
 *
 * 支持单选/多选、滚动、高亮、自定义渲染。
 * 可通过 render() 绘制到画布，通过 handle_key() 处理键盘事件。
 */
class list_view {
public:
    /// 自定义项渲染回调：canvas, 项区域, 项数据, 是否高亮
    using item_renderer = std::function<void(canvas&, const rect&,
                                             const list_view_item&, bool)>;

    list_view() = default;

    explicit list_view(const list_view_config& config)
        : config_(config) {}

    list_view(const list_view&) = delete;
    list_view& operator=(const list_view&) = delete;
    list_view(list_view&&) = default;
    list_view& operator=(list_view&&) = default;

    // ---- 配置 ----

    void set_config(const list_view_config& config) { config_ = config; }
    list_view_config& get_config() { return config_; }
    const list_view_config& get_config() const { return config_; }

    void set_multi_select(bool multi) { config_.multi_select = multi; }
    bool is_multi_select() const { return config_.multi_select; }

    void set_item_renderer(item_renderer renderer) {
        custom_renderer_ = std::move(renderer);
    }

    // ---- 项管理 ----

    void add_item(const list_view_item& item) {
        items_.push_back(item);
    }

    void add_items(const std::vector<list_view_item>& items) {
        for (const auto& item : items)
            items_.push_back(item);
    }

    void insert_item(int index, const list_view_item& item) {
        if (index >= 0 && index <= static_cast<int>(items_.size()))
            items_.insert(items_.begin() + index, item);
    }

    void remove_item(int index) {
        if (index >= 0 && index < static_cast<int>(items_.size())) {
            if (items_[index].selected) {
                selected_ids_.erase(items_[index].id);
            }
            items_.erase(items_.begin() + index);
            clamp_selection();
        }
    }

    void clear_items() {
        items_.clear();
        selected_ids_.clear();
        highlight_index_ = 0;
        scroll_offset_ = 0;
    }

    size_t item_count() const { return items_.size(); }
    bool is_empty() const { return items_.empty(); }

    list_view_item* get_item(int index) {
        if (index >= 0 && index < static_cast<int>(items_.size()))
            return &items_[index];
        return nullptr;
    }

    const list_view_item* get_item(int index) const {
        if (index >= 0 && index < static_cast<int>(items_.size()))
            return &items_[index];
        return nullptr;
    }

    // ---- 选择 ----

    void select_item(int id) {
        if (!config_.multi_select) {
            // 单选：清除所有选中
            for (auto& item : items_)
                item.selected = false;
            selected_ids_.clear();
        }

        for (auto& item : items_) {
            if (item.id == id && item.enabled) {
                item.selected = true;
                selected_ids_.insert(id);
                break;
            }
        }
    }

    void deselect_item(int id) {
        for (auto& item : items_) {
            if (item.id == id) {
                item.selected = false;
                break;
            }
        }
        selected_ids_.erase(id);
    }

    void toggle_select(int id) {
        if (config_.multi_select) {
            auto it = selected_ids_.find(id);
            if (it != selected_ids_.end())
                deselect_item(id);
            else
                select_item(id);
        } else {
            select_item(id);
        }
    }

    void select_all() {
        if (!config_.multi_select) return;
        for (auto& item : items_) {
            if (item.enabled) {
                item.selected = true;
                selected_ids_.insert(item.id);
            }
        }
    }

    void deselect_all() {
        for (auto& item : items_)
            item.selected = false;
        selected_ids_.clear();
    }

    int get_selected_id() const {
        if (selected_ids_.empty()) return -1;
        return *selected_ids_.begin();
    }

    std::vector<int> get_selected_ids() const {
        return std::vector<int>(selected_ids_.begin(), selected_ids_.end());
    }

    size_t selected_count() const { return selected_ids_.size(); }

    // ---- 高亮（当前聚焦项） ----

    void set_highlight(int index) {
        if (index >= 0 && index < static_cast<int>(items_.size()))
            highlight_index_ = index;
        ensure_visible(highlight_index_);
    }

    int get_highlight() const { return highlight_index_; }

    // ---- 悬浮态与鼠标交互 ----

    void set_hovered(bool hovered) {
        hovered_ = hovered;
        if (!hovered) hovered_index_ = -1;
    }
    bool is_hovered() const { return hovered_; }
    int hovered_index() const { return hovered_index_; }

    /// @brief 屏幕字符格坐标 -> 项下标（考虑滚动偏移与滚动条；不在列表内返回 -1）
    int item_index_at(int mx, int my, const rect& area) const {
        if (area.is_empty() || config_.item_height <= 0 || items_.empty()) return -1;
        if (mx < area.x || mx >= area.x + area.width ||
            my < area.y || my >= area.y + area.height) return -1;
        const int sb = config_.show_scrollbar ? 1 : 0;
        if (mx >= area.x + area.width - sb) return -1;
        const int row = (my - area.y) / config_.item_height;
        const int idx = scroll_offset_ + row;
        if (idx < 0 || idx >= static_cast<int>(items_.size())) return -1;
        return idx;
    }

    /**
     * @brief 鼠标事件：悬浮高亮、左键选中激活、滚轮滚动
     * @param m 屏幕字符格鼠标事件
     * @param area 列表渲染矩形（绝对坐标）
     * @return true 表示消费了该事件；点击禁用项消费但不改变选中
     */
    bool handle_mouse(const terminal_mouse_event& m, const rect& area) {
        if (area.is_empty() || items_.empty()) return false;
        switch (m.type) {
            case terminal_mouse_event::kind::move: {
                const int idx = item_index_at(m.x, m.y, area);
                hovered_ = (idx >= 0);
                hovered_index_ = idx;
                hovered_x_ = m.x;
                hovered_y_ = m.y;
                return hovered_;
            }
            case terminal_mouse_event::kind::wheel:
                if (m.wheel_delta >= 0) scroll_up(3);
                else scroll_down(3);
                return true;
            case terminal_mouse_event::kind::press:
            case terminal_mouse_event::kind::double_click: {
                if (m.button != 1) return false;
                const int idx = item_index_at(m.x, m.y, area);
                if (idx < 0) return false;
                set_highlight(idx);
                if (items_[static_cast<std::size_t>(idx)].enabled) {
                    toggle_select(items_[static_cast<std::size_t>(idx)].id);
                }
                return true;
            }
            default:
                return false;
        }
    }

    // ---- 滚屏 ----

    void scroll_to(int offset) {
        scroll_offset_ = std::clamp(offset, 0, get_max_scroll());
    }

    void scroll_up(int lines = 1) {
        scroll_offset_ = std::max(0, scroll_offset_ - lines);
    }

    void scroll_down(int lines = 1) {
        scroll_offset_ = std::min(get_max_scroll(), scroll_offset_ + lines);
    }

    void scroll_page_up() {
        scroll_up(std::max(1, visible_lines_));
    }

    void scroll_page_down() {
        scroll_down(std::max(1, visible_lines_));
    }

    int get_scroll_offset() const { return scroll_offset_; }

    // ---- 渲染 ----

    /**
     * @brief 渲染列表视图
     * @param cvs 画布
     * @param area 渲染区域
     */
    void render(canvas& cvs, const rect& area) {
        if (area.is_empty()) return;

        // 悬浮索引按当前滚动偏移与区域重算（尺寸或滚动变化后仍准确）
        hovered_index_ = hovered_ ? item_index_at(hovered_x_, hovered_y_, area) : -1;

        int total = static_cast<int>(items_.size());
        if (total == 0) return;

        visible_lines_ = area.height / config_.item_height;
        if (visible_lines_ <= 0) visible_lines_ = 1;

        // 确保高亮项可见
        ensure_visible(highlight_index_);

        // 计算滚动条区域
        int scrollbar_width = config_.show_scrollbar ? 1 : 0;
        int content_width = area.width - scrollbar_width;
        rect content_area{area.x, area.y, content_width, area.height};

        // 绘制可见项
        int draw_count = std::min(visible_lines_, total - scroll_offset_);
        for (int i = 0; i < draw_count; ++i) {
            int item_idx = scroll_offset_ + i;
            if (item_idx >= total) break;

            const auto& item = items_[item_idx];
            int y = area.y + i * config_.item_height;
            rect item_area{area.x, y, content_width, config_.item_height};

            bool is_highlighted = (item_idx == highlight_index_);
            bool is_hovered = (item_idx == hovered_index_) && !is_highlighted;

            if (custom_renderer_) {
                custom_renderer_(cvs, item_area, item, is_highlighted);
            } else {
                render_default_item(cvs, item_area, item, is_highlighted, is_hovered);
            }
        }

        // 绘制滚动条
        if (config_.show_scrollbar && total > visible_lines_) {
            render_scrollbar(cvs, area);
        }
    }

    // ---- 键盘事件 ----

    /**
     * @brief 处理键盘事件
     * @return 是否发生了选中操作（Enter/空格选中）
     */
    bool handle_key(int key) {
        if (items_.empty()) return false;

        switch (key) {
            case KEY_UP:
                move_highlight(-1);
                return false;

            case KEY_DOWN:
                move_highlight(1);
                return false;

            case KEY_PAGE_UP:
                move_highlight(-visible_lines_);
                return false;

            case KEY_PAGE_DOWN:
                move_highlight(visible_lines_);
                return false;

            case KEY_HOME:
                highlight_index_ = 0;
                ensure_visible(0);
                return false;

            case KEY_END:
                highlight_index_ = static_cast<int>(items_.size()) - 1;
                ensure_visible(highlight_index_);
                return false;

            case terminal_ui_manager::kMouseWheelUpKey:
                scroll_up(3);
                return true;

            case terminal_ui_manager::kMouseWheelDownKey:
                scroll_down(3);
                return true;

            case KEY_ENTER:
            case ' ':
                if (highlight_index_ >= 0 &&
                    highlight_index_ < static_cast<int>(items_.size()) &&
                    items_[highlight_index_].enabled) {
                    toggle_select(items_[highlight_index_].id);
                    return true;
                }
                return false;

            default:
                return false;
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
    list_view_config config_;
    std::vector<list_view_item> items_;
    std::set<int> selected_ids_;
    int highlight_index_ = 0;
    int scroll_offset_ = 0;
    int visible_lines_ = 10;
    bool hovered_ = false;
    int hovered_index_ = -1;
    int hovered_x_ = -1;
    int hovered_y_ = -1;
    item_renderer custom_renderer_;

    // ---- 辅助 ----

    void move_highlight(int delta) {
        int new_index = highlight_index_ + delta;
        new_index = std::clamp(new_index, 0,
                               static_cast<int>(items_.size()) - 1);
        highlight_index_ = new_index;
        ensure_visible(highlight_index_);
    }

    void ensure_visible(int index) {
        if (index < scroll_offset_) {
            scroll_offset_ = index;
        } else if (index >= scroll_offset_ + visible_lines_) {
            scroll_offset_ = index - visible_lines_ + 1;
        }
        scroll_offset_ = std::clamp(scroll_offset_, 0, get_max_scroll());
    }

    int get_max_scroll() const {
        int total = static_cast<int>(items_.size());
        return std::max(0, total - visible_lines_);
    }

    void clamp_selection() {
        if (highlight_index_ >= static_cast<int>(items_.size()))
            highlight_index_ = std::max(0, static_cast<int>(items_.size()) - 1);
        ensure_visible(highlight_index_);
    }

    // ---- 渲染辅助 ----

    void render_default_item(canvas& cvs, const rect& item_area,
                             const list_view_item& item, bool is_highlighted,
                             bool is_hovered = false) {
        // 清空行背景
        for (int y = item_area.y; y < item_area.y + item_area.height; ++y)
            for (int x = item_area.x; x < item_area.x + item_area.width; ++x)
                cvs.set_cell(x, y, cell{U' ', config_.fg, config_.bg});

        // 确定颜色
        terminal_color fg, bg;
        if (is_highlighted && item.enabled) {
            fg = config_.selected_fg;
            bg = config_.selected_bg;
        } else if (is_hovered && item.enabled) {
            fg = config_.hover_fg;
            bg = config_.hover_bg;
        } else if (!item.enabled) {
            fg = config_.disabled_fg;
            bg = config_.bg;
        } else if (item.selected) {
            fg = config_.highlight_fg;
            bg = config_.bg;
        } else {
            fg = config_.fg;
            bg = config_.bg;
        }

        // 高亮行背景填充
        if (is_highlighted && item.enabled) {
            for (int y = item_area.y; y < item_area.y + item_area.height; ++y)
                for (int x = item_area.x; x < item_area.x + item_area.width; ++x)
                    cvs.set_cell(x, y, cell{U' ', fg, bg});
        }

        // 构建文本
        std::string display_text;
        if (is_highlighted)
            display_text += "▸ ";
        else
            display_text += "  ";

        if (config_.show_icons && !item.icon.empty())
            display_text += item.icon + " ";

        display_text += item.text;

        // 裁剪
        int max_width = item_area.width - 2;
        display_text = text_utils::truncate_utf8_with_ellipsis(
            display_text, max_width, config_.text_policy);

        cvs.draw_text(item_area.x + 1, item_area.y, display_text, fg, bg);
    }

    void render_scrollbar(canvas& cvs, const rect& area) {
        int total = static_cast<int>(items_.size());
        if (total <= visible_lines_) return;

        int sb_x = area.x + area.width - 1;
        float thumb_height_f = static_cast<float>(area.height) * visible_lines_ / total;
        int thumb_height = std::max(1, static_cast<int>(thumb_height_f));
        float max_scroll = static_cast<float>(total - visible_lines_);
        float thumb_y_f = (max_scroll > 0.f)
            ? (static_cast<float>(scroll_offset_) / max_scroll) * (area.height - thumb_height)
            : 0.f;
        int thumb_y = area.y + static_cast<int>(thumb_y_f);

        for (int y = area.y; y < area.y + area.height; ++y) {
            char32_t ch = (y >= thumb_y && y < thumb_y + thumb_height)
                        ? U'█' : U'░';
            cvs.set_cell(sb_x, y, cell{ch, config_.scrollbar_fg,
                                        terminal_color::default_color()});
        }
    }
};

} // namespace terminal
} // namespace ui
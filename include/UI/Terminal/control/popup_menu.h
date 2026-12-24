#pragma once

/**
 * @file popup_menu.h
 * @brief 弹出菜单控件 - 支持模态弹出菜单和右键菜单
 *
 * 继承 terminal_widget 基类，提供浮动弹出菜单，支持：
 *   - 菜单项添加和分隔符
 *   - 弹出位置控制
 *   - 键盘导航（Up/Down/Enter/Escape）
 *   - 鼠标点击选择
 *   - 菜单项禁用状态
 */

#include "widgets.h"
#include <vector>
#include <functional>
#include <string>
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 菜单项
struct popup_menu_item {
    std::string text;
    std::string shortcut;
    std::function<void()> callback;
    bool enabled = true;
    bool is_separator = false;
};

/// @brief 弹出菜单控件
class terminal_popup_menu : public terminal_widget {
public:
    terminal_popup_menu() = default;

    // ===== 菜单构建 =====

    void add_item(const std::string& text, std::function<void()> callback,
                  const std::string& shortcut = "") {
        items_.push_back({text, shortcut, std::move(callback), true, false});
    }

    void add_separator() {
        items_.push_back({"", "", nullptr, true, true});
    }

    void clear_items() { items_.clear(); }
    size_t item_count() const { return items_.size(); }

    // ===== 弹出控制 =====

    void show(int x, int y) {
        pos_x_ = x;
        pos_y_ = y;
        selected_ = 0;
        visible_ = true;
        // 跳过初始分隔符，选中第一个有效项
        ensure_valid_selection();
    }

    void hide() { visible_ = false; }
    bool is_showing() const { return visible_; }

    // ===== 选中高亮 =====

    void set_selected_index(int idx) {
        if (idx >= 0 && idx < static_cast<int>(items_.size())) {
            selected_ = idx;
        }
    }

    int selected_index() const { return selected_; }

    // ===== 更新与渲染 =====

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!visible_ || items_.empty()) return;

        const auto& pal = palette();
        int menu_w = calculate_width();
        int menu_h = calculate_height();

        rect menu_rect = {pos_x_, pos_y_, menu_w, menu_h};

        // 绘制菜单背景和边框
        cvs.draw_border(menu_rect, border_style::single, pal.border, pal.input_bg);

        // 绘制菜单项
        int y = pos_y_ + 1;
        for (size_t i = 0; i < items_.size(); ++i) {
            const auto& item = items_[i];
            if (item.is_separator) {
                // 分隔线
                for (int x = pos_x_ + 1; x < pos_x_ + menu_w - 1; ++x)
                    cvs.set_cell(x, y, cell{U'\u2500', pal.dim, pal.input_bg});
            } else {
                // 菜单项背景
                bool is_selected = (static_cast<int>(i) == selected_);
                terminal_color bg = is_selected ? pal.accent : pal.input_bg;
                terminal_color fg = item.enabled
                    ? (is_selected ? pal.bg : pal.fg)
                    : pal.dim;

                for (int x = pos_x_ + 1; x < pos_x_ + menu_w - 1; ++x)
                    cvs.set_cell(x, y, cell{U' ', fg, bg});

                // 文本
                int text_max_w = menu_w - 4;
                cvs.draw_text_bounded(pos_x_ + 2, y, text_max_w,
                                      item.text, fg, bg);

                // 快捷键（右对齐）
                if (!item.shortcut.empty()) {
                    int shortcut_x = pos_x_ + menu_w - 2 - static_cast<int>(item.shortcut.size());
                    cvs.draw_text_bounded(shortcut_x, y, static_cast<int>(item.shortcut.size()),
                                          item.shortcut, fg, bg);
                }
            }
            ++y;
        }
    }

    // ===== 键盘事件 =====

    bool handle_key(int key_code) override {
        if (!visible_ || !is_enabled()) return false;

        switch (key_code) {
            case key::up:
                select_prev();
                return true;
            case key::down:
                select_next();
                return true;
            case key::enter:
            case key::space:
                activate_selected();
                return true;
            case key::esc:
                hide();
                return true;
        }
        return false;
    }

    // ===== 鼠标事件 =====

    /// @brief 处理鼠标事件（外部调用，非 virtual override）
    /// @param x 屏幕字符格 x 坐标
    /// @param y 屏幕字符格 y 坐标
    /// @param pressed 是否为按下事件
    /// @return true 表示消费了该事件
    bool handle_mouse(int x, int y, bool pressed) {
        if (!visible_ || !is_enabled()) return false;

        rect menu_rect = {pos_x_, pos_y_, calculate_width(), calculate_height()};
        if (!menu_rect.contains(x, y)) {
            if (pressed) hide();
            return false;
        }

        // 计算点击的菜单项
        int item_y = y - pos_y_ - 1;
        int current_item = 0;
        for (size_t i = 0; i < items_.size(); ++i) {
            if (items_[i].is_separator) {
                if (item_y == current_item) return true; // 点击分隔符，消费事件
            } else {
                if (item_y == current_item) {
                    selected_ = static_cast<int>(i);
                    if (pressed) activate_selected();
                    return true;
                }
            }
            ++current_item;
        }
        return true;
    }

    /// @brief 统一鼠标入口：菜单内悬浮高亮、点击选择、滚轮移动选中
    bool handle_mouse(const terminal_mouse_event& m, const rect& /*bounds*/) override {
        if (!visible_ || !is_enabled()) {
            set_hovered(false);
            return false;
        }
        const rect menu_rect = {pos_x_, pos_y_, calculate_width(), calculate_height()};
        const bool inside = menu_rect.contains(m.x, m.y);
        if (m.type == terminal_mouse_event::kind::wheel) {
            if (!inside) return false;
            if (m.wheel_delta >= 0) select_prev();
            else select_next();
            return true;
        }
        if (m.type == terminal_mouse_event::kind::move) {
            if (!inside) {
                set_hovered(false);
                return false;
            }
            const int item_y = m.y - pos_y_ - 1;
            int current_item = 0;
            for (std::size_t i = 0; i < items_.size(); ++i) {
                if (item_y == current_item && !items_[i].is_separator &&
                    items_[i].enabled) {
                    selected_ = static_cast<int>(i);
                    set_hovered(true);
                    return true;
                }
                ++current_item;
            }
            set_hovered(false);
            return false;
        }
        const bool pressed = (m.type == terminal_mouse_event::kind::press ||
                              m.type == terminal_mouse_event::kind::double_click);
        return handle_mouse(m.x, m.y, pressed);
    }

private:
    std::vector<popup_menu_item> items_;
    int pos_x_ = 0;
    int pos_y_ = 0;
    int selected_ = 0;
    bool visible_ = false;

    int calculate_width() const {
        int max_width = 10;
        for (const auto& item : items_) {
            if (item.is_separator) continue;
            int w = static_cast<int>(item.text.size()) + 4;
            if (!item.shortcut.empty())
                w += static_cast<int>(item.shortcut.size()) + 2;
            max_width = (std::max)(max_width, w);
        }
        return max_width + 2; // 加上左右边框
    }

    int calculate_height() const {
        return static_cast<int>(items_.size()) + 2; // 加上上下边框
    }

    void select_next() {
        if (items_.empty()) return;
        do {
            selected_ = (selected_ + 1) % static_cast<int>(items_.size());
        } while (items_[selected_].is_separator);
    }

    void select_prev() {
        if (items_.empty()) return;
        do {
            selected_ = (selected_ - 1 + static_cast<int>(items_.size())) %
                        static_cast<int>(items_.size());
        } while (items_[selected_].is_separator);
    }

    void activate_selected() {
        if (selected_ >= 0 && selected_ < static_cast<int>(items_.size())) {
            const auto& item = items_[selected_];
            if (item.enabled && item.callback) {
                item.callback();
            }
            hide();
        }
    }

    /// @brief 确保 selected_ 指向一个非分隔符的有效项
    void ensure_valid_selection() {
        if (items_.empty()) return;
        int attempts = 0;
        while (items_[selected_].is_separator &&
               attempts < static_cast<int>(items_.size())) {
            selected_ = (selected_ + 1) % static_cast<int>(items_.size());
            ++attempts;
        }
    }
};

} // namespace terminal
} // namespace ui
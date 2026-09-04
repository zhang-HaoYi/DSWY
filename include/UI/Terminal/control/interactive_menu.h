#pragma once

/**
 * @file interactive_menu.h
 * @brief 交互式菜单控件
 *
 * 提供终端全屏交互菜单，支持方向键导航、快捷键选择、鼠标点击选择/滚轮滚动
 * 终端原始模式、按键/鼠标读取委托给 terminal_ui_manager 统一管理
 */

#include "../terminal_ui.h"
#include "../text_utils.h"
#include <vector>
#include <string>
#include <functional>
#include <iostream>
#include <thread>
#include <chrono>

namespace ui {

struct menu_item {
    int id = -1;
    std::string label;
    std::string description;
    bool enabled = true;

    menu_item() = default;
    menu_item(int id, const std::string& label, const std::string& desc = "")
        : id(id), label(label), description(desc), enabled(true) {}
    menu_item(int id, const std::string& label, const std::string& desc, bool enabled_val)
        : id(id), label(label), description(desc), enabled(enabled_val) {}
};

enum class menu_action {
    selected,
    cancelled,
    none
};

struct menu_result {
    menu_action action = menu_action::none;
    int selected_id = -1;
};

class interactive_menu {
public:
    interactive_menu() = default;

    ~interactive_menu() {
        restore();
    }

    interactive_menu(const interactive_menu&) = delete;
    interactive_menu& operator=(const interactive_menu&) = delete;
    interactive_menu(interactive_menu&&) = default;
    interactive_menu& operator=(interactive_menu&&) = default;

    void set_title(const std::string& title) { title_ = title; }
    void set_subtitle(const std::string& subtitle) { subtitle_ = subtitle; }
    void set_footer(const std::string& footer) { footer_ = footer; }

    void add_item(const menu_item& item) {
        items_.push_back(item);
    }

    void clear_items() {
        items_.clear();
        selected_index_ = 0;
        scroll_offset_ = 0;
    }

    void set_selected_index(int index) {
        if (index >= 0 && index < static_cast<int>(items_.size()))
            selected_index_ = index;
    }

    menu_result run() {
        if (items_.empty())
            return {menu_action::cancelled, -1};

        auto& ui_man = terminal::terminal_ui_manager::instance();
        if (!ui_man.enable_raw_mode())
            return fallback_run();

        ui_man.initialize({});

        menu_result result;
        while (true) {
            ui_man.check_terminal_resize();
            render();

            // 非阻塞轮询统一输入事件（按键/鼠标）：阻塞读键期间无法感知终端 resize，
            // 改为轮询 + 短休眠，使 resize 能及时检测并重建画布
            terminal::input_event ev = ui_man.poll_event_nowait();
            menu_action action = menu_action::none;

            if (ev.type == terminal::input_event::kind::key && ev.key != ui_man.KEY_NONE) {
                action = handle_key(ev.key);
            } else if (ev.type == terminal::input_event::kind::mouse) {
                action = handle_mouse(ev.mouse);
            }

            if (action == menu_action::selected) {
                result = {menu_action::selected, items_[selected_index_].id};
                break;
            }
            if (action == menu_action::cancelled) {
                result = {menu_action::cancelled, -1};
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        restore();
        return result;
    }

    // 键码常量（与 terminal_ui_manager 保持一致）
    static constexpr int KEY_UP       = 0x0100;
    static constexpr int KEY_DOWN     = 0x0101;
    static constexpr int KEY_LEFT     = 0x0102;
    static constexpr int KEY_RIGHT    = 0x0103;
    static constexpr int KEY_ENTER    = '\r';
    static constexpr int KEY_ESC      = '\x1b';
    static constexpr int KEY_PAGE_UP  = 0x0107;
    static constexpr int KEY_PAGE_DOWN= 0x0108;
    static constexpr int KEY_HOME     = 0x0105;
    static constexpr int KEY_END      = 0x0106;
    static constexpr int KEY_NONE     = -1;

    [[nodiscard]] int get_selected_index() const { return selected_index_; }

    /**
     * @brief 处理按键输入（用于测试，非全屏模式下也可使用）
     */
    menu_action handle_key(int key) {
        return process_key(key);
    }

    /**
     * @brief 处理鼠标输入（屏幕字符格坐标 → 菜单项）
     *
     * - 悬停移动：将选中高亮移动到悬停项（返回 none）
     * - 左键点击：选中并激活对应菜单项（返回 selected）
     * - 右键点击：取消（返回 cancelled）
     * - 滚轮：上下滚动选择
     * 菜单全屏渲染于屏幕 (0,0)，项区从 content_y = HEADER_LINES 开始。
     */
    menu_action handle_mouse(const terminal::terminal_mouse_event& m) {
        if (m.type == terminal::terminal_mouse_event::kind::move) {
            hover_select(m.x, m.y);  // 悬停高亮：将选中移动到悬停项
            return menu_action::none;
        }
        if (m.type == terminal::terminal_mouse_event::kind::wheel) {
            if (m.wheel_delta > 0) move_selection(-1);
            else if (m.wheel_delta < 0) move_selection(1);
            return menu_action::none;
        }
        if (m.type != terminal::terminal_mouse_event::kind::press)
            return menu_action::none;  // double_click 前必有 press，仅处理 press

        if (m.button == 2)            // 右键 = 返回
            return menu_action::cancelled;
        if (m.button != 1)            // 仅响应左键
            return menu_action::none;

        // 点击行 → 菜单项（考虑滚动偏移）
        int item_idx = item_index_at(m.x, m.y);
        if (item_idx >= 0 && item_idx < static_cast<int>(items_.size())) {
            const auto& item = items_[item_idx];
            if (!item.enabled) return menu_action::none;
            selected_index_ = item_idx;
            adjust_scroll();
            return menu_action::selected;
        }
        return menu_action::none;
    }

    void set_background_color(const terminal::terminal_color& bg) { bg_color_ = bg; }

private:
    std::string title_ = "Menu";
    std::string subtitle_;
    std::string footer_ = "Up/Down: Navigate  Enter: Select  Esc: Back";
    std::vector<menu_item> items_;
    int selected_index_ = 0;
    int scroll_offset_ = 0;
    bool restored_ = false;
    terminal::terminal_color bg_color_ = terminal::terminal_theme_manager::instance().palette().bg;
    terminal::canvas cvs_;      // 复用画布：跨帧差异渲染，避免每次按键整幅重绘
    int cvs_width_ = 0;         // 当前画布尺寸（用于终端 resize 时重建）
    int cvs_height_ = 0;

    static constexpr int HEADER_LINES = 3;
    static constexpr int BOTTOM_LINES = 3;

    void restore() {
        if (restored_) return;
        restored_ = true;
        auto& ui_man = terminal::terminal_ui_manager::instance();
        ui_man.disable_raw_mode();
        ui_man.show_cursor();
    }

    menu_action process_key(int key) {
        int enabled_count = get_enabled_count();
        if (enabled_count == 0) return menu_action::none;

        switch (key) {
            case KEY_UP:       move_selection(-1); return menu_action::none;
            case KEY_DOWN:     move_selection(1);  return menu_action::none;
            case KEY_LEFT:     move_selection(-1); return menu_action::none;
            case KEY_RIGHT:    move_selection(1);  return menu_action::none;
            case KEY_PAGE_UP:  move_selection(-5); return menu_action::none;
            case KEY_PAGE_DOWN:move_selection(5);  return menu_action::none;
            case KEY_HOME:     move_to_first();     return menu_action::none;
            case KEY_END:      move_to_last();      return menu_action::none;
    case KEY_ENTER:
        if (items_[selected_index_].enabled)
            return menu_action::selected;
        return menu_action::none;
    case KEY_ESC:
        return menu_action::cancelled;
    case 'q':
    case 'Q':
        return menu_action::cancelled;
    default:
        if (key >= '0' && key <= '9') {
            int num = key - '0';
            if (num <= static_cast<int>(items_.size())) {
                selected_index_ = num - 1;
                if (items_[selected_index_].enabled)
                    return menu_action::selected;
            }
        }
        return menu_action::none;
        }
    }

    void move_selection(int delta) {
        int new_index = selected_index_;
        int attempts = 0;
        do {
            new_index += delta;
            if (new_index < 0) new_index = static_cast<int>(items_.size()) - 1;
            if (new_index >= static_cast<int>(items_.size())) new_index = 0;
            ++attempts;
        } while (!items_[new_index].enabled && attempts < static_cast<int>(items_.size()));
        selected_index_ = new_index;
        adjust_scroll();
    }

    /**
     * @brief 屏幕坐标 → 菜单项索引（考虑滚动偏移；标题区/空白区返回 -1）
     */
    int item_index_at(int mx, int my) const {
        int row = my - HEADER_LINES;
        if (row < 0) return -1;  // 标题区
        int item_idx = scroll_offset_ + row;
        if (item_idx < 0 || item_idx >= static_cast<int>(items_.size()))
            return -1;
        return item_idx;
    }

    /**
     * @brief 鼠标悬停：将选中高亮移动到悬停项（仅在悬停在有效可选项行时更新）
     */
    void hover_select(int mx, int my) {
        int item_idx = item_index_at(mx, my);
        if (item_idx < 0) return;
        if (!items_[item_idx].enabled) return;
        if (item_idx == selected_index_) return;  // 已在悬停项，避免无谓重绘
        selected_index_ = item_idx;
        adjust_scroll();
    }

    void move_to_first() {
        for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
            if (items_[i].enabled) { selected_index_ = i; break; }
        }
        adjust_scroll();
    }

    void move_to_last() {
        for (int i = static_cast<int>(items_.size()) - 1; i >= 0; --i) {
            if (items_[i].enabled) { selected_index_ = i; break; }
        }
        adjust_scroll();
    }

    int get_enabled_count() const {
        int count = 0;
        for (const auto& item : items_)
            if (item.enabled) ++count;
        return count;
    }

    void adjust_scroll() {
        int visible_lines = get_visible_lines();
        if (selected_index_ < scroll_offset_)
            scroll_offset_ = selected_index_;
        else if (selected_index_ >= scroll_offset_ + visible_lines)
            scroll_offset_ = selected_index_ - visible_lines + 1;
    }

    int get_visible_lines() const {
        auto& ui_man = terminal::terminal_ui_manager::instance();
        return std::max(1, ui_man.get_terminal_height() - HEADER_LINES - BOTTOM_LINES);
    }

    void render() {
        auto& ui_man = terminal::terminal_ui_manager::instance();

        int term_width = ui_man.get_terminal_width();
        int term_height = ui_man.get_terminal_height();

        // 首帧或终端尺寸变化时重建画布，使差异渲染在帧间生效；
        // 仅首帧清屏一次，后续由差异渲染增量更新，避免整幅重绘闪烁
        if (cvs_width_ != term_width || cvs_height_ != term_height) {
            cvs_ = terminal::canvas(term_width, term_height, bg_color_);
            cvs_width_ = term_width;
            cvs_height_ = term_height;
            std::cout << "\033[2J\033[H" << std::flush;
        }

        cvs_.clear();

        terminal::rect bounds{0, 0, term_width, term_height};
        cvs_.draw_border(bounds, terminal::border_style::rounded,
                         terminal::colors::opencode::border, terminal::colors::opencode::bg);

        terminal::rect title_area{2, 0, term_width - 4, 1};
        terminal::primitives::draw_aligned_text(
            cvs_, title_area, terminal::tr(title_),
            terminal::horizontal_align::center, terminal::vertical_align::top,
            terminal::colors::opencode::title, terminal::colors::opencode::bg,
            terminal::cell_flags::bold);

        if (!subtitle_.empty()) {
            terminal::rect sub_area{2, 1, term_width - 4, 1};
            terminal::primitives::draw_aligned_text(
                cvs_, sub_area, terminal::tr(subtitle_),
                terminal::horizontal_align::center, terminal::vertical_align::top,
                terminal::colors::opencode::dim, terminal::colors::opencode::bg);
        }

        cvs_.draw_horizontal_line(1, HEADER_LINES - 1, term_width - 2,
                                  U'─', terminal::colors::opencode::dim);

        int content_x = 3;
        int content_y = HEADER_LINES;
        int max_item_width = term_width - 6;
        int visible_lines = get_visible_lines();
        int total = static_cast<int>(items_.size());

        for (int i = 0; i < visible_lines && (scroll_offset_ + i) < total; ++i) {
            int item_idx = scroll_offset_ + i;
            const auto& item = items_[item_idx];
            int y = content_y + i;

            if (y >= term_height - 2) break;

            std::string prefix;
            if (item_idx == selected_index_)
                prefix = " > ";
            else if (item_idx < 9)
                prefix = " " + std::to_string(item_idx + 1) + ". ";
            else
                prefix = std::to_string(item_idx + 1) + ". ";

            std::string display_text = prefix + terminal::tr(item.label);
            display_text = terminal::text_utils::truncate_utf8(display_text, max_item_width);

            if (item_idx == selected_index_) {
                cvs_.draw_text(content_x, y, display_text,
                               terminal::colors::opencode::bg, terminal::colors::opencode::accent,
                               terminal::cell_flags::bold);
            } else if (!item.enabled) {
                cvs_.draw_text(content_x, y, display_text,
                               terminal::colors::opencode::dim);
            } else {
                cvs_.draw_text(content_x, y, display_text,
                               terminal::colors::opencode::fg);
            }
        }

        if (total > visible_lines) {
            float progress = (total > 0)
                ? static_cast<float>(selected_index_) / (total - 1) : 0.0f;
            terminal::rect bar_area{term_width - 3, HEADER_LINES, 1, visible_lines};
            terminal::primitives::draw_progress_bar(cvs_, bar_area, progress,
                                          terminal::colors::opencode::accent,
                                          terminal::colors::opencode::dim,
                                          terminal::colors::opencode::fg,
                                          false);
        }

        cvs_.draw_horizontal_line(1, term_height - 3, term_width - 2,
                                  U'─', terminal::colors::opencode::dim);

        std::string footer_text = terminal::tr(footer_);
        if (selected_index_ >= 0 && selected_index_ < total) {
            const auto& desc = items_[selected_index_].description;
            if (!desc.empty())
                footer_text = terminal::tr(desc);
        }
        terminal::rect footer_area{2, term_height - 2, term_width - 4, 1};
        terminal::primitives::draw_aligned_text(
            cvs_, footer_area, footer_text,
            terminal::horizontal_align::center, terminal::vertical_align::top,
            terminal::colors::opencode::dim);

        cvs_.render_at(0, 0);
    }

    menu_result fallback_run() {
        using namespace terminal;
        std::cout << "\n===== " << terminal::tr(title_) << " =====\n";
        if (!subtitle_.empty())
            std::cout << "  " << terminal::tr(subtitle_) << "\n";
        std::cout << "-------------------------------\n";

        for (size_t i = 0; i < items_.size(); ++i) {
            if (items_[i].enabled)
                std::cout << "  " << (i + 1) << ". " << tr(items_[i].label) << "\n";
            else
                std::cout << "  " << (i + 1) << ". " << tr(items_[i].label) << " [禁用]\n";
        }
        std::cout << "-------------------------------\n";
        std::cout << "请输入编号 (0 返回): ";
        std::cout.flush();

        std::string input_str;
        std::getline(std::cin, input_str);

        try {
            int choice = std::stoi(input_str);
            if (choice == 0)
                return {menu_action::cancelled, -1};
            if (choice >= 1 && choice <= static_cast<int>(items_.size())) {
                const auto& item = items_[choice - 1];
                if (item.enabled)
                    return {menu_action::selected, item.id};
            }
        } catch (...) {}
        return {menu_action::cancelled, -1};
    }
};

} // namespace ui

#pragma once

#include "../terminal_ui.h"
#include "../../../message/print.hpp"
#include <vector>
#include <string>
#include <functional>

#if defined(_WIN32) || defined(_WIN64)
    #include <conio.h>
    #define NOMINMAX
    #include <windows.h>
#else
    #include <termios.h>
    #include <unistd.h>
    #include <sys/select.h>
    #include <cstring>
#endif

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
    
    // 析构函数：确保终端模式被恢复（RAII 保护）
    ~interactive_menu() {
        restore_terminal();
    }
    
    // 禁用拷贝（避免重复恢复终端模式）
    interactive_menu(const interactive_menu&) = delete;
    interactive_menu& operator=(const interactive_menu&) = delete;
    
    // 允许移动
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
        if (index >= 0 && index < static_cast<int>(items_.size())) {
            selected_index_ = index;
        }
    }

    menu_result run() {
        if (items_.empty()) {
            return {menu_action::cancelled, -1};
        }

        if (!init_terminal()) {
            return fallback_run();
        }

        menu_result result;
        while (true) {
            render();

            int key = read_key();
            menu_action action = handle_key(key);

            if (action == menu_action::selected) {
                result = {menu_action::selected, items_[selected_index_].id};
                break;
            }
            if (action == menu_action::cancelled) {
                result = {menu_action::cancelled, -1};
                break;
            }
        }

        restore_terminal();
        return result;
    }

private:
    std::string title_ = "Menu";
    std::string subtitle_;
    std::string footer_ = "Up/Down: Navigate  Enter: Select  Esc: Back";
    std::vector<menu_item> items_;
    int selected_index_ = 0;
    int scroll_offset_ = 0;

    terminal::canvas cvs_;
    bool use_ui_ = false;
    bool terminal_restored_ = false;  // 跟踪终端模式是否已恢复

#if defined(_WIN32) || defined(_WIN64)
    HANDLE h_console_in_ = nullptr;
    DWORD old_mode_ = 0;
    DWORD old_output_mode_ = 0;
    HANDLE h_console_out_ = nullptr;
    bool terminal_initialized_ = false;  // Windows 也需要跟踪初始化状态
#else
    int stdin_fd_ = -1;
    termios old_termios_;
    bool terminal_initialized_ = false;
#endif

    static constexpr int BORDER_EXTRA = 4;
    static constexpr int HEADER_LINES = 3;
    static constexpr int FOOTER_LINES = 1;
    static constexpr int BOTTOM_LINES = 3;

    bool init_terminal() {
        if (terminal_initialized_) return true;  // 已经初始化
        
#if defined(_WIN32) || defined(_WIN64)
        h_console_in_ = GetStdHandle(STD_INPUT_HANDLE);
        h_console_out_ = GetStdHandle(STD_OUTPUT_HANDLE);

        if (h_console_in_ == INVALID_HANDLE_VALUE || h_console_out_ == INVALID_HANDLE_VALUE) {
            print(MES::_war, "无法获取控制台句柄，降级为文本模式");
            return false;
        }

        if (!GetConsoleMode(h_console_in_, &old_mode_)) {
            print(MES::_war, "无法获取控制台输入模式，降级为文本模式");
            return false;
        }

        GetConsoleMode(h_console_out_, &old_output_mode_);

        // 不启用 ENABLE_VIRTUAL_TERMINAL_INPUT，保持传统扫描码模式
        // 这样 _getch() 可以正确处理方向键等特殊键
        DWORD new_mode = old_mode_;
        new_mode &= ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
        // 注意：不设置 ENABLE_VIRTUAL_TERMINAL_INPUT
        
        if (!SetConsoleMode(h_console_in_, new_mode)) {
            print(MES::_war, "无法设置控制台输入模式，降级为文本模式");
            return false;
        }

        // 输出模式保持启用虚拟终端处理（用于 ANSI 颜色等）
        DWORD out_mode = old_output_mode_ | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
        SetConsoleMode(h_console_out_, out_mode);
        
        terminal_initialized_ = true;
#else
        stdin_fd_ = STDIN_FILENO;
        if (!isatty(stdin_fd_)) {
            print(MES::_war, "标准输入不是终端，降级为文本模式");
            return false;
        }

        if (tcgetattr(stdin_fd_, &old_termios_) < 0) {
            print(MES::_war, "无法获取终端属性，降级为文本模式");
            return false;
        }

        termios new_termios = old_termios_;
        new_termios.c_lflag &= ~(ICANON | ECHO);
        new_termios.c_cc[VMIN] = 0;
        new_termios.c_cc[VTIME] = 0;

        if (tcsetattr(stdin_fd_, TCSANOW, &new_termios) < 0) {
            print(MES::_war, "无法设置终端属性，降级为文本模式");
            return false;
        }

        terminal_initialized_ = true;
#endif

        terminal::terminal_config config;
        config.enable_utf8 = true;
        config.enable_ansi_colors = true;
        config.clear_screen_on_init = true;
        terminal::initialize(config);

        use_ui_ = true;
        terminal_restored_ = false;
        return true;
    }

    void restore_terminal() {
        // 避免重复恢复
        if (terminal_restored_) return;
        if (!terminal_initialized_) return;
        
        terminal_restored_ = true;
        
#if defined(_WIN32) || defined(_WIN64)
        // 恢复输入模式（直接恢复原始模式，不添加额外标志）
        if (h_console_in_ && h_console_in_ != INVALID_HANDLE_VALUE) {
            SetConsoleMode(h_console_in_, old_mode_);
        }
        // 恢复输出模式（直接恢复原始模式）
        if (h_console_out_ && h_console_out_ != INVALID_HANDLE_VALUE) {
            SetConsoleMode(h_console_out_, old_output_mode_);
        }
        terminal_initialized_ = false;
#else
        if (stdin_fd_ >= 0) {
            tcsetattr(stdin_fd_, TCSANOW, &old_termios_);
            terminal_initialized_ = false;
        }
#endif
        terminal::shutdown();
        use_ui_ = false;
    }

    int read_key() {
#if defined(_WIN32) || defined(_WIN64)
        int ch = _getch();
        if (ch == 0 || ch == 0xE0) {
            ch = _getch();
            switch (ch) {
                case 72: return KEY_UP;
                case 80: return KEY_DOWN;
                case 75: return KEY_LEFT;
                case 77: return KEY_RIGHT;
                case 73: return KEY_PAGE_UP;
                case 81: return KEY_PAGE_DOWN;
                case 71: return KEY_HOME;
                case 79: return KEY_END;
                default: return KEY_NONE;
            }
        }
        return ch;
#else
        char buf[32];
        ssize_t n = read(stdin_fd_, buf, sizeof(buf));
        if (n <= 0) {
            usleep(10000);
            return KEY_NONE;
        }

        if (n == 1) {
            unsigned char ch = buf[0];
            if (ch == 27) return KEY_ESC;
            if (ch == 13 || ch == 10) return KEY_ENTER;
            return ch;
        }

        if (n >= 3 && buf[0] == 27 && buf[1] == '[') {
            switch (buf[2]) {
                case 'A': return KEY_UP;
                case 'B': return KEY_DOWN;
                case 'C': return KEY_RIGHT;
                case 'D': return KEY_LEFT;
                case 'H': return KEY_HOME;
                case 'F': return KEY_END;
                case '5': return KEY_PAGE_UP;
                case '6': return KEY_PAGE_DOWN;
            }
        }

        return KEY_NONE;
#endif
    }

    menu_action handle_key(int key) {
        int enabled_count = get_enabled_count();
        if (enabled_count == 0) return menu_action::none;

        switch (key) {
            case KEY_UP:
                move_selection(-1);
                return menu_action::none;
            case KEY_DOWN:
                move_selection(1);
                return menu_action::none;
            case KEY_PAGE_UP:
                move_selection(-5);
                return menu_action::none;
            case KEY_PAGE_DOWN:
                move_selection(5);
                return menu_action::none;
            case KEY_HOME:
                move_to_first();
                return menu_action::none;
            case KEY_END:
                move_to_last();
                return menu_action::none;
            case KEY_ENTER:
                if (items_[selected_index_].enabled) {
                    return menu_action::selected;
                }
                return menu_action::none;
            case KEY_ESC:
                return menu_action::cancelled;
            default:
                if (key >= '0' && key <= '9') {
                    int num = key - '0';
                    if (num == 0) num = 10;
                    if (num <= static_cast<int>(items_.size())) {
                        selected_index_ = num - 1;
                        if (items_[selected_index_].enabled) {
                            return menu_action::selected;
                        }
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

    void move_to_first() {
        for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
            if (items_[i].enabled) {
                selected_index_ = i;
                break;
            }
        }
        adjust_scroll();
    }

    void move_to_last() {
        for (int i = static_cast<int>(items_.size()) - 1; i >= 0; --i) {
            if (items_[i].enabled) {
                selected_index_ = i;
                break;
            }
        }
        adjust_scroll();
    }

    int get_enabled_count() const {
        int count = 0;
        for (const auto& item : items_) {
            if (item.enabled) ++count;
        }
        return count;
    }

    void adjust_scroll() {
        int visible_lines = get_visible_lines();
        if (selected_index_ < scroll_offset_) {
            scroll_offset_ = selected_index_;
        } else if (selected_index_ >= scroll_offset_ + visible_lines) {
            scroll_offset_ = selected_index_ - visible_lines + 1;
        }
    }

    int get_visible_lines() const {
        int term_height = terminal::get_terminal_height();
        return (std::max)(1, term_height - HEADER_LINES - BOTTOM_LINES);
    }

    void render() {
        std::cout << "\033[2J\033[H" << std::flush;

        int term_width = terminal::get_terminal_width();
        int term_height = terminal::get_terminal_height();

        cvs_ = terminal::canvas(term_width, term_height);
        cvs_.clear();

        terminal::rect bounds{0, 0, term_width, term_height};
        cvs_.draw_border(bounds, terminal::border_style::rounded,
                         terminal::colors::cyan, terminal::colors::default_color);

        terminal::rect title_area{2, 0, term_width - 4, 1};
        terminal::primitives::draw_aligned_text(
            cvs_, title_area, terminal::tr(title_),
            terminal::horizontal_align::center, terminal::vertical_align::top,
            terminal::colors::cyan, terminal::colors::default_color,
            terminal::cell_flags::bold);

        if (!subtitle_.empty()) {
            terminal::rect sub_area{2, 1, term_width - 4, 1};
            terminal::primitives::draw_aligned_text(
                cvs_, sub_area, terminal::tr(subtitle_),
                terminal::horizontal_align::center, terminal::vertical_align::top,
                terminal::colors::bright_black, terminal::colors::default_color);
        }

        cvs_.draw_horizontal_line(1, HEADER_LINES - 1, term_width - 2,
                                  U'─', terminal::colors::bright_black);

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
            if (item_idx == selected_index_) {
                prefix = " > ";
            } else if (item_idx < 9) {
                prefix = " " + std::to_string(item_idx + 1) + ". ";
            } else {
                prefix = std::to_string(item_idx + 1) + ". ";
            }

            std::string display_text = prefix + terminal::tr(item.label);
            display_text = terminal::text_width::truncate_by_width(display_text, max_item_width);

            if (item_idx == selected_index_) {
                cvs_.draw_text(content_x, y, display_text,
                               terminal::colors::black, terminal::colors::cyan,
                               terminal::cell_flags::bold);
            } else if (!item.enabled) {
                cvs_.draw_text(content_x, y, display_text,
                               terminal::colors::bright_black);
            } else {
                cvs_.draw_text(content_x, y, display_text,
                               terminal::colors::white);
            }
        }

        if (total > visible_lines) {
            float progress = (total > 0) ?
                static_cast<float>(selected_index_) / (total - 1) : 0.0f;
            terminal::rect bar_area{term_width - 3, HEADER_LINES, 1, visible_lines};
            terminal::primitives::draw_progress_bar(
                cvs_, bar_area, progress,
                terminal::colors::cyan, terminal::colors::default_color,
                terminal::colors::bright_black, terminal::colors::default_color);
        }

        cvs_.draw_horizontal_line(1, term_height - 3, term_width - 2,
                                  U'─', terminal::colors::bright_black);

        std::string footer_text = terminal::tr(footer_);
        if (selected_index_ >= 0 && selected_index_ < total) {
            const auto& desc = items_[selected_index_].description;
            if (!desc.empty()) {
                footer_text = terminal::tr(desc);
            }
        }
        terminal::rect footer_area{2, term_height - 2, term_width - 4, 1};
        terminal::primitives::draw_aligned_text(
            cvs_, footer_area, footer_text,
            terminal::horizontal_align::center, terminal::vertical_align::top,
            terminal::colors::bright_black);

        cvs_.render_at(0, 0);
        std::cout.flush();
    }

    menu_result fallback_run() {
        print(MES::_inf, "====================================");
        print(MES::_inf, "           " + title_);
        if (!subtitle_.empty()) {
            print(MES::_inf, "  " + subtitle_);
        }
        print(MES::_inf, "====================================");

        for (size_t i = 0; i < items_.size(); ++i) {
            if (items_[i].enabled) {
                print(MES::_inf, "  " + std::to_string(i + 1) + ". " + items_[i].label);
            } else {
                print(MES::_inf, "  " + std::to_string(i + 1) + ". " + items_[i].label + " [禁用]");
            }
        }
        print(MES::_inf, "====================================");
        print(MES::_inf, "请输入编号 (0 返回): ");

        std::string input_str;
        std::getline(std::cin, input_str);

        try {
            int choice = std::stoi(input_str);
            if (choice == 0) {
                return {menu_action::cancelled, -1};
            }
            if (choice >= 1 && choice <= static_cast<int>(items_.size())) {
                const auto& item = items_[choice - 1];
                if (item.enabled) {
                    return {menu_action::selected, item.id};
                }
            }
        } catch (...) {
        }
        return {menu_action::cancelled, -1};
    }

    static constexpr int KEY_UP = 1000;
    static constexpr int KEY_DOWN = 1001;
    static constexpr int KEY_LEFT = 1002;
    static constexpr int KEY_RIGHT = 1003;
    static constexpr int KEY_ENTER = 13;
    static constexpr int KEY_ESC = 27;
    static constexpr int KEY_PAGE_UP = 1004;
    static constexpr int KEY_PAGE_DOWN = 1005;
    static constexpr int KEY_HOME = 1006;
    static constexpr int KEY_END = 1007;
    static constexpr int KEY_NONE = -1;
};

} // namespace ui

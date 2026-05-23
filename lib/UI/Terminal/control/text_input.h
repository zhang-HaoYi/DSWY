#pragma once

#include "../types.h"
#include "../color.h"
#include "../canvas.h"
#include "../primitives.h"
#include "../terminal_ui.h"
#include "../../../message/print.h"
#include "../../../message/ASNI_Escape_code.h"
#include "../../../message/console.h"
#include <string>
#include <string_view>
#include <functional>
#include <vector>
#include <chrono>
#include <thread>

#if defined(_WIN32) || defined(_WIN64)
    #include <conio.h>
    #include <windows.h>
#else
    #include <termios.h>
    #include <unistd.h>
    #include <sys/select.h>
    #include <cstring>
#endif

namespace ui {
namespace terminal {

struct text_input_config {
    std::string initial_value;
    size_t max_length = 256;
    bool password_mode = false;
    char32_t password_char = U'*';
    std::string placeholder;
    std::function<bool(char32_t)> validator;
    std::function<void(const std::string&)> on_complete;
    std::function<void(const std::string&)> on_change;
    
    terminal_color foreground = terminal_color::default_color();
    terminal_color background = terminal_color::default_color();
    terminal_color cursor_fg = terminal_color::from_standard(color::black);
    terminal_color cursor_bg = terminal_color::from_standard(color::cyan);
    terminal_color placeholder_fg = terminal_color::from_standard(color::bright_black);
    terminal_color border_fg = terminal_color::default_color();
    
    border_style border = border_style::single;
    bool show_border = true;
    int cursor_blink_interval_ms = 500;
};

struct text_input_result {
    bool confirmed = false;
    bool cancelled = false;
    std::string text;
};

class text_input {
public:
    text_input(const rect& area, const text_input_config& config = {})
        : area_(area), config_(config) {
        
        if (!config_.initial_value.empty()) {
            set_text(config_.initial_value);
        }
        
        adjust_scroll();
    }
    
    // 析构函数：确保终端模式被恢复（RAII 保护）
    ~text_input() {
        restore_terminal();
    }
    
    // 禁用拷贝（避免重复恢复终端模式）
    text_input(const text_input&) = delete;
    text_input& operator=(const text_input&) = delete;
    
    // 允许移动
    text_input(text_input&&) = default;
    text_input& operator=(text_input&&) = default;
    
    void set_text(const std::string& text) {
        text_ = utf8_to_utf32(text);
        cursor_pos_ = text_.size();
        adjust_scroll();
        
        if (config_.on_change) {
            config_.on_change(get_text());
        }
    }
    
    std::string get_text() const {
        return utf32_to_utf8(text_);
    }
    
    void clear() {
        text_.clear();
        cursor_pos_ = 0;
        scroll_offset_ = 0;
        
        if (config_.on_change) {
            config_.on_change(get_text());
        }
    }
    
    void set_cursor_position(size_t pos) {
        cursor_pos_ = (std::min)(pos, text_.size());
        adjust_scroll();
    }
    
    size_t get_cursor_position() const {
        return cursor_pos_;
    }
    
    void render(canvas& cvs) {
        if (area_.is_empty()) return;
        
        if (config_.show_border) {
            cvs.draw_border(area_, config_.border, config_.border_fg, config_.background);
        }
        
        rect content_area = get_content_area();
        if (content_area.is_empty()) return;
        
        for (int y = content_area.y; y < content_area.y + content_area.height; ++y) {
            for (int x = content_area.x; x < content_area.x + content_area.width; ++x) {
                cvs.set_cell(x, y, cell{U' ', config_.foreground, config_.background});
            }
        }
        
        if (text_.empty() && !config_.placeholder.empty()) {
            std::string truncated = text_width::truncate_by_width(
                config_.placeholder, content_area.width);
            cvs.draw_text(content_area.x, content_area.y, 
                         truncated, config_.placeholder_fg, config_.background);
        } else {
            std::u32string display_text = get_display_text();
            
            int skip_width = scroll_offset_;
            size_t start_idx = 0;
            
            if (skip_width > 0) {
                int current_width = 0;
                for (size_t i = 0; i < display_text.size(); ++i) {
                    int char_w = text_width::char_width(display_text[i]);
                    if (current_width + char_w > skip_width) {
                        start_idx = i;
                        break;
                    }
                    current_width += char_w;
                }
            }
            
            std::u32string visible_text;
            int visible_width = 0;
            for (size_t i = start_idx; i < display_text.size() && visible_width < content_area.width; ++i) {
                int char_w = text_width::char_width(display_text[i]);
                if (visible_width + char_w <= content_area.width) {
                    visible_text += display_text[i];
                    visible_width += char_w;
                } else {
                    break;
                }
            }
            
            cvs.draw_text(content_area.x, content_area.y, visible_text,
                         config_.foreground, config_.background);
        }
        
        if (cursor_visible_) {
            int cursor_x = content_area.x + get_cursor_screen_x();
            int cursor_y = content_area.y;
            
            if (cursor_x < content_area.x + content_area.width) {
                char32_t char_under_cursor = U' ';
                if (!text_.empty() && cursor_pos_ < text_.size()) {
                    char_under_cursor = get_display_char(text_[cursor_pos_]);
                }
                
                cvs.set_cell(cursor_x, cursor_y, 
                           cell{char_under_cursor, config_.cursor_fg, config_.cursor_bg});
            }
        }
    }
    
    bool handle_key(int key) {
        switch (key) {
            case KEY_ENTER:
                if (config_.on_complete) {
                    config_.on_complete(get_text());
                }
                return true;
                
            case KEY_ESC:
                return true;
                
            case KEY_BACKSPACE:
                delete_char_before();
                return false;
                
            case KEY_DELETE:
                delete_char_after();
                return false;
                
            case KEY_LEFT:
                move_cursor_left();
                return false;
                
            case KEY_RIGHT:
                move_cursor_right();
                return false;
                
            case KEY_HOME:
                move_cursor_home();
                return false;
                
            case KEY_END:
                move_cursor_end();
                return false;
                
            default:
                // ASCII 可打印字符（32-126）
                if (key >= 32 && key < 127) {
                    insert_char(static_cast<char32_t>(key));
                }
                // Unicode 字符（>= 0x100，如中文等）
                else if (key >= 0x100 && key < 0x110000) {
                    insert_char(static_cast<char32_t>(key));
                }
                return false;
        }
    }
    
    text_input_result run(int screen_x = 0, int screen_y = 0) {
        if (!init_terminal()) {
            return fallback_run();
        }
        
        terminal_config tconfig;
        tconfig.enable_utf8 = true;
        tconfig.enable_ansi_colors = true;
        tconfig.clear_screen_on_init = false;
        initialize(tconfig);
        
        canvas cvs(area_.width, area_.height);
        
        auto last_blink = std::chrono::steady_clock::now();
        cursor_visible_ = true;
        
        text_input_result result;
        
        while (true) {
            auto now = std::chrono::steady_clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - last_blink).count();
            
            if (elapsed >= config_.cursor_blink_interval_ms) {
                cursor_visible_ = !cursor_visible_;
                last_blink = now;
            }
            
            cvs.clear();
            render(cvs);
            cvs.render_at(screen_x, screen_y);
            std::cout.flush();
            
#if defined(_WIN32) || defined(_WIN64)
            DWORD num_events;
            if (GetNumberOfConsoleInputEvents(h_console_in_, &num_events) && num_events > 0) {
                INPUT_RECORD records[16];
                DWORD read_count;
                if (ReadConsoleInputW(h_console_in_, records, 16, &read_count)) {
                    for (DWORD i = 0; i < read_count; ++i) {
                        if (records[i].EventType == KEY_EVENT) {
                            const auto& key_event = records[i].Event.KeyEvent;
                            if (key_event.bKeyDown) {
                                int key = process_console_key(key_event);
                                
                                if (key == KEY_ENTER) {
                                    result.confirmed = true;
                                    result.text = get_text();
                                    
                                    if (config_.on_complete) {
                                        config_.on_complete(result.text);
                                    }
                                    restore_terminal();
                                    return result;
                                }
                                
                                if (key == KEY_ESC) {
                                    result.cancelled = true;
                                    result.text = get_text();
                                    restore_terminal();
                                    return result;
                                }
                                
                                if (key >= 0) {
                                    handle_key(key);
                                    cursor_visible_ = true;
                                    last_blink = now;
                                }
                            }
                        }
                    }
                }
            }
#else
            if (kbhit()) {
                int key = read_key();
                
                if (key == KEY_ENTER) {
                    result.confirmed = true;
                    result.text = get_text();
                    
                    if (config_.on_complete) {
                        config_.on_complete(result.text);
                    }
                    break;
                }
                
                if (key == KEY_ESC) {
                    result.cancelled = true;
                    result.text = get_text();
                    break;
                }
                
                handle_key(key);
                cursor_visible_ = true;
                last_blink = now;
            }
#endif
            
            sleep_ms(16);
        }
        
        restore_terminal();
        return result;
    }
    
#if defined(_WIN32) || defined(_WIN64)
    int process_console_key(const KEY_EVENT_RECORD& key_event) {
        WORD vk = key_event.wVirtualKeyCode;
        WCHAR ch = key_event.uChar.UnicodeChar;
        
        if (vk == VK_RETURN) return KEY_ENTER;
        if (vk == VK_ESCAPE) return KEY_ESC;
        if (vk == VK_BACK) return KEY_BACKSPACE;
        if (vk == VK_DELETE) return KEY_DELETE;
        if (vk == VK_LEFT) return KEY_LEFT;
        if (vk == VK_RIGHT) return KEY_RIGHT;
        if (vk == VK_HOME) return KEY_HOME;
        if (vk == VK_END) return KEY_END;
        
        if (ch >= 32) {
            return static_cast<int>(ch);
        }
        
        return -1;
    }
#endif
    
    void set_cursor_visible(bool visible) {
        cursor_visible_ = visible;
    }
    
    void toggle_cursor() {
        cursor_visible_ = !cursor_visible_;
    }

private:
    rect area_;
    text_input_config config_;
    std::u32string text_;
    size_t cursor_pos_ = 0;
    int scroll_offset_ = 0;
    bool cursor_visible_ = true;
    bool terminal_restored_ = false;  // 跟踪终端模式是否已恢复
    
#if defined(_WIN32) || defined(_WIN64)
    HANDLE h_console_in_ = nullptr;
    DWORD old_mode_ = 0;
    HANDLE h_console_out_ = nullptr;
    DWORD old_output_mode_ = 0;
    bool terminal_initialized_ = false;  // Windows 也需要跟踪初始化状态
#else
    int stdin_fd_ = -1;
    termios old_termios_;
    bool terminal_initialized_ = false;
#endif
    
    static constexpr int KEY_ENTER = 13;
    static constexpr int KEY_ESC = 27;
    static constexpr int KEY_BACKSPACE = 8;
    static constexpr int KEY_DELETE = 1008;
    static constexpr int KEY_LEFT = 1002;
    static constexpr int KEY_RIGHT = 1003;
    static constexpr int KEY_HOME = 1006;
    static constexpr int KEY_END = 1007;

    static void sleep_ms(int ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    
    bool kbhit() {
#if defined(_WIN32) || defined(_WIN64)
        return _kbhit() != 0;
#else
        if (stdin_fd_ < 0) return false;
        
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(stdin_fd_, &readfds);
        
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 0;
        
        return select(stdin_fd_ + 1, &readfds, nullptr, nullptr, &tv) > 0;
#endif
    }
    
    rect get_content_area() const {
        if (!config_.show_border) {
            return area_;
        }
        
        return rect{
            area_.x + 1,
            area_.y + 1,
            (std::max)(0, area_.width - 2),
            (std::max)(0, area_.height - 2)
        };
    }
    
    std::u32string get_display_text() const {
        if (config_.password_mode) {
            std::u32string display;
            display.reserve(text_.size());
            for (size_t i = 0; i < text_.size(); ++i) {
                display += config_.password_char;
            }
            return display;
        }
        return text_;
    }
    
    char32_t get_display_char(char32_t ch) const {
        if (config_.password_mode) {
            return config_.password_char;
        }
        return ch;
    }
    
    int get_cursor_screen_x() const {
        std::u32string display_text = get_display_text();
        
        int width = 0;
        for (size_t i = 0; i < cursor_pos_ && i < display_text.size(); ++i) {
            width += text_width::char_width(display_text[i]);
        }
        
        return width - scroll_offset_;
    }
    
    void insert_char(char32_t ch) {
        if (text_.size() >= config_.max_length) {
            return;
        }
        
        if (config_.validator && !config_.validator(ch)) {
            return;
        }
        
        text_.insert(cursor_pos_, 1, ch);
        ++cursor_pos_;
        adjust_scroll();
        
        if (config_.on_change) {
            config_.on_change(get_text());
        }
    }
    
    void delete_char_before() {
        if (cursor_pos_ == 0) return;
        
        text_.erase(cursor_pos_ - 1, 1);
        --cursor_pos_;
        adjust_scroll();
        
        if (config_.on_change) {
            config_.on_change(get_text());
        }
    }
    
    void delete_char_after() {
        if (cursor_pos_ >= text_.size()) return;
        
        text_.erase(cursor_pos_, 1);
        adjust_scroll();
        
        if (config_.on_change) {
            config_.on_change(get_text());
        }
    }
    
    void move_cursor_left() {
        if (cursor_pos_ > 0) {
            --cursor_pos_;
            adjust_scroll();
        }
    }
    
    void move_cursor_right() {
        if (cursor_pos_ < text_.size()) {
            ++cursor_pos_;
            adjust_scroll();
        }
    }
    
    void move_cursor_home() {
        cursor_pos_ = 0;
        scroll_offset_ = 0;
    }
    
    void move_cursor_end() {
        cursor_pos_ = text_.size();
        adjust_scroll();
    }
    
    void adjust_scroll() {
        rect content_area = get_content_area();
        if (content_area.is_empty()) return;
        
        int cursor_screen_x = 0;
        std::u32string display_text = get_display_text();
        
        for (size_t i = 0; i < cursor_pos_ && i < display_text.size(); ++i) {
            cursor_screen_x += text_width::char_width(display_text[i]);
        }
        
        if (cursor_screen_x < scroll_offset_) {
            scroll_offset_ = cursor_screen_x;
        } else if (cursor_screen_x >= scroll_offset_ + content_area.width) {
            scroll_offset_ = cursor_screen_x - content_area.width + 1;
        }
    }
    
    bool init_terminal() {
        if (terminal_initialized_) return true;  // 已经初始化
        
#if defined(_WIN32) || defined(_WIN64)
        h_console_in_ = GetStdHandle(STD_INPUT_HANDLE);
        h_console_out_ = GetStdHandle(STD_OUTPUT_HANDLE);
        
        if (h_console_in_ == INVALID_HANDLE_VALUE || h_console_out_ == INVALID_HANDLE_VALUE) {
            print(MES::_war, "无法获取控制台句柄");
            return false;
        }
        
        if (!GetConsoleMode(h_console_in_, &old_mode_)) {
            print(MES::_war, "无法获取控制台输入模式");
            return false;
        }
        
        GetConsoleMode(h_console_out_, &old_output_mode_);
        
        // 不启用 ENABLE_VIRTUAL_TERMINAL_INPUT，保持传统扫描码模式
        // 这样 _getch() 可以正确处理方向键等特殊键
        DWORD new_mode = old_mode_;
        new_mode &= ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
        // 注意：不设置 ENABLE_VIRTUAL_TERMINAL_INPUT
        
        if (!SetConsoleMode(h_console_in_, new_mode)) {
            print(MES::_war, "无法设置控制台输入模式");
            return false;
        }
        
        // 输出模式保持启用虚拟终端处理（用于 ANSI 颜色等）
        DWORD out_mode = old_output_mode_ | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
        SetConsoleMode(h_console_out_, out_mode);
        
        terminal_initialized_ = true;
#else
        stdin_fd_ = STDIN_FILENO;
        if (!isatty(stdin_fd_)) {
            print(MES::_war, "标准输入不是终端");
            return false;
        }
        
        if (tcgetattr(stdin_fd_, &old_termios_) < 0) {
            print(MES::_war, "无法获取终端属性");
            return false;
        }
        
        termios new_termios = old_termios_;
        new_termios.c_lflag &= ~(ICANON | ECHO);
        new_termios.c_cc[VMIN] = 0;
        new_termios.c_cc[VTIME] = 0;
        
        if (tcsetattr(stdin_fd_, TCSANOW, &new_termios) < 0) {
            print(MES::_war, "无法设置终端属性");
            return false;
        }
        
        terminal_initialized_ = true;
#endif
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
        // 最后调用 shutdown() 重置 ANSI 状态
        shutdown();
    }
    
    int read_key() {
#if defined(_WIN32) || defined(_WIN64)
        int ch = _getch();
        
        // 特殊键处理（方向键等）
        if (ch == 0 || ch == 0xE0) {
            ch = _getch();
            switch (ch) {
                case 75: return KEY_LEFT;
                case 77: return KEY_RIGHT;
                case 71: return KEY_HOME;
                case 79: return KEY_END;
                case 83: return KEY_DELETE;
                default: return -1;
            }
        }
        
        // UTF-8 多字节字符处理
        if (ch >= 0x80) {
            // 判断 UTF-8 字符的字节数
            int num_bytes = 0;
            if ((ch & 0xE0) == 0xC0) {
                num_bytes = 2;  // 2字节 UTF-8
            } else if ((ch & 0xF0) == 0xE0) {
                num_bytes = 3;  // 3字节 UTF-8（中文）
            } else if ((ch & 0xF8) == 0xF0) {
                num_bytes = 4;  // 4字节 UTF-8
            } else {
                // 无效的 UTF-8 起始字节
                return ch;
            }
            
            // 读取后续字节
            unsigned char bytes[4] = {static_cast<unsigned char>(ch), 0, 0, 0};
            for (int i = 1; i < num_bytes; ++i) {
                int next = _getch();
                if (next == -1 || (next & 0xC0) != 0x80) {
                    // 无效的后续字节
                    return ch;
                }
                bytes[i] = static_cast<unsigned char>(next);
            }
            
            // 将 UTF-8 转换为 Unicode 码点
            char32_t code_point = 0;
            if (num_bytes == 2) {
                code_point = ((bytes[0] & 0x1F) << 6) | (bytes[1] & 0x3F);
            } else if (num_bytes == 3) {
                code_point = ((bytes[0] & 0x0F) << 12) | ((bytes[1] & 0x3F) << 6) | (bytes[2] & 0x3F);
            } else if (num_bytes == 4) {
                code_point = ((bytes[0] & 0x07) << 18) | ((bytes[1] & 0x3F) << 12) | ((bytes[2] & 0x3F) << 6) | (bytes[3] & 0x3F);
            }
            
            return static_cast<int>(code_point);
        }
        
        return ch;
#else
        char buf[32];
        ssize_t n = read(stdin_fd_, buf, sizeof(buf));
        if (n <= 0) {
            return -1;
        }

        if (n == 1) {
            unsigned char ch = buf[0];
            if (ch == 127) return KEY_BACKSPACE;
            
            // UTF-8 多字节字符处理
            if (ch >= 0x80) {
                int num_bytes = 0;
                if ((ch & 0xE0) == 0xC0) {
                    num_bytes = 2;
                } else if ((ch & 0xF0) == 0xE0) {
                    num_bytes = 3;
                } else if ((ch & 0xF8) == 0xF0) {
                    num_bytes = 4;
                } else {
                    return ch;
                }
                
                // 读取后续字节
                unsigned char bytes[4] = {ch, 0, 0, 0};
                for (int i = 1; i < num_bytes && i < n; ++i) {
                    bytes[i] = static_cast<unsigned char>(buf[i]);
                }
                
                // 将 UTF-8 转换为 Unicode 码点
                char32_t code_point = 0;
                if (num_bytes == 2) {
                    code_point = ((bytes[0] & 0x1F) << 6) | (bytes[1] & 0x3F);
                } else if (num_bytes == 3) {
                    code_point = ((bytes[0] & 0x0F) << 12) | ((bytes[1] & 0x3F) << 6) | (bytes[2] & 0x3F);
                } else if (num_bytes == 4) {
                    code_point = ((bytes[0] & 0x07) << 18) | ((bytes[1] & 0x3F) << 12) | ((bytes[2] & 0x3F) << 6) | (bytes[3] & 0x3F);
                }
                
                return static_cast<int>(code_point);
            }
            
            return ch;
        }

        if (n >= 3 && buf[0] == 27 && buf[1] == '[') {
            switch (buf[2]) {
                case 'D': return KEY_LEFT;
                case 'C': return KEY_RIGHT;
                case 'H': return KEY_HOME;
                case 'F': return KEY_END;
                case '3': return KEY_DELETE;
            }
        }

        return -1;
#endif
    }
    
    text_input_result fallback_run() {
        text_input_result result;
        
        if (!config_.placeholder.empty()) {
            print(MES::_inf, config_.placeholder);
        }
        
        std::string line;
        std::getline(std::cin, line);
        
        result.text = line;
        result.confirmed = true;
        
        if (config_.on_complete) {
            config_.on_complete(result.text);
        }
        
        return result;
    }
    
    static std::u32string utf8_to_utf32(const std::string& utf8) {
        std::u32string utf32;
        size_t i = 0;
        
        while (i < utf8.size()) {
            char32_t codepoint = 0;
            unsigned char c = static_cast<unsigned char>(utf8[i]);
            
            if (c < 0x80) {
                codepoint = c;
                i += 1;
            } else if ((c & 0xE0) == 0xC0) {
                if (i + 1 < utf8.size()) {
                    codepoint = (static_cast<char32_t>(c & 0x1F) << 6) |
                               (static_cast<char32_t>(utf8[i + 1]) & 0x3F);
                    i += 2;
                } else {
                    i += 1;
                }
            } else if ((c & 0xF0) == 0xE0) {
                if (i + 2 < utf8.size()) {
                    codepoint = (static_cast<char32_t>(c & 0x0F) << 12) |
                               (static_cast<char32_t>(utf8[i + 1] & 0x3F) << 6) |
                               (static_cast<char32_t>(utf8[i + 2] & 0x3F));
                    i += 3;
                } else {
                    i += 1;
                }
            } else if ((c & 0xF8) == 0xF0) {
                if (i + 3 < utf8.size()) {
                    codepoint = (static_cast<char32_t>(c & 0x07) << 18) |
                               (static_cast<char32_t>(utf8[i + 1] & 0x3F) << 12) |
                               (static_cast<char32_t>(utf8[i + 2] & 0x3F) << 6) |
                               (static_cast<char32_t>(utf8[i + 3] & 0x3F));
                    i += 4;
                } else {
                    i += 1;
                }
            } else {
                i += 1;
            }
            
            utf32 += codepoint;
        }
        
        return utf32;
    }
    
    static std::string utf32_to_utf8(const std::u32string& utf32) {
        std::string utf8;
        
        for (char32_t codepoint : utf32) {
            if (codepoint <= 0x7F) {
                utf8 += static_cast<char>(codepoint);
            } else if (codepoint <= 0x7FF) {
                utf8 += static_cast<char>(0xC0 | ((codepoint >> 6) & 0x1F));
                utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
            } else if (codepoint <= 0xFFFF) {
                utf8 += static_cast<char>(0xE0 | ((codepoint >> 12) & 0x0F));
                utf8 += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
                utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
            } else if (codepoint <= 0x10FFFF) {
                utf8 += static_cast<char>(0xF0 | ((codepoint >> 18) & 0x07));
                utf8 += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
                utf8 += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
                utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
            }
        }
        
        return utf8;
    }
};

inline std::string input_text(const std::string& prompt, 
                              const std::string& default_value = "",
                              size_t max_length = 256) {
    int term_width = get_terminal_width();
    int term_height = get_terminal_height();
    
    int box_width = (std::min)(60, term_width - 4);
    int box_height = 3;
    int box_x = (term_width - box_width) / 2;
    int box_y = term_height / 2 - 1;
    
    canvas cvs(term_width, term_height);
    cvs.clear();
    
    rect prompt_area{box_x, box_y - 1, box_width, 1};
    primitives::draw_aligned_text(cvs, prompt_area, prompt,
                                 horizontal_align::center, vertical_align::top,
                                 colors::cyan);
    
    rect input_area{box_x, box_y, box_width, box_height};
    text_input_config config;
    config.initial_value = default_value;
    config.max_length = max_length;
    config.show_border = true;
    config.border = border_style::rounded;
    config.border_fg = colors::cyan;
    
    text_input input(input_area, config);
    
    input.render(cvs);
    cvs.render();
    
    auto result = input.run(box_x, box_y);
    
    return result.confirmed ? result.text : "";
}

inline std::string input_password(const std::string& prompt) {
    int term_width = get_terminal_width();
    int term_height = get_terminal_height();
    
    int box_width = (std::min)(60, term_width - 4);
    int box_height = 3;
    int box_x = (term_width - box_width) / 2;
    int box_y = term_height / 2 - 1;
    
    canvas cvs(term_width, term_height);
    cvs.clear();
    
    rect prompt_area{box_x, box_y - 1, box_width, 1};
    primitives::draw_aligned_text(cvs, prompt_area, prompt,
                                 horizontal_align::center, vertical_align::top,
                                 colors::cyan);
    
    rect input_area{box_x, box_y, box_width, box_height};
    text_input_config config;
    config.password_mode = true;
    config.password_char = U'*';
    config.show_border = true;
    config.border = border_style::rounded;
    config.border_fg = colors::cyan;
    
    text_input input(input_area, config);
    
    input.render(cvs);
    cvs.render();
    
    auto result = input.run(box_x, box_y);
    
    return result.confirmed ? result.text : "";
}

}
}

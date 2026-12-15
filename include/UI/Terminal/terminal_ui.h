#pragma once

/**
 * @file terminal_ui.h
 * @brief 终端UI库标准入口
 *
 * 提供统一的终端UI库入口点，包含初始化、画布管理、终端原始模式控制
 * 不再暴露免费函数包装器，所有操作通过 terminal_ui_manager 类进行
 */

#include "types.h"
#include "color.h"
#include "canvas.h"
#include "theme.h"
#include "primitives.h"
#include "i18n.h"
#include "text_utils.h"
#include "../../message/ansi.hpp"
#include "../../message/console.hpp"
#include <iostream>
#include <string>
#include <string_view>
#include <vector>
#include <functional>
#include <optional>

#ifdef _WIN32
#include <windows.h>
#include <conio.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace ui {
namespace terminal {

/**
 * @brief 终端UI配置
 */
struct terminal_config {
    bool enable_utf8 = true;
    bool enable_ansi_colors = true;
    bool hide_cursor_during_render = true;
    bool clear_screen_on_init = false;
    terminal_color default_background = terminal_color::default_color();
    terminal_color default_foreground = terminal_color::default_color();
};

/**
 * @brief 鼠标事件（Windows 控制台 MOUSE_EVENT 精简模型，坐标为字符格）
 *
 * 注意：命名带 terminal_ 前缀以避免与 Win32 API 全局函数 mouse_event 冲突。
 */
struct terminal_mouse_event {
    enum class kind : uint8_t { none, press, double_click, wheel, move };
    kind type = kind::none;      ///< 事件类型
    uint8_t button = 0;          ///< 1=左键 2=右键 3=左右同按
    int x = 0;                   ///< 字符格列（屏幕坐标，0 起始）
    int y = 0;                   ///< 字符格行（屏幕坐标，0 起始）
    int wheel_delta = 0;         ///< 滚轮滚动量（>0 向上，<0 向下）
};

/**
 * @brief 统一输入事件（按键或鼠标）
 */
struct input_event {
    enum class kind : uint8_t { none, key, mouse };
    kind type = kind::none;
    int key = -1;                    ///< 按键码（type==key 时有效）
    terminal_mouse_event mouse;      ///< 鼠标事件（type==mouse 时有效）
};

/**
 * @brief 终端UI管理器
 *
 * 单例类，提供终端UI库的初始化、配置、全局功能
 * 统一管理终端原始模式、按键读取和画布工厂
 */
class terminal_ui_manager {
public:
    static terminal_ui_manager& instance() {
        static terminal_ui_manager inst;
        return inst;
    }

    void initialize(const terminal_config& config = terminal_config{}) {
        config_ = config;

        if (config_.enable_utf8) {
            MES::get_console().set_console_utf8();
        }

        query_terminal_size();

        if (config_.clear_screen_on_init) {
            clear_screen();
        }

        initialized_ = true;
    }

    void shutdown() {
        if (initialized_) {
            disable_raw_mode();
            std::cout << ansi::reset;
            std::cout << ansi::cursor_show;
            initialized_ = false;
        }
    }

    [[nodiscard]] bool is_initialized() const { return initialized_; }
    [[nodiscard]] const terminal_config& config() const { return config_; }

    // ---- 终端控制 ----

    void clear_screen() {
        std::cout << ansi::clear_screen;
        std::cout << ansi::cursor_home;
    }

    void hide_cursor() { std::cout << ansi::cursor_hide; }
    void show_cursor() { std::cout << ansi::cursor_show; }

    void set_cursor_position(int x, int y) {
        std::cout << ansi::cursor_position(y + 1, x + 1);
    }

    void set_cursor_position(const point& pos) {
        set_cursor_position(pos.x, pos.y);
    }

    void save_cursor() { std::cout << ansi::cursor_save; }
    void restore_cursor() { std::cout << ansi::cursor_restore; }

    void set_color(const terminal_color& fg,
                   const terminal_color& bg = terminal_color::default_color()) {
        std::cout << fg.to_foreground_ansi();
        if (bg.mode() != color_mode::default_mode) {
            std::cout << bg.to_background_ansi();
        }
    }

    void reset_color() { std::cout << ansi::reset; }

    void print_at(int x, int y, std::string_view text,
                  const terminal_color& fg = terminal_color::default_color(),
                  const terminal_color& bg = terminal_color::default_color()) {
        save_cursor();
        set_cursor_position(x, y);
        set_color(fg, bg);
        std::cout << text;
        reset_color();
        restore_cursor();
    }

    // ---- 画布工厂 ----
    // 创建画布时默认带当前主题背景色，实现「主题色传递」：
    // 否则画布默认背景透明，露出终端原生底色，与主题/控件背景不一致

    canvas create_canvas(int width, int height) {
        return canvas(width, height, terminal_theme_manager::instance().palette().bg);
    }
    canvas create_canvas(const size& sz) {
        return canvas(sz.width, sz.height, terminal_theme_manager::instance().palette().bg);
    }

    canvas create_full_screen_canvas() {
        return canvas(get_terminal_width(), get_terminal_height(),
                      terminal_theme_manager::instance().palette().bg);
    }

    // ---- 终端尺寸 ----

    [[nodiscard]] int get_terminal_width() const { return terminal_width_; }
    [[nodiscard]] int get_terminal_height() const { return terminal_height_; }
    [[nodiscard]] size get_terminal_size() const { return size{terminal_width_, terminal_height_}; }

    void update_terminal_size(int width, int height) {
        terminal_width_ = width;
        terminal_height_ = height;
    }

    void query_terminal_size() {
#ifdef _WIN32
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (h_out != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h_out, &csbi)) {
            terminal_width_ = csbi.srWindow.Right - csbi.srWindow.Left + 1;
            terminal_height_ = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
        }
#else
        struct winsize ws;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
            terminal_width_ = ws.ws_col;
            terminal_height_ = ws.ws_row;
        }
#endif
    }

    bool check_terminal_resize() {
        int old_w = terminal_width_;
        int old_h = terminal_height_;
        query_terminal_size();
        return terminal_width_ != old_w || terminal_height_ != old_h;
    }

    // ---- 终端原始模式（Win32） ----

    /**
     * @brief 启用终端原始模式（禁用回显、行缓冲等）
     * 用于交互式输入场景
     */
    bool enable_raw_mode() {
#ifdef _WIN32
        // 嵌套调用：已处于 raw 模式时仅递增深度，避免句柄/原始模式被二次保存，
        // 否则内层 disable_raw_mode 会把 h_stdin_ 置无效，导致外层事件轮询失效（卡死）
        if (raw_depth_ > 0) { ++raw_depth_; return true; }
        h_stdin_ = GetStdHandle(STD_INPUT_HANDLE);
        if (h_stdin_ == INVALID_HANDLE_VALUE) return false;

        if (!GetConsoleMode(h_stdin_, &original_console_mode_)) return false;

        DWORD new_mode = original_console_mode_;
        new_mode &= ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT
                       | ENABLE_WINDOW_INPUT);
        // 显式启用鼠标输入：以收到 MOUSE_EVENT 支持鼠标点击（点击坐标即字符格屏幕坐标），
        // 由 poll_event_nowait() 统一分发按键/鼠标事件
        new_mode |= ENABLE_MOUSE_INPUT;
        // 关闭快速编辑模式（需配合 ENABLE_EXTENDED_FLAGS 才会生效），
        // 否则鼠标点击会被控制台用于文本选择（工字形光标），不会产生 MOUSE_EVENT
        new_mode |= ENABLE_EXTENDED_FLAGS;
        new_mode &= ~ENABLE_QUICK_EDIT_MODE;
        // 不启用 ENABLE_VIRTUAL_TERMINAL_INPUT，因为 _getch() 使用传统扫描码
        // 启用 VT 输入会导致方向键产生 \x1b[A 序列，与 _getch() 的 0/0xE0 前缀冲突
        bool ok = SetConsoleMode(h_stdin_, new_mode) != 0;
        if (ok) raw_depth_ = 1;
        return ok;
#else
        // POSIX raw mode could be added here
        return false;
#endif
    }

    /**
     * @brief 恢复终端原始模式
     */
    void disable_raw_mode() {
#ifdef _WIN32
        if (raw_depth_ == 0) return;
        if (--raw_depth_ > 0) return;  // 仍有外层调用者保持 raw，不真正恢复
        if (h_stdin_ != INVALID_HANDLE_VALUE && original_console_mode_ != 0) {
            SetConsoleMode(h_stdin_, original_console_mode_);
            h_stdin_ = INVALID_HANDLE_VALUE;
            original_console_mode_ = 0;
        }
#endif
    }

    /// 无按键
    static constexpr int KEY_NONE = -1;

    /// Ctrl+V 粘贴键码（翻译层产出，文本输入框消费；新键码按 k 前缀命名，KEY_* 为历史键码家族）
    static constexpr int kPasteKey = 0x16;

    /**
     * @brief 检查是否有按键输入
     */
    bool kbhit() const {
#ifdef _WIN32
        if (h_stdin_ == INVALID_HANDLE_VALUE) return false;
        DWORD events = 0;
        if (!GetNumberOfConsoleInputEvents(h_stdin_, &events)) return false;
        return events > 0;
#else
        return false;
#endif
    }

    /**
     * @brief 非阻塞读取一个统一输入事件（按键或鼠标）
     * @return input_event；无事件时 type == none
     *
     * 交互控件（菜单/输入框）应优先使用本接口统一分发按键与鼠标事件。
     */
    input_event poll_event_nowait() {
#ifdef _WIN32
        if (h_stdin_ == INVALID_HANDLE_VALUE) return {};
        INPUT_RECORD rec;
        while (read_input_record_nowait(rec)) {
            input_event ev = translate_record(rec);
            // 无意义事件（鼠标移动、按键释放等）：继续读取下一条
            if (ev.type != input_event::kind::none)
                return ev;
        }
#endif
        return {};
    }

    /**
     * @brief 非阻塞读取一个按键
     * @return 按键码，无按键时返回 KEY_NONE
     *
     * 读取到的鼠标事件会暂存，可用 read_mouse_nowait() 单独取用。
     */
    int read_key_nowait() {
        for (;;) {
            input_event ev = poll_event_nowait();
            if (ev.type == input_event::kind::none) return KEY_NONE;
            if (ev.type == input_event::kind::mouse) {
                pending_mouse_ = ev.mouse;  // 暂存鼠标事件，供 read_mouse_nowait 取用
                continue;
            }
            return ev.key;
        }
    }

    /**
     * @brief 读取暂存的鼠标事件（非阻塞）
     * @return 最近一次鼠标事件；无事件时返回 nullopt
     */
    std::optional<terminal_mouse_event> read_mouse_nowait() {
        if (pending_mouse_) {
            auto m = *pending_mouse_;
            pending_mouse_.reset();
            return m;
        }
        return std::nullopt;
    }

    /**
     * @brief 读取一个按键（阻塞）
     * @return 按键对应的码点，特殊键用负值或转义序列
     */
    int read_key() {
#ifdef _WIN32
        // 优先使用非阻塞方式读取（兼容渲染循环）
        int key = read_key_nowait();
        if (key != KEY_NONE) return key;
        // 回退到阻塞读取
        for (;;) {
            input_event ev = poll_event_blocking();
            if (ev.type == input_event::kind::mouse) {
                pending_mouse_ = ev.mouse;
                continue;
            }
            if (ev.type == input_event::kind::key) return ev.key;
            return 0;  // 句柄无效等异常：避免无限空转
        }
#else
        return std::cin.get();
#endif
    }

private:
    /**
     * @brief 阻塞读取一个统一输入事件（按键或鼠标）
     * @return input_event；无事件时返回 type == none
     *
     * 用于 read_key() 的阻塞回退；无意义事件（鼠标移动等）会循环等待下一条。
     */
    input_event poll_event_blocking() {
#ifdef _WIN32
        if (h_stdin_ == INVALID_HANDLE_VALUE) return {};
        INPUT_RECORD rec;
        while (read_input_record_blocking(rec)) {
            input_event ev = translate_record(rec);
            if (ev.type != input_event::kind::none)
                return ev;
        }
#else
        (void)0;
#endif
        return {};
    }

    /**
     * @brief 非阻塞读取一条 INPUT_RECORD（不阻塞等待）
     */
    bool read_input_record_nowait(INPUT_RECORD& rec) {
#ifdef _WIN32
        DWORD read = 0;
        // 显式 W 版：代码页恒 CP_UTF8（console.cpp set_console_utf8），A 版读取在 UTF-8
        // 代码页下会被 conhost 转换/毒化，导致中文 IME 上屏记录读取卡死（R1）
        if (PeekConsoleInputW(h_stdin_, &rec, 1, &read) && read > 0) {
            ReadConsoleInputW(h_stdin_, &rec, 1, &read);
            return read > 0;
        }
#else
        (void)rec;
#endif
        return false;
    }

    /**
     * @brief 阻塞读取一条 INPUT_RECORD（无事件时挂起等待）
     */
    bool read_input_record_blocking(INPUT_RECORD& rec) {
#ifdef _WIN32
        DWORD read = 0;
        return ReadConsoleInputW(h_stdin_, &rec, 1, &read) && read > 0;
#else
        (void)rec;
        return false;
#endif
    }

    /**
     * @brief 将 INPUT_RECORD 翻译为统一输入事件
     *
     * 暴露为 public 供单元测试构造 INPUT_RECORD 验证翻译链（纯函数，无副作用）。
     */
public:
    static input_event translate_record(const INPUT_RECORD& rec) {
        input_event ev;
        if (rec.EventType == KEY_EVENT) {
            if (!rec.Event.KeyEvent.bKeyDown) return ev;  // 按键释放：忽略
            ev.type = input_event::kind::key;
            // 读 UnicodeChar：AsciiChar 只是 uChar 联合体的低字节，中文等非 ASCII 会被误当 ASCII
            ev.key = translate_key(rec.Event.KeyEvent.uChar.UnicodeChar,
                                   rec.Event.KeyEvent.wVirtualScanCode,
                                   rec.Event.KeyEvent.dwControlKeyState);
            return ev;
        }
        if (rec.EventType == MOUSE_EVENT) {
            const MOUSE_EVENT_RECORD& me = rec.Event.MouseEvent;
            ev.type = input_event::kind::mouse;
            ev.mouse.x = me.dwMousePosition.X;
            ev.mouse.y = me.dwMousePosition.Y;

            const DWORD flags = me.dwEventFlags;
            if (flags & DOUBLE_CLICK) {
                ev.mouse.type = terminal_mouse_event::kind::double_click;
                ev.mouse.button = mouse_button_from_state(me.dwButtonState);
            } else if (flags & MOUSE_WHEELED) {
                ev.mouse.type = terminal_mouse_event::kind::wheel;
                ev.mouse.wheel_delta = static_cast<short>(HIWORD(me.dwButtonState));
            } else if (flags == 0 && mouse_button_from_state(me.dwButtonState) != 0) {
                // 按钮按下（flags==0 且当前有按键按下）
                ev.mouse.type = terminal_mouse_event::kind::press;
                ev.mouse.button = mouse_button_from_state(me.dwButtonState);
            } else if (flags & MOUSE_MOVED) {
                // 鼠标移动（悬停）：供菜单等控件高亮当前悬停项
                ev.mouse.type = terminal_mouse_event::kind::move;
            } else {
                // 按钮释放等其他事件：对 UI 无意义，忽略
                ev.type = input_event::kind::none;
            }
            return ev;
        }
        return ev;  // 其他事件（窗口尺寸、菜单等）：忽略
    }

private:
    /**
     * @brief 从按钮状态位提取按钮掩码（1=左 2=右 3=左右）
     */
    static uint8_t mouse_button_from_state(DWORD state) {
        uint8_t b = 0;
        if (state & FROM_LEFT_1ST_BUTTON_PRESSED) b |= 1;
        if (state & RIGHTMOST_BUTTON_PRESSED)    b |= 2;
        return b;
    }

    /**
     * @brief 将按键记录翻译为内部键码
     *
     * 暴露为 public 供单元测试直接验证键码翻译（纯函数，无副作用）。
     * @param unicode_char 按键字符（uChar.UnicodeChar；uChar 为联合体，AsciiChar 即其
     *                      低字节，历史 ascii==0/0xE0 特殊键判定等价于本参数为 0）
     * @param scan_code 虚拟扫描码（无字符键按扫描码映射方向键等）
     * @param control_state 控制键状态位（识别 Ctrl+V 粘贴键）
     * @return 可打印字符返回其码点；特殊键返回 0x0100 起键码；其余返回 0
     */
public:
    static int translate_key(WCHAR unicode_char, WORD scan_code, DWORD control_state) {
        // 特殊键（方向键、Delete、Home 等）：无字符时按扫描码映射，键码域 0x0100 起保持不变
        if (unicode_char == 0) {
            switch (scan_code) {
                case 72: return 0x0100;  // ↑
                case 80: return 0x0101;  // ↓
                case 75: return 0x0102;  // ←
                case 77: return 0x0103;  // →
                case 83: return 0x0104;  // Delete
                case 71: return 0x0105;  // Home
                case 79: return 0x0106;  // End
                case 73: return 0x0107;  // Page Up
                case 81: return 0x0108;  // Page Down
                default: return 0;
            }
        }
        // Ctrl+V：产出粘贴键码 kPasteKey，由文本输入框消费（剪贴板仅粘贴进输入框，不做复制）
        if ((control_state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0
            && unicode_char == 0x16)
            return kPasteKey;
        if (unicode_char == L'\r' || unicode_char == L'\b' || unicode_char == L'\t'
            || unicode_char == L'\n')
            return unicode_char;
        // ESC（0x1b）必须显式返回，否则上层 ev.key == '\x1b' 判断永远不成立
        if (unicode_char == L'\x1b')
            return unicode_char;
        // 可打印字符：ASCII 与非 ASCII 码点统一放行（修复中文低字节被误当 ASCII 插入）
        if (unicode_char >= 32)
            return unicode_char;
        return 0;
    }

private:
    terminal_ui_manager() = default;
    ~terminal_ui_manager() { shutdown(); }
    terminal_ui_manager(const terminal_ui_manager&) = delete;
    terminal_ui_manager& operator=(const terminal_ui_manager&) = delete;

    bool initialized_ = false;
    terminal_config config_;
    int terminal_width_ = 80;
    int terminal_height_ = 24;
    std::optional<terminal_mouse_event> pending_mouse_;  // 最近一次暂存的鼠标事件

#ifdef _WIN32
    HANDLE h_stdin_ = INVALID_HANDLE_VALUE;
    DWORD original_console_mode_ = 0;
    int raw_depth_ = 0;  ///< raw 模式嵌套深度（外层保持 raw，内层 disable 不恢复）
#endif
};

namespace utils {

/**
 * @brief 绘制简单消息框
 */
inline void draw_message_box(canvas& cvs, const rect& area, std::string_view title,
                             std::string_view message,
                             const terminal_color& title_fg = colors::opencode::title,
                             const terminal_color& title_bg = colors::opencode::bg,
                             const terminal_color& message_fg = colors::opencode::fg,
                             const terminal_color& border_fg = colors::opencode::border) {
    if (area.is_empty()) return;

    primitives::draw_titled_border(cvs, area, title, border_style::rounded,
                                   border_fg, terminal_color::default_color(),
                                   title_fg, title_bg);

    rect content_area = area;
    content_area.x += 2;
    content_area.y += 2;
    content_area.width -= 4;
    content_area.height -= 4;

    if (!content_area.is_empty()) {
        primitives::draw_multiline_text(cvs, content_area, message, message_fg);
    }
}

/**
 * @brief 绘制简单菜单
 */
inline void draw_menu(canvas& cvs, const point& pos,
                      const std::vector<std::string>& items,
                      int selected_index = 0,
                      const terminal_color& selected_fg = colors::opencode::fg,
                      const terminal_color& selected_bg = colors::opencode::accent,
                      const terminal_color& normal_fg = colors::opencode::fg) {
    int y = pos.y;
    int canvas_width = cvs.width();

    for (size_t i = 0; i < items.size(); ++i) {
        if (y >= cvs.height()) break;

        std::string prefix = (static_cast<int>(i) == selected_index) ? "▶ " : "  ";
        std::string translated_text = tr(items[i]);
        std::string text = prefix + translated_text;

        int max_width = canvas_width - pos.x;
        std::string truncated = text_utils::truncate_utf8(text, max_width);

        if (static_cast<int>(i) == selected_index) {
            cvs.draw_text(pos.x, y, truncated, selected_fg, selected_bg);
        } else {
            cvs.draw_text(pos.x, y, truncated, normal_fg);
        }
        ++y;
    }
}

/**
 * @brief 绘制状态栏
 */
inline void draw_status_bar(canvas& cvs, int y, int width, std::string_view text,
                            const terminal_color& fg = colors::opencode::fg,
                            const terminal_color& bg = colors::opencode::dim) {
    if (y < 0 || y >= cvs.height()) return;

    int actual_width = (std::min)(width, cvs.width());
    rect status_rect{0, y, actual_width, 1};
    cvs.draw_rect(status_rect, U' ', fg, bg, fill_mode::filled);

    std::string translated_text = tr(std::string(text));
    std::string truncated = text_utils::truncate_utf8(translated_text, actual_width - 2);
    cvs.draw_text({1, y}, truncated, fg, bg);
}

/**
 * @brief 绘制标题
 */
inline void draw_title(canvas& cvs, int y, int width, std::string_view title,
                       const terminal_color& fg = colors::opencode::title,
                       const terminal_color& bg = terminal_color::transparent(),
                       horizontal_align align = horizontal_align::center) {
    if (y < 0 || y >= cvs.height()) return;

    int actual_width = (std::min)(width, cvs.width());
    rect title_rect{0, y, actual_width, 1};
    primitives::draw_aligned_text(cvs, title_rect, tr(std::string(title)),
                                  align, vertical_align::top, fg, bg);
}

} // namespace utils

} // namespace terminal
} // namespace ui

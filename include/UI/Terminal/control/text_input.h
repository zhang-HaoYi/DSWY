#pragma once

/**
 * @file text_input.h
 * @brief 文本输入控件
 *
 * 提供交互式文本输入功能，支持光标移动、插入/删除、密码模式、占位符
 * 终端原始模式和按键读取委托给 terminal_ui_manager 统一管理
 */

#include "../types.h"
#include "../color.h"
#include "../canvas.h"
#include "../primitives.h"
#include "../terminal_ui.h"
#include "../text_utils.h"
#include <string>
#include <string_view>
#include <functional>
#include <cstdint>
#include <vector>
#include <chrono>
#include <thread>
#ifdef _WIN32
#include <windows.h>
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
    terminal_color cursor_fg = colors::opencode::bg;
    terminal_color cursor_bg = colors::opencode::accent;
    terminal_color placeholder_fg = colors::opencode::dim;
    terminal_color border_fg = colors::opencode::border;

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

        if (!config_.initial_value.empty())
            set_text(config_.initial_value);

        adjust_scroll();
    }

    text_input(const text_input&) = delete;
    text_input& operator=(const text_input&) = delete;
    text_input(text_input&&) = default;
    text_input& operator=(text_input&&) = default;

    void set_text(const std::string& text) {
        text_ = text_utils::to_utf32(text);
        cursor_pos_ = text_.size();
        adjust_scroll();
        if (config_.on_change) config_.on_change(get_text());
    }

    std::string get_text() const {
        return text_utils::to_utf8(text_);
    }

    void clear() {
        text_.clear();
        cursor_pos_ = 0;
        scroll_offset_ = 0;
        if (config_.on_change) config_.on_change(get_text());
    }

    void set_cursor_position(size_t pos) {
        cursor_pos_ = std::min(pos, text_.size());
        adjust_scroll();
    }

    size_t get_cursor_position() const { return cursor_pos_; }

    /**
     * @brief 渲染输入框（绝对坐标）
     *
     * 供整屏画布预览场景使用（如 input_text() 先绘制到全屏画布）。
     */
    void render(canvas& cvs) {
        render_impl(cvs, false);
    }

    bool handle_key(int key) {
        if (key == KEY_ENTER) {
            if (config_.on_complete) config_.on_complete(get_text());
            return true;
        }
        if (key == KEY_ESC) return true;
        if (key == KEY_BACKSPACE) { delete_char_before(); return false; }
        if (key == KEY_DELETE) { delete_char_after(); return false; }
        if (key == KEY_LEFT) { move_cursor_left(); return false; }
        if (key == KEY_RIGHT) { move_cursor_right(); return false; }
        if (key == KEY_HOME) { move_cursor_home(); return false; }
        if (key == KEY_END) { move_cursor_end(); return false; }

        // Ctrl+V 粘贴键：接进已有剪贴板粘贴（剪贴板仅粘贴进输入框，不做复制）
        if (key == terminal_ui_manager::kPasteKey) {
            paste_clipboard();
            return false;
        }

        // ASCII 可打印字符和 Unicode 字符
        if ((key >= 32 && key < 127) || (key >= 0x100 && key < 0x110000))
            insert_char(static_cast<char32_t>(key));
        return false;
    }

    /**
     * @brief 处理鼠标点击：将光标定位到点击的字符位置
     * @param m 鼠标事件（屏幕字符格坐标）
     * @param draw_x 局部画布在屏幕上的 x 起点（run() 的 draw_x）
     * @param draw_y 局部画布在屏幕上的 y 起点
     */
    void handle_mouse(const terminal_mouse_event& m, int draw_x = 0, int draw_y = 0) {
        // 插件支持：右键(button == 2)粘贴剪贴板最新文本到光标处。
        // 右键双份缺陷：Windows Terminal 默认右键即粘贴，且会把点击转发给启用
        // 鼠标的应用，应用侧再粘一次会得到两份。WT 会话（Windows Terminal 注入
        // 的 WT_SESSION 环境变量）跳过应用侧粘贴，由宿主注入的按键流进 text_input；
        // 经典 conhost 的原生右键粘贴依赖快速编辑模式，raw 模式已清
        // ENABLE_QUICK_EDIT_MODE，仍由应用侧粘贴，右键粘贴能力两宿主各保留一次。
        if (m.type == terminal_mouse_event::kind::press && m.button == 2) {
#ifndef _WIN32
            const bool host_pastes = false;
#else
            const bool host_pastes =
                GetEnvironmentVariableW(L"WT_SESSION", nullptr, 0) > 0;
#endif
            if (!host_pastes) paste_clipboard();
            return;
        }
        if (m.type != terminal_mouse_event::kind::press || m.button != 1) return;

        rect ca = get_content_area();
        if (ca.is_empty()) return;

        // 屏幕坐标 → 局部画布坐标（局部画布原点即 (draw_x, draw_y)）
        int lx = m.x - draw_x;
        int ly = m.y - draw_y;
        int cx = ca.x - area_.x;  // 内容区在局部画布中的 x
        int cy = ca.y - area_.y;  // 内容区在局部画布中的 y

        if (ly < cy || ly >= cy + ca.height) return;
        if (lx < cx || lx >= cx + ca.width) return;

        // 局部列 → 文本偏移（叠加横向滚动量），再逐字符累加宽度找到字符位置
        int rel_x = lx - cx + scroll_offset_;
        size_t pos = 0;
        int w = 0;
        for (; pos < text_.size(); ++pos) {
            int cw = text_utils::char_width(text_[pos]);
            if (w + cw > rel_x) break;
            w += cw;
        }
        cursor_pos_ = pos;
        adjust_scroll();
        cursor_visible_ = true;
    }

    text_input_result run(int screen_x = 0, int screen_y = 0) {
        auto& ui = terminal_ui_manager::instance();

        // 未初始化时补默认初始化：保障 CP_UTF8 输入输出编码（B7）；
        // 已初始化的调用方跳过，避免覆盖其 terminal_config
        if (!ui.is_initialized()) ui.initialize();

        if (!ui.enable_raw_mode())
            return fallback_run();

        canvas cvs(area_.width, area_.height);
        auto last_blink = std::chrono::steady_clock::now();
        cursor_visible_ = true;

        text_input_result result;

        // 局部画布在屏幕上的绘制原点（resize 时随 area_ 同步更新，避免坐标错位）
        int draw_x = screen_x;
        int draw_y = screen_y;

        while (true) {
            if (ui.check_terminal_resize()) {
                auto sz = ui.get_terminal_size();
                area_.x = 0;
                // 终端变矮时限制输入框不超出底部
                area_.y = (std::min)(area_.y, std::max(0, sz.height - area_.height));
                area_.width = sz.width;
                cvs = canvas(area_.width, area_.height);
                draw_x = area_.x;
                draw_y = area_.y;
                adjust_scroll();
            }
            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_blink).count()
                >= config_.cursor_blink_interval_ms) {
                cursor_visible_ = !cursor_visible_;
                last_blink = now;
            }

            // 差异渲染：render_impl 使用相对坐标绘制到局部画布；
            // 光标闪烁仅改动一个单元格，canvas 会只重绘变化区域，避免整幅刷新闪烁
            render_impl(cvs, true);
            cvs.render_at(draw_x, draw_y);

            input_event ev = ui.poll_event_nowait();
            if (ev.type == input_event::kind::mouse) {
                if (ev.mouse.type == terminal_mouse_event::kind::press) {
                    // 全部按钮转发给 handle_mouse：左键(1)定位光标，右键(2)粘贴剪贴板
                    handle_mouse(ev.mouse, draw_x, draw_y);
                    cursor_visible_ = true;
                    last_blink = now;
                }
            } else if (ev.type == input_event::kind::key && ev.key != ui.KEY_NONE) {
                int key = ev.key;
                if (key == KEY_ENTER) {
                    result.confirmed = true;
                    result.text = get_text();
                    if (config_.on_complete) config_.on_complete(result.text);
                    ui.disable_raw_mode();
                    ui.show_cursor();  // 渲染期间真实光标已隐藏，退出时恢复
                    return result;
                }

                if (key == KEY_ESC) {
                    result.cancelled = true;
                    result.text = get_text();
                    ui.disable_raw_mode();
                    ui.show_cursor();  // 渲染期间真实光标已隐藏，退出时恢复
                    return result;
                }

                if (key >= 0) {
                    handle_key(key);
                    cursor_visible_ = true;
                    last_blink = now;
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }

    void set_cursor_visible(bool v) { cursor_visible_ = v; }
    void toggle_cursor() { cursor_visible_ = !cursor_visible_; }

    // ---- 键码常量（与 terminal_ui_manager 保持一致） ----
    static constexpr int KEY_ENTER     = '\r';   // 13
    static constexpr int KEY_ESC       = '\x1b'; // 27
    static constexpr int KEY_BACKSPACE = '\b';   // 8
    static constexpr int KEY_DELETE    = 0x0104;
    static constexpr int KEY_LEFT      = 0x0102;
    static constexpr int KEY_RIGHT     = 0x0103;
    static constexpr int KEY_HOME      = 0x0105;
    static constexpr int KEY_END       = 0x0106;

private:
    rect area_;
    text_input_config config_;
    std::u32string text_;
    size_t cursor_pos_ = 0;
    int scroll_offset_ = 0;
    bool cursor_visible_ = true;

    text_input_result fallback_run() {
        text_input_result result;
        if (!config_.placeholder.empty())
            std::cout << config_.placeholder << std::endl;
        std::string line;
        std::getline(std::cin, line);
        result.text = line;
        result.confirmed = true;
        if (config_.on_complete) config_.on_complete(result.text);
        return result;
    }

    rect get_content_area() const {
        if (!config_.show_border) return area_;
        return rect{
            area_.x + 1, area_.y + 1,
            std::max(0, area_.width - 2),
            std::max(0, area_.height - 2)
        };
    }

    /**
     * @brief 输入框渲染实现
     * @param local true 表示相对坐标（run() 的局部画布，原点即 area_ 左上角）；
     *              false 表示绝对坐标（全屏画布预览场景）
     */
    void render_impl(canvas& cvs, bool local) {
        if (area_.is_empty()) return;

        // 画布坐标 = 绝对坐标 - 画布原点：
        // local 模式画布原点即 area_ 左上角 (area_.x, area_.y)；绝对模式原点为 (0, 0)
        int ox = local ? area_.x : 0;
        int oy = local ? area_.y : 0;

        if (config_.show_border) {
            if (local)
                cvs.draw_border(0, 0, area_.width, area_.height,
                                config_.border, config_.border_fg, config_.background);
            else
                cvs.draw_border(area_, config_.border, config_.border_fg, config_.background);
        }

        rect content_area = get_content_area();
        if (content_area.is_empty()) return;

        int content_x = content_area.x - ox;
        int content_y = content_area.y - oy;
        int content_w = content_area.width;
        int content_h = content_area.height;

        // 填充背景
        for (int y = content_y; y < content_y + content_h; ++y)
            for (int x = content_x; x < content_x + content_w; ++x)
                cvs.set_cell(x, y, cell{U' ', config_.foreground, config_.background});

        if (text_.empty() && !config_.placeholder.empty()) {
            cvs.draw_text_bounded(content_x, content_y, content_w,
                                  config_.placeholder, config_.placeholder_fg, config_.background);
        } else {
            std::u32string display_text = get_display_text();
            int skip_w = scroll_offset_;
            size_t start = 0;

            if (skip_w > 0) {
                int w = 0;
                for (size_t i = 0; i < display_text.size(); ++i) {
                    w += text_utils::char_width(display_text[i]);
                    if (w > skip_w) { start = i; break; }
                }
            }

            std::u32string visible;
            int vw = 0;
            for (size_t i = start; i < display_text.size() && vw < content_w; ++i) {
                int cw = text_utils::char_width(display_text[i]);
                if (vw + cw > content_w) break;
                visible += display_text[i];
                vw += cw;
            }

            cvs.draw_text(content_x, content_y, visible,
                          config_.foreground, config_.background);
        }

        // 光标
        if (cursor_visible_) {
            int cx = content_x + get_cursor_screen_x();
            int cy = content_y;
            if (cx < content_x + content_w) {
                char32_t ch = U' ';
                if (!text_.empty() && cursor_pos_ < text_.size())
                    ch = get_display_char(text_[cursor_pos_]);
                cvs.set_cell(cx, cy, cell{ch, config_.cursor_fg, config_.cursor_bg});
            }
        }
    }

    std::u32string get_display_text() const {
        if (!config_.password_mode) return text_;
        std::u32string display;
        display.reserve(text_.size());
        for (size_t i = 0; i < text_.size(); ++i)
            display += config_.password_char;
        return display;
    }

    char32_t get_display_char(char32_t ch) const {
        return config_.password_mode ? config_.password_char : ch;
    }

    int get_cursor_screen_x() const {
        int w = 0;
        for (size_t i = 0; i < cursor_pos_ && i < text_.size(); ++i)
            w += text_utils::char_width(text_[i]);
        return w - scroll_offset_;
    }

    void paste_clipboard() {
#ifdef _WIN32
        // 流式解码剪贴板 UTF-16 为 UTF-32，按剩余容量截断后逐字插入。
        // 不做全量 UTF-16→UTF-8→UTF-32 转换，避免超长剪贴板阻塞 run() 线程
        // 导致 ESC/回车无法响应。
        if (!OpenClipboard(nullptr)) return;
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            LPCWSTR ws = static_cast<LPCWSTR>(GlobalLock(h));
            if (ws) {
                size_t src_len = wcslen(ws);
                size_t remaining = config_.max_length > text_.size()
                                       ? config_.max_length - text_.size()
                                       : 0;
                size_t inserted = 0;
                size_t i = 0;
                while (i < src_len && inserted < remaining) {
                    uint32_t cp = ws[i++];
                    // 处理 UTF-16 代理对，避免截断后产生非法码点
                    if (cp >= 0xD800 && cp <= 0xDBFF && i < src_len) {
                        uint32_t lo = ws[i];
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            ++i;
                        }
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        // 孤立低代理单元，跳过
                        continue;
                    }
                    if (config_.validator &&
                        !config_.validator(static_cast<char32_t>(cp)))
                        continue;
                    text_.insert(cursor_pos_, 1, static_cast<char32_t>(cp));
                    ++cursor_pos_;
                    ++inserted;
                }
                GlobalUnlock(h);
                if (inserted > 0) {
                    adjust_scroll();
                    if (config_.on_change) config_.on_change(get_text());
                }
            }
        }
        CloseClipboard();
#endif  // _WIN32
    }

    void insert_char(char32_t ch) {
        if (text_.size() >= config_.max_length) return;
        if (config_.validator && !config_.validator(ch)) return;
        text_.insert(cursor_pos_, 1, ch);
        ++cursor_pos_;
        adjust_scroll();
        if (config_.on_change) config_.on_change(get_text());
    }

    void delete_char_before() {
        if (cursor_pos_ == 0) return;
        text_.erase(cursor_pos_ - 1, 1);
        --cursor_pos_;
        adjust_scroll();
        if (config_.on_change) config_.on_change(get_text());
    }

    void delete_char_after() {
        if (cursor_pos_ >= text_.size()) return;
        text_.erase(cursor_pos_, 1);
        adjust_scroll();
        if (config_.on_change) config_.on_change(get_text());
    }

    void move_cursor_left() {
        if (cursor_pos_ > 0) { --cursor_pos_; adjust_scroll(); }
    }

    void move_cursor_right() {
        if (cursor_pos_ < text_.size()) { ++cursor_pos_; adjust_scroll(); }
    }

    void move_cursor_home() { cursor_pos_ = 0; scroll_offset_ = 0; }

    void move_cursor_end() { cursor_pos_ = text_.size(); adjust_scroll(); }

    void adjust_scroll() {
        rect ca = get_content_area();
        if (ca.is_empty()) return;
        int cx = 0;
        for (size_t i = 0; i < cursor_pos_ && i < text_.size(); ++i)
            cx += text_utils::char_width(text_[i]);
        if (cx < scroll_offset_)
            scroll_offset_ = cx;
        else if (cx >= scroll_offset_ + ca.width)
            scroll_offset_ = cx - ca.width + 1;
    }
};

// ---- 便捷函数 ----

inline std::string input_text(const std::string& prompt,
                              const std::string& default_value = "",
                              size_t max_length = 256) {
    auto& ui = terminal_ui_manager::instance();
    int tw = ui.get_terminal_width();
    int th = ui.get_terminal_height();
    int bw = std::min(60, tw - 4);
    int bx = (tw - bw) / 2;
    int by = th / 2 - 1;

    canvas cvs(tw, th);
    cvs.clear();

    rect pa{bx, by - 1, bw, 1};
    primitives::draw_aligned_text(cvs, pa, prompt,
                                  horizontal_align::center, vertical_align::top,
                                  colors::opencode::accent);

    text_input_config config;
    config.initial_value = default_value;
    config.max_length = max_length;
    config.show_border = true;
    config.border = border_style::rounded;
    config.border_fg = colors::opencode::accent;

    text_input input(rect{bx, by, bw, 3}, config);
    input.render(cvs);
    // 中文输入法(IME)在 raw 模式下会拦截 `\`/`|` 等标点键致界面卡死，给出警示
    cvs.draw_text(bx + 1, by + 3,
                  "⚠ 请勿开启中文输入法或粘贴含中文内容，会导致程序卡死",
                  terminal_color::from_hex(0xff5555), terminal_color::default_color(),
                  cell_flags::dim);
    cvs.render();
    auto result = input.run(bx, by);
    return result.confirmed ? result.text : "";
}

inline std::string input_password(const std::string& prompt) {
    auto& ui = terminal_ui_manager::instance();
    int tw = ui.get_terminal_width();
    int th = ui.get_terminal_height();
    int bw = std::min(60, tw - 4);
    int bx = (tw - bw) / 2;
    int by = th / 2 - 1;

    canvas cvs(tw, th);
    cvs.clear();

    rect pa{bx, by - 1, bw, 1};
    primitives::draw_aligned_text(cvs, pa, prompt,
                                  horizontal_align::center, vertical_align::top,
                                  colors::opencode::accent);

    text_input_config config;
    config.password_mode = true;
    config.password_char = U'*';
    config.show_border = true;
    config.border = border_style::rounded;
    config.border_fg = colors::opencode::accent;

    text_input input(rect{bx, by, bw, 3}, config);
    input.render(cvs);
    cvs.draw_text(bx + 1, by + 3,
                  "⚠ 请勿开启中文输入法或粘贴含中文内容，会导致程序卡死",
                  terminal_color::from_hex(0xff5555), terminal_color::default_color(),
                  cell_flags::dim);
    cvs.render();
    auto result = input.run(bx, by);
    return result.confirmed ? result.text : "";
}

} // namespace terminal
} // namespace ui

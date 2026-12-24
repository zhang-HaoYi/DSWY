#pragma once

/**
 * @file console_output.h
 * @brief 终端控制台输出控件 - 支持多级日志、自动滚动、环形缓冲
 *
 * terminal_console_output：继承 terminal_widget 基类，提供：
 *   - 多级日志（debug/info/warning/error/fatal）带颜色区分
 *   - 环形缓冲区（可配置最大行数）
 *   - 自动滚动到底部
 *   - 搜索高亮
 *   - 滚动条渲染
 */

#include "widget.h"
#include "scroll_view.h"
#include "../primitives.h"
#include "../color.h"
#include "../text_utils.h"
#include <optional>
#include <cstdint>
#include <vector>
#include <string>
#include <deque>
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 日志级别
enum class log_level {
    debug,
    info,
    warning,
    error,
    fatal
};

/// @brief 一段带颜色的可见文本（ansi_parse_to_runs 解析产物）
struct ansi_run {
    std::string text;                 ///< 该段可见文本（不含转义）
    std::optional<terminal_color> fg; ///< 前景色；空=用行级别默认色
};

/// 把 SGR 参数序列映射为可选前景色（空=复位到默认/纯样式）
inline std::optional<terminal_color> ansi_sgr_to_fg(const std::vector<int>& p) {
    for (size_t i = 0; i < p.size(); ++i) {
        int v = p[i];
        if (v == 0) return std::nullopt;                                  // 复位
        if (v >= 30 && v <= 37) return terminal_color::from_256(static_cast<uint8_t>(v - 30));
        if (v >= 90 && v <= 97) return terminal_color::from_256(static_cast<uint8_t>(v - 90 + 8));
        if (v == 38 && i + 3 < p.size() && p[i + 1] == 2) {              // 真彩色前景
            uint32_t rgb = (static_cast<uint32_t>(p[i + 2]) << 16)
                         | (static_cast<uint32_t>(p[i + 3]) << 8)
                         | static_cast<uint32_t>(p[i + 4]);
            return terminal_color::from_hex(rgb);
        }
        // 背景/样式参数忽略（仅取前景）
    }
    return std::nullopt;
}

/// 解析文本中的 ANSI SGR（含裸 [..m，兼容 ESC 被传输层剥掉的情况），产生分段着色与纯文本
inline void ansi_parse_to_runs(const std::string& in,
                               std::vector<ansi_run>& runs,
                               std::string& plain) {
    std::optional<terminal_color> cur;
    std::string buf;
    auto flush = [&]() {
        if (!buf.empty()) { runs.push_back({std::move(buf), cur}); buf.clear(); }
    };

    size_t i = 0;
    while (i < in.size()) {
        unsigned char c = static_cast<unsigned char>(in[i]);

        // 标准 ANSI: ESC '[' 参数... 'm'
        if (c == 0x1B && i + 1 < in.size() && in[i + 1] == '[') {
            size_t j = i + 2;
            std::vector<int> p;
            bool is_sgr = false;
            while (j < in.size()) {
                char cc = in[j];
                if (cc == ';') { ++j; continue; }
                if (cc == 'm') { is_sgr = true; ++j; break; }
                if (cc >= '0' && cc <= '9') {
                    int v = 0;
                    while (j < in.size() && in[j] >= '0' && in[j] <= '9') { v = v * 10 + (in[j] - '0'); ++j; }
                    p.push_back(v);
                } else break;  // 未知终结符，整体跳过该转义
            }
            if (is_sgr) {
                flush();
                cur = ansi_sgr_to_fg(p);
                i = j;
                continue;
            }
        }

        // 裸 SGR（ESC 被剥掉，如 [33m）：[ 数字 ; ... m
        if (c == '[' && i + 1 < in.size() && in[i + 1] >= '0' && in[i + 1] <= '9') {
            size_t j = i + 1;
            std::vector<int> p;
            bool is_sgr = false;
            while (j < in.size()) {
                char cc = in[j];
                if (cc == ';') { ++j; continue; }
                if (cc == 'm') { is_sgr = true; ++j; break; }
                if (cc >= '0' && cc <= '9') {
                    int v = 0;
                    while (j < in.size() && in[j] >= '0' && in[j] <= '9') { v = v * 10 + (in[j] - '0'); ++j; }
                    p.push_back(v);
                } else break;
            }
            if (is_sgr && !p.empty()) {
                flush();
                cur = ansi_sgr_to_fg(p);
                i = j;
                continue;
            }
        }

        buf.push_back(static_cast<char>(c));
        ++i;
    }
    flush();

    plain.clear();
    for (const auto& r : runs) plain += r.text;
}

/// @brief 日志行数据
struct log_line {
    std::string text;       ///< 纯文本（已剥离颜色码，供搜索/行号）
    log_level level = log_level::info;
    std::vector<ansi_run> runs;  ///< 分段着色（append 解析填充）；空=按单色 text 绘制
};

/// @brief 终端控制台输出控件
class terminal_console_output : public terminal_widget {
public:
    terminal_console_output() = default;
    explicit terminal_console_output(const rect& r) { set_bounds(r); }

    // 让内部滚动条感知视口尺寸：否则其 bounds 高度为 0，
    // scroll_to_bottom 会把滚动量钳到全文高度（首行越界→visible_h=0→整页空白/黑屏）
    void set_bounds(const rect& r) override {
        terminal_widget::set_bounds(r);
        scroll_.set_bounds(r);
    }

    // 滚轮/外部翻页：向上翻旧日志、向下翻新日志
    void scroll_up(int n = 3) { scroll_.scroll_up(n); }
    void scroll_down(int n = 3) { scroll_.scroll_down(n); }

    // ===== 日志操作 =====

    void append(const std::string& text, log_level level = log_level::info) {
        log_line ln;
        ln.level = level;
        // 解析消息内置的 ANSI SGR 颜色码，拆成分段着色，避免转义以字面量残留（如 [37m）
        ansi_parse_to_runs(text, ln.runs, ln.text);
        lines_.push_back(std::move(ln));
        while (static_cast<int>(lines_.size()) > max_lines_) {
            lines_.pop_front();
        }
        // 先同步内容高度再贴底：否则 scroll_to_bottom 基于 append 前的旧行数计算，
        // 追加越多 offset 越不准（视口停在历史/中间，最新行不在屏内）。
        // update() 才刷新 content_height_，故此处必须先 set_content_height。
        scroll_.set_content_height(static_cast<int>(lines_.size()));
        if (auto_scroll_) {
            scroll_.scroll_to_bottom();
        }
    }

    void append_line(const std::string& text, log_level level = log_level::info) {
        append(text, level);
    }

    void clear() {
        lines_.clear();
        scroll_.set_scroll_y(0);
    }

    // ===== 配置 =====

    void set_max_lines(int n) { max_lines_ = (std::max)(1, n); }
    int get_max_lines() const { return max_lines_; }

    void set_auto_scroll(bool v) { auto_scroll_ = v; }
    bool is_auto_scroll() const { return auto_scroll_; }

    void set_show_line_numbers(bool v) { show_line_numbers_ = v; }
    bool is_show_line_numbers() const { return show_line_numbers_; }

    void set_log_level_filter(log_level level) { filter_level_ = level; }
    log_level get_log_level_filter() const { return filter_level_; }

    // ===== 搜索 =====

    void search(const std::string& query) { search_query_ = query; }
    void set_search_query(const std::string& query) { search(query); }

    // ===== 内容访问 =====

    size_t get_line_count() const { return lines_.size(); }
    const std::deque<log_line>& get_lines() const { return lines_; }

    // ===== 更新与渲染 =====

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        scroll_.set_content_height(static_cast<int>(lines_.size()));
        scroll_.update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        int line_num_width = show_line_numbers_ ? 4 : 0;

        // 背景
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, pal.bg});

        // 获取过滤后的行
        std::vector<int> visible_indices;
        for (int i = 0; i < static_cast<int>(lines_.size()); ++i) {
            if (lines_[i].level >= filter_level_) {
                visible_indices.push_back(i);
            }
        }

        int total_lines = static_cast<int>(visible_indices.size());
        int first_line = scroll_.scroll_y();
        int visible_h = (std::min)(b.height, total_lines - first_line);

        for (int i = 0; i < visible_h; ++i) {
            int line_idx = visible_indices[first_line + i];
            const auto& line = lines_[line_idx];
            int line_y = b.y + i;

            // 日志级别颜色
            terminal_color fg = pal.fg;
            switch (line.level) {
                case log_level::debug:   fg = pal.dim; break;
                case log_level::info:    fg = pal.fg; break;
                case log_level::warning: fg = pal.warning; break;
                case log_level::error:   fg = pal.error; break;
                case log_level::fatal:   fg = pal.error; break;
            }

            // 行号
            if (show_line_numbers_) {
                std::string num = std::to_string(line_idx + 1);
                while (num.size() < 3) num = " " + num;
                cvs.draw_text(b.x, line_y, num, pal.dim, pal.bg);
            }

            // 日志文本（右侧预留一列给滚动条，避免被滚动条覆盖）
            int has_scrollbar = scroll_.content_height() > b.height ? 1 : 0;
            int max_chars = b.width - line_num_width - has_scrollbar;
            max_chars = (std::max)(0, max_chars);

            if (line.runs.empty()) {
                cvs.draw_text_bounded(b.x + line_num_width, line_y,
                                      max_chars, line.text, fg, pal.bg);
            } else {
                // 分段着色：按 ansi_run 依次绘制，颜色取 run.fg，缺省用行级别色
                int col = 0;
                for (const auto& run : line.runs) {
                    if (col >= max_chars) break;
                    auto txt = text_utils::truncate_utf8(run.text, max_chars - col);
                    if (txt.empty()) continue;
                    terminal_color rf = run.fg ? *run.fg : fg;
                    cvs.draw_text(b.x + line_num_width + col, line_y, txt, rf, pal.bg);
                    col += text_utils::string_width(txt);
                }
            }
        }

        // 手动绘制右缘滚动条（不调用 scroll_.render：它会整区清填充，抹掉下方日志文本）
        if (scroll_.content_height() > b.height) {
            int track_h = b.height;
            int thumb_h = (std::max)(1, static_cast<int>(
                static_cast<long long>(track_h) * std::min(track_h, scroll_.content_height()) /
                scroll_.content_height()));
            int max_sy = (std::max)(0, scroll_.content_height() - track_h);
            int thumb_y = max_sy > 0
                ? static_cast<int>(static_cast<long long>(scroll_.scroll_y()) *
                                   static_cast<long long>(track_h - thumb_h) / max_sy)
                : 0;
            int sx = b.x + b.width - 1;
            for (int yy = 0; yy < track_h; ++yy) {
                bool is_thumb = yy >= thumb_y && yy < thumb_y + thumb_h;
                cvs.set_cell(sx, b.y + yy,
                             cell{is_thumb ? U'\u2588' : U'\u2502',
                                  is_thumb ? pal.accent : pal.dim, pal.bg});
            }
        }
    }

    // ===== 键盘事件 =====
    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        if (key_code == terminal_ui_manager::kMouseWheelUpKey ||
            key_code == terminal_ui_manager::kMouseWheelDownKey) {
            return handle_key(key_code == terminal_ui_manager::kMouseWheelUpKey
                                  ? terminal_scroll_view::KEY_UP
                                  : terminal_scroll_view::KEY_DOWN);
        }
        return scroll_.handle_key(key_code);
    }

    // ===== 鼠标事件 =====
    bool handle_mouse(int x, int y, bool pressed) {
        if (!is_enabled() || !is_visible()) return false;
        const rect& b = get_bounds();
        if (!b.contains(x, y)) return false;
        return scroll_.handle_mouse(x, y, pressed);
    }

    /// @brief 统一鼠标入口：滚轮滚动日志、点击滚动条、move 驱动悬浮态
    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible() || !bounds.contains(m.x, m.y)) {
            set_hovered(false);
            return false;
        }
        if (m.type == terminal_mouse_event::kind::move) {
            set_hovered(true);
            return true;
        }
        if (m.type == terminal_mouse_event::kind::wheel) {
            if (m.wheel_delta >= 0) scroll_.scroll_up(3);
            else scroll_.scroll_down(3);
            return true;
        }
        const bool pressed = (m.type == terminal_mouse_event::kind::press ||
                              m.type == terminal_mouse_event::kind::double_click);
        return handle_mouse(m.x, m.y, pressed);
    }

private:
    std::deque<log_line> lines_;
    int max_lines_ = 10000;
    bool auto_scroll_ = true;
    bool show_line_numbers_ = true;
    log_level filter_level_ = log_level::debug;
    std::string search_query_;
    terminal_scroll_view scroll_;
};

} // namespace terminal
} // namespace ui
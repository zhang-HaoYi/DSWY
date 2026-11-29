#pragma once

// 控制台输出控件 - 阶段 D
// 特性: 环形缓冲区、ANSI 16色解析、新行动画、自动滚动、搜索高亮、滚动条自适应
// 暗色终端风格

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../core/animation.h"
#include "../../utils/color.h"
#include "../../theme.h"
#include "../../core/text_metrics.h"
#include <string>
#include <vector>
#include <deque>
#include <algorithm>
#include <cctype>
#include <functional>

namespace ui {
namespace control {

// 日志级别
enum class log_level {
    debug,
    info,
    warning,
    error,
    fatal
};

// 日志行数据
struct log_line {
    std::string text;
    log_level level = log_level::info;
    float timestamp = 0.0f;
    float alpha = 1.0f;
    float slide_offset = 0.0f;
};

// ANSI 16色定义
inline color ansi_color(int index) {
    static const color colors[] = {
        color::from_hex(0x1E1E1E),  // 0: 黑
        color::from_hex(0xCD3131),  // 1: 红
        color::from_hex(0x0DBC79),  // 2: 绿
        color::from_hex(0xC586C0),  // 3: 黄
        color::from_hex(0x3B78FF),  // 4: 蓝
        color::from_hex(0x6A9955),  // 5: 品红
        color::from_hex(0x17A2B8),  // 6: 青
        color::from_hex(0xD4D4D4),  // 7: 白
        color::from_hex(0x808080),  // 8: 亮黑
        color::from_hex(0xF14C4C),  // 9: 亮红
        color::from_hex(0x23D18B),  // 10: 亮绿
        color::from_hex(0xE5E510),  // 11: 亮黄
        color::from_hex(0x3B78FF),  // 12: 亮蓝
        color::from_hex(0xB4009E),  // 13: 亮品红
        color::from_hex(0x07C7F0),  // 14: 亮青
        color::from_hex(0xE5E5E5),  // 15: 亮白
    };
    return colors[std::clamp(index, 0, 15)];
}

// 解析后的 ANSI 格式片段
struct ansi_segment {
    std::string text;
    color fg = color::white();
};

// 简单 ANSI 转义序列解析（支持 SGR 30-37, 40-47, 90-97, 100-107, 0, 1, 22）
inline std::vector<ansi_segment> parse_ansi(const std::string& input) {
    std::vector<ansi_segment> segments;
    color current_fg = color::white();
    std::string buffer;
    size_t i = 0;

    while (i < input.size()) {
        if (input[i] == '\x1b' && i + 1 < input.size() && input[i + 1] == '[') {
            if (!buffer.empty()) {
                segments.push_back({buffer, current_fg});
                buffer.clear();
            }
            i += 2;
            std::string params;
            while (i < input.size() && input[i] != 'm') {
                params += input[i];
                i++;
            }
            if (i < input.size()) i++;

            size_t pos = 0;
            while (pos < params.size()) {
                size_t next = params.find(';', pos);
                std::string token = (next == std::string::npos) ? params.substr(pos) : params.substr(pos, next - pos);
                int code = 0;
                try { code = std::stoi(token); } catch (...) {}
                if (code == 0) {
                    current_fg = color::white();
                } else if (code == 1) {
                    current_fg = current_fg.lighter();
                } else if (code == 22) {
                    // SGR 22 = normal intensity, keep current color as-is
                } else if (code >= 30 && code <= 37) {
                    current_fg = ansi_color(code - 30);
                } else if (code >= 40 && code <= 47) {
                    // 背景色暂忽略，只处理前景
                } else if (code >= 90 && code <= 97) {
                    current_fg = ansi_color(code - 90 + 8);
                } else if (code >= 100 && code <= 107) {
                    // 亮背景色暂忽略
                }
                if (next == std::string::npos) break;
                pos = next + 1;
            }
        } else {
            buffer += input[i];
            i++;
        }
    }
    if (!buffer.empty()) {
        segments.push_back({buffer, current_fg});
    }
    return segments;
}

// 搜索结果高亮位置
struct search_match {
    int line = 0;
    int start = 0;
    int length = 0;
};

// 控制台主题
struct console_theme {
    color bg          = color::from_hex(0x1E1E1E);
    color text        = color::from_hex(0xD4D4D4);
    color error_text  = color::from_hex(0xF14C4C);
    color warn_text   = color::from_hex(0xE5E510);
    color info_text   = color::from_hex(0xD4D4D4);
    color debug_text  = color::from_hex(0x808080);
    color fatal_text  = color::from_hex(0xFF0000);
    color line_number = color::from_hex(0x858585);
    color scrollbar   = color::from_hex(0x424242);
    color scrollbar_bg= color::from_hex(0x2D2D2D);
    color search_hl   = color::from_hex(0xFF8C00);  // 亮橙色高亮
    color search_hl_cur = color::from_hex(0x515C6D);
    color gutter_bg   = color::from_hex(0x1E1E1E);
    color border      = color::from_hex(0x3C3C3C);

    int font_size = 14;
    int line_height = 20;
    int gutter_width = 50;
    int scrollbar_width = 10;

    void sync_from_theme() {
        auto& pal = theme_manager::get().palette();
        if (bg.a == 0) bg = pal.background;
    }
};

// 控制台输出控件
class console_output : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::console_output;
    }

    static control_base* create() { return new console_output(); }

    console_output() {
        bounds_ = rect(0, 0, 600, 400);
        theme_.sync_from_theme();
    }

    control_type get_type() const override { return control_type::console_output; }

    // scene::add_control 需要 set_text
    void set_text(const std::string& text) override {
        if (!text.empty()) append(text);
    }

    bool is_focusable() const override { return true; }
    bool is_focused() const override { return has_focus_; }
    void set_focused(bool f) override { has_focus_ = f; }

    // ===== 日志操作 =====

    void append(const std::string& text, log_level level = log_level::info) {
        log_line line;
        line.text = text;
        line.level = level;
        line.timestamp = total_time_;
        line.alpha = 0.0f;
        line.slide_offset = theme_.line_height;

        lines_.push_back(std::move(line));

        // 折行行数缓存同步：宽度未变时只算新增的一行，否则下帧整体重建
        if (word_wrap_ && wrap_width_ > 0 &&
            wrap_rows_.size() + 1 == lines_.size()) {
            wrap_rows_.push_back(count_wrap_rows(lines_.back(), wrap_width_));
        } else {
            wrap_rows_.clear();
            wrap_width_ = -1;
        }

        while (static_cast<int>(lines_.size()) > max_lines_) {
            lines_.pop_front();
            if (!wrap_rows_.empty()) wrap_rows_.pop_front();
        }

        if (auto_scroll_) {
            pending_scroll_ = true;
        }

        dirty_search_ = true;
    }

    void append_line(const std::string& line, log_level level = log_level::info) {
        append(line, level);
    }

    void clear() {
        lines_.clear();
        wrap_rows_.clear();
        wrap_width_ = -1;
        scroll_offset_ = 0;
        dirty_search_ = true;
    }

    // ===== 配置 =====

    void set_max_lines(int n) { max_lines_ = std::max(1, n); }
    int get_max_lines() const { return max_lines_; }

    // 自动换行（默认开启）：单条日志的像素宽度超过可视文本宽度时折行到下一行
    // 继续显示 —— 不截断、不溢出控件边界。逻辑行数（get_line_count）不受影响，
    // 滚动/滚动条按折行后的「可视行」计数。
    void set_word_wrap(bool v) {
        if (word_wrap_ == v) return;
        word_wrap_ = v;
        wrap_rows_.clear();
        wrap_width_ = -1;
    }
    bool is_word_wrap() const { return word_wrap_; }

    void set_auto_scroll(bool v) { auto_scroll_ = v; }
    bool is_auto_scroll() const { return auto_scroll_; }

    void set_show_timestamp(bool v) { show_timestamp_ = v; }
    bool is_show_timestamp() const { return show_timestamp_; }

    void set_show_line_numbers(bool v) { show_line_numbers_ = v; }
    bool is_show_line_numbers() const { return show_line_numbers_; }

    void set_log_level_filter(log_level level) { filter_level_ = level; }
    log_level get_log_level_filter() const { return filter_level_; }

    // ===== 搜索 =====

    void search(const std::string& query) {
        search_query_ = query;
        dirty_search_ = true;
    }

    void set_search_query(const std::string& query) { search(query); }

    // ===== 主题 =====

    void set_theme(const console_theme& theme) { theme_ = theme; }
    const console_theme& get_theme() const { return theme_; }

    // ===== 动画更新 =====

    void update(float delta_time) override {
        total_time_ += delta_time;

        for (auto& line : lines_) {
            if (line.alpha < 1.0f) {
                line.alpha = (std::min)(1.0f, line.alpha + delta_time * 8.0f);
            }
            if (line.slide_offset > 0.0f) {
                line.slide_offset = (std::max)(0.0f, line.slide_offset - delta_time * 200.0f);
            }
        }

        if (scrollbar_alpha_ > 0.0f && !scrollbar_hovered_) {
            last_scroll_time_ += delta_time;
            if (last_scroll_time_ > 2.0f) {
                scrollbar_alpha_ = (std::max)(0.0f, scrollbar_alpha_ - delta_time * 2.0f);
            }
        }

        if (anim_manager_) {
            anim_manager_->update(delta_time);
        }
    }

    // ===== 渲染 =====

    void render(ui_renderer* renderer) override {
        if (!visible_) return;

        // 背景
        renderer->draw_rect(bounds_, theme_.bg);

        // 裁剪区域（简化实现：用边框模拟）
        auto* font = font_manager::instance().get_default_font(theme_.font_size);

        // 更新搜索高亮
        if (dirty_search_) {
            update_search_results();
            dirty_search_ = false;
        }

        // 可视高度（按折行后的「可视行」计）
        int content_height = bounds_.height;
        int visible_lines = content_height / theme_.line_height;

        // 行号区宽度 → 可用文本宽度（右侧预留滚动条），折行即以它为界
        const int gutter_w = show_line_numbers_ ? theme_.gutter_width : 0;
        const int avail_w = avail_text_width();

        // 折行行数缓存（与绘制共用同一套断行口径，避免两处漂移）
        ensure_wrap(avail_w);

        // 获取过滤后的行
        std::vector<int> visible_indices;
        for (int i = 0; i < static_cast<int>(lines_.size()); ++i) {
            if (lines_[i].level >= filter_level_) {
                visible_indices.push_back(i);
            }
        }

        int total_lines = static_cast<int>(visible_indices.size());
        int total_visual = 0;
        for (int idx : visible_indices) total_visual += rows_for(idx, avail_w);

        // 自动滚动到底部
        if (pending_scroll_) {
            scroll_offset_ = (std::max)(0, total_visual - visible_lines);
            pending_scroll_ = false;
        }

        scroll_offset_ = std::clamp(scroll_offset_, 0, (std::max)(0, total_visual - visible_lines));

        // 行号区域背景
        if (gutter_w > 0) {
            rect gutter_rect(bounds_.x, bounds_.y, gutter_w, bounds_.height);
            renderer->draw_rect(gutter_rect, theme_.gutter_bg);
            int gutter_right = bounds_.x + gutter_w;
            renderer->draw_line(point(gutter_right, bounds_.y), point(gutter_right, bounds_.y + bounds_.height), theme_.border, 1);
        }

        const int text_x = bounds_.x + gutter_w + 8;

        // 定位起始可视行：可能落在某条逻辑行的中间折行处（从该行第 start_row 行画起）
        int start_k = 0;
        int start_row = 0;
        int acc = 0;
        for (int k = 0; k < total_lines; ++k) {
            const int rows = rows_for(visible_indices[k], avail_w);
            if (acc + rows > scroll_offset_) {
                start_k = k;
                start_row = scroll_offset_ - acc;
                break;
            }
            acc += rows;
        }

        // 绘制日志行（每条逻辑行可能占多可视行）
        int drawn = 0;
        for (int k = start_k; k < total_lines && drawn <= visible_lines; ++k) {
            const int real_idx = visible_indices[k];
            const auto& line = lines_[real_idx];
            const int rows = rows_for(real_idx, avail_w);
            const int from = (k == start_k) ? start_row : 0;

            // 日志级别颜色
            color level_color = theme_.text;
            switch (line.level) {
                case log_level::debug:   level_color = theme_.debug_text; break;
                case log_level::info:    level_color = theme_.info_text; break;
                case log_level::warning: level_color = theme_.warn_text; break;
                case log_level::error:   level_color = theme_.error_text; break;
                case log_level::fatal:   level_color = theme_.fatal_text; break;
            }

            // ANSI 颜色渲染
            auto segments = parse_ansi(line.text);
            if (segments.empty()) {
                segments.push_back({line.text, level_color});
            }

            float alpha = line.alpha;

            for (int rr = from; rr < rows && drawn <= visible_lines; ++rr, ++drawn) {
                int y = bounds_.y + drawn * theme_.line_height + static_cast<int>(line.slide_offset);

                // 行号只画在该逻辑行的首个可视行上
                if (show_line_numbers_ && rr == 0) {
                    std::string num_str = std::to_string(real_idx + 1);
                    int num_w = text_metrics::text_width(font, num_str, theme_.font_size);
                    renderer->draw_text(num_str, point(bounds_.x + gutter_w - num_w - 8, y + 2), font, theme_.line_number);
                }

                int x_offset = text_x;
                int row_i = 0;              // 当前字符落在该逻辑行的第几个可视行
                int global_char_pos = 0;    // 行内全局字符位置（搜索高亮用）
                for (const auto& seg : segments) {
                    color c = seg.fg;
                    if (c == color::white()) c = level_color;
                    c.a = static_cast<uint8_t>(255 * alpha);

                    auto* font_seg = font_manager::instance().get_default_font(theme_.font_size);
                    for (int ci = 0; ci < static_cast<int>(seg.text.size()); ++ci) {
                        char ch = seg.text[ci];
                        std::string char_str(1, ch);
                        int char_w = text_metrics::text_width(font_seg, char_str, theme_.font_size);

                        // ② 自动换行：本行已用宽度 + 本字符宽超出可用宽度 → 折到下一行
                        //（行首字符不折，避免超宽单字符死循环；不截断、不溢出）
                        if (word_wrap_ && x_offset > text_x &&
                            x_offset + char_w > text_x + avail_w) {
                            ++row_i;
                            x_offset = text_x;
                        }

                        if (row_i == rr) {
                            // 检查该全局位置是否在搜索匹配范围内
                            bool is_matched = false;
                            for (const auto& m : search_results_) {
                                if (m.line == real_idx && global_char_pos >= m.start && global_char_pos < m.start + m.length) {
                                    is_matched = true;
                                    break;
                                }
                            }

                            if (is_matched) {
                                rect hl_rect(x_offset, y, char_w, theme_.line_height);
                                renderer->draw_rect(hl_rect, theme_.search_hl);
                            }

                            renderer->draw_text(char_str, point(x_offset, y + 2), font_seg, c);
                        }
                        x_offset += char_w;
                        global_char_pos++;
                    }
                }
            }
        }

        // 滚动条（按可视行总量）
        if (total_visual > visible_lines) {
            draw_scrollbar(renderer, total_visual, visible_lines);
        }
    }

    // ===== 事件处理 =====

    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        auto* m = e.mouse();
        if (m && bounds_.contains(m->x, m->y)) {
            if (e.type == ui_event_type::mouse_wheel) {
                int content_height = bounds_.height;
                int visible_lines = content_height / theme_.line_height;
                const int avail_w = avail_text_width();
                ensure_wrap(avail_w);                  // 滚动按折行后的可视行计
                int total_filtered = 0;
                for (size_t i = 0; i < lines_.size(); ++i) {
                    if (lines_[i].level >= filter_level_) {
                        total_filtered += rows_for(static_cast<int>(i), avail_w);
                    }
                }
                scroll_offset_ = std::clamp(scroll_offset_ - m->wheel_y * 3, 0,
                    (std::max)(0, total_filtered - visible_lines));
                last_scroll_time_ = 0.0f;
                scrollbar_alpha_ = 1.0f;
                return true;
            }

            if (e.type == ui_event_type::mouse_button_down) {
                has_focus_ = true;
                last_scroll_time_ = 0.0f;
                scrollbar_alpha_ = 1.0f;
                return true;
            }

            if (e.type == ui_event_type::mouse_motion) {
                scrollbar_hovered_ = is_scrollbar_hovered(m->x, m->y);
                if (scrollbar_hovered_) {
                    scrollbar_alpha_ = 1.0f;
                    last_scroll_time_ = 0.0f;
                }
                return false;
            }
        }

        return false;
    }

    // ===== 获取内容 =====

    size_t get_line_count() const { return lines_.size(); }
    const std::deque<log_line>& get_lines() const { return lines_; }

private:
    void update_search_results() {
        search_results_.clear();
        if (search_query_.empty()) return;

        for (int i = 0; i < static_cast<int>(lines_.size()); ++i) {
            const std::string& text = lines_[i].text;
            size_t pos = 0;
            while ((pos = text.find(search_query_, pos)) != std::string::npos) {
                search_results_.push_back({i, static_cast<int>(pos), static_cast<int>(search_query_.size())});
                pos += search_query_.size();
            }
        }
    }

    // ===== 自动换行（②：文本行宽超过容器宽度即折行，不截断不溢出）=====

    // 可用文本宽度：控件宽 − 行号栏 − 左右内边距 − 右侧滚动条预留
    int avail_text_width() const {
        const int gutter_w = show_line_numbers_ ? theme_.gutter_width : 0;
        const int w = bounds_.width - gutter_w - 8 - 8 - theme_.scrollbar_width;
        return (std::max)(1, w);
    }

    // 某条逻辑行占用的可视行数（关闭换行、或缓存宽度不匹配时恒为 1）
    int rows_for(int real_idx, int avail_w) const {
        if (!word_wrap_ || avail_w != wrap_width_) return 1;
        if (real_idx >= 0 && real_idx < static_cast<int>(wrap_rows_.size())) {
            return wrap_rows_[real_idx];
        }
        return 1;
    }

    // 折行行数缓存：宽度或行数变化时整体重算（append 只算新增的一行）
    void ensure_wrap(int avail_w) {
        if (!word_wrap_) {
            wrap_rows_.clear();
            wrap_width_ = -1;
            return;
        }
        if (wrap_width_ == avail_w && wrap_rows_.size() == lines_.size()) return;
        wrap_width_ = avail_w;
        wrap_rows_.assign(lines_.size(), 1);
        for (size_t i = 0; i < lines_.size(); ++i) {
            wrap_rows_[i] = count_wrap_rows(lines_[i], avail_w);
        }
    }

    // 单条日志的可视行数：按像素宽度累加，断行条件与 render 的绘制循环逐字一致
    int count_wrap_rows(const log_line& ln, int avail_w) const {
        if (!word_wrap_ || avail_w <= 1) return 1;
        auto* f = font_manager::instance().get_default_font(theme_.font_size);
        auto segments = parse_ansi(ln.text);
        if (segments.empty()) segments.push_back({ln.text, theme_.text});
        int row = 0;
        int x = 0;
        for (const auto& seg : segments) {
            for (size_t ci = 0; ci < seg.text.size(); ++ci) {
                std::string cs(1, seg.text[ci]);
                const int w = text_metrics::text_width(f, cs, theme_.font_size);
                if (x > 0 && x + w > avail_w) {   // 行首字符不折（与绘制一致）
                    ++row;
                    x = 0;
                }
                x += w;
            }
        }
        return row + 1;
    }

    void draw_scrollbar(ui_renderer* renderer, int total_lines, int visible_lines) {
        if (scrollbar_alpha_ <= 0.01f) return;

        int sb_w = theme_.scrollbar_width;
        int sb_x = bounds_.x + bounds_.width - sb_w;
        int sb_h = bounds_.height;

        // 滚动条背景
        rect bg_rect(sb_x, bounds_.y, sb_w, sb_h);
        color bg = theme_.scrollbar_bg;
        bg.a = static_cast<uint8_t>(bg.a * scrollbar_alpha_);
        renderer->draw_rect(bg_rect, bg);

        // 滚动条滑块
        float ratio = static_cast<float>(visible_lines) / static_cast<float>(total_lines);
        int thumb_h = (std::max)(20, static_cast<int>(sb_h * ratio));
        float scroll_ratio = static_cast<float>(scroll_offset_) / (float)(std::max)(1, total_lines - visible_lines);
        int thumb_y = bounds_.y + static_cast<int>((sb_h - thumb_h) * scroll_ratio);

        rect thumb_rect(sb_x + 1, thumb_y, sb_w - 2, thumb_h);
        color thumb = theme_.scrollbar;
        thumb.a = static_cast<uint8_t>(thumb.a * scrollbar_alpha_);
        renderer->draw_rect(thumb_rect, thumb);
    }

    bool is_scrollbar_hovered(int mx, int my) const {
        int sb_x = bounds_.x + bounds_.width - theme_.scrollbar_width;
        return mx >= sb_x && mx < bounds_.x + bounds_.width && my >= bounds_.y && my < bounds_.y + bounds_.height;
    }

    // 日志缓冲（环形）
    std::deque<log_line> lines_;
    int max_lines_ = 10000;
    int scroll_offset_ = 0;
    bool auto_scroll_ = true;
    bool pending_scroll_ = false;
    bool show_timestamp_ = false;
    bool show_line_numbers_ = true;
    log_level filter_level_ = log_level::debug;

    // 自动换行（②）：默认开启；wrap_rows_[i] = 第 i 条逻辑行占用的可视行数，
    // 按 wrap_width_ 键控（宽度变化即整体重算），与绘制共用同一断行口径
    bool word_wrap_ = true;
    std::deque<int> wrap_rows_;
    int wrap_width_ = -1;

    // 搜索
    std::string search_query_;
    std::vector<search_match> search_results_;
    bool dirty_search_ = true;

    // 主题
    console_theme theme_;

    // 动画
    float total_time_ = 0.0f;

    // 滚动条
    float scrollbar_alpha_ = 0.0f;
    float last_scroll_time_ = 0.0f;
    bool scrollbar_hovered_ = false;

    bool has_focus_ = false;
};

} // namespace control
} // namespace ui

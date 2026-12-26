#pragma once

/**
 * @file widgets.h
 * @brief 终端 UI 控件集（对齐 Window UI 的常用控件）
 *
 * 提供与 Window UI 对齐的常用控件，均继承 terminal_widget（control/widget.h，
 * Mixin 组合 + CRTP 架构），属性 API 命名与 Window 对齐，支持主题取色与帧动画：
 *   - label        文本标签（可多行）
 *   - button       按钮（按下动画 + 回调）
 *   - checkbox     复选框（勾选动画 + 回调）
 *   - progress_bar 进度条（数值平滑过渡动画）
 *   - slider       滑块（数值平滑过渡动画 + 左右调节）
 *   - dropdown     下拉选择（展开动画）
 *   - status_bar   状态栏文本
 *   - text_input   单行文本输入（光标 / 编辑键）
 *   - list_view    列表视图（包装现有 list_view）
 *   - tree_view    树形视图（包装现有 tree_view_terminal）
 *
 * 颜色统一从 terminal_theme_manager 解析，支持运行时切换主题。
 */

#include "widget.h"
#include "list_view.h"
#include "tree_view_terminal.h"
#include "../terminal_ui.h"
#include <string>
#include <vector>
#include <functional>
#include <algorithm>
#include <cmath>

namespace ui {
namespace terminal {

/// @brief 终端按键码（与 terminal_ui_manager / 现有控件保持一致）
namespace key {
    inline constexpr int up        = 0x0100;
    inline constexpr int down      = 0x0101;
    inline constexpr int left      = 0x0102;
    inline constexpr int right     = 0x0103;
    inline constexpr int delete_   = 0x0104;
    inline constexpr int home      = 0x0105;
    inline constexpr int end_      = 0x0106;
    inline constexpr int page_up   = 0x0107;
    inline constexpr int page_down = 0x0108;
    inline constexpr int enter     = '\r';
    inline constexpr int esc       = '\x1b';
    inline constexpr int backspace = '\b';
    inline constexpr int tab       = '\t';
    inline constexpr int space     = ' ';
}

// =============================================================================
// terminal_label — 文本标签（可多行 / 对齐）
// =============================================================================

class terminal_label : public terminal_widget {
public:
    terminal_label() = default;
    explicit terminal_label(const rect& r) { set_bounds(r); }

    void set_h_align(horizontal_align a) { h_align_ = a; }
    void set_multiline(bool m) { multiline_ = m; }
    void set_flags(cell_flags f) { flags_ = f; }

    bool is_text_truncated() const override {
        const rect& b = get_bounds();
        if (b.is_empty() || multiline_) return false;
        return ui::widget::is_text_truncated(
            get_text(), b.width, get_text_policy(),
            [](const std::string& s) { return text_utils::string_width(s); });
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        terminal_color fg = get_text_color().mode() != color_mode::default_mode ? get_text_color() : pal.fg;
        terminal_color bg = get_background_color().mode() != color_mode::default_mode ? get_background_color() : pal.bg;

        // 背景填充
        if (!bg.is_transparent()) {
            for (int y = b.y; y < b.y + b.height; ++y)
                for (int x = b.x; x < b.x + b.width; ++x)
                    cvs.set_cell(x, y, cell{U' ', fg, bg});
        }

        if (multiline_)
            primitives::draw_multiline_text(cvs, b, get_text(), fg, bg, flags_);
        else
            primitives::draw_aligned_text(cvs, b, get_text(), h_align_,
                                          vertical_align::center, fg, bg, flags_,
                                          get_text_policy());
    }

private:
    horizontal_align h_align_ = horizontal_align::left;
    bool multiline_ = false;
    cell_flags flags_ = cell_flags::none;
};

// =============================================================================
// terminal_button — 按钮
// =============================================================================

class terminal_button : public terminal_widget {
public:
    terminal_button() = default;
    explicit terminal_button(const rect& r) { set_bounds(r); }

    void set_on_click(std::function<void()> cb) { on_click_ = std::move(cb); }
    void set_pressed(bool p) { pressed_ = p; }
    bool is_pressed() const { return pressed_; }

    bool is_text_truncated() const override {
        const rect& b = get_bounds();
        if (b.is_empty()) return false;
        return ui::widget::is_text_truncated(
            get_text(), b.width, get_text_policy(),
            [](const std::string& s) { return text_utils::string_width(s); });
    }

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        press_tween_.update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        terminal_color fg = get_text_color().mode() != color_mode::default_mode ? get_text_color() : pal.fg;
        terminal_color bg = get_background_color().mode() != color_mode::default_mode ? get_background_color() : pal.accent;
        if (is_hovered() && is_enabled()) {
            bg = pal.accent;
        }
        if (!is_enabled()) {
            fg = pal.dim;
            bg = pal.input_bg;
        }

        // 按下动画：文字下移一格（pressed_offset 由补间驱动）
        int offset = (is_pressed() || press_tween_.value() > 0.5f) ? 1 : 0;
        rect draw_b = b;
        if (offset > 0) draw_b.y += 1;

        primitives::draw_button(cvs, draw_b, get_text(), fg, bg,
                                pressed_ || offset > 0, get_text_policy());
    }

    bool is_focusable() const override { return true; }

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        if (key_code == key::enter || key_code == key::space) {
            trigger();
            return true;
        }
        return false;
    }

    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible() || !bounds.contains(m.x, m.y)) {
            set_hovered(false);
            return false;
        }
        if (m.type == terminal_mouse_event::kind::move) {
            set_hovered(true);
            return true;
        }
        if (m.type == terminal_mouse_event::kind::press ||
            m.type == terminal_mouse_event::kind::double_click) {
            if (m.button == 1) { trigger(); return true; }
        }
        return false;
    }

    /// @brief 编程方式触发点击
    void trigger() {
        if (!is_enabled()) return;
        press_tween_.start(0.0f, 1.0f, 90.0f, easing::ease_in_out);
        if (on_click_) on_click_();
    }

private:
    std::function<void()> on_click_;
    bool pressed_ = false;
    tween press_tween_;
};

// =============================================================================
// terminal_checkbox — 复选框
// =============================================================================

class terminal_checkbox : public terminal_widget {
public:
    terminal_checkbox() = default;
    explicit terminal_checkbox(const rect& r) { set_bounds(r); }

    void set_checked(bool c) { checked_ = c; check_tween_.start(checked_ ? 0.0f : 1.0f,
                                                                 checked_ ? 1.0f : 0.0f, 150.0f); }
    bool is_checked() const { return checked_; }
    void toggle() { set_checked(!checked_); if (on_change_) on_change_(checked_); }
    void set_on_change(std::function<void(bool)> cb) { on_change_ = std::move(cb); }

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        check_tween_.update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        terminal_color fg = pal.fg;
        terminal_color bg = is_hovered() && is_enabled() ? pal.input_bg : pal.bg;
        if (!is_enabled()) fg = pal.dim;

        // 勾选动画：check_tween_ 0->1，>0.5 视为勾选完成
        bool draw_checked = checked_ || check_tween_.value() > 0.5f;
        char32_t box = draw_checked ? U'☑' : U'☐';
        int x = b.x;
        int y = b.y + b.height / 2;
        const bool accent = is_focused() || is_hovered();
        cvs.set_cell(x, y, cell{box, accent ? pal.accent : fg, bg});

        std::string label = " " + get_text();
        int max_w = b.width - 2;
        cvs.draw_text_ellipsis(x + 2, y, max_w, label, get_text_policy(),
                               accent ? pal.accent : fg, bg);
    }

    bool is_focusable() const override { return true; }

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        if (key_code == key::enter || key_code == key::space) {
            toggle();
            return true;
        }
        return false;
    }

    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible() || !bounds.contains(m.x, m.y)) {
            set_hovered(false);
            return false;
        }
        if (m.type == terminal_mouse_event::kind::move) {
            set_hovered(true);
            return true;
        }
        if ((m.type == terminal_mouse_event::kind::press ||
             m.type == terminal_mouse_event::kind::double_click) && m.button == 1) {
            toggle();
            return true;
        }
        return false;
    }

private:
    bool checked_ = false;
    std::function<void(bool)> on_change_;
    tween check_tween_;
};

// =============================================================================
// terminal_progress_bar — 进度条（数值平滑过渡动画）
// =============================================================================

class terminal_progress_bar : public terminal_widget {
public:
    terminal_progress_bar() = default;
    explicit terminal_progress_bar(const rect& r) { set_bounds(r); }

    void set_progress(float p) {
        p = std::clamp(p, 0.0f, 1.0f);
        if (!value_tween_.running) {
            value_tween_.start(display_progress_, p, 200.0f, easing::ease_out);
        } else {
            // 追赶目标
            value_tween_.to = p;
            value_tween_.elapsed_ms = 0.0f;
        }
        target_progress_ = p;
    }
    float progress() const { return target_progress_; }
    void set_show_percent(bool s) { show_percent_ = s; }

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        value_tween_.update(delta_ms);
        if (!value_tween_.running) display_progress_ = target_progress_;
        else display_progress_ = value_tween_.value();
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        primitives::draw_progress_bar(cvs, b, display_progress_,
                                      pal.accent, pal.dim, pal.fg, show_percent_);
    }

private:
    float target_progress_ = 0.0f;
    float display_progress_ = 0.0f;
    bool show_percent_ = true;
    tween value_tween_;
};

// =============================================================================
// terminal_slider — 滑块
// =============================================================================

class terminal_slider : public terminal_widget {
public:
    terminal_slider() = default;
    explicit terminal_slider(const rect& r) { set_bounds(r); }

    void set_range(float min, float max, float step = 1.0f) {
        min_ = min; max_ = max; step_ = (std::max)(0.001f, step);
    }
    void set_value(float v) {
        value_ = std::clamp(v, min_, max_);
        if (!value_tween_.running)
            value_tween_.start(display_value_, value_, 150.0f);
        else
            value_tween_.to = value_;
        if (on_change_) on_change_(value_);
    }
    float value() const { return value_; }
    void set_on_change(std::function<void(float)> cb) { on_change_ = std::move(cb); }

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        value_tween_.update(delta_ms);
        display_value_ = value_tween_.running ? value_tween_.value() : value_;
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        int track_w = b.width;
        if (track_w < 2) return;
        int track_y = b.y + b.height / 2;

        // 轨道
        for (int x = b.x; x < b.x + track_w; ++x)
            cvs.set_cell(x, track_y, cell{U'─', pal.dim, pal.bg});

        float t = (max_ > min_) ? (display_value_ - min_) / (max_ - min_) : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        int thumb_x = b.x + static_cast<int>(t * (track_w - 1));

        // 已填充部分
        for (int x = b.x; x < thumb_x; ++x)
            cvs.set_cell(x, track_y, cell{U'━', pal.accent, pal.bg});

        // 滑块
        cvs.set_cell(thumb_x, track_y,
                     cell{(is_focused() || is_hovered()) ? U'█' : U'●', pal.accent, pal.bg});

        // 数值文本
        std::string text = std::to_string(static_cast<int>(display_value_));
        cvs.draw_text_bounded(b.x, track_y - 1, b.width, text, pal.dim, pal.bg);
    }

    bool is_focusable() const override { return true; }

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        float delta = step_;
        if (key_code == key::left)  { set_value(value_ - delta); return true; }
        if (key_code == key::right) { set_value(value_ + delta); return true; }
        if (key_code == key::home)  { set_value(min_); return true; }
        if (key_code == key::end_)  { set_value(max_); return true; }
        if (key_code == terminal_ui_manager::kMouseWheelUpKey) {
            set_value(value_ + step_);
            return true;
        }
        if (key_code == terminal_ui_manager::kMouseWheelDownKey) {
            set_value(value_ - step_);
            return true;
        }
        return false;
    }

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
            set_value(value_ + ((m.wheel_delta >= 0) ? step_ : -step_));
            return true;
        }
        if ((m.type == terminal_mouse_event::kind::press ||
             m.type == terminal_mouse_event::kind::double_click) && m.button == 1 &&
            bounds.width > 0) {
            const float t = std::clamp(static_cast<float>(m.x - bounds.x) /
                                           static_cast<float>(bounds.width),
                                       0.0f, 1.0f);
            const float raw = min_ + t * (max_ - min_);
            const float snapped = min_ + std::round((raw - min_) / step_) * step_;
            set_value(snapped);
            return true;
        }
        return false;
    }

private:
    float min_ = 0.0f, max_ = 100.0f, step_ = 1.0f;
    float value_ = 0.0f, display_value_ = 0.0f;
    std::function<void(float)> on_change_;
    tween value_tween_;
};

// =============================================================================
// terminal_dropdown — 下拉选择
// =============================================================================

class terminal_dropdown : public terminal_widget {
public:
    terminal_dropdown() = default;
    explicit terminal_dropdown(const rect& r) { set_bounds(r); }

    void set_options(const std::vector<std::string>& opts) { options_ = opts; }
    const std::vector<std::string>& options() const { return options_; }

    void set_selected_index(int idx) {
        if (!options_.empty()) {
            idx = std::clamp(idx, 0, static_cast<int>(options_.size()) - 1);
        }
        selected_ = idx;
        if (on_change_) on_change_(selected_);
    }
    int selected_index() const { return selected_; }
    std::string selected_text() const {
        if (selected_ >= 0 && selected_ < static_cast<int>(options_.size()))
            return options_[selected_];
        return "";
    }
    void set_open(bool o) { open_ = o; open_tween_.start(open_ ? 0.0f : 1.0f,
                                                         open_ ? 1.0f : 0.0f, 120.0f); }
    bool is_open() const { return open_; }
    void set_on_change(std::function<void(int)> cb) { on_change_ = std::move(cb); }

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        open_tween_.update(delta_ms);
        if (open_ && !options_.empty()) {
            highlight_ = std::clamp(highlight_, 0, static_cast<int>(options_.size()) - 1);
        }
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        // 主体：当前选项 + 下拉箭头
        terminal_color fg = pal.fg, bg = is_hovered() && is_enabled() ? pal.accent : pal.input_bg;
        if (is_hovered() && is_enabled()) fg = pal.bg;
        if (!is_enabled()) { fg = pal.dim; }
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', fg, bg});

        std::string display = selected_text();
        if (display.empty()) display = get_text();
        cvs.draw_text_ellipsis(b.x, b.y, b.width - 2, display, get_text_policy(), fg, bg);
        cvs.draw_text(b.x + b.width - 2, b.y, open_ ? U"▲" : U"▼", pal.dim, bg);

        // 展开选项列表（动画滑动）
        if (open_ && !options_.empty()) {
            int list_h = static_cast<int>(options_.size());
            int draw_h = static_cast<int>(open_tween_.value() * list_h) + 1;
            draw_h = std::clamp(draw_h, 1, list_h);
            int start_y = b.y + b.height;
            int max_w = (std::max)(b.width, 20);
            for (int i = 0; i < draw_h && start_y + i < 120; ++i) {
                int opt_y = start_y + i;
                bool sel = (i == highlight_);
                terminal_color of = sel ? pal.bg : pal.fg;
                terminal_color ob = sel ? pal.accent : pal.bg;
                std::string text = options_[i];
                int max_width = (std::max)(b.width, 1);
                for (int x = b.x; x < b.x + max_w; ++x)
                    cvs.set_cell(x, opt_y, cell{U' ', of, ob});
                cvs.draw_text_ellipsis(b.x, opt_y, max_w, text, get_text_policy(), of, ob);
            }
        }
    }

    bool is_focusable() const override { return true; }

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        if (!open_) {
            if (key_code == key::enter || key_code == key::space) {
                highlight_ = (std::max)(0, selected_);
                set_open(true);
                return true;
            }
            if (key_code == key::down) { set_selected_index(selected_ + 1); return true; }
            if (key_code == key::up)   { set_selected_index(selected_ - 1); return true; }
            return false;
        }
        // 展开状态
        if (key_code == key::up)   { highlight_ = (std::max)(0, highlight_ - 1); return true; }
        if (key_code == key::down) { highlight_ = (std::min)(static_cast<int>(options_.size()) - 1, highlight_ + 1); return true; }
        if (key_code == key::enter || key_code == key::space) {
            set_selected_index(highlight_);
            set_open(false);
            return true;
        }
        if (key_code == key::esc) { set_open(false); return true; }
        return false;
    }

    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible()) {
            set_hovered(false);
            return false;
        }
        if (m.type == terminal_mouse_event::kind::move) {
            set_hovered(bounds.contains(m.x, m.y));
            return is_hovered();
        }
        if (m.type != terminal_mouse_event::kind::press || m.button != 1) return false;
        const int list_y = bounds.y + bounds.height;
        // 展开态点击选项行（列表宽取 max(bounds.width, 20)，与 render 一致）
        const int list_w = (std::max)(bounds.width, 20);
        if (open_ && m.y >= list_y && m.y < list_y + static_cast<int>(options_.size()) &&
            m.x >= bounds.x && m.x < bounds.x + list_w) {
            set_selected_index(m.y - list_y);
            set_open(false);
            return true;
        }
        if (!bounds.contains(m.x, m.y)) return false;
        set_open(!open_);
        return true;
    }

private:
    std::vector<std::string> options_;
    int selected_ = 0;
    int highlight_ = 0;
    bool open_ = false;
    std::function<void(int)> on_change_;
    tween open_tween_;
};

// =============================================================================
// terminal_status_bar — 状态栏文本
// =============================================================================

class terminal_status_bar : public terminal_widget {
public:
    terminal_status_bar() = default;
    explicit terminal_status_bar(const rect& r) { set_bounds(r); }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        terminal_color fg = get_text_color().mode() != color_mode::default_mode ? get_text_color() : pal.fg;
        terminal_color bg = get_background_color().mode() != color_mode::default_mode ? get_background_color() : pal.dim;

        for (int x = b.x; x < b.x + b.width; ++x)
            cvs.set_cell(x, b.y, cell{U' ', fg, bg});

        cvs.draw_text_ellipsis(b.x + 1, b.y, b.width - 2, get_text(),
                               get_text_policy(), fg, bg);
    }
};

// =============================================================================
// terminal_text_input — 单行文本输入（可编辑）
// =============================================================================

class terminal_text_input : public terminal_widget {
public:
    terminal_text_input() = default;
    explicit terminal_text_input(const rect& r) { set_bounds(r); }

    void set_placeholder(const std::string& p) { placeholder_ = p; }
    const std::string& placeholder() const { return placeholder_; }

    void set_value(const std::string& v) {
        value_ = v;
        cursor_ = value_.size();
        if (on_change_) on_change_(value_);
    }
    const std::string& value() const { return value_; }
    const std::string& get_text() const override { return value_; }
    void set_text(const std::string& v) override { set_value(v); }

    void set_password_mode(bool p) { password_ = p; }
    void set_on_change(std::function<void(const std::string&)> cb) { on_change_ = std::move(cb); }
    void set_on_submit(std::function<void(const std::string&)> cb) { on_submit_ = std::move(cb); }

    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        if (is_focused()) {
            blink_ms_ += delta_ms;
            if (blink_ms_ >= 500) { blink_ms_ = 0; blink_on_ = !blink_on_; }
        } else {
            blink_on_ = true;
        }
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const auto& pal = palette();
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        terminal_color fg = pal.fg, bg = pal.input_bg;
        if (is_hovered() && is_enabled()) fg = pal.accent;
        if (!is_enabled()) fg = pal.dim;

        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', fg, bg});
        if (is_hovered() && is_enabled()) {
            cvs.draw_border(b, border_style::single, pal.accent, bg);
        }

        // 光标同步
        if (cursor_ > value_.size()) cursor_ = value_.size();

        std::string display = value_;
        if (password_) display = std::string(display.size(), '*');
        if (display.empty() && placeholder_.empty() == false)
            display = placeholder_;

        int content_w = b.width - 2;
        // 滚动偏移
        int cursor_w = static_cast<int>(display.size());
        if (cursor_ > scroll_ + content_w) scroll_ = static_cast<int>(cursor_) - content_w;
        if (cursor_ < scroll_) scroll_ = static_cast<int>(cursor_);

        std::string visible = display.substr(scroll_, (std::max)(0, content_w));
        cvs.draw_text_bounded(b.x + 1, b.y, content_w, visible, fg, bg);

        if (is_focused() && blink_on_ && cursor_ >= scroll_ && cursor_ < scroll_ + content_w) {
            int cx = b.x + 1 + (cursor_ - scroll_);
            char32_t ch = (cursor_ < display.size()) ? U'_' : U'▏';
            cvs.set_cell(cx, b.y, cell{ch, pal.accent, bg});
        }
    }

    bool is_focusable() const override { return true; }

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;

        if (key_code == key::left)  { if (cursor_ > 0) --cursor_; return true; }
        if (key_code == key::right) { if (cursor_ < value_.size()) ++cursor_; return true; }
        if (key_code == key::home)  { cursor_ = 0; return true; }
        if (key_code == key::end_)  { cursor_ = value_.size(); return true; }
        if (key_code == key::backspace) {
            if (cursor_ > 0) { value_.erase(cursor_ - 1, 1); --cursor_; notify_change(); }
            return true;
        }
        if (key_code == key::delete_) {
            if (cursor_ < value_.size()) { value_.erase(cursor_, 1); notify_change(); }
            return true;
        }
        if (key_code == key::enter) {
            if (on_submit_) on_submit_(value_);
            return true;
        }
        // 可打印字符（ASCII 与 Unicode）；Ctrl 组合键码（0x0200-0x021F）与
        // 鼠标语义码（0x0300-0x03FF）都不是字符，先排除再判断，
        // 否则 Ctrl+A 或鼠标折键会被当字符插进文本
        const bool is_non_text = terminal_ui_manager::is_non_text_key(key_code);
        if (!is_non_text
            && ((key_code >= 32 && key_code < 127)
                || (key_code >= 0x100 && key_code < 0x110000))) {
            value_.insert(cursor_, 1, static_cast<char32_t>(key_code));
            ++cursor_;
            notify_change();
            return true;
        }
        return false;
    }

    /// @brief 点击定位光标（bounds 为绝对坐标）；move 驱动悬浮态
    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible() || !bounds.contains(m.x, m.y)) {
            set_hovered(false);
            return false;
        }
        if (m.type == terminal_mouse_event::kind::move) {
            set_hovered(true);
            return true;
        }
        if ((m.type != terminal_mouse_event::kind::press &&
             m.type != terminal_mouse_event::kind::double_click) || m.button != 1) {
            return false;
        }
        const int rel_x = m.x - (bounds.x + 1) + scroll_;
        size_t pos = 0;
        size_t i = 0;
        int w = 0;
        while (i < value_.size()) {
            const char32_t cp = text_utils::decode_utf8(value_, i);
            const int cw = text_utils::char_width(cp);
            if (w + cw > rel_x) break;
            w += cw;
            pos = i;
        }
        cursor_ = pos;
        return true;
    }

private:
    std::string value_;
    std::string placeholder_;
    size_t cursor_ = 0;
    int scroll_ = 0;
    bool password_ = false;
    bool blink_on_ = true;
    int blink_ms_ = 0;
    std::function<void(const std::string&)> on_change_;
    std::function<void(const std::string&)> on_submit_;

    void notify_change() { if (on_change_) on_change_(value_); }
};

// =============================================================================
// terminal_list_view — 列表视图（包装现有 list_view）
// =============================================================================

class terminal_list_view : public terminal_widget {
public:
    terminal_list_view() = default;
    explicit terminal_list_view(const rect& r) { set_bounds(r); }

    list_view& inner() { return inner_; }
    const list_view& inner() const { return inner_; }

    void add_item(const list_view_item& item) { inner_.add_item(item); }
    void add_items(const std::vector<list_view_item>& items) { inner_.add_items(items); }
    void clear_items() { inner_.clear_items(); }
    int selected_id() const { return inner_.get_selected_id(); }

    void update(int delta_ms) override { terminal_widget::update(delta_ms); }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        inner_.get_config().text_policy = get_text_policy();
        inner_.render(cvs, get_bounds());
    }

    bool is_focusable() const override { return true; }

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        return inner_.handle_key(key_code);
    }

    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (!is_enabled() || !is_visible()) {
            set_hovered(false);
            inner_.set_hovered(false);
            return false;
        }
        const rect b = get_bounds();
        const bool inside = b.contains(m.x, m.y);
        set_hovered(inside && m.type == terminal_mouse_event::kind::move);
        (void)bounds;
        return inner_.handle_mouse(m, b);
    }

private:
    list_view inner_;
};

// =============================================================================
// terminal_tree_view — 树形视图（包装现有 tree_view_terminal）
// =============================================================================

class terminal_tree_view : public terminal_widget {
public:
    terminal_tree_view() = default;
    explicit terminal_tree_view(const rect& r) { set_bounds(r); }

    tree_view_terminal& inner() { return inner_; }
    const tree_view_terminal& inner() const { return inner_; }

    void add_node(const tree_view_node& node) { inner_.add_node(node); }
    void add_nodes(const std::vector<tree_view_node>& nodes) { inner_.add_nodes(nodes); }
    void clear_nodes() { inner_.clear_nodes(); }

    void update(int delta_ms) override { terminal_widget::update(delta_ms); }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        inner_.get_config().text_policy = get_text_policy();
        inner_.render(cvs, get_bounds());
    }

    bool is_focusable() const override { return true; }

    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        return inner_.handle_key(key_code);
    }

private:
    tree_view_terminal inner_;
};

} // namespace terminal
} // namespace ui
#pragma once

/**
 * @file spinner.h
 * @brief 加载指示器（Spinner）控件
 *
 * 提供帧动画效果，支持旋转线条、点阵等多种模式。
 * 支持自定义颜色、大小、速度，以及 start/stop 控制。
 *
 * 注意：Windows RPC 头文件（rpcndr.h）定义了宏 `small`，
 * 本文件使用 push_macro/pop_macro 保护所有枚举值免受宏污染。
 */

// 保护 small 枚举值免受 Windows RPC 宏污染
#pragma push_macro("small")
#undef small

#include "../terminal_ui.h"
#include "../text_utils.h"
#include <string>
#include <vector>
#include <functional>
#include <chrono>
#include <thread>

namespace ui {
namespace terminal {

/**
 * @brief 动画帧模式
 */
enum class spinner_style {
    dots,       ///< 点阵旋转 ⣾⣽⣻⢿⡿⣟⣯⣷
    line,       ///< 线条旋转 ◴◷◶◵
    braille,    ///< 盲文点阵 ⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏
    arc,        ///< 圆弧 ◜◝◞◟
    simple      ///< 简单线条旋转
};

/**
 * @brief Spinner 大小枚举
 */
enum class spinner_size {
    small,
    medium,
    large
};

/**
 * @brief Spinner 配置
 */
struct spinner_config {
    spinner_style style = spinner_style::braille;
    spinner_size size = spinner_size::medium;
    int frame_interval_ms = 80;             ///< 帧间隔（毫秒）
    terminal_color color = colors::opencode::accent;
    std::string text;                       ///< 伴随文本
    bool show_text = true;
};

/**
 * @brief 加载指示器控件
 *
 * 非阻塞动画指示器，支持帧动画渲染。
 * 通过 next_frame() 推进动画，或使用 animate() 阻塞运行。
 */
class spinner {
public:
    spinner() {
        build_frames();
    }

    explicit spinner(const spinner_config& config)
        : config_(config) {
        build_frames();
    }

    spinner(const spinner&) = default;
    spinner& operator=(const spinner&) = default;
    spinner(spinner&&) = default;
    spinner& operator=(spinner&&) = default;

    // ---- 配置 ----

    void set_style(spinner_style style) {
        config_.style = style;
        build_frames();
    }

    spinner_style get_style() const { return config_.style; }

    void set_size(spinner_size size) {
        config_.size = size;
        build_frames();
    }

    spinner_size get_size() const { return config_.size; }

    void set_color(const terminal_color& color) { config_.color = color; }
    terminal_color get_color() const { return config_.color; }

    void set_speed(int interval_ms) {
        config_.frame_interval_ms = std::max(16, interval_ms);
    }

    int get_speed() const { return config_.frame_interval_ms; }

    void set_text(const std::string& text) { config_.text = text; }
    std::string get_text() const { return config_.text; }

    void set_show_text(bool show) { config_.show_text = show; }
    bool get_show_text() const { return config_.show_text; }

    // ---- 控制 ----

    void start() { running_ = true; }
    void stop() { running_ = false; }
    bool is_running() const { return running_; }

    /// 重置到第一帧
    void reset() { frame_index_ = 0; }

    /// 推进到下一帧
    void next_frame() {
        if (!frames_.empty())
            frame_index_ = (frame_index_ + 1) % frames_.size();
    }

    /// 获取当前帧字符串
    std::string current_frame() const {
        if (frames_.empty()) return "";
        return frames_[frame_index_ % frames_.size()];
    }

    /// 获取当前帧索引
    int current_frame_index() const { return frame_index_; }

    /// 获取总帧数
    int frame_count() const { return static_cast<int>(frames_.size()); }

    // ---- 渲染 ----

    /**
     * @brief 在画布上渲染当前帧
     * @param cvs 画布
     * @param x 位置 x
     * @param y 位置 y
     */
    void render(canvas& cvs, int x, int y) const {
        std::string frame = current_frame();
        if (!frame.empty()) {
            cvs.draw_text(x, y, frame, config_.color);
        }
        if (config_.show_text && !config_.text.empty()) {
            int frame_width = text_utils::string_width(frame);
            cvs.draw_text(x + frame_width + 1, y, config_.text, config_.color);
        }
    }

    /**
     * @brief 在指定区域内居中渲染
     */
    void render_centered(canvas& cvs, const rect& area) const {
        if (area.is_empty()) return;

        std::string frame = current_frame();
        std::string display_text = frame;
        if (config_.show_text && !config_.text.empty()) {
            display_text += " " + config_.text;
        }

        int txt_w = text_utils::string_width(display_text);
        int x = area.x + (area.width - txt_w) / 2;
        int y = area.y + area.height / 2;

        cvs.draw_text(x, y, display_text, config_.color);
    }

    /**
     * @brief 单步动画：推进一帧并渲染
     */
    void step(canvas& cvs, int x, int y) {
        next_frame();
        render(cvs, x, y);
    }

    /**
     * @brief 运行动画循环（阻塞），直到 stop() 被调用或条件满足
     * @param screen_x 屏幕 x 偏移
     * @param screen_y 屏幕 y 偏移
     * @param stop_condition 停止条件回调，返回 true 时停止
     */
    void animate(int screen_x, int screen_y,
                 std::function<bool()> stop_condition = nullptr) {
        auto& ui = terminal_ui_manager::instance();
        running_ = true;

        // 复用同一画布，使差异渲染在帧间生效：每帧仅重绘变化的动画字符，避免整行闪烁
        canvas cvs(20, 1, ui.config().default_background);
        while (running_) {
            if (stop_condition && stop_condition()) {
                running_ = false;
                break;
            }

            render(cvs, 0, 0);
            cvs.render_at(screen_x, screen_y);

            next_frame();
            std::this_thread::sleep_for(
                std::chrono::milliseconds(config_.frame_interval_ms));
        }
    }

    // ---- 帧构建 ----

    /// 重新构建帧列表
    void build_frames() {
        frames_.clear();
        frame_index_ = 0;

        switch (config_.style) {
            case spinner_style::dots:
                if (config_.size == spinner_size::small)
                    frames_ = {"⣷", "⣯", "⣟", "⡿", "⢿", "⣻", "⣽", "⣾"};
                else if (config_.size == spinner_size::medium)
                    frames_ = {"⣷", "⣯", "⣟", "⡿", "⢿", "⣻", "⣽", "⣾"};
                else
                    frames_ = {"⣾", "⣽", "⣻", "⢿", "⡿", "⣟", "⣯", "⣷"};
                break;

            case spinner_style::line:
                if (config_.size == spinner_size::small)
                    frames_ = {"◴", "◷", "◶", "◵"};
                else if (config_.size == spinner_size::medium)
                    frames_ = {"◴", "◷", "◶", "◵"};
                else
                    frames_ = {"◰", "◳", "◲", "◱"};
                break;

            case spinner_style::braille:
                if (config_.size == spinner_size::small)
                    frames_ = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
                else if (config_.size == spinner_size::medium)
                    frames_ = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
                else
                    frames_ = {"⢎⡰", "⢎⡡", "⢎⢑", "⢎⢒", "⢎⢂", "⢎⢁", "⢎⢐", "⢎⢠"};
                break;

            case spinner_style::arc:
                if (config_.size == spinner_size::small)
                    frames_ = {"◜", "◝", "◞", "◟"};
                else if (config_.size == spinner_size::medium)
                    frames_ = {"◜", "◝", "◞", "◟"};
                else
                    frames_ = {"◜", "◝", "◞", "◟"};
                break;

            case spinner_style::simple:
            default:
                if (config_.size == spinner_size::small)
                    frames_ = {"|", "/", "-", "\\"};
                else if (config_.size == spinner_size::medium)
                    frames_ = {"|", "/", "-", "\\"};
                else
                    frames_ = {"█", "▓", "▒", "░"};
                break;
        }

        if (frames_.empty())
            frames_ = {"|", "/", "-", "\\"};
    }

private:
    spinner_config config_;
    std::vector<std::string> frames_;
    int frame_index_ = 0;
    bool running_ = false;
};

} // namespace terminal
} // namespace ui

// 恢复 Windows RPC small 宏（如果之前存在）
#pragma pop_macro("small")
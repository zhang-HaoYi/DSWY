#pragma once

/**
 * @file theme.h
 * @brief 终端 UI 主题系统
 *
 * 提供统一调色板（terminal_palette）与主题管理器（terminal_theme_manager），
 * 使终端控件可以像 Window UI 一样运行时切换主题，对齐 Window 的 theme_manager。
 *
 * 内置主题：
 *   - opencode  （默认，OpenCode 官方深色：深黑背景 + 暖橙主色）
 *   - minimal   （简洁 16 色）
 *   - light     （浅色主题）
 *   - ocean     （深海蓝主题）
 *   - monokai   （Monokai 经典主题）
 */

#include "color.h"
#include <string>

namespace ui {
namespace terminal {

/// @brief 终端调色板：所有控件从该结构取色（对齐 colors::opencode 命名）
struct terminal_palette {
    std::string name = "opencode";
    terminal_color bg;          ///< 背景
    terminal_color fg;          ///< 前景
    terminal_color accent;      ///< 强调
    terminal_color success;     ///< 成功
    terminal_color warning;     ///< 警告
    terminal_color error;       ///< 错误
    terminal_color info;        ///< 信息
    terminal_color dim;         ///< 暗淡
    terminal_color border;      ///< 边框
    terminal_color input_bg;    ///< 输入框背景
    terminal_color title;       ///< 标题
    terminal_color link;        ///< 链接
    terminal_color highlight;   ///< 高亮

    // ---- 内置主题预设 ----

    static terminal_palette opencode() {
        terminal_palette p;
        p.name    = "opencode";
        p.bg      = colors::opencode::bg;
        p.fg      = colors::opencode::fg;
        p.accent  = colors::opencode::accent;
        p.success = colors::opencode::success;
        p.warning = colors::opencode::warning;
        p.error   = colors::opencode::error;
        p.info    = colors::opencode::info;
        p.dim     = colors::opencode::dim;
        p.border  = colors::opencode::border;
        p.input_bg= colors::opencode::input_bg;
        p.title   = colors::opencode::title;
        p.link    = colors::opencode::link;
        p.highlight = colors::opencode::highlight;
        return p;
    }

    static terminal_palette minimal() {
        terminal_palette p;
        p.name    = "minimal";
        p.bg      = colors::minimal::bg;
        p.fg      = colors::minimal::fg;
        p.accent  = colors::minimal::accent;
        p.success = colors::minimal::success;
        p.warning = colors::minimal::warning;
        p.error   = colors::minimal::error;
        p.info    = colors::minimal::accent;
        p.dim     = colors::minimal::dim;
        p.border  = colors::minimal::dim;
        p.input_bg= colors::minimal::bg;
        p.title   = colors::minimal::accent;
        p.link    = colors::minimal::accent;
        p.highlight = colors::minimal::accent;
        return p;
    }

    static terminal_palette light() {
        terminal_palette p;
        p.name    = "light";
        p.bg      = colors::light::bg;
        p.fg      = colors::light::fg;
        p.accent  = colors::light::accent;
        p.success = colors::light::success;
        p.warning = colors::light::warning;
        p.error   = colors::light::error;
        p.info    = colors::light::accent;
        p.dim     = colors::light::dim;
        p.border  = colors::light::dim;
        p.input_bg= colors::light::bg;
        p.title   = colors::light::accent;
        p.link    = colors::light::accent;
        p.highlight = colors::light::accent;
        return p;
    }

    /// @brief 深海蓝主题（新增）
    static terminal_palette ocean() {
        terminal_palette p;
        p.name     = "ocean";
        p.bg       = terminal_color::from_hex(0x0b1929);   // 深海背景
        p.fg       = terminal_color::from_hex(0xd0e8ff);   // 冰白前景
        p.accent   = terminal_color::from_hex(0x38bdf8);   // 天空蓝
        p.success  = terminal_color::from_hex(0x34d399);   // 海绿
        p.warning  = terminal_color::from_hex(0xfbbf24);   // 沙金
        p.error    = terminal_color::from_hex(0xf87171);   // 珊瑚红
        p.info     = terminal_color::from_hex(0x22d3ee);   // 青碧
        p.dim      = terminal_color::from_hex(0x64748b);   // 灰蓝
        p.border   = terminal_color::from_hex(0x1e3a5f);   // 深蓝边框
        p.input_bg = terminal_color::from_hex(0x112a45);
        p.title    = terminal_color::from_hex(0x93c5fd);   // 淡蓝
        p.link     = terminal_color::from_hex(0x7dd3fc);
        p.highlight= terminal_color::from_hex(0xf0abfc);   // 淡紫
        return p;
    }

    /// @brief Monokai 主题（新增）
    static terminal_palette monokai() {
        terminal_palette p;
        p.name     = "monokai";
        p.bg       = terminal_color::from_hex(0x272822);   // Monokai 背景
        p.fg       = terminal_color::from_hex(0xf8f8f2);   // 米白前景
        p.accent   = terminal_color::from_hex(0xa6e22e);   // 荧光绿
        p.success  = terminal_color::from_hex(0xa6e22e);
        p.warning  = terminal_color::from_hex(0xe6db74);   // 亮黄
        p.error    = terminal_color::from_hex(0xf92672);   // 粉红
        p.info     = terminal_color::from_hex(0x66d9ef);   // 青蓝
        p.dim      = terminal_color::from_hex(0x75715e);   // 灰褐
        p.border   = terminal_color::from_hex(0x49483e);   // 边框
        p.input_bg = terminal_color::from_hex(0x3e3d32);
        p.title    = terminal_color::from_hex(0xae81ff);   // 紫
        p.link     = terminal_color::from_hex(0x66d9ef);
        p.highlight= terminal_color::from_hex(0xf92672);
        return p;
    }
};

/// @brief 终端主题管理器（全局单例）
class terminal_theme_manager {
public:
    static terminal_theme_manager& instance() {
        static terminal_theme_manager inst;
        return inst;
    }

    /// @brief 设置当前主题
    void set_theme(const terminal_palette& p) { current_ = p; }

    /// @brief 按名称设置内置主题
    bool set_theme_by_name(const std::string& name) {
        if (name == "opencode")      { set_theme(terminal_palette::opencode()); return true; }
        if (name == "minimal")       { set_theme(terminal_palette::minimal());  return true; }
        if (name == "light")         { set_theme(terminal_palette::light());    return true; }
        if (name == "ocean")         { set_theme(terminal_palette::ocean());    return true; }
        if (name == "monokai")       { set_theme(terminal_palette::monokai());  return true; }
        return false;
    }

    const terminal_palette& palette() const { return current_; }
    terminal_palette& palette()             { return current_; }
    const std::string& name() const         { return current_.name; }

private:
    terminal_theme_manager() = default;
    terminal_theme_manager(const terminal_theme_manager&) = delete;
    terminal_theme_manager& operator=(const terminal_theme_manager&) = delete;
    terminal_palette current_ = terminal_palette::opencode();
};

} // namespace terminal
} // namespace ui

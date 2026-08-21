#pragma once

// 样式 Mixin（终端版，对齐 Window control/mixin/style_mixin.h）
// 职责：管理控件颜色与边框（背景色/文本色/边框色/边框宽度）
// 设计理念：命名与 Window 对齐（set_background_color / set_text_color），
//           实际取色仍从 terminal_theme_manager 解析（控件可覆盖）。

#include "../../color.h"

namespace ui {
namespace terminal {
namespace mixin {

// 样式 Mixin 类
template<typename Derived>
class style_mixin {
public:
    style_mixin() = default;
    virtual ~style_mixin() = default;

    // ===== 背景色（对齐 Window） =====
    virtual void set_background_color(const terminal_color& c) { bg_color_ = c; }
    virtual terminal_color get_background_color() const { return bg_color_; }

    // ===== 文本色（对齐 Window） =====
    virtual void set_text_color(const terminal_color& c) { text_color_ = c; }
    virtual terminal_color get_text_color() const { return text_color_; }

    // ===== 边框（对齐 Window） =====
    virtual void set_border_color(const terminal_color& c) { border_color_ = c; }
    virtual terminal_color get_border_color() const { return border_color_; }

    virtual void set_border_width(int width) { border_width_ = width; }
    virtual int get_border_width() const { return border_width_; }

protected:
    terminal_color bg_color_;         // 背景色（未设置时为透明，由主题解析）
    terminal_color text_color_;       // 文本色
    terminal_color border_color_;     // 边框色
    int border_width_ = 0;            // 边框宽度

    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace terminal
} // namespace ui

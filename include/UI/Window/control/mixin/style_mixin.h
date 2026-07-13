#pragma once

// 样式 Mixin
// 职责：管理控件的样式属性（背景色、文本色、边框色、边框宽度）
// 设计理念：样式属性可独立管理，便于主题化

#include "../../core/ui_types.h"
#include "../../utils/color.h"

namespace ui {
namespace control {
namespace mixin {

// 样式 Mixin 类
template<typename Derived>
class style_mixin {
public:
    style_mixin() = default;
    virtual ~style_mixin() = default;

    // ===== 样式应用接口 =====
    virtual void apply_style(const color& bg, const color& text, const color& border) {
        background_color_ = bg;
        text_color_ = text;
        border_color_ = border;
    }

    // ===== 背景色 =====
    virtual void set_background_color(const color& c) { background_color_ = c; }
    virtual color get_background_color() const { return background_color_; }

    // ===== 文本色 =====
    virtual void set_text_color(const color& c) { text_color_ = c; }
    virtual color get_text_color() const { return text_color_; }

    // ===== 边框色 =====
    virtual void set_border_color(const color& c) { border_color_ = c; }
    virtual color get_border_color() const { return border_color_; }

    // ===== 边框宽度 =====
    virtual void set_border_width(int width) { border_width_ = width; }
    virtual int get_border_width() const { return border_width_; }

protected:
    // 样式属性成员
    color background_color_ = color::from_hex(0x404040);  // 默认背景色
    color text_color_ = color::white();                   // 默认文本色
    color border_color_ = color::transparent();           // 默认边框色（透明）
    int border_width_ = 0;                                // 默认边框宽度

    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace control
} // namespace ui
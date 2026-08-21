#pragma once

// 布局 Mixin（终端版，对齐 Window control/mixin/layout_mixin.h）
// 职责：布局拉伸模式（stretch_mode）与锚点，父容器尺寸变化通知
// 终端目前以绝对定位 + 面板线性布局为主，此 Mixin 提供与 Window 对齐的
// stretch 语义声明（manual/fill/fill_h/fill_v/anchor），供后续布局引擎使用。

#include "../../types.h"

namespace ui {
namespace terminal {
namespace mixin {

/// @brief 布局拉伸模式（镜像 Window ui::stretch_mode 语义）
enum class stretch_mode : uint8_t {
    manual,     ///< 手动定位（默认）
    fill,       ///< 填满可用区域（宽高均拉伸）
    fill_h,     ///< 仅水平填充
    fill_v,     ///< 仅垂直填充
    anchor      ///< 锚点定位（保持相对偏移）
};

// 布局 Mixin 类
template<typename Derived>
class layout_mixin {
public:
    layout_mixin() = default;
    virtual ~layout_mixin() = default;

    // ===== 拉伸模式（对齐 Window） =====
    virtual void set_stretch_mode(stretch_mode mode) { stretch_ = mode; }
    virtual stretch_mode get_stretch_mode() const { return stretch_; }

    // ===== 锚点（对齐 Window） =====
    virtual void set_anchor(int x, int y) { anchor_ = point{x, y}; }
    virtual void set_anchor(const point& p) { anchor_ = p; }
    virtual int get_anchor_x() const { return anchor_.x; }
    virtual int get_anchor_y() const { return anchor_.y; }

    // ===== 父容器尺寸变化通知（对齐 Window，默认空实现） =====
    virtual void on_parent_resize(const rect& available) { (void)available; }

protected:
    stretch_mode stretch_ = stretch_mode::manual;
    point anchor_{0, 0};

    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace terminal
} // namespace ui

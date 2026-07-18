#pragma once

// 布局 Mixin
// 职责：管理控件的布局响应（拉伸模式、锚点定位、父容器调整）
// 设计理念：窗口 resize 时控件如何响应可用空间变化

#include "../../core/ui_types.h"
#include "../../utils/geometry.h"

namespace ui {
namespace control {
namespace mixin {

// 布局 Mixin 类
template<typename Derived>
class layout_mixin {
public:
    layout_mixin() = default;
    virtual ~layout_mixin() = default;

    // ===== 布局拉伸模式 =====
    virtual void set_stretch_mode(stretch_mode mode) { stretch_mode_ = mode; }
    virtual stretch_mode get_stretch_mode() const { return stretch_mode_; }

    // ===== 父容器通知子控件可用空间变化 =====
    // 默认实现：根据 stretch_mode 自动调整 bounds
    // 注意：此方法需要访问 bounds_，因此需要与 property_mixin 组合使用
    virtual void on_parent_resize(rect& bounds, const rect& available) {
        switch (stretch_mode_) {
            case stretch_mode::fill:
                bounds.x = available.x;
                bounds.y = available.y;
                bounds.width = available.width;
                bounds.height = available.height;
                break;
            case stretch_mode::fill_h:
                bounds.x = available.x;
                bounds.width = available.width;
                break;
            case stretch_mode::fill_v:
                bounds.y = available.y;
                bounds.height = available.height;
                break;
            case stretch_mode::anchor: {
                // 锚点模式：保持左上角相对偏移
                int rel_x = anchor_x_ - available.x;
                int rel_y = anchor_y_ - available.y;
                bounds.x = available.x + rel_x;
                bounds.y = available.y + rel_y;
                break;
            }
            case stretch_mode::manual:
            default:
                break;
        }
    }

    // ===== 锚点定位 =====
    void set_anchor(int x, int y) {
        anchor_x_ = x;
        anchor_y_ = y;
    }

    int get_anchor_x() const { return anchor_x_; }
    int get_anchor_y() const { return anchor_y_; }

protected:
    // 布局属性成员
    stretch_mode stretch_mode_ = stretch_mode::manual;  // 默认手动定位
    int anchor_x_ = 0;  // 锚点参考原点 X（anchor 模式时使用）
    int anchor_y_ = 0;  // 锚点参考原点 Y（anchor 模式时使用）

    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace control
} // namespace ui
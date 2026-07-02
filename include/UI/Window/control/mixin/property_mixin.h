#pragma once

// 基础属性 Mixin
// 职责：管理控件的基本属性（文本、名称、位置、尺寸、可见性、启用状态、控件状态）
// 设计理念：单一职责，所有控件都需要这些基础属性

#include "../../core/ui_types.h"
#include "../../utils/geometry.h"
#include <string>

namespace ui {
namespace control {
namespace mixin {

// 基础属性 Mixin 类
// 使用 CRTP 模式，允许派生类访问 Mixin 的成员
template<typename Derived>
class property_mixin {
public:
    property_mixin() = default;
    virtual ~property_mixin() = default;

    // ===== 文本属性 =====
    virtual void set_text(const std::string& text) { text_ = text; }
    virtual const std::string& get_text() const { return text_; }

    // ===== 名称 =====
    virtual void set_name(const std::string& name) { name_ = name; }
    virtual const std::string& get_name() const { return name_; }

    // ===== 位置和尺寸 =====
    virtual void set_position(int x, int y) {
        bounds_.x = x;
        bounds_.y = y;
    }

    virtual int get_x() const { return bounds_.x; }
    virtual int get_y() const { return bounds_.y; }

    virtual void set_size(int w, int h) {
        bounds_.width = w;
        bounds_.height = h;
    }

    virtual int get_width() const { return bounds_.width; }
    virtual int get_height() const { return bounds_.height; }

    virtual void set_bounds(const rect& r) { bounds_ = r; }
    virtual rect get_bounds() const { return bounds_; }

    // ===== 可见性和启用状态 =====
    virtual void set_visible(bool visible) { visible_ = visible; }
    virtual bool is_visible() const { return visible_; }

    virtual void set_enabled(bool enabled) { enabled_ = enabled; }
    virtual bool is_enabled() const { return enabled_; }

    // ===== 控件状态 =====
    virtual control_state get_state() const { return state_; }
    virtual void set_state(control_state s) { state_ = s; }

protected:
    // 基础属性成员
    std::string text_;              // 文本内容
    std::string name_;              // 控件名称（用于查找）
    rect bounds_;                   // 位置和尺寸
    bool visible_ = true;           // 可见性
    bool enabled_ = true;           // 启用状态
    control_state state_ = control_state::normal;  // 控件状态

    // 辅助方法：获取派生类指针
    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace control
} // namespace ui
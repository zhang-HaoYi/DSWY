#pragma once

// 基础属性 Mixin（终端版，对齐 Window control/mixin/property_mixin.h）
// 职责：管理控件基础属性（文本、名称、位置、尺寸、可见性、启用、焦点）
// 设计理念：单一职责，所有终端控件都继承此 Mixin；使用 CRTP 模式。

#include "../../types.h"
#include <string>

namespace ui {
namespace terminal {
namespace mixin {

// 基础属性 Mixin 类
template<typename Derived>
class property_mixin {
public:
    property_mixin() = default;
    virtual ~property_mixin() = default;

    // ===== 文本属性（对齐 Window） =====
    virtual void set_text(const std::string& text) { text_ = text; }
    virtual const std::string& get_text() const { return text_; }

    // ===== 名称（对齐 Window） =====
    virtual void set_name(const std::string& name) { name_ = name; }
    virtual const std::string& get_name() const { return name_; }

    // ===== 位置和尺寸（对齐 Window） =====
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
    virtual void set_bounds(int x, int y, int w, int h) { bounds_ = rect{x, y, w, h}; }
    virtual const rect& get_bounds() const { return bounds_; }

    // ===== 可见性和启用状态（对齐 Window） =====
    virtual void set_visible(bool visible) { visible_ = visible; }
    virtual bool is_visible() const { return visible_; }

    virtual void set_enabled(bool enabled) { enabled_ = enabled; }
    virtual bool is_enabled() const { return enabled_; }

    // ===== 焦点（对齐 Window） =====
    virtual void set_focused(bool focused) { focused_ = focused; }
    virtual bool is_focused() const { return focused_; }

protected:
    std::string text_;              // 文本内容
    std::string name_;              // 控件名称（用于查找）
    rect bounds_;                   // 位置和尺寸
    bool visible_ = true;           // 可见性
    bool enabled_ = true;           // 启用状态
    bool focused_ = false;          // 焦点状态

    // 辅助方法：获取派生类指针
    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace terminal
} // namespace ui

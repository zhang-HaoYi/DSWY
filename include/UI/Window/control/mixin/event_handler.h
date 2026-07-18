#pragma once

// 事件处理 Mixin
// 职责：处理 UI 事件（鼠标、键盘、文本输入、碰撞检测）
// 设计理念：统一事件处理逻辑，可被子类重写

#include "../../core/ui_event.h"
#include "../../utils/geometry.h"

namespace ui {
namespace control {
namespace mixin {

// 事件处理 Mixin 类
template<typename Derived>
class event_handler {
public:
    event_handler() = default;
    virtual ~event_handler() = default;

    // ===== 具体事件处理方法（可被子类重写）=====
    // 注意：这些方法需要访问 bounds_，因此 Derived 必须提供 get_bounds() 方法
    virtual bool on_mouse_down(ui_event& e) {
        auto* m = e.mouse();
        if (m && derived()->hit_test(m->x, m->y)) {
            return true;
        }
        return false;
    }

    virtual bool on_mouse_up(ui_event& /*e*/) { return false; }
    virtual bool on_mouse_move(ui_event& /*e*/) { return false; }
    virtual bool on_mouse_enter() { return false; }
    virtual bool on_mouse_leave() { return false; }
    virtual bool on_key_down(ui_event& /*e*/) { return false; }
    virtual bool on_key_up(ui_event& /*e*/) { return false; }
    virtual bool on_text_input(ui_event& /*e*/) { return false; }

    // ===== 碰撞检测 =====
    // 注意：此方法需要访问 bounds_，因此 Derived 必须提供 get_bounds() 方法
    virtual bool hit_test(int px, int py) const {
        return derived()->get_bounds().contains(px, py);
    }

protected:
    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace control
} // namespace ui
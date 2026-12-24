#pragma once

// 事件处理 Mixin（终端版，对齐 Window control/mixin/event_handler.h）
// 职责：按键与鼠标事件入口。终端经 VT 鼠标跟踪与 Win32 MOUSE_EVENT 统一为
// terminal_mouse_event；具体控件重写 handle_key / handle_mouse 处理交互。

#include "../../terminal_ui.h"

namespace ui {
namespace terminal {
namespace mixin {

// 事件处理 Mixin 类
template<typename Derived>
class event_handler {
public:
    event_handler() = default;
    virtual ~event_handler() = default;

    // ===== 按键处理 =====
    // @return true 表示消费了该按键
    virtual bool handle_key(int /*key*/) { return false; }

    // ===== 鼠标处理 =====
    // bounds 为控件在屏幕上的矩形（绝对字符格坐标），供统一分发与命中判断
    // @return true 表示消费了该鼠标事件
    virtual bool handle_mouse(const terminal_mouse_event& /*mouse*/,
                              const rect& /*bounds*/) { return false; }

    // ===== 悬浮态（move 事件驱动） =====
    virtual void set_hovered(bool hovered) { hovered_ = hovered; }
    bool is_hovered() const { return hovered_; }

protected:
    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }

    bool hovered_ = false;
};

} // namespace mixin
} // namespace terminal
} // namespace ui

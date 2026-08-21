#pragma once

// 事件处理 Mixin（终端版，对齐 Window control/mixin/event_handler.h）
// 职责：按键事件入口。终端无鼠标输入（与窗口异构），仅提供键盘子集；
// 具体控件重写 handle_key 处理交互。

namespace ui {
namespace terminal {
namespace mixin {

// 事件处理 Mixin 类
template<typename Derived>
class event_handler {
public:
    event_handler() = default;
    virtual ~event_handler() = default;

    // ===== 按键处理（终端唯一输入源） =====
    // @return true 表示消费了该按键
    virtual bool handle_key(int /*key*/) { return false; }

protected:
    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace terminal
} // namespace ui

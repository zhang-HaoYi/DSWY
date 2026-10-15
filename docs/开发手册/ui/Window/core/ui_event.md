# ui_event 模块手册

> 模块文件：include/UI/Window/core/ui_event.h
> 职责：定义统一事件模型、事件工厂与控件事件分发辅助
> 交叉链接：[ui_types.md §3](ui_types.md)、[ui_device.md §2](ui_device.md)、[event_converter.md §4](event_converter.md)

ui_event.h 把鼠标、键盘、文本、窗口四类平台事件统一成 ui_event 结构。事件负载用 std::variant 存储（头注释标注 S12 改造），配套类型安全访问器、静态工厂和一个逆序分发器。

> ⚠️ 使用前须知：dispatch_to_controls 对只读事件做了 const_cast，处理函数可以改写共享的事件对象；mouse_enter、mouse_leave、custom 三种类型没有工厂方法，只能手工构造；key_down 工厂不填 scan_code 与 modifiers，修饰键组合需自行写入 data。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

事件层要解决三个问题。第一，用一套结构表达鼠标、键盘、文本输入和窗口事件，控件的 handle_event 只面对 ui_event。第二，每个事件只携带对应负载，ui_event_data 的 variant 替代了旧的联合体式结构。第三，给测试和工具提供免手写的事件构造途径，工厂方法覆盖常用事件。控件列表的事件派发由 ui_event_dispatcher::dispatch_to_controls 完成。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/ui_event.h"
```

依赖 ui_types.h 与标准库 string、functional、variant。要求 C++17（std::variant）。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `ui_event_type` | none、mouse_button_down、mouse_button_up、mouse_motion、mouse_wheel、mouse_enter、mouse_leave、key_down、key_up、text_input、focus_gain、focus_loss、window_resize、window_close、custom。 |
| `ui_mouse_button` | left=1、middle=2、right=3、x1=4、x2=5。 |
| `ui_key_mod` | 整型标志位：none=0、shift=1、ctrl=2、alt=4、super=8、caps_lock=16、num_lock=32。 |
| `ui_key_code` | unknown=0，随后是 enter、escape、backspace、tab、space、方向键、insert、delete_key、home、end、page_up、page_down、a 到 z、num0 到 num9、f1 到 f12、左右 shift/control/alt。 |
| `ui_mouse_data` | x、y、button（1=左 2=中 3=右）、wheel_x、wheel_y、pressed。 |
| `ui_key_data` | key_code（虚拟键码）、scan_code、modifiers、repeat。 |
| `ui_text_input_data` | text 字符串。 |
| `ui_window_data` | width、height。 |
| `ui_event_data` | std::variant<monostate, ui_mouse_data, ui_key_data, ui_text_input_data, ui_window_data>。 |
| `ui_event` | type、data、user_data（void* 自定义数据）、source_window_id（uint32_t，0 表示未知）。 |
| `ui_event_handler` | std::function<bool(const ui_event&)>。 |

## 4 API 参考

### 4.1 访问器

`mouse()`、`key()`、`text()`、`window()` 各有 const 与非 const 两版，用 std::get_if 取对应负载指针，类型不匹配时返回 nullptr。`user_data` 与 `source_window_id` 是公开字段，直接读写。

### 4.2 工厂方法

| 函数 | 生成事件 | 附加说明 |
|------|----------|----------|
| `mouse_down(x, y, button, win_id = 0)` | mouse_button_down | pressed=true |
| `mouse_up(x, y, button, win_id = 0)` | mouse_button_up | pressed=false |
| `mouse_move(x, y, win_id = 0)` | mouse_motion | button=0 |
| `mouse_wheel(x, y, wheel_x, wheel_y, win_id = 0)` | mouse_wheel | 携带双轴滚轮量 |
| `key_down(ui_key_code, repeat = false, win_id = 0)` | key_down | scan_code=0、modifiers=0 |
| `key_up(ui_key_code, win_id = 0)` | key_up | scan_code=0、modifiers=0 |
| `text_input(const std::string&, win_id = 0)` | text_input | 文本整串放入负载 |
| `window_resize(width, height, win_id = 0)` | window_resize | |
| `focus_gain(win_id = 0)` / `focus_loss(win_id = 0)` | 焦点事件 | 无负载 |
| `window_close(win_id = 0)` | window_close | 无负载 |

所有工厂都把 win_id 写入 source_window_id。构造函数 `explicit ui_event(ui_event_type t)` 可造任意类型，data 默认 monostate。

### 4.3 分发器

```cpp
template<typename ControlContainer>
static bool dispatch_to_controls(ControlContainer& controls, const ui_event& e);
```

从容器末尾向前（rbegin 到 rend）逐个调用 handle_event，命中（返回 true）即停止并返回 true；全部未消费返回 false。容器元素需是指针或智能指针，且暴露 handle_event(ui_event&)。

## 5 行为详解

访问器返回指针而不是可选值，用类型区分负载。同一事件的 type 与 data 不做强一致校验，工厂保证一致，手工构造时调用方自己负责。

dispatch_to_controls 逆序遍历，符合后绘制的控件在上层、优先收到事件的直觉。它接收 const ui_event& 却把 const_cast 掉再传给 handle_event，因此消费事件的控件可以就地修改事件内容，后续控件看到的是被改过的版本。多窗口场景下分发器不看 source_window_id，过滤窗口归属是调用方的职责。

工厂生成的键盘事件 scan_code 与 modifiers 恒为 0。需要 Ctrl+S 之类的组合键时，先用 key_down 构造，再写 `e.key()->modifiers = ui_key_mod::ctrl`；或按 ui_key_code 枚举直接判断按键加自行维护修饰键状态。

mouse_enter、mouse_leave、custom 没有工厂。自定义事件用 `ui_event e(ui_event_type::custom)` 构造，负载留空，业务数据放 user_data。

## 6 旧版兼容接口

无。头注释说明 variant 存储是 S12 阶段对联合体式结构的替代，已无旧接口。

## 7 完整示例

以下示例构造一组事件并用假控件容器分发。示例未编译运行。

```cpp
#include "UI/Window/core/ui_event.h"
#include <vector>

using namespace ui;

struct mock_control {
    bool handle_event(ui_event& e) {
        if (e.type == ui_event_type::mouse_button_down) {
            auto* m = e.mouse();
            last_click_x = m->x;
            return true;               // 消费事件
        }
        return false;
    }
    int last_click_x = 0;
};

int main() {
    std::vector<mock_control*> controls(2);
    controls[0] = new mock_control();
    controls[1] = new mock_control();

    auto click = ui_event::mouse_down(40, 20, 1, /*win_id=*/7);

    // 后加入的 controls[1] 先收到
    bool handled = ui_event_dispatcher::dispatch_to_controls(controls, click);

    auto save = ui_event::key_down(ui_key_code::s);
    save.key()->modifiers = ui_key_mod::ctrl;
    return handled ? 0 : 1;
}
```

## 8 常见问题

**key_down 构造的事件为什么判断不了 Ctrl 组合？** 工厂把 modifiers 固定填 0。构造后手动写 e.key()->modifiers，或参考 [event_converter.md §5](event_converter.md) 让后端转换器填好修饰键。

**handle_event 为什么能修改看似只读的事件？** dispatch_to_controls 传入前做了 const_cast。这是接口现状，控件里改写 data 会影响后续控件，谨慎使用。

**custom 事件怎么带数据？** data 的 variant 不含自由结构，把业务数据放 user_data 指针，接收方按约定的类型还原。

**为什么我的控件收不到 mouse_enter？** 该类型在枚举里但没有工厂，也没有分发逻辑。除非自己构造并派发，否则不会凭空产生。

# event_handler 开发手册

> 模块文件：`include/UI/Terminal/control/mixin/event_handler.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件按键与鼠标事件入口 Mixin，定义 `handle_key` / `handle_mouse` 虚函数与悬浮态，控件重写它们处理交互。
> 交叉链接：[../../README.md](../../README.md)、[mixin_entry.md](./mixin_entry.md)、[../../terminal_ui.md](../../terminal_ui.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 职责 | 与本模块的关系 |
|---|---|---|
| [../../terminal_ui.md](../../terminal_ui.md) | 输入采集（按键与鼠标） | 键码由 `terminal_ui_manager` 产生，交给本入口 |
| 各控件（[../widget.md](../widget.md) 等） | 具体交互 | 重写 `handle_key` 实现导航、编辑等 |

设计要点：

1. 键盘入口为 `handle_key(int)`，鼠标入口为 `handle_mouse(const terminal_mouse_event&, const rect&)`；两者统一由 `terminal_ui_manager::poll_event_nowait` 产生的 `input_event` 分发（T10A 反哺）。
2. 返回值表达"是否消费"，容器据此决定是否继续冒泡给其他控件。
3. 基类默认不消费任何按键。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/mixin/event_handler.h"
```

头文件内部无相对引入，不依赖标准库头。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 template<typename Derived> class event_handler（受保护成员）

| 成员 | 类型 | 说明 |
|---|---|---|
| `derived()` | `Derived*` / `const Derived*` | CRTP 取派生类指针 |
| `hovered_` | `bool` | 悬浮态，move 事件驱动 |

## 4. API 参考

```cpp
virtual bool handle_key(int key);
virtual bool handle_mouse(const terminal_mouse_event& mouse, const rect& bounds);
virtual void set_hovered(bool hovered);
bool is_hovered() const;
```

| 参数 | 说明 |
|---|---|
| `key` | 键码，取值见 [../../terminal_ui.md §3.4](../../terminal_ui.md)（ASCII 或 `0x0100` 一类特殊键码） |

| 返回值 | 含义 |
|---|---|
| `true` | 控件消费了该按键，容器不再转发 |
| `false` | 未处理（基类默认），继续冒泡 |

鼠标入口参数：`mouse` 为屏幕字符格坐标事件，`bounds` 为控件绝对矩形；基类默认返回 `false`。`set_hovered` / `is_hovered` 供 move 事件驱动悬浮高亮。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 基类收到任意键 | 返回 `false` | 默认实现 |
| 控件覆写后返回 `true` | 容器停止转发 | 约定语义 |
| 传入鼠标事件 | 转发到 `handle_mouse(mouse, bounds)`，默认 `false` | T10A 统一入口 |
| move 进入控件 | `set_hovered(true)` 由容器驱动 | 悬浮高亮 |

> ⚠️ 重写 `handle_key` 时对不认识的键要返回 `false`，别一律返回 `true`，否则容器里的 Tab 切换、Esc 关闭等全局键会被吞掉。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/mixin/event_handler.h"
#include <iostream>

using namespace ui::terminal;

struct my_widget : mixin::event_handler<my_widget> {
    bool handle_key(int key) override {
        if (key == '\r') { ++enter_count; return true; }
        return false;
    }
    int enter_count = 0;
};

int main() {
    my_widget w;
    std::cout << w.handle_key('a') << "\n";
    std::cout << w.handle_key('\r') << "\n";
    std::cout << w.enter_count << "\n";
    return 0;
}
```

预期输出：

```text
0
1
1
```

## 8. 常见问题

**键码从哪来？** 用 `terminal_ui_manager::poll_event_nowait()` 或 `read_key()` 拿到的 `int`，映射表见 [../../terminal_ui.md §3.4](../../terminal_ui.md)。

**鼠标事件怎么接？** 重写 `handle_mouse(const terminal_mouse_event&, const rect&)`（T10A 起为虚函数），或调用独立控件的同名接口；旧版 `handle_mouse(int, int, bool)` 仍保留兼容既有调用。
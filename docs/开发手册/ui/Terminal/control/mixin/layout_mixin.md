# layout_mixin 开发手册

> 模块文件：`include/UI/Terminal/control/mixin/layout_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件布局语义 Mixin，存拉伸模式（`stretch_mode`）与锚点，并声明父容器尺寸变化通知接口。
> 交叉链接：[../../README.md](../../README.md)、[mixin_entry.md](./mixin_entry.md)、[property_mixin.md](./property_mixin.md)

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

| Mixin | 职责 | 与本模块的关系 |
|---|---|---|
| [property_mixin.md](./property_mixin.md) | 位置与尺寸数值 | 本模块只声明布局意图，不动 `bounds_` |
| [hierarchy_mixin.md](./hierarchy_mixin.md) | 子控件列表 | 容器把可用区域经 `on_parent_resize` 通知子控件 |

设计要点：

1. 终端当前以绝对定位加面板线性布局为主，本 Mixin 按头文件注释提供与 Window 对齐的 stretch 语义声明，供布局引擎使用。
2. `on_parent_resize` 默认空实现，需要响应的控件自行覆写。
3. 锚点是普通 `point` 值，本类不做相对偏移计算。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/mixin/layout_mixin.h"
```

头文件内部相对引入：

```text
layout_mixin.h
└── ../../types.h → include/UI/Terminal/types.h（point、rect、uint8_t 所在的 <cstdint>）
```

链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 enum class stretch_mode : uint8_t

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `manual` | 手动定位（默认） | 绝对定位控件 |
| `fill` | 填满可用区域（宽高都拉伸） | 主内容面板 |
| `fill_h` | 仅水平填充 | 状态栏、标题行 |
| `fill_v` | 仅垂直填充 | 侧边栏 |
| `anchor` | 锚点定位，保持相对偏移 | 随窗口角落固定的控件 |

### 3.2 template<typename Derived> class layout_mixin（受保护成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `stretch_` | `stretch_mode` | `manual` | 拉伸模式 |
| `anchor_` | `point` | `{0, 0}` | 锚点 |
| `derived()` | `Derived*` / `const Derived*` | — | CRTP 取派生类指针 |

## 4. API 参考

```cpp
virtual void set_stretch_mode(stretch_mode mode);
virtual stretch_mode get_stretch_mode() const;
virtual void set_anchor(int x, int y);
virtual void set_anchor(const point& p);
virtual int get_anchor_x() const;
virtual int get_anchor_y() const;
virtual void on_parent_resize(const rect& available);
```

| 参数 | 说明 |
|---|---|
| `mode` | 拉伸模式，见 §3.1 |
| `x, y` / `p` | 锚点坐标 |
| `available` | 父容器给出的可用区域；默认实现忽略该参数 |

`on_parent_resize` 默认实现 `(void)available;` 空函数（与实现一致），无返回值。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 只调 `set_stretch_mode` | 不改变控件实际位置与尺寸 | 本类不写 `bounds_` |
| `set_anchor` 两次 | 后值覆盖前值 | 直接赋值 |
| 父容器 resize | 需控件覆写 `on_parent_resize` 才有响应 | 默认空实现 |

> ⚠️ 拉伸模式目前只是语义声明，布局引擎是否消费取决于容器实现。使用前确认所在容器的布局流程真的按 `stretch_mode` 分配区域，否则控件仍停在手动坐标。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/mixin/layout_mixin.h"
#include <iostream>

using namespace ui::terminal;

struct my_widget : mixin::layout_mixin<my_widget> {
    rect last_available;
    void on_parent_resize(const rect& available) override {
        last_available = available;
    }
};

int main() {
    my_widget w;
    std::cout << (w.get_stretch_mode() == mixin::stretch_mode::manual) << "\n";

    w.set_stretch_mode(mixin::stretch_mode::fill);
    w.set_anchor(2, 3);
    w.on_parent_resize(rect{0, 0, 80, 24});

    std::cout << w.get_anchor_x() << "," << w.get_anchor_y() << "\n";
    std::cout << w.last_available.width << "," << w.last_available.height << "\n";
    return 0;
}
```

预期输出：

```text
1
2,3
80,24
```

## 8. 常见问题

**`anchor` 模式下偏移谁来算？** 本类只存锚点，偏移计算在布局引擎或控件覆写的 `on_parent_resize` 里做。

**为什么枚举要 `: uint8_t`？** 与 Window 侧 `ui::stretch_mode` 对齐，跨端共享序列化与接口定义时类型宽度一致。

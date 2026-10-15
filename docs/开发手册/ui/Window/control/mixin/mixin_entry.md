# mixin_entry 模块手册

> 模块文件：`include/UI/Window/control/mixin/mixin_entry.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：Mixin 组合入口头，聚合六个 Mixin 并说明各自适用的控件类型。
> 交叉链接：[README.md](../../README.md)、[../base.md](../base.md)

> ⚠️ 使用前须知（以下均经源码逐条核验）
> 1. 本头文件不含任何类型或函数定义，只做六个 mixin 头的统一引入，需要 API 时看对应 mixin 手册。
> 2. 头内注释给出的适用范围约定：property_mixin 与 event_handler 所有控件需要，style_mixin 按需，layout_mixin 给需要布局响应的控件，hierarchy_mixin 只给容器控件，animation_mixin 可选。
> 3. 引入本头会连带六个 mixin 的头文件，编译依赖比按需单独引入更重。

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

本文件不含类型与函数，只做六个 Mixin 的聚合引入：`property_mixin`、`style_mixin`、`layout_mixin`、`event_handler`、`hierarchy_mixin`、`animation_mixin`。[control_base](../base.h) 通过它一次拿到全部基类。

| Mixin | 适用控件 | 手册 |
|---|---|---|
| `property_mixin` | 全部 | [property_mixin.md](./property_mixin.md) |
| `style_mixin` | 需要样式的控件 | [style_mixin.md](./style_mixin.md) |
| `layout_mixin` | 需要布局响应的控件 | [layout_mixin.md](./layout_mixin.md) |
| `event_handler` | 全部 | [event_handler.md](./event_handler.md) |
| `hierarchy_mixin` | 容器控件 | [hierarchy_mixin.md](./hierarchy_mixin.md) |
| `animation_mixin` | 需要动画的控件（可选） | [animation_mixin.md](./animation_mixin.md) |

## 2 引入方式与依赖

```cpp
#include "UI/Window/control/mixin/mixin_entry.h"
```

内部依次引入同目录六个 Mixin 头。链接目标：无独立编译单元。

## 3 类型定义

无。

## 4 API 参考

无。API 见各 Mixin 手册。

## 5 行为详解

`control_base` 把六个 Mixin 全部纳入（见 [../base.md](../base.md)）。单独使用某个 Mixin 时直接包含对应头文件即可，`mixin_entry.h` 只是便利入口。

## 6 旧版兼容接口

无。

## 7 完整示例

```cpp
#include "UI/Window/control/mixin/mixin_entry.h"

using namespace ui::control::mixin;

// 只组合属性与事件两个 Mixin 的最小控件骨架
struct mini_control : property_mixin<mini_control>,
                      event_handler<mini_control> {
};
```

预期输出：无（仅类型定义）。

> 示例未编译运行。

## 8 常见问题

**必须通过 `control_base` 才能用这些 Mixin 吗？** 不是。Mixin 是独立模板类，可以按需组合；`control_base` 只是把六个都组合好的标准基类。

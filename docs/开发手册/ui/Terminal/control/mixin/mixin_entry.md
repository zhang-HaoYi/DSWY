# mixin_entry 开发手册

> 模块文件：`include/UI/Terminal/control/mixin/mixin_entry.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：Mixin 组合入口，一次性引入终端控件的 6 个 Mixin 头文件；本文件不含任何类型或函数。
> 交叉链接：[../../README.md](../../README.md)、[property_mixin.md](./property_mixin.md)、[../widget.md](../widget.md)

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

与 Window 侧 `control/mixin/mixin_entry.h` 对齐的聚合入口。6 个 Mixin 的职责划分（与文件头注释一致）：

| Mixin | 适用范围 |
|---|---|
| [property_mixin.md](./property_mixin.md) | 所有控件（基础属性） |
| [style_mixin.md](./style_mixin.md) | 需要颜色 / 边框的控件 |
| [layout_mixin.md](./layout_mixin.md) | 需要布局响应的控件 |
| [event_handler.md](./event_handler.md) | 所有控件（按键处理） |
| [hierarchy_mixin.md](./hierarchy_mixin.md) | 容器控件（子控件管理） |
| [animation_mixin.md](./animation_mixin.md) | 需要动画的控件（可选） |

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/mixin/mixin_entry.h"
```

头文件内部相对引入（全部同目录）：

```text
mixin_entry.h
├── property_mixin.h → control/mixin/property_mixin.h
├── style_mixin.h    → control/mixin/style_mixin.h
├── layout_mixin.h   → control/mixin/layout_mixin.h
├── event_handler.h  → control/mixin/event_handler.h
├── hierarchy_mixin.h→ control/mixin/hierarchy_mixin.h
└── animation_mixin.h→ control/mixin/animation_mixin.h
```

链接目标：无独立编译单元。

## 3. 类型定义

无。本文件只有 `#include` 与 `namespace ui::terminal::mixin` 的说明注释。

## 4. API 参考

无。各 Mixin 的 API 见对应手册。

## 5. 行为详解

引入本文件等价于引入全部 6 个 Mixin 头。只需要部分 Mixin 时直接包含对应头文件，可减少编译依赖（与实现一致，本文件无额外逻辑）。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/mixin/mixin_entry.h"
#include <iostream>

using namespace ui::terminal;

struct my_widget : mixin::property_mixin<my_widget>,
                   mixin::style_mixin<my_widget>,
                   mixin::event_handler<my_widget> {};

int main() {
    my_widget w;
    w.set_text("hi");
    std::cout << w.get_text() << "\n";
    return 0;
}
```

预期输出：

```text
hi
```

## 8. 常见问题

**一定要用聚合入口吗？** 不是。`mixin_entry.h` 只是省一次包含的写法。按需包含单个 Mixin 头文件完全等价，编译更快。

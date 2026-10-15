# style_mixin 开发手册

> 模块文件：`include/UI/Terminal/control/mixin/style_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件样式 Mixin，存背景色、文本色、边框色与边框宽度，命名与 Window 侧对齐。
> 交叉链接：[../../README.md](../../README.md)、[mixin_entry.md](./mixin_entry.md)、[property_mixin.md](./property_mixin.md)、[../../theme.md](../../theme.md)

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
| [property_mixin.md](./property_mixin.md) | 文本、位置、状态 | 同级组合，共成控件属性层 |
| [../../theme.md](../../theme.md) | 主题调色板 | 颜色未设置时由控件从主题解析（本类只存值） |

设计要点：

1. 三个颜色字段未设置时是默认构造的 `terminal_color`（`default_mode`），注释约定此时按透明处理、由控件回退到主题色。
2. 命名对齐 Window 侧 `set_background_color` / `set_text_color`，跨端迁移不改调用代码。
3. 属性函数为 `virtual`，控件可覆写以联动内部状态。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/mixin/style_mixin.h"
```

头文件内部相对引入：

```text
style_mixin.h
└── ../../color.h → include/UI/Terminal/color.h（terminal_color）
```

链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 template<typename Derived> class style_mixin（受保护成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `bg_color_` | `terminal_color` | `default_color()` | 背景色，未设置时按透明由主题解析 |
| `text_color_` | `terminal_color` | `default_color()` | 文本色 |
| `border_color_` | `terminal_color` | `default_color()` | 边框色 |
| `border_width_` | `int` | `0` | 边框宽度 |
| `derived()` | `Derived*` / `const Derived*` | — | CRTP 取派生类指针 |

## 4. API 参考

```cpp
virtual void set_background_color(const terminal_color& c);
virtual terminal_color get_background_color() const;
virtual void set_text_color(const terminal_color& c);
virtual terminal_color get_text_color() const;
virtual void set_border_color(const terminal_color& c);
virtual terminal_color get_border_color() const;
virtual void set_border_width(int width);
virtual int get_border_width() const;
```

| 参数 | 说明 |
|---|---|
| `c` | 颜色值，原样存入对应字段 |
| `width` | 边框宽度（格），不校验负值（与实现一致） |

全部函数直接存取，无失败分支（与实现一致）。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 未设置颜色就 `get_*_color` | 返回 `default_color()`（`default_mode`） | 字段默认构造 |
| `set_border_width(-1)` | 原样存 `-1` | 无校验 |
| 颜色置回 `default_color()` | 与未设置状态等价（同为 `default_mode`） | 存的是值，无"已设置"标志 |

> ⚠️ 本 Mixin 不区分"未设置"与"显式设为默认色"。需要"跟随主题"语义时，控件渲染侧按 `mode() == color_mode::default_mode` 判断并从 [../../theme.md](../../theme.md) 取色。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/mixin/style_mixin.h"
#include <iostream>

using namespace ui::terminal;

struct my_widget : mixin::style_mixin<my_widget> {};

int main() {
    my_widget w;
    std::cout << (w.get_background_color().mode() == color_mode::default_mode) << "\n";

    w.set_background_color(colors::opencode::bg);
    w.set_text_color(colors::opencode::fg);
    w.set_border_width(1);

    std::cout << (w.get_background_color() == colors::opencode::bg) << "\n";
    std::cout << w.get_border_width() << "\n";
    return 0;
}
```

预期输出：

```text
1
1
1
```

## 8. 常见问题

**颜色不设置会怎样？** 存的默认值是 `default_mode`，控件渲染时按约定回退主题色。想强制某个颜色就显式 `set_*_color`。

**边框宽度有单位吗？** 有，终端单元格列数。终端 UI 里通常取 0 或 1，实际画线仍由控件决定用哪种边框字符。

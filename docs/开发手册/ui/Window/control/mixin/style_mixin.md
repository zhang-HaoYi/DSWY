# style_mixin 开发手册

> 模块文件：`include/UI/Window/control/mixin/style_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件样式属性，管理背景色、文本色、边框色与边框宽度。
> 交叉链接：[README.md](../../README.md)、[property_mixin.md](./property_mixin.md)、[../../theme.md](../../theme.md)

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

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [../../theme.md](../../theme.md) | 主题调色板 | 控件渲染时用主题色覆盖本模块的默认色 |
| [property_mixin.md](./property_mixin.md) | 基础属性 | 同为控件静态状态 |

设计要点：样式与布局分离，四个样式字段互相独立，`apply_style` 一次设置三个颜色。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/mixin/style_mixin.h"
```

内部引入 `core/ui_types.h`、`utils/color.h`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 template<typename Derived> class style_mixin

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `background_color_` | `color` | `0x404040` | 背景色 |
| `text_color_` | `color` | `color::white()` | 文本色 |
| `border_color_` | `color` | `color::transparent()` | 边框色（透明） |
| `border_width_` | `int` | `0` | 边框宽度 |

## 4. API 参考

```cpp
virtual void apply_style(const color& bg, const color& text, const color& border);
virtual void set_background_color(const color& c);  virtual color get_background_color() const;
virtual void set_text_color(const color& c);        virtual color get_text_color() const;
virtual void set_border_color(const color& c);      virtual color get_border_color() const;
virtual void set_border_width(int width);           virtual int get_border_width() const;
```

`apply_style` 一次写入背景、文本、边框三个颜色字段，不改 `border_width`。

## 5. 行为详解

- 基类默认背景是 `0x404040`，与控件样式结构体（如 `button_style` 的 `normal_bg` 默认 `color::transparent()`）不同。控件是否回填主题色由控件自己的渲染逻辑决定。
- 边框默认宽度 0 且颜色透明，多数控件默认不画边框。

> ⚠️ 想让控件跟随主题，把对应颜色设为 `color::transparent()`（或控件支持的哨兵值），再由控件渲染时回填。直接设置过的颜色不参与主题切换。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/mixin/style_mixin.h"

using namespace ui;
using namespace ui::control::mixin;

struct styled : style_mixin<styled> {};

int main() {
    styled s;
    s.apply_style(color::from_hex(0x222222), color::white(), color::from_hex(0x666666));
    s.set_border_width(2);
    return (s.get_border_width() == 2 && s.get_background_color().a == 255) ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。

## 8. 常见问题

**`apply_style` 会重置边框宽度吗？** 不会，它只写三个颜色字段。边框宽度用 `set_border_width` 单独设置。

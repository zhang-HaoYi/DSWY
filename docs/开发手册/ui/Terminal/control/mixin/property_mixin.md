# property_mixin 开发手册

> 模块文件：`include/UI/Terminal/control/mixin/property_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件基础属性 Mixin（文本、名称、位置尺寸、可见、启用、焦点），CRTP 模板基类。
> 交叉链接：[../../README.md](../../README.md)、[mixin_entry.md](./mixin_entry.md)、[style_mixin.md](./style_mixin.md)、[../widget.md](../widget.md)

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

所有终端控件的属性层，与 Window 侧 `control/mixin/property_mixin.h` 命名对齐，便于跨端迁移。分工：

| Mixin | 职责 | 与本模块的关系 |
|---|---|---|
| [style_mixin.md](./style_mixin.md) | 背景 / 文本色、边框 | 与本模块同级组合 |
| [layout_mixin.md](./layout_mixin.md) | 拉伸与锚点 | 读写本模块的 `bounds_` |
| [hierarchy_mixin.md](./hierarchy_mixin.md) | 子控件列表 | 容器在子控件上调用本模块属性 |

设计要点：

1. CRTP 模板 `property_mixin<Derived>`，同时把属性函数声明为 `virtual`，派生类可覆写。
2. 位置与尺寸合存在 `bounds_`（`rect`）里，`set_position` / `set_size` 只改对应分量。
3. 全部属性带默认值：可见、启用为真，焦点为假。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/mixin/property_mixin.h"
```

头文件内部相对引入：

```text
property_mixin.h
└── ../../types.h → include/UI/Terminal/types.h（rect）
```

标准库依赖：`<string>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 template<typename Derived> class property_mixin（受保护成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `text_` | `std::string` | 空 | 文本内容 |
| `name_` | `std::string` | 空 | 控件名（用于查找） |
| `bounds_` | `rect` | `{0,0,0,0}` | 位置与尺寸 |
| `visible_` | `bool` | `true` | 可见性 |
| `enabled_` | `bool` | `true` | 启用状态 |
| `focused_` | `bool` | `false` | 焦点状态 |
| `derived()` | `Derived*` / `const Derived*` | — | CRTP 取派生类指针 |

## 4. API 参考

```cpp
virtual void set_text(const std::string& text);
virtual const std::string& get_text() const;
virtual void set_name(const std::string& name);
virtual const std::string& get_name() const;
virtual void set_position(int x, int y);
virtual int get_x() const;
virtual int get_y() const;
virtual void set_size(int w, int h);
virtual int get_width() const;
virtual int get_height() const;
virtual void set_bounds(const rect& r);
virtual void set_bounds(int x, int y, int w, int h);
virtual const rect& get_bounds() const;
virtual void set_visible(bool visible);
virtual bool is_visible() const;
virtual void set_enabled(bool enabled);
virtual bool is_enabled() const;
virtual void set_focused(bool focused);
virtual bool is_focused() const;
```

| 参数 | 说明 |
|---|---|
| `text` / `name` | 字符串属性，直接存值 |
| `x, y` | 新位置，只改 `bounds_.x` / `bounds_.y` |
| `w, h` | 新尺寸，只改 `bounds_.width` / `bounds_.height` |
| `r` / `x,y,w,h` | 整体替换 `bounds_` |
| `visible` / `enabled` / `focused` | 布尔状态 |

所有函数无失败分支（与实现一致）。`get_bounds` 返回 `bounds_` 的常引用。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `set_position` 后 `get_width` | 尺寸不变 | 只改坐标分量 |
| `set_size` 后 `get_x` | 坐标不变 | 只改尺寸分量 |
| 传负宽高 | 原样存入，`rect::is_empty()` 为真 | 不做校验（与实现一致） |
| 派生类覆写虚函数 | 走派生实现 | 全部为 `virtual` |

> ⚠️ 本 Mixin 只存属性，不触发重绘。改完属性后需要按控件的渲染流程重新绘制（如调用 `canvas::mark_all_dirty()` 或等待下一帧）。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/mixin/property_mixin.h"
#include <iostream>

using namespace ui::terminal;

struct my_widget : mixin::property_mixin<my_widget> {};

int main() {
    my_widget w;
    w.set_text("hello");
    w.set_position(3, 4);
    w.set_size(10, 2);

    std::cout << w.get_text() << "\n";
    std::cout << w.get_x() << "," << w.get_y() << "\n";
    std::cout << w.get_width() << "," << w.get_height() << "\n";
    std::cout << w.is_visible() << w.is_enabled() << w.is_focused() << "\n";
    return 0;
}
```

预期输出：

```text
hello
3,4
10,2
110
```

## 8. 常见问题

**CRTP 和 `virtual` 同时用会不会冲突？** 不会。CRTP 的 `derived()` 供 Mixin 内部静态转换到派生类，`virtual` 让控件能覆写属性行为（比如 `set_text` 同步内部状态）。代价是控件带虚表，需要轻量 POD 时别继承本 Mixin。

**属性改了为什么不立即刷新？** Mixin 层没有画布引用。刷新由控件自己的 `update` / `render` 驱动（见 [../widget.md](../widget.md)）。

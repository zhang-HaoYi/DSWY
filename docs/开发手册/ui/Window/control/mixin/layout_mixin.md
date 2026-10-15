# layout_mixin 开发手册

> 模块文件：`include/UI/Window/control/mixin/layout_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件布局响应，定义拉伸模式、锚点定位与父容器尺寸变化时的 bounds 调整规则。
> 交叉链接：[README.md](../../README.md)、[property_mixin.md](./property_mixin.md)、[../base.md](../base.md)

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
| [property_mixin.md](./property_mixin.md) | `bounds_` 的存储 | 本模块的 `on_parent_resize` 修改传入的 bounds |
| [../base.md](../base.md) | 控件基类 | `control_base::on_parent_resize` 把 `bounds_` 交给本模块 |

设计要点：默认 `manual`（不动），窗口 resize 时只有非 manual 的控件会被重排。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/mixin/layout_mixin.h"
```

内部引入 `core/ui_types.h`（`stretch_mode`）、`utils/geometry.h`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 template<typename Derived> class layout_mixin

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `stretch_mode_` | `stretch_mode` | `manual` | 拉伸模式 |
| `anchor_x_` / `anchor_y_` | `int` | `0` / `0` | 锚点参考原点 |

`stretch_mode` 枚举取值见 [../../core/ui_types.md](../../core/ui_types.md)。

## 4. API 参考

```cpp
virtual void set_stretch_mode(stretch_mode mode);
virtual stretch_mode get_stretch_mode() const;
virtual void on_parent_resize(rect& bounds, const rect& available);
void set_anchor(int x, int y);
int get_anchor_x() const;
int get_anchor_y() const;
```

`on_parent_resize` 按模式调整 bounds（与实现一致）：

| 模式 | bounds 变化 |
|---|---|
| `fill` | x、y、width、height 全部取 `available` |
| `fill_h` | x、width 取 `available`，y、height 不变 |
| `fill_v` | y、height 取 `available`，x、width 不变 |
| `anchor` | x、y 置为 `anchor_x_`、`anchor_y_`，尺寸不变 |
| `manual` 及其他 | 不变 |

## 5. 行为详解

- `anchor` 模式的实现是 `rel = anchor - available.origin; bounds.origin = available.origin + rel`，化简后 bounds 左上角固定在锚点坐标，父容器移动不会带动它。锚点在 `set_anchor` 时记录，不会随 resize 更新。

> ⚠️ `fill` 会把控件铺满整个 `available`（含位置）。同一容器内多个 `fill` 子控件会完全重叠，需要分栏时用 [../model/layout.md](../model/layout.md) 或 [../model/dock_layout.md](../model/dock_layout.md)。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/mixin/layout_mixin.h"

using namespace ui;
using namespace ui::control::mixin;

struct lay : layout_mixin<lay> {};

int main() {
    lay l;
    rect bounds{0, 0, 100, 30};
    l.set_stretch_mode(stretch_mode::fill_h);
    l.on_parent_resize(bounds, rect(0, 0, 800, 600));
    return (bounds.width == 800 && bounds.height == 30) ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。

## 8. 常见问题

**为什么 resize 后控件纹丝不动？** 默认 `stretch_mode::manual`。需要跟随窗口就设置 `fill` / `fill_h` / `fill_v` / `anchor`，[../../scene.md](../../scene.md) 的 `layout_all_controls` 只对非 manual 控件调 `on_parent_resize`。

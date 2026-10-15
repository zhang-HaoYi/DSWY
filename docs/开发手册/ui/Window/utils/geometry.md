# geometry 模块手册

> 模块文件：include/UI/Window/utils/geometry.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：几何工具函数（兼容层），提供矩形求交、求并与点钳制；`point`、`size`、`rect` 类型定义在 core/ui_types.h。
> 交叉链接：[core/ui_types.md §3](../core/ui_types.md)、[core/ui_types.md §4](../core/ui_types.md)

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

> ⚠️ 使用前须知（以下均经源码逐条核验）
> 1. `intersect_rect` 在两矩形不相交时返回 `{}`（全零矩形），不是返回原矩形也不是空指针语义，调用方需自行判断返回值宽高。
> 2. `unite_rect` 把 `width <= 0 || height <= 0` 的输入视为空矩形，直接返回另一个。含负宽高的矩形会被当成空处理。
> 3. `clamp_point` 的边界按 `x .. x+width-1` 闭区间钳制；bounds 为空矩形时结果恒为 `(bounds.x, bounds.y)`。
> 4. `rect::intersects` 与 `rect::contains` 的区间语义（半开区间）见 [core/ui_types.md §4](../core/ui_types.md)，本模块的求交结果与之对齐。

## 1 模块定位

`geometry.h` 提供 `ui::geometry_utils` 命名空间下的三个内联函数，做矩形集合运算与点约束。类型与 `rect::intersects` 等成员函数在 [core/ui_types.md §3](../core/ui_types.md)。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_types.md](../core/ui_types.md) | `point`/`size`/`rect` 定义与成员函数 | 依赖其字段与 `intersects` |
| 布局与命中模块（control/mixin/layout_mixin.md 等） | 消费矩形运算 | 使用本模块做裁剪与命中区合并 |

设计要点：

1. 纯函数，无状态。
2. 空矩形语义统一：宽或高 ≤ 0 视为无效矩形。

## 2 引入方式与依赖

```cpp
#include <UI/Window/utils/geometry.h>
```

头文件内部引入树：

```text
geometry.h
├── #include "../core/ui_types.h"   → include/UI/Window/core/ui_types.h
└── <algorithm>                     → std::min / std::max（带括号防宏冲突写法）
```

无链接依赖（全部内联）。

## 3 类型定义

本模块不定义新类型。使用到的 `rect` 结构（定义于 core/ui_types.h）：

| 字段 | 类型 | 说明 |
|---|---|---|
| x / y | int | 左上角坐标 |
| width / height | int | 尺寸，≤0 视为空矩形 |

## 4 API 参考

### 4.1 `inline rect intersect_rect(const rect& a, const rect& b)`

| 参数 | 类型 | 说明 |
|---|---|---|
| a / b | `const rect&` | 参与求交的两个矩形 |

- 成功值：交集矩形 `{max(ax,bx), max(ay,by), min(a右,b右)-nx, min(a下,b下)-ny}`。
- 失败值：`a.intersects(b)` 为 false 时返回 `{}`（x/y/width/height 全为 0）。
- 处理流程（与实现一致）：
  1. `!a.intersects(b)` 判定不相交，返回 `{}`。
  2. 左上角取两矩形 x/y 的较大值。
  3. 宽高取两边右/下边界较小值减去新左上角。

### 4.2 `inline rect unite_rect(const rect& a, const rect& b)`

| 参数 | 类型 | 说明 |
|---|---|---|
| a / b | `const rect&` | 参与求并的两个矩形 |

- 返回值：包围盒（左上角取最小、右下角取最大）。
- 处理流程（与实现一致）：
  1. a 为空（`width <= 0 || height <= 0`）返回 b；b 为空返回 a。
  2. 否则取 `min(ax,bx)`、`min(ay,by)` 为新原点，宽高为 `max(右) - nx`、`max(下) - ny`。

### 4.3 `inline point clamp_point(const point& p, const rect& bounds)`

| 参数 | 类型 | 说明 |
|---|---|---|
| p | `const point&` | 待约束的点 |
| bounds | `const rect&` | 约束矩形 |

- 返回值：x 钳制到 `[bounds.x, bounds.x + bounds.width - 1]`，y 同理。
- 处理流程：`max(下界, min(p值, 上界))` 两轴各一次。

## 5 行为详解

### 5.1 空矩形处理矩阵

| 函数 | 输入含空矩形 | 行为 |
|---|---|---|
| `intersect_rect` | a 或 b 为空 | `intersects` 为 false 的情形返回 `{}` |
| `unite_rect` | a 为空 | 返回 b |
| `unite_rect` | b 为空 | 返回 a |
| `unite_rect` | 两者都空 | 返回 b（第二个参数） |
| `clamp_point` | bounds 为空 | 结果恒为 `(bounds.x, bounds.y)` |

### 5.2 边界口径

- `intersect_rect` 的相交判定走 `rect::intersects`，区间语义与 core/ui_types.md §4 一致（右/下边界不含）。
- `clamp_point` 的上界为 `bounds.x + width - 1`，即按像素闭区间约束；bounds 宽为 0 时上界 `bounds.x - 1` 小于下界，两级 min/max 后落到 `bounds.x`。

## 6 旧版兼容接口

本文件整体是兼容层，函数为现行接口，无 deprecated 标注。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

```cpp
#include <UI/Window/utils/geometry.h>
#include <cstdio>

int main() {
    ui::rect a{0, 0, 100, 100};
    ui::rect b{50, 50, 100, 100};
    ui::rect i = ui::geometry_utils::intersect_rect(a, b);  // {50, 50, 50, 50}
    ui::rect u = ui::geometry_utils::unite_rect(a, b);      // {0, 0, 150, 150}
    ui::point p = ui::geometry_utils::clamp_point({-5, 200}, a);  // {0, 99}
    std::printf("%d %d | %d %d | %d %d\n", i.width, i.height, u.width, u.height, p.x, p.y);
    return 0;
}
```

## 8 常见问题

**`intersect_rect` 返回的全零矩形怎么判断？**
看 `width <= 0 || height <= 0`。全零矩形同时是 `unite_rect` 眼中的空矩形，可直接参与后续求并。

**求并时为什么有一个矩形消失了？**
`unite_rect` 把宽或高 ≤ 0 的输入当空矩形跳过。若你的矩形合法但被误判，检查 width/height 是否为正。

**`clamp_point` 能把点约束到矩形右下角边界吗？**
能，上界是 `x + width - 1` 的最后一个有效像素，不是半开区间的右边界。

# layout 开发手册

> 模块文件：`include/UI/Terminal/layout.h`（纯头文件实现，无对应 `.cpp`）
> 职责：终端布局分区工具——分栏比例钳制与矩形二分两个纯函数，供左导航右内容、上标题下内容一类的分栏布局重算 bounds。
> 交叉链接：[README.md](README.md)、[terminal_ui.md](terminal_ui.md)、[control/split_panel.md](./control/split_panel.md)
> 来源：按 STANDARDS 第 8 章由 examples/灵枢 T4 自写的分栏纯函数反哺进库，项目侧已改为调用本模块。

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [types.md](./types.md) | 几何类型 `point` / `size` / `rect` | 本模块的入参与产出都是 `rect` |
| [control/split_panel.md](./control/split_panel.md) | 控件树分割面板（可拖拽改比例） | 控件形态的分栏；本模块是无状态纯函数，不进控件树 |
| [terminal_ui.md](terminal_ui.md) | 输入与终端控制 | 本模块只算几何，不涉及输入 |

设计要点：

1. 全部为无副作用纯函数，可直接单测，resize 后按当帧尺寸重算即可生效。
2. 比例口径 `[0.1, 0.9]` 与 `split_panel` 的比例钳制一致，全库单点取值。
3. 两块矩形之间固定留 1 列（左右分栏）或 1 行（上下分栏）分隔条，分隔条不属于任何一侧。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/layout.h"
```

头文件内部相对引入：`types.h`（几何类型）。无平台分支、无外部依赖，链接目标仍为 `mylib_UI`（INTERFACE）。

## 3. 类型定义

### 3.1 常量

| 名称 | 值 | 说明 |
|---|---|---|
| `kSplitRatioMin` | `0.1f` | 分栏比例下限（`inline constexpr`，与 split_panel 口径一致） |
| `kSplitRatioMax` | `0.9f` | 分栏比例上限 |

### 3.2 enum class split_axis

| 取值 | 语义 |
|---|---|
| `left_right` | 左右分栏，中间留 1 列分隔条（默认） |
| `top_bottom` | 上下分栏，中间留 1 行分隔条 |

用方位而不是线条方向命名，避免与既有 `direction` 枚举（描述分割条形状，`vertical` 指左右栏）混淆。

### 3.3 struct SplitBounds

| 字段 | 类型 | 说明 |
|---|---|---|
| `first_` | `rect` | 比例侧矩形 |
| `second_` | `rect` | 余下侧矩形 |

两块之间隔着 1 列（行）分隔条，分隔条不属于任何一侧。新结构按 STANDARDS 第 1 章用大驼峰命名。

## 4. API 参考

```cpp
inline float clamp_split_ratio(float ratio,
                               float min_ratio = kSplitRatioMin,
                               float max_ratio = kSplitRatioMax);

inline SplitBounds split_bounds(const rect& area, float ratio,
                                split_axis axis = split_axis::left_right);
```

| 参数 | 说明 |
|---|---|
| `ratio` | 比例侧占比；越界先经 `clamp_split_ratio` 钳到 `[min_ratio, max_ratio]` 再算分界 |
| `min_ratio` / `max_ratio` | 自定义上下限，默认 `kSplitRatioMin` / `kSplitRatioMax` |
| `area` | 待分矩形（坐标任意，含非零原点） |
| `axis` | 分栏轴向，默认 `split_axis::left_right` |
| 返回 | 两块矩形（含 1 列 / 行分隔条间隙）；退化输入给原点处的零尺寸矩形 |

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 分界计算 | `split = (int)(长边 * 钳制后比例)`，再钳到 `[1, 长边 - 2]`，两侧各至少 1 列（行）且分隔条正好 1 列（行） | 实现 |
| 比例越界 | 先钳到 `[0.1, 0.9]`（或自定义上下限）再算分界 | `clamp_split_ratio` |
| 左右分栏退化 | `width < 3` 或 `height <= 0`：`first_` 与 `second_` 都给 `{area.x, area.y, 0, 0}` | 实现 |
| 上下分栏退化 | `height < 3` 或 `width <= 0`：同样给 `{area.x, area.y, 0, 0}` | 实现 |
| 坐标保持 | 产出矩形沿用 `area` 的原点，比例侧与余下侧都以 `area.x` / `area.y` 起算 | 实现 |
| 浮点截断 | 宽高乘比例后向零取整（`static_cast<int>`），与反哺前项目侧行为逐位一致 | 实现 |

> ⚠️ 退化分支给的是零尺寸矩形而不是原矩形，调用方要判空跳过绘制；`rect::is_empty()` 对宽或高为 0 都返回 `true`。

## 6. 完整示例

```cpp
#include "UI/Terminal/layout.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    const rect main_area{0, 1, 80, 22};
    const SplitBounds split = split_bounds(main_area, 0.11f);
    std::cout << split.first_.width << " " << split.second_.width << "\n";   // 8 71
    std::cout << (split.second_.x == split.first_.x + split.first_.width + 1) << "\n";  // 1

    const SplitBounds column = split_bounds(rect{0, 0, 40, 20}, 0.5f,
                                            split_axis::top_bottom);
    std::cout << column.first_.height << " " << column.second_.height << "\n";  // 10 9

    const SplitBounds degenerate = split_bounds(rect{0, 0, 2, 5}, 0.5f);
    std::cout << degenerate.first_.width << "\n";  // 0
    return 0;
}
```

预期输出：

```text
8 71
1
10 9
0
```

> 示例未编译运行，输出按源码推导。

## 7. 常见问题

**为什么不用 `terminal_split_panel`？** `split_panel` 走控件树、渲染时覆盖子 bounds 且不恢复，还要求子件是 `terminal_widget`；本模块给的是每帧可重算的纯几何，独立类（如 `list_view`）与回调式页内容区都能直接收 `rect`。选型对照见 [examples/灵枢 tui.md](../../examples/灵枢/tui.md) 第 5 章。

**比例想改到别的区间怎么办？** `clamp_split_ratio` 支持传自定义上下限；`split_bounds` 内部用默认口径，需要自定义区间时先自行钳制再传入一个已在区间内的比例。

**分隔条算谁的？** 都不算：左右分栏时 `first_.width + 1 + second_.width == area.width`，分隔条列由调用方自己画（灵枢画 `│`）。

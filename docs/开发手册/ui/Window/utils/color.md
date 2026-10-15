# color 模块手册

> 模块文件：include/UI/Window/utils/color.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：颜色工具函数（兼容层），提供线性插值与 ABGR 打包/解包；`color` 类型定义在 core/ui_types.h。
> 交叉链接：[core/ui_types.md §3](../core/ui_types.md)、[core/style.md §3](../core/style.md)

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
> 1. `color_utils::lerp(a, b, t)` 对 t 不做钳制。t 超出 [0, 1] 时各通道计算结果越出 [0, 255]，`static_cast<uint8_t>` 的截断行为不可依赖，调用方必须自行保证 t 在 [0, 1]。
> 2. 本头文件是兼容层，`color` 类型不在此定义，需引用 core/ui_types.h 才有完整类型。

## 1 模块定位

`color.h` 只提供 `ui::color_utils` 命名空间下的三个内联函数，处理颜色插值与 32 位 ABGR 打包。类型定义、`from_hex`、`from_rgba` 等构造逻辑都在 [core/ui_types.md §3](../core/ui_types.md)。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_types.md](../core/ui_types.md) | `color` 结构定义 | 依赖其 r/g/b/a 字段（uint8_t） |
| [core/style.md](../core/style.md) | 样式颜色 | 可用 `lerp` 做主题过渡 |

设计要点：

1. 纯函数集合，无状态、无副作用。
2. 兼容层定位，历史上独立的 color 工具并入本命名空间，类型本体已上移。

## 2 引入方式与依赖

```cpp
#include <UI/Window/utils/color.h>
```

头文件内部引入树：

```text
color.h
└── #include "../core/ui_types.h"   → include/UI/Window/core/ui_types.h（color 类型）
```

无标准库依赖，无链接依赖（全部内联）。

## 3 类型定义

本模块不定义新类型。使用到的 `color` 结构（定义于 core/ui_types.h）：

| 字段 | 类型 | 说明 |
|---|---|---|
| r / g / b / a | `uint8_t` | 四通道，0 至 255 |

## 4 API 参考

### 4.1 `inline color lerp(const color& a, const color& b, float t)`

| 参数 | 类型 | 说明 |
|---|---|---|
| a | `const color&` | 起点色（t = 0） |
| b | `const color&` | 终点色（t = 1） |
| t | float | 插值系数，不做钳制 |

- 返回值：逐通道 `static_cast<uint8_t>(a.ch + (b.ch - a.ch) * t)`，alpha 通道同样插值。
- 处理流程：r/g/b/a 四通道各按一次线性插值，组成新 `color` 返回。

### 4.2 `inline uint32_t to_abgr(const color& c)`

| 参数 | 类型 | 说明 |
|---|---|---|
| c | `const color&` | 待打包颜色 |

- 返回值：`0xAABBGGRR` 布局的 32 位整数。alpha 占最高 8 位，b、g、r 依次向低字节排列。
- 计算式：`(a << 24) | (b << 16) | (g << 8) | r`。

### 4.3 `inline color from_abgr(uint32_t abgr)`

| 参数 | 类型 | 说明 |
|---|---|---|
| abgr | `uint32_t` | `0xAABBGGRR` 布局整数 |

- 返回值：最低字节到 r，其次 g、b，最高字节到 a。与 `to_abgr` 互逆。

## 5 行为详解

### 5.1 打包布局对照

| 位段 | 31..24 | 23..16 | 15..8 | 7..0 |
|---|---|---|---|---|
| `to_abgr` 输出 | a | b | g | r |
| `from_abgr` 输入 | a | b | g | r |

`to_abgr` 与 `from_abgr` 对同一颜色往返结果一致。

### 5.2 lerp 的边界

| t 取值 | 结果 |
|---|---|
| 0 | 等于 a |
| 1 | 等于 b |
| (0, 1) | 通道线性插值并截断小数 |
| < 0 或 > 1 | 通道值越界，`uint8_t` 转换行为不可依赖 |

浮点小数部分直接截断（向零取整），与四舍五入的插值结果相差不到 1。

## 6 旧版兼容接口

本文件整体是兼容层，函数为现行接口，无 deprecated 标注。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

```cpp
#include <UI/Window/utils/color.h>
#include <cstdio>

int main() {
    ui::color a{0, 0, 0, 255};
    ui::color b{255, 255, 255, 255};
    ui::color mid = ui::color_utils::lerp(a, b, 0.5f);   // {127, 127, 127, 255}

    uint32_t packed = ui::color_utils::to_abgr(mid);     // 0xFF7F7F7F
    ui::color back = ui::color_utils::from_abgr(packed); // 与 mid 一致
    std::printf("%u %u %u %u\n", back.r, back.g, back.b, back.a);
    return 0;
}
```

## 8 常见问题

**`lerp` 传入 1.5 会怎样？**
各通道结果按 `a + (b-a)*1.5` 计算后强转 `uint8_t`，越出 [0, 255] 的值转换行为不可依赖。插值系数请钳制在 [0, 1] 再传入。

**`to_abgr` 和 `from_hex` 的字节顺序一样吗？**
不一样。`to_abgr` 产出 `0xAABBGGRR`（r 在最低字节），core/ui_types.h 的 `from_hex` 按 `0xRRGGBBAA` 一类的十六进制文本语义解析。混用前先确认目标 API 的布局，往返请固定用 `to_abgr`/`from_abgr` 配对。

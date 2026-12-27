# metrics_timer

> 模块文件：`include/rhi/debug/metrics_timer.h`（声明，R1b 新增） / 无独立 `.cpp`
> 职责：定义 `cpu_timer`、`frame_time_recorder`（**纯标准库**，零 GL 依赖）。
> 交叉链接：[rhi 分支总览](../README.md) · [gpu_timer](gpu_timer.md) · 方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md` §7.1 偏差台账

## 1. 模块定位

`cpu_timer` / `frame_time_recorder` 原本住在 `gpu_timer.h` 里，而 `gpu_timer.h` 是
**GL 专用**头（`#include "../opengl/gl_utils.h"` → `glew_init.h:7` → `<GL/glew.h>`）。
`statistics.h` 用到这两个类却没包含它们 ⇒ R0 探针报
`statistics.h(368,15) error C3646: "frame_timer"` 等 13 条。直接补
`#include "gpu_timer.h"` 会把 GL 硬依赖传染进统计类（实测无 GL 构建 C1083），
所以把这 119 行纯标准库内容拆到本头。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| 计时工具 | CPU 计时与帧时间统计 | `statistics.h` 直接包含本头；`gpu_timer.h` 保留 GL 专用部分 |

## 2. 引入方式与依赖

```cpp
#include <rhi/debug/metrics_timer.h>
```

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `<chrono>` `<cstdint>` `<cstddef>` `<deque>` | 标准库 |
| `#include` | `rhi_debug_config.h` | 宏层（`DSWY_RHI_DEBUG_ENABLE` 的唯一定义点，须在 `#if` 之前） |

**不含** `GL/glew.h`、不含 `../opengl/*`、不含 `message/print.hpp`。

## 3. 类型定义

### `cpu_timer`

`begin()` / `end()` / `get_elapsed_time_ns()` / `get_elapsed_time_ms()` / `get_elapsed_time_us()`。
注意 `get_elapsed_time_ns()` 在计时未结束（`started == true`）时返回 0。

### `frame_time_recorder`

`record_frame(double)` / `get_average_frame_time()` / `get_average_fps()` /
`get_min_frame_time()` / `get_max_frame_time()` / `get_frame_times()` / `clear()` /
`get_frame_count()`。默认保留最近 60 帧（环形，超出即 `pop_front`）。

## 4. 行为详解

- 本头受**整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹**：关闭态（`DSWY_RHI_DEBUG_ENABLE=0`）不产生任何类型/符号。
- **ODR 硬约束**：这两个类只能有一个定义点。`gpu_timer.h` 里已删除副本并改为
  `#include "metrics_timer.h"` —— 两处各留一份会在合并 TU 里炸 C2011（R0 实测）。

## 5. 常见问题

**为什么不能直接让 `statistics.h` 包含 `gpu_timer.h`？**  
会把 GL 硬依赖传染进统计类，无 GL 构建直接 C1083（R0 实测）。

## 待确认清单

无。

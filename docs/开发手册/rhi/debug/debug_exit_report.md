# debug_exit_report

> 头文件：`include/rhi/debug/debug_exit_report.h`｜R2 新增（2026-12-01）
> 方案：`docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md` §6 R2 任务 2 + §1 硬约束 C6

## 1. 模块定位

RHI 调试层的**退出报告**：在调试上下文析构或显式 `shutdown()` 时，汇总一份运行期统计并输出。

整头受 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 —— 关闭态不产生任何类型、函数、字符串（C3）。

## 2. 引入方式与依赖

```cpp
#include <rhi/debug/debug_exit_report.h>
```

依赖：`rhi_debug_config.h`（宏层，无条件）、`statistics.h`、`debug_resource.h`、`perf_timeline.h`。全部只含标准库，零后端依赖。

## 3. 硬约束 C6：退出期不得走 message

历史事故：退出期 message 模块静态析构竞态导致 `0xC0000409` / `0xC00005`。因此本模块：

| 禁止 | 说明 |
|---|---|
| `print()` / 任何 `MES::` 入口 | 退出期不碰 message 模块 |
| `atexit` | 回调顺序不可控，会把报告拖到静态析构之后 |
| `std::cout` / `std::cerr` | 走 C 流，避免 iostream 静态对象的析构顺序问题 |

实际使用的只有 `<cstdio>`：`vsnprintf` / `fwrite` / `fputs` / `fflush` / `fopen` / `fclose`，外加 `getenv`。

## 4. API 参考

### `struct exit_report_snapshot`

| 字段 | 类型 | 含义 |
|---|---|---|
| `frame_count` | `uint64_t` | 统计到的总帧数 |
| `average_frame_time_ms` | `double` | 平均帧时（毫秒） |
| `average_fps` | `double` | 平均 FPS |
| `gpu_time_ms` | `double` | 最近一次采集到的 GPU 时间 |
| `cpu_time_ms` | `double` | 最近一次帧的 CPU 时间 |
| `timeline_available` | `bool` | GPU 时间轴是否可用（不可用时如实报 false，**不伪造**） |
| `timeline_backend` | `const char*` | 时间轴后端名（`"dx12"` / `"gl"` / `"vk"` / `"none"`） |
| `buffer_count` / `texture_count` / `shader_count` / `pipeline_count` / `framebuffer_count` | `uint64_t` | 资源计数 |
| `leak_count` | `size_t` | 泄漏检查：未释放条目数 |
| `ok` | `bool` | 快照是否取到 |

### 函数

| 函数 | 说明 |
|---|---|
| `exit_report_snapshot collect_exit_report_snapshot()` | 采集当前数据快照。不打印、不阻塞、可在任意线程调用 |
| `bool write_exit_report_once()` | 输出一次报告。**幂等**：返回 `true` = 本次真正输出，`false` = 已输出过或输出失败 |

## 5. 输出目标与格式

| 条件 | 目标 |
|---|---|
| 未设 `DSWY_RHI_DEBUG_REPORT` | `stderr` |
| 设了 `DSWY_RHI_DEBUG_REPORT=<路径>` | `fopen(path, "ab")` 追加写的显式文件句柄 |

格式（实测输出）：

```
========== RHI 调试层退出报告 ==========
[frames] 总帧数=0 平均帧时=0.000 ms 平均FPS=0.00
[gpu-timeline] available=false backend=none gpu_time=0.000 ms cpu_time=0.000 ms
[resources] buffer=0 texture=0 shader=0 pipeline=0 framebuffer=0
[leaks] unreleased=0 (clean)
======================================
```

## 6. 触发时机与幂等

`rhi::debug::debug_context` 的两条路径都会调用 `write_exit_report_once()`：

1. `shutdown()` — 在 `inner->shutdown()` **之前**（资源计数才是关闭前的真实值）；
2. 析构 — 在最前（此刻 `inner` 仍存活）。

静态布尔闸门保证「shutdown + 析构」只打一份。

## 7. 已知限制

| 项 | 说明 |
|---|---|
| 覆盖面 | 挂在 `debug_context` 析构/`shutdown`，进程 `_exit` 或崩溃时无报告。不用 `atexit` 是 C6 的要求 |
| `framebuffer` 计数恒 0 | `resource_tracker::resource_statistics` 结构没有 framebuffer 分类，**如实留 0**，不是漏采 |
| GPU 时间轴 | GL/VK 当前无真实时间轴（方案 §3「明确不做」），`available=false` 是正确结果 |

## 8. 相关

- [debug_layer.md](debug_layer.md) — 退出报告的触发方
- [statistics.md](statistics.md) — 帧统计来源
- [debug_resource.md](debug_resource.md) — 资源计数与泄漏检查来源
- [perf_timeline.md](perf_timeline.md) — GPU 时间轴来源

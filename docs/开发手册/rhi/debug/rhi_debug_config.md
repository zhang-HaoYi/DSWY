# rhi_debug_config

> 模块文件：`include/rhi/debug/rhi_debug_config.h`（**宏层**，R1a 新增） / 无独立 `.cpp`
> 职责：定义 `DSWY_RHI_DEBUG_ENABLE`、`debug_level`、`should_log` 等实体与 `RHI_TRACE` / `RHI_DEBUG_*` 全部宏体。
> 交叉链接：[rhi 分支总览](../README.md) · [本分支开关与旁路映射表](README.md) · [debug_macros](debug_macros.md) · 方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md` §4 / §6 R1、`docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md` §6 T2

## 目录

1. [模块定位：两层头分工](#1-模块定位两层头分工)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [缺省派生链](#3-缺省派生链)
4. [API 参考](#4-api-参考)
5. [R4 计数/计时设施（仅启用态）](#5-r4-计数计时设施仅启用态)
6. [包含序规则与调用点纪律](#6-包含序规则与调用点纪律)
7. [关闭态零成本口径（C3）](#7-关闭态零成本口径c3)
8. [常见问题](#8-常见问题)

## 1. 模块定位：两层头分工

rhi 调试层的头分两层（R0 修复审查轮实验裁定，方案 §4）：

| 层 | 头 | 是否被整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 |
|---|---|---|
| **宏层（永远编译）** | `rhi_debug_config.h` | **不包裹** —— 它自己就是开关 |
| 兼容壳 | `debug_macros.h`（只有一句 include） | 不包裹（无实体可消） |
| **重头** | `profiler.h`、`statistics.h`、`frame_history.h`、`debug_device.h`、`debug_resource.h`、`debug_layer.h`、`resource_viewer.h`、`buffer_inspector.h`、`texture_preview.h`、`gpu_timer.h`、`metrics_timer.h` | **整头包裹**（R1b 落地） |
| 例外 | `perf_timeline.h` | **不包裹**，由自有开关 `DSWY_PERF_TIMELINE` 控制（T1 契约；被 `dx12_perf_timeline.h`、`dx12_backend_register.cpp`、`profile_layer.cpp` 真实包含，叠加包裹会在 `DSWY_PERF_TIMELINE=1 && DSWY_RHI_DEBUG_ENABLE=0` 时把其 `#if` 段打残成 C2039） |

宏层允许四类依赖：标准库 + `../../message/print.hpp` + 中立头 `../../debug/debug_config.hpp` + 零依赖纯头 `../../debug/env.hpp`（T3 统一 env 解析，仅开启态包含）。
**不含任何 `AI/` 头**（C1），`DSWY_RHI_DEBUG_ENABLE` 也不由 AI 头派生。

## 2. 引入方式与依赖

```cpp
#include <rhi/debug/rhi_debug_config.h>
```

| 构型 | 拉入的 include |
|---|---|
| `DSWY_RHI_DEBUG_ENABLE=0` | `../../debug/debug_config.hpp`（中立头，零依赖）+ 标准头 —— **不拉 `print.hpp`** |
| `DSWY_RHI_DEBUG_ENABLE=1` | 上者 + `<atomic>` `<chrono>` `<cstdint>` `<sstream>` `<string>` `<string_view>` + `../../debug/env.hpp` + `../../message/print.hpp`（T3 起多拉统一 env 纯头；R4 起多拉三个标准头：`<atomic>`/`<chrono>`/`<cstdint>`） |

## 3. 缺省派生链

```
cmake/Variables.cmake（T2 唯一入口）
    DSWY_DEBUG_LAYER=ON ⇒ 全局 -DDSWY_V3_PROFILE=1
include/debug/debug_config.hpp      中立主开关（唯一定义点）
    #ifndef DSWY_V3_PROFILE
    #  define DSWY_V3_PROFILE   _DEBUG ? 1 : 0     ← 沿用 AI 旧名（缺省）
    #define DSWY_DEBUG_PROFILE  DSWY_V3_PROFILE    ← 严格派生，无覆盖口
include/debug/debug_config.hpp（统合登记 + 别名区）
    #if defined(RHI_DEBUG_ENABLE)
    #  error "RHI_DEBUG_ENABLE 禁止外部覆盖，请走 -DDSWY_DEBUG_LAYER=ON"   ← 旧名封口
    #endif
    #ifndef DSWY_RHI_DEBUG_ENABLE
    #  ifdef MYLIB_RHI_DEBUG_ENABLE
    #    define DSWY_RHI_DEBUG_ENABLE MYLIB_RHI_DEBUG_ENABLE
    #  else
    #    define DSWY_RHI_DEBUG_ENABLE DSWY_DEBUG_PROFILE      ← 派生
    #  endif
    #endif
    ... #if DSWY_RHI_DEBUG_ENABLE != DSWY_DEBUG_PROFILE → #error ← 等值不变量
include/rhi/debug/rhi_debug_config.h
    只消费 DSWY_RHI_DEBUG_ENABLE；旧别名 RHI_DEBUG_ENABLE 由 debug_config.hpp 别名区映射
```

- 改 `include/debug/debug_config.hpp` **一处**，AI 侧调试层与 rhi 调试层同时开/关；
- **覆盖口（T2，C2 联动不变量）**：旧名 `RHI_DEBUG_ENABLE` 被外部定义（命令行 -D 或上层头私带）
  仍直接编译期 `#error`，提示改走统一入口 `-DDSWY_DEBUG_LAYER=ON`；规范名
  `DSWY_RHI_DEBUG_ENABLE` 可在命令行给出，但必须与 `DSWY_DEBUG_PROFILE` 同值且只接受 0/1，
  否则在 `debug_config.hpp` 末尾触发 `#error`（例如 Release 且 debug_layer=OFF 时
  `-DDSWY_RHI_DEBUG_ENABLE=0` 合法，`=1` 会因不等值报错）。因此
  `DSWY_RHI_DEBUG_ENABLE == DSWY_DEBUG_PROFILE == DSWY_V3_PROFILE` 结构性成立；
- 只接受 0/1，写错值是编译期 `#error`，不会静默当成「未定义」；
- 两态取值：**Release 缺省 0 / Debug 缺省 1**（`_DEBUG` 由 /MDd、/MTd、/LDd 定义）；
  Release 下要开态必须配置入口 `DSWY_DEBUG_LAYER=ON`。

## 4. API 参考

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool should_log(debug_level level)` | level | `bool` | **必须是真 inline 函数**（见 §6 反证前提） |
| `void set_debug_level(debug_level level)` | level | `void` | 关闭态只赋值，不打印 |
| `debug_level get_debug_level()` | 无 | `debug_level` | |
| `bool is_debug_enabled()` | 无 | `bool` | 开启态恒 `true`、关闭态恒 `false` |
| `void trace_write(MES::print_type, std::string_view, std::string_view)` | — | `void` | 仅开启态存在；一次分配落地 |
| `debug_level debug_level_from_env()` | 无 | `debug_level` | 仅开启态；读 `DSWY_DEBUG_LOG_LEVEL`，非法值回退 info |
| `debug_level refresh_debug_level_from_env()` | 无 | `debug_level` | 仅开启态；重读 env 并刷新当前级别 |
| `MES::print_type to_print_type(debug_level)` | level | `MES::print_type` | 仅开启态；RHI_TRACE 出口按级别选类型 |

### 4.1 级别映射表（T3）

`RHI_TRACE` 出口不再把级别压平成 `MES::_log`，而是经 `to_print_type` 按级别携带类型：

| `debug_level` | `MES::print_type` | 说明 |
|---|---|---|
| `none` | `_log` | 中性映射，级别门先拦掉，不进 trace_write |
| `error` | `_err` | 错误 |
| `warning` | `_war` | 警告 |
| `info` | `_log` | 信息（旧实现的唯一出口） |
| `verbose` | `_inf` | 详细跟踪 |
| `all` | `_log` | 中性映射，verbose 门已先放行 |

`DSWY_DEBUG_LOG_LEVEL` 在静态初始化期由 `debug_level_from_env()` 求值一次；运行期切换显式调用 `refresh_debug_level_from_env()`。解析走 [debug/env.md](../../debug/env.md) 的 `env_canonical`，真值表不另立一套。

宏：`RHI_TRACE(level, expr)`、`RHI_DEBUG_LOG/WARN/INFO/VERBOSE/ERROR`、
`RHI_DEBUG_API_CALL(api_name)`、`RHI_DEBUG_RESOURCE_CREATE/DESTROY`。

- 开启态：`expr` 只在通过级别检查**之后**才求值（在 `if` 体内）⇒ 级别不够时不拼串；
- 关闭态：全部 `((void)0)`，实参不进 AST。
- R1a 修正：`RHI_DEBUG_ERROR` 补了 `error` 级门（原先无门无条件求值）；
  `RHI_DEBUG_API_CALL` 去掉死可变参；宏体改 `string_view` 拼接，每次调用从 2 次分配降到 1 次。

## 5. R4 计数/计时设施（仅启用态）

R4（2026-12-02，方案 §6 R4）在**开启态专属块**（`#if DSWY_RHI_DEBUG_ENABLE` 内）追加了
追踪输出的计数/计时设施；关闭态整段不存在，不产生任何类型/符号/字符串。

| API | 返回 | 说明 |
|---|---|---|
| `trace_readout read_trace_stats()` | `{call_count, estimated_bytes, accumulated_ns}` | 读累计读数：`trace_write` 调用数、估算字节（前缀+行体+换行）、`trace_write` 自身累计耗时 |
| `void reset_trace_stats()` | — | 清零三个计数器（A/B 驱动端进入采样窗口前调用） |

- **计数通道唯一**：`RHI_TRACE` 家族（含 `RHI_DEBUG_*`、`RHI_DEBUG_RESOURCE_*`）的
  唯一 print 通道是 `trace_write`，其内部带 3 个 relaxed 原子增量
  （`trace_stats_aggregate`：`call_count` / `estimated_bytes` / `accumulated_ns`）——
  计它即等于计全部追踪输出；
- **调用点纪律同样适用**：这组函数是开启态专属实体，调用点必须 `#if DSWY_RHI_DEBUG_ENABLE`
  门控（同重头形态），产品代码不得非门控直调；
- **C9 口径**：计数器自身有开销（2 次时钟读取 + 3 次 relaxed 原子读改写/次调用），
  A/B 报告把「none/verbose 差值」与「计数器自身开销」单列，见
  `build/_r4/r4_report.md`；
- 估算字节与日志文件侧字节的换算关系：文件侧每行还带时间戳/线程号/通道前缀包装，
  实测比值见 R4 报告的交叉核对节。

## 6. 包含序规则与调用点纪律

**包含序（硬性）**：任何写 `RHI_TRACE(...)` 的头必须**自己直接、无条件**包含本头。
不能靠重头间接带入 —— `statistics.h` 根本不包含 `debug_macros.h`，靠间接带入在
E0/E1 **两态都编不过**（C2065 `verbose`、C3861 `RHI_TRACE`）。

**两类调用点纪律（实测，二者不可混）**：

| 调用点种类 | 是否写 `#if DSWY_RHI_DEBUG_ENABLE` |
|---|---|
| `RHI_TRACE` / `RHI_DEBUG_*`（宏层） | **不写** —— 关闭态展开为 `((void)0)` |
| 重头类型 / 函数（`render_statistics`、`statistics_collector`、`profiler`、`frame_history` …） | **必须写** —— 关闭态整头消失，不门控直接 C2039/C3861 |

**重头包裹的形状**（照 `profile_layer.cpp:13` 与 R0 overlay）：`#pragma once` → 无条件
`#include "rhi_debug_config.h"` → `#if DSWY_RHI_DEBUG_ENABLE` → 把 `#include` 块与
`namespace` 开闭**一起**包进去 → `#endif`。只包 namespace 内部会括号失衡（C1075）。

## 7. 关闭态零成本口径（C3）

关闭态（`DSWY_RHI_DEBUG_ENABLE=0`）必须做到：

1. **字符串层 = 0（无论门控与否）**：`[RHI_DEBUG]`、`调试级别设置为`、`[RHI_API]`、
   `[RHI_RESOURCE]`、各采样串在 obj 内 **0 命中**；
2. **重头类型/函数/符号 = 0**：`rhi::debug::`、`@debug@rhi@@` 在**门控调用形态**的 TU 内 **0 命中**；
3. **同 obj 内外部链接对照串必须 >0**：否则「0 命中」无法与「检索失效」区分
   （只 include 不调用的探针是**假绿反例**：两态都读 0，什么都没测到）；
4. **开启态同 TU 串与符号 >0**：证明不是删代码冒充关闭。

**C3 符号层裁定（父裁定，2026-12-01）**：

- 关闭态**字符串必须 0**，无论调用点门控与否；
- 符号层按「**产品真实形态**」验：`RHI_TRACE` 零 `#if` + 重头调用点门控；
- **非门控直调宏层 inline 实体**（`should_log`/`set_debug_level`/`get_debug_level`/`is_debug_enabled`）
  残留**少量符号不判 FAIL** —— 这是刻意设计：`should_log` 必须是真函数，
  否则「关闭态符号 = 0」就成了「本来就不存在」的套套逻辑，证不出宏真的没引用它；
- **产品代码禁止新增**非门控直调这四个宏层实体的调用点。

实测基线（`build/_r1b/out/`，R1b 真实调用 TU `r1b_realcall`）：

| 构型/态 | obj 字节 | `[RHI_DEBUG]` | `调试级别设置为` | `should_log` | `@debug@rhi@@` | 对照串 |
|---|---:|---:|---:|---:|---:|---:|
| Release E0 | 11868 | 0 | 0 | 0 | 0 | 1/1/1 |
| Release E1 | 373271 | 2 | 1 | 1 | 1158 | 1/1/1 |
| Debug E0 | 292593 | 0 | 0 | 0 | 0 | 1/1/1 |
| Debug E1 | 1165746 | 3 | 1 | 4 | 1887 | 1/1/1 |

## 8. 常见问题

**为什么宏层在关闭态还要保留 `should_log` 等实体？**  
两个原因：① C3 反证的前提（见 §6）；② 跨轮优雅降级 —— 重头引用它们，
删掉会让两态报错集从 R0 基线 5 条涨到 22 条。

**外部 `-DDSWY_RHI_DEBUG_ENABLE=1`（或 `=0`）会怎样？**
- 旧名 `-DRHI_DEBUG_ENABLE=...`：始终编译期 `#error`（T2 封死的旧覆盖口）。
- 规范名 `-DDSWY_RHI_DEBUG_ENABLE=0|1`：与 `DSWY_DEBUG_PROFILE` 同值且为 0/1 时允许
  （例如 Release 且 debug_layer=OFF 时 `=0` 与派生值一致，不报错）；不等值或非 0/1 时
  编译期 `#error`。推荐仍走统一入口 `-DDSWY_DEBUG_LAYER=ON`
  （`cmake/Variables.cmake`），全部旁路开关见[统一映射表](README.md)。

**`DSWY_DEBUG_LOG_LEVEL` 怎么生效？**  
仅开启态消费：进程启动读一次 none/error/warning/info/verbose/all，非法值回退 info；运行期用 `refresh_debug_level_from_env()` 重读。关闭态无输出路径，不解析该 env。

**为什么关闭态不拉 `print.hpp`？**  
`print.hpp` 拖进 `<mutex>/<thread>/<filesystem>/<chrono>/<map>/<sstream>/<fstream>`，
而 R3 要把本头加进 6+ 个 `dx12_*.h`。关闭态没有任何 print 调用路径 ⇒ 整段关掉，
关闭构型的包含图零变化。

**与 `DSWY_PERF_TIMELINE` 什么关系？**  
无关且并存：本头管 `DSWY_RHI_DEBUG_ENABLE`（rhi 调试层），`DSWY_PERF_TIMELINE`（GPU 时间轴）
统合登记在 `include/debug/debug_config.hpp`，`perf_timeline.h` 只消费不自行派生；两者互不包裹。

## 待确认清单

- R2 接线后需补链接期验证（`resource_tracker` 单例静态析构顺序、`debug_device` 包装后
  `dynamic_cast<dx12_device*>` 是否仍成立，方案 C7）。

# debug_macros

> 模块文件：`include/rhi/debug/debug_macros.h`（**兼容壳**，R1a 起无实体） / 无独立 `.cpp`
> 职责：把宏层 `rhi_debug_config.h` 带进来，保持旧包含路径与旧名字继续可用。
> 交叉链接：[rhi 分支总览](../README.md) · [rhi_debug_config](rhi_debug_config.md) · 方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md` §6 R1

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

**R1a 起，本头是「实体已迁走、只留兼容 include」的空壳**：文件只有 `#pragma once` +
`#include "rhi_debug_config.h"` + 注释，**零宏定义、零类型定义、零函数定义**。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| 包含路径 | 无条件把宏层 `rhi_debug_config.h` 引入 | 所有实体（开关、`debug_level`、`should_log`、`RHI_TRACE`、`RHI_DEBUG_*`）的**唯一定义点**在宏层 |

设计要点：

- 这是**迁移**，不是转发：本头必须删净原实体。若只加一句 `#include` 而保留原实体，
  同一 TU 会炸 10 条 C2011/C2084（`debug_level` 类型重定义、`should_log`/`set_debug_level`/
  `get_debug_level` 已有主体）—— R0 修复审查轮实测。
- 本头**不做**整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹：包裹的意义是「关闭态让类型/函数/字符串消失」，
  而本头已经没有可消失的东西；而且一旦包裹，宏层就会失去无条件的引入路径。

## 2. 引入方式与依赖

引入路径（新旧两种写法等价，旧路径保留兼容）：

```cpp
#include <rhi/debug/debug_macros.h>      // 兼容壳（旧名）
#include <rhi/debug/rhi_debug_config.h>  // 直接引宏层（推荐，见包含序规则）
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `rhi_debug_config.h` | 宏层（实体所在） |

`print.hpp` 现在**只在开启态**由宏层引入（关闭态一个 include 都不拉）。

## 3. 类型定义

本头不定义任何类型。`rhi::debug::debug_level` 等由
[rhi_debug_config](rhi_debug_config.md) 定义，此处仅列出供查阅：

### `debug_level`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 不输出任何调试信息 |
| `error` | `1` | 仅输出错误 |
| `warning` | `2` | 输出错误和警告 |
| `info` | `3` | 输出错误、警告和信息 |
| `verbose` | `4` | 输出所有调试信息（包括详细跟踪） |
| `all` | `5` | 输出所有可能的调试信息 |

## 4. API 参考

本头不提供 API。下列名字在包含本头后**照旧可用**（定义点已移到宏层，名字与语义不变）：

| 名字 | 说明 |
|---|---|
| `DSWY_RHI_DEBUG_ENABLE` | 主开关（缺省派生自 `DSWY_DEBUG_PROFILE`） |
| `rhi::debug::debug_level` / `current_debug_level` | 运行期级别 |
| `rhi::debug::should_log` / `get_debug_level` / `set_debug_level` / `is_debug_enabled` | 级别查询与设置 |
| `RHI_TRACE` / `RHI_DEBUG_LOG` / `RHI_DEBUG_WARN` / `RHI_DEBUG_INFO` / `RHI_DEBUG_VERBOSE` / `RHI_DEBUG_ERROR` | 懒求值追踪宏 |
| `RHI_DEBUG_API_CALL` / `RHI_DEBUG_RESOURCE_CREATE` / `RHI_DEBUG_RESOURCE_DESTROY` | API / 资源追踪宏 |

> `RHI_DEBUG_API_CALL` 的可变参 `...` 已去掉（全仓 47 处调用无一传第二参的死参数）。

## 5. 行为详解

- 关闭态（`DSWY_RHI_DEBUG_ENABLE=0`）：所有 `RHI_DEBUG_*` / `RHI_TRACE` 宏展开为 `((void)0)`，
  实参（含字符串字面量与拼接）整段不进 obj；`set_debug_level` 只做赋值，**不产生**
  `[RHI_DEBUG] 调试级别设置为` 字符串。
- 包含序规则（硬性）：任何写 `RHI_TRACE(...)` 的头**必须自己直接、无条件**包含
  `rhi_debug_config.h`，不能指望经过本头或任何重头间接带入。
- 调用点纪律：`RHI_TRACE` 调用点**不写 `#if`**；重头类型/函数调用点**必须写 `#if DSWY_RHI_DEBUG_ENABLE`**。

| 项目 | 约定 |
|---|---|
| 线程 | `current_debug_level` 是普通 inline 变量，跨线程读写不做同步约定 |
| 资源 | 无 |

## 6. 常见问题

**为什么本头几乎是空的？**  
因为它已经是壳。实体在 `rhi_debug_config.h`；保留旧路径是为了不改动既有包含者。

**为什么关闭态还会看到少量 `@debug@rhi@@` 符号？**  
若调用点**不加 `#if`** 直接调 `should_log`/`set_debug_level` 这类两态都存在的宏层
inline 实体，关闭态会留下少量符号 —— 这是刻意设计（`should_log` 必须是真函数，
否则「关闭态符号 = 0」就无法反证宏真的没引用它）。**字符串层在两种形态下都是 0。**

## 待确认清单

无。

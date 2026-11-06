# fence_wait_counter

> 模块文件：`src/rhi/fence_wait_counter.cpp`（实现文件，无独立头文件）
> 职责：提供 note_fence_wait、add_fence_wait_us、set_current_fence_wait_kind、current_fence_wait_kind、fence_wait_count 等函数。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`src/rhi/fence_wait_counter.cpp` 的职责是：提供 note_fence_wait、add_fence_wait_us、set_current_fence_wait_kind、current_fence_wait_kind、fence_wait_count 等函数。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| 类型 / 函数 | 声明、常量与轻量辅助逻辑 | 具体行为由实现文件或后端实现 |

设计要点：

- 以实现文件中的函数和内部状态为主。

## 2. 引入方式与依赖

引入路径：

该文件是实现文件，不作为用户侧头文件引入。

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `rhi/types.h` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |

链接目标：`mylib_rhi`。

## 3. 类型定义

本文件未定义公开枚举、结构体或常量。

## 4. API 参考

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void note_fence_wait()` | 无 | `void` | 未提供说明 |
| `void note_fence_wait(fence_wait_kind kind)` | kind: fence_wait_kind | `void` | 未提供说明 |
| `void add_fence_wait_us(fence_wait_kind kind, uint64_t us)` | kind: fence_wait_kind, us: uint64_t | `void` | T5-R0：在次数记账旁追加该次等待的耗时（fence_wait_elapsed 析构调用） |
| `void set_current_fence_wait_kind(fence_wait_kind kind)` | kind: fence_wait_kind | `void` | 未提供说明 |
| `fence_wait_kind current_fence_wait_kind()` | 无 | `fence_wait_kind` | 未提供说明 |
| `uint64_t fence_wait_count()` | 无 | `uint64_t` | 未提供说明 |
| `uint64_t fence_wait_count(fence_wait_kind kind)` | kind: fence_wait_kind | `uint64_t` | 未提供说明 |
| `uint64_t fence_wait_us()` | 无 | `uint64_t` | 未提供说明 |
| `uint64_t fence_wait_us(fence_wait_kind kind)` | kind: fence_wait_kind | `uint64_t` | 未提供说明 |
| `uint64_t fence_wait_ms()` | 无 | `uint64_t` | 未提供说明 |
| `uint64_t fence_wait_ms(fence_wait_kind kind)` | kind: fence_wait_kind | `uint64_t` | 未提供说明 |
| `void reset_fence_wait_count()` | 无 | `void` | 未提供说明 |

## 5. 行为详解

实现路径：

- `src/rhi/fence_wait_counter.cpp`

实现函数清单：

| 函数 | 返回 | 实现文件 |
|---|---|---|
| `void note_fence_wait()` | `void` | `src/rhi/fence_wait_counter.cpp` |
| `void note_fence_wait(fence_wait_kind kind)` | `void` | `src/rhi/fence_wait_counter.cpp` |
| `void add_fence_wait_us(fence_wait_kind kind, uint64_t us)` | `void` | `src/rhi/fence_wait_counter.cpp` |
| `void set_current_fence_wait_kind(fence_wait_kind kind)` | `void` | `src/rhi/fence_wait_counter.cpp` |
| `fence_wait_kind current_fence_wait_kind()` | `fence_wait_kind` | `src/rhi/fence_wait_counter.cpp` |
| `uint64_t fence_wait_count()` | `uint64_t` | `src/rhi/fence_wait_counter.cpp` |
| `uint64_t fence_wait_count(fence_wait_kind kind)` | `uint64_t` | `src/rhi/fence_wait_counter.cpp` |
| `uint64_t fence_wait_us()` | `uint64_t` | `src/rhi/fence_wait_counter.cpp` |
| `uint64_t fence_wait_us(fence_wait_kind kind)` | `uint64_t` | `src/rhi/fence_wait_counter.cpp` |
| `uint64_t fence_wait_ms()` | `uint64_t` | `src/rhi/fence_wait_counter.cpp` |
| `uint64_t fence_wait_ms(fence_wait_kind kind)` | `uint64_t` | `src/rhi/fence_wait_counter.cpp` |
| `void reset_fence_wait_count()` | `void` | `src/rhi/fence_wait_counter.cpp` |

实现未使用 `false` 或 `nullptr` 作为统一失败返回；读写接口按函数签名返回统计值、句柄或 `void`。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 实现使用原子计数或线程局部状态；具体内存序以实现文件为准 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**接口返回值如何理解？**  
按 API 表中的返回类型读取；源码未提供统一错误码。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


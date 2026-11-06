# rhi_utils

> 模块文件：`include/rhi/window/rhi_utils.h`（声明） / 无独立 `.cpp`
> 职责：定义 window_attachment 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/window/rhi_utils.h` 的职责是：定义 window_attachment 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `window_attachment` | 通过 win::window 基类指针统一操作，不暴露具体后端类型 | 具体后端或调用方按接口使用 |

设计要点：

- `window_attachment`：通过 win::window 基类指针统一操作，不暴露具体后端类型

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/window/rhi_utils.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `window.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct window_attachment`

通过 win::window 基类指针统一操作，不暴露具体后端类型

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `window` | `win::window*` | `nullptr` | 未提供说明 |

## 4. API 参考

### `window_attachment`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool is_valid() const` | 无 | `bool` | 检查附件是否有效 |
| `bool make_current() const` | 无 | `bool` | 使上下文成为当前 |
| `void swap_buffers() const` | 无 | `void` | 交换缓冲区 |
| `static window_attachment from_window(win::window* win)` | win: win::window* | `window_attachment` | 从 win::window 指针构造附件（通用方式） |
| `bool make_current() const { return window ? window->make_context_current() : false; }` | ) const { return window ? window->make_context_current(: ) const { return window ? window->make_context_current( | `bool` | 使上下文成为当前 |
| `bool done_current() const { return window ? window->release_context() : false; }` | ) const { return window ? window->release_context(: ) const { return window ? window->release_context( | `bool` | 解除当前上下文 |
| `void swap_buffers() const { if (window) { window->swap_buffers(); } }` | ) const { if (window) { window->swap_buffers(: ) const { if (window) { window->swap_buffers( | `void` | 交换缓冲区 |
| `win::window_framework_type get_framework() const { return window ? window->get_framework_type() : win::window_framework_type::none; }` | ) const { return window ? window->get_framework_type(: ) const { return window ? window->get_framework_type( | `win::window_framework_type` | 获取窗口框架类型 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::string framework_type_to_string(win::window_framework_type framework)` | framework: win::window_framework_type | `std::string` | 未提供说明 |
| `std::string backend_rendering_to_string(win::backend_rendering backend)` | backend: win::backend_rendering | `std::string` | 未提供说明 |
| `rhi::extents2d get_window_extents(win::window* window_handle)` | window_handle: win::window* | `rhi::extents2d` | 获取窗口大小 |
| `void get_window_scale_factor(win::window* window_handle, float& scale_x, float& scale_y)` | window_handle: win::window*, scale_x: float&, scale_y: float& | `void` | 获取窗口缩放因子 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


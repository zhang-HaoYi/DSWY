# context_manager

> 模块文件：`include/rhi/window/context_manager.h`（声明） / 无独立 `.cpp`
> 职责：定义 context_create_desc、context_manager 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/window/context_manager.h` 的职责是：定义 context_create_desc、context_manager 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `context_create_desc` | 上下文创建描述 | 具体后端或调用方按接口使用 |
| `context_manager` | 上下文管理器抽象接口 * * 负责 RHI 上下文的创建、管理和销毁 | 具体后端或调用方按接口使用 |

设计要点：

- `context_create_desc`：上下文创建描述
- `context_manager`：上下文管理器抽象接口 * * 负责 RHI 上下文的创建、管理和销毁

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/window/context_manager.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `string` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `context_creation_mode`

上下文创建模式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `headless` | `0` | 未提供说明 |
| `visible` | `1` | 未提供说明 |

### `struct context_create_desc`

上下文创建描述

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `title` | `std::string` | `"RHI"` | 未提供说明 |
| `width` | `int` | `800` | 未提供说明 |
| `height` | `int` | `600` | 未提供说明 |
| `mode` | `context_creation_mode` | `context_creation_mode::headless` | 未提供说明 |
| `opengl_major` | `int` | `4` | 未提供说明 |
| `opengl_minor` | `int` | `6` | 未提供说明 |
| `vsync` | `bool` | `true` | 未提供说明 |
| `resizable` | `bool` | `true` | 未提供说明 |

### `class context_manager`

上下文管理器抽象接口 * * 负责 RHI 上下文的创建、管理和销毁

无公开字段。

## 4. API 参考

### `context_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~context_manager() = default` | 无 | `析构` | 未提供说明 |
| `context_manager(const context_manager&) = delete` | const context_manager&: const context_manager& | `构造` | 未提供说明 |
| `context_manager& operator=(const context_manager&) = delete` | 无 | `见签名` | 未提供说明 |
| `context_manager(context_manager&&) = delete` | context_manager&&: context_manager&& | `构造` | 未提供说明 |
| `context_manager& operator=(context_manager&&) = delete` | 无 | `见签名` | 未提供说明 |
| `virtual bool initialize(const context_create_desc& desc) = 0` | desc: const context_create_desc& | `bool` | 初始化上下文 |
| `virtual void shutdown() = 0` | 无 | `void` | 关闭上下文 |
| `virtual void poll_events() = 0` | 无 | `void` | 轮询事件 |
| `virtual bool should_close() const = 0` | 无 | `bool` | 是否应关闭 |
| `virtual void swap_buffers() = 0` | 无 | `void` | 交换缓冲区 |
| `public: context_manager() = default` | 无 | `public:` | 未提供说明 |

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


# rhi

> 模块文件：`include/rhi/rhi.h`（声明） / 无独立 `.cpp`
> 职责：提供 create_context、create_context_with_fallback 等函数。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/rhi.h` 的职责是：提供 create_context、create_context_with_fallback 等函数。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| 类型 / 函数 | 声明、常量与轻量辅助逻辑 | 具体行为由实现文件或后端实现 |

设计要点：

- 以头文件声明为主，未引入额外运行时状态。

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/rhi.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `context.h` | 由源码声明引入 |
| `#include` | `device.h` | 由源码声明引入 |
| `#include` | `resources.h` | 由源码声明引入 |
| `#include` | `active_device.h` | 由源码声明引入 |
| `#include` | `window/rhi_utils.h` | 由源码声明引入 |
| `#include` | `backend_registry.h` | 由源码声明引入 |
| `#include` | `shader_loader.h` | 由源码声明引入 |
| `#include` | `shader_validator.h` | 由源码声明引入 |
| `#include` | `postprocess/postprocess.h` | 由源码声明引入 |
| `#include` | `material/material.h` | 由源码声明引入 |
| `#include` | `compute_shader.h` | 由源码声明引入 |
| `#include` | `error_recovery.h` | 由源码声明引入 |
| `#include` | `command_queue.h` | 由源码声明引入 |
| `#include` | `multi_gpu.h` | 由源码声明引入 |
| `#include` | `directx12/dx12_multi_gpu.h` | 由源码声明引入 |
| `#include` | `opengl/gl_multi_gpu.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

本文件未定义公开枚举、结构体或常量。

## 4. API 参考

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::unique_ptr<context> create_context(backend_type type)` | type: backend_type | `std::unique_ptr<context>` | RHI（Rendering Hardware Interface）统一入口点 |
| `std::unique_ptr<context> create_context_with_fallback( backend_type type = backend_type::none)` | type: backend_type = backend_type::none | `std::unique_ptr<context>` | 带回退的上下文创建（不抛异常） |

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

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


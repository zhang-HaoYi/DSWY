# opengl_backend

> 模块文件：`include/rhi/opengl/opengl_backend.h`（声明） / 无独立 `.cpp`
> 职责：定义 opengl_features 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/opengl_backend.h` 的职责是：定义 opengl_features 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `opengl_features` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/opengl_backend.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `gl_context.h` | 由源码声明引入 |
| `#include` | `gl_device.h` | 由源码声明引入 |
| `#include` | `gl_resources.h` | 由源码声明引入 |
| `#include` | `gl_shader.h` | 由源码声明引入 |
| `#include` | `gl_pipeline.h` | 由源码声明引入 |
| `#include` | `gl_command.h` | 由源码声明引入 |
| `#include` | `gl_utils.h` | 由源码声明引入 |
| `#include` | `../backend_registry.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct opengl_features`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `compute_shader` | `bool` | `true` | 未提供说明 |
| `tessellation` | `bool` | `true` | 未提供说明 |
| `geometry_shader` | `bool` | `true` | 未提供说明 |
| `texture_filter_anisotropic` | `bool` | `true` | 未提供说明 |
| `texture_compression` | `bool` | `true` | 未提供说明 |
| `depth_bounds_test` | `bool` | `false` | 未提供说明 |
| `logic_op` | `bool` | `true` | 未提供说明 |
| `multi_draw_indirect` | `bool` | `true` | 未提供说明 |
| `shader_storage_buffer` | `bool` | `true` | 未提供说明 |
| `uniform_buffer` | `bool` | `true` | 未提供说明 |

## 4. API 参考

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `opengl_features get_opengl_features()` | 无 | `opengl_features` | 未提供说明 |
| `void register_opengl_backend()` | 无 | `void` | 显式注册入口（inline 版，供头文件场景直接调用） 注意：不再定义静态自动注册实例——静态对象可能被链接器剥离，且与 "先调用后可用"语义冲突 |
| `std::unique_ptr<context> create_gl_context()` | 无 | `std::unique_ptr<context>` | 未提供说明 |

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


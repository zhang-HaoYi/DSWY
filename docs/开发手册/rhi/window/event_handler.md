# event_handler

> 模块文件：`include/rhi/window/event_handler.h`（声明） / 无独立 `.cpp`
> 职责：定义 event_handler 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/window/event_handler.h` 的职责是：定义 event_handler 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `event_handler` | 事件处理器类 | 具体后端或调用方按接口使用 |

设计要点：

- `event_handler`：事件处理器类

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/window/event_handler.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `event.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class event_handler`

事件处理器类

无公开字段。

## 4. API 参考

### `event_handler`

继承关系：`public event_listener`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool on_event(event& event) override` | event: event& | `bool` | 未提供说明 |
| `public: event_handler(event_callback cb) : m_callback(cb) {}` | cb: event_callback cb) : m_callback( | `public:` | 未提供说明 |
| `bool on_event(event& event) override { return m_callback(event); }` | event: event& event) override { return m_callback( | `bool` | 未提供说明 |
| `return m_callback(event)` | event: event | `return` | 未提供说明 |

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


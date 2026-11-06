# buffer_pool

> 模块文件：`include/rhi/buffer_pool.h`（声明） / 无独立 `.cpp`
> 职责：定义 buffer_pool 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/buffer_pool.h` 的职责是：定义 buffer_pool 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `buffer_pool` | 显存缓冲池抽象接口 | 具体后端或调用方按接口使用 |

设计要点：

- `buffer_pool`：显存缓冲池抽象接口

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/buffer_pool.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `AI/network/gpu/gpu_backend.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class buffer_pool`

显存缓冲池抽象接口

无公开字段。

## 4. API 参考

### `buffer_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual AI::network::gpu::gpu_tensor acquire(size_t size_bytes) = 0` | size_bytes: size_t | `AI::network::gpu::gpu_tensor` | 获取一块至少 size_bytes 字节的 GPU 缓冲 优先命中对应分桶的空闲表 |
| `virtual void release(AI::network::gpu::gpu_tensor buf) = 0` | buf: AI::network::gpu::gpu_tensor | `void` | 显式归还缓冲到池：进入 pending 延迟退役队列并标记当前提交序号 注：通过 gpu_tensor 析构（shared_ptr 最后引用释放）也会触发同样的归还路径 |
| `virtual size_t retire_until(uint64_t submit_seq) = 0` | submit_seq: uint64_t | `size_t` | 确认 submit_seq 及以前标记的提交均已由 GPU 完成 实现应把对应 pending 缓冲退回空闲表供 acquire 复用 |
| `virtual uint64_t current_submit_seq() const = 0` | 无 | `uint64_t` | 当前提交序号（每次 GPU 提交完成后由 advance_submit_seq 递增） |
| `void advance_submit_seq()` | 无 | `void` | 推进提交序号：在每次 dispatch submit 完成后调用 |
| `uint64_t generation() const` | 无 | `uint64_t` | 实现每次【物理驱逐】（delete 空闲缓冲——LRU 超预算 / 空闲总数超限 / OOM 跨桶救援） 递增 m_generation_ |
| `public: virtual ~buffer_pool() = default` | 无 | `public: virtual ~` | 未提供说明 |
| `virtual std::string stats_summary() { return {}; }` | 无 | `std::string` | 缓冲池健康统计摘要（供训练每 epoch 健康输出融合 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**接口返回值如何理解？**  
按 API 表中的返回类型读取；源码未提供统一错误码。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


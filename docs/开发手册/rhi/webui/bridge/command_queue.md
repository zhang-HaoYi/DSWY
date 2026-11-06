# command_queue

> 模块文件：`include/rhi/webui/bridge/command_queue.h`（声明） / 无独立 `.cpp`
> 职责：定义 queued_command、command_queue 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/bridge/command_queue.h` 的职责是：定义 queued_command、command_queue 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `queued_command` | command_queue.h * @brief 命令队列 * * 用于批量处理 WebGL 命令，支持帧批量提交 | 具体后端或调用方按接口使用 |
| `command_queue` | command_queue.h * @brief 命令队列 * * 用于批量处理 WebGL 命令，支持帧批量提交 | 具体后端或调用方按接口使用 |

设计要点：

- `queued_command`：command_queue.h * @brief 命令队列 * * 用于批量处理 WebGL 命令，支持帧批量提交
- `command_queue`：command_queue.h * @brief 命令队列 * * 用于批量处理 WebGL 命令，支持帧批量提交

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/bridge/command_queue.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `nlohmann/json.hpp` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct queued_command`

command_queue.h * @brief 命令队列 * * 用于批量处理 WebGL 命令，支持帧批量提交

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `request_id` | `uint64_t` | `见定义` | 未提供说明 |
| `command` | `json` | `见定义` | 未提供说明 |
| `is_binary` | `bool` | `false` | 未提供说明 |
| `binary_data` | `std::vector<uint8_t>` | `见定义` | 未提供说明 |

### `class command_queue`

command_queue.h * @brief 命令队列 * * 用于批量处理 WebGL 命令，支持帧批量提交

无公开字段。

## 4. API 参考

### `command_queue`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~command_queue() = default` | 无 | `析构` | 未提供说明 |
| `command_queue(const command_queue&) = delete` | const command_queue&: const command_queue& | `构造` | 未提供说明 |
| `command_queue& operator=(const command_queue&) = delete` | 无 | `见签名` | 未提供说明 |
| `void push(json cmd, uint64_t req_id = 0)` | cmd: json, req_id: uint64_t = 0 | `void` | 未提供说明 |
| `void push_binary(uint64_t req_id, const std::vector<uint8_t>& data)` | req_id: uint64_t, data: const std::vector<uint8_t>& | `void` | 未提供说明 |
| `public: command_queue() = default` | 无 | `public:` | 未提供说明 |
| `void push(json cmd, uint64_t req_id = 0) { queued_command qc; qc.request_id = req_id; qc.command = std::move(cmd); queue_.push_back(std::move(qc)); }` | cmd: json, command: uint64_t req_id = 0) { queued_command qc; qc.request_id = req_id; qc. = std::move(cmd); queue_.push_back(std::move(qc) | `void` | 未提供说明 |
| `qc.command = std::move(cmd)` | cmd: cmd | `qc.command =` | 未提供说明 |
| `queue_.push_back(std::move(qc))` | std::move(qc): std::move(qc) | `queue_.` | 未提供说明 |
| `void push_binary(uint64_t req_id, const std::vector<uint8_t>& data) { queued_command qc; qc.request_id = req_id; qc.is_binary = true; qc.binary_data = data; queue_.push_back(std::move(qc)); }` | req_id: uint64_t, binary_data: const std::vector<uint8_t>& data) { queued_command qc; qc.request_id = req_id; qc.is_binary = true; qc. = data; queue_.push_back(std::move(qc) | `void` | 未提供说明 |
| `std::vector<queued_command> flush() { std::vector<queued_command> result; std::swap(result, queue_); return result; }` | result: ) { std::vector<queued_command> result; std::swap(, queue_: queue_ | `std::vector<queued_command>` | 未提供说明 |
| `std::swap(result, queue_)` | result: result, queue_: queue_ | `构造` | 未提供说明 |
| `void clear() { queue_.clear(); }` | ) { queue_.clear(: ) { queue_.clear( | `void` | 未提供说明 |
| `queue_.clear()` | 无 | `queue_.` | 未提供说明 |
| `size_t size() const { return queue_.size(); }` | ) const { return queue_.size(: ) const { return queue_.size( | `size_t` | 未提供说明 |
| `return queue_.size()` | 无 | `return queue_.` | 未提供说明 |
| `bool empty() const { return queue_.empty(); }` | ) const { return queue_.empty(: ) const { return queue_.empty( | `bool` | 未提供说明 |
| `return queue_.empty()` | 无 | `return queue_.` | 未提供说明 |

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


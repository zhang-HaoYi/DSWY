# network_module 模块手册

> 模块文件：`include/message/node/network_module.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：`MES::node` 统一入口聚合头——一行 include 引入节点通信全部功能。
> 相关：[README.md](../README.md) · [node/node_handle.md](./node_handle.md)（核心入口）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [暴露的符号](#3-暴露的符号)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

- 职责边界：零自有符号的聚合头；引入哪些子头由 `DSWY_NODE_ENABLED` 决定。

## 2. 引入方式与依赖

```cpp
#include "message/node/network_module.h"
```

内部引入树：

条件变量口径：本文件正文区统一 #include <debug/debug_config.hpp> 并使用 DSWY_NODE_ENABLED（及需要的 DSWY_HAS_HTTPLIB）；旧名 MYLIB_NODE_ENABLED / MYLIB_HAS_HTTPLIB 由统合头双向兼容，CMake 侧统合入口为 cmake/DSWYDebugConfig.cmake，目标规范名为 dswy_message_node（mylib_message_node 为兼容别名）。

```text
node/network_module.h
├── message_base.h                 — 消息封装
├── transport.h                    — 传输抽象
├── intra_process_transport.h      — 同进程传输
├── queue_transport.h              — 异步队列传输（含 ../core/message_bus.h）
├── publisher.h / subscriber.h     — JSON 收发
├── service_server.h / service_client.h — RPC
├── node_handle.h                  — 节点句柄
└── #ifdef DSWY_NODE_ENABLED
    ├── http_transport.h           — 跨进程 HTTP（含 network/api/http_server|client）
    └── node_master.h              — Master 注册中心
```

## 3. 暴露的符号

| 子头 | 代表符号 | 详见 |
|---|---|---|
| `message_base.h` | `message_base`、`normalize_name` | [message_base.md](./message_base.md) |
| `transport.h` | `transport` | [transport.md](./transport.md) |
| `intra_process_transport.h` | `intra_process_transport` | [intra_process_transport.md](./intra_process_transport.md) |
| `queue_transport.h` | `queue_transport` | [queue_transport.md](./queue_transport.md) |
| `publisher.h`/`subscriber.h` | `publisher<T>`/`subscriber<T>` | [publisher.md](./publisher.md)、[subscriber.md](./subscriber.md) |
| `service_*.h` | `service_server<>`/`service_client<>` | [service_server.md](./service_server.md)、[service_client.md](./service_client.md) |
| `node_handle.h` | `node_handle`、`node_mode` | [node_handle.md](./node_handle.md) |
| `http_transport.h`（条件） | `http_transport` | [http_transport.md](./http_transport.md) |
| `node_master.h`（条件） | `node_master` | [node_master.md](./node_master.md) |

## 4. 行为详解

| 事项 | 事实 |
|---|---|
| `DSWY_NODE_ENABLED` 未定义 | `http_transport.h`/`node_master.h` 不引入；`node_handle` 退化为同进程模式（见 [node_handle.md §5](./node_handle.md)） |
| 该宏来源 | `src/message/node/CMakeLists.txt` 对 `dswy_message_node` **PUBLIC** 定义，链接该目标即自动生效 |
| `typed_*` 头 | 不经本聚合头引入，用到类型化载荷时单独引 `typed_endpoint.h`（`node_handle.h` 内部已连带） |

## 5. 完整示例

```cpp
#include "message/node/network_module.h"   // ① 一行引入

int main() {
    auto node = MES::node::node_handle::create("demo");   // ② 同进程节点
    auto pub = node->advertise("/topic", 10);                 // ③ 发布者
    pub.publish({{"k", "v"}});
}
```

## 6. 常见问题

**为什么引了 `network_module.h` 还是没有 `http_transport`？**
结论：`http_transport.h`/`node_master.h` 只在 `DSWY_NODE_ENABLED` 下引入；该宏由 `dswy_message_node` 目标公开定义，需链接该库（nlohmann_json 存在时才生成）。

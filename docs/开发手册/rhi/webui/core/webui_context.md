# webui_context

> 模块文件：`include/rhi/webui/core/webui_context.h`（声明） / 无独立 `.cpp`
> 职责：定义 webui_context 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/core/webui_context.h` 的职责是：定义 webui_context 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `webui_context` | webui_context.h * @brief WebUI 上下文 * * 顶层上下文，管理设备和服务器的生命周期 | 具体后端或调用方按接口使用 |

设计要点：

- `webui_context`：webui_context.h * @brief WebUI 上下文 * * 顶层上下文，管理设备和服务器的生命周期

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/core/webui_context.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `webui_device.h` | 由源码声明引入 |
| `#include` | `../protocol/http_server.h` | 由源码声明引入 |
| `#include` | `../protocol/websocket_server.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class webui_context`

webui_context.h * @brief WebUI 上下文 * * 顶层上下文，管理设备和服务器的生命周期

无公开字段。

## 4. API 参考

### `webui_context`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_context()` | 无 | `析构` | 未提供说明 |
| `webui_context(const webui_context&) = delete` | const webui_context&: const webui_context& | `构造` | 未提供说明 |
| `webui_context& operator=(const webui_context&) = delete` | 无 | `见签名` | 未提供说明 |
| `bool initialize()` | 无 | `bool` | 未提供说明 |
| `void shutdown()` | 无 | `void` | 未提供说明 |
| `webui_device* get_device()` | 无 | `webui_device*` | 未提供说明 |
| `bool is_valid() const` | 无 | `bool` | 未提供说明 |
| `public: webui_context()` | 无 | `public:` | 未提供说明 |
| `webui_device* get_device() { return device_.get(); }` | ) { return device_.get(: ) { return device_.get( | `webui_device*` | 未提供说明 |
| `return device_.get()` | 无 | `return device_.` | 未提供说明 |
| `bool start_servers(uint16_t http_port = 8080, uint16_t ws_port = 8081)` | http_port: uint16_t = 8080, ws_port: uint16_t = 8081 | `bool` | 服务器管理 |
| `void stop_servers()` | 无 | `void` | 未提供说明 |
| `size_t get_client_count() const` | 无 | `size_t` | 客户端管理 |
| `void broadcast(const std::string& message)` | message: const std::string& | `void` | 未提供说明 |
| `void send_to(uint32_t client_id, const std::string& message)` | client_id: uint32_t, message: const std::string& | `void` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `webui_context::webui_context()` | 无 | `构造` | WebUI 上下文 |
| `webui_context::~webui_context()` | 无 | `webui_context::~` | WebUI 上下文 |
| `bool webui_context::initialize()` | 无 | `bool` | WebUI 上下文 |
| `void webui_context::shutdown()` | 无 | `void` | WebUI 上下文 |
| `bool webui_context::start_servers(uint16_t http_port, uint16_t ws_port)` | http_port: uint16_t, ws_port: uint16_t | `bool` | WebUI 上下文 |
| `void webui_context::stop_servers()` | 无 | `void` | WebUI 上下文 |
| `size_t webui_context::get_client_count()` | 无 | `size_t` | WebUI 上下文 |
| `void webui_context::broadcast(const std::string& message)` | message: const std::string& | `void` | WebUI 上下文 |
| `void webui_context::send_to(uint32_t client_id, const std::string& message)` | client_id: uint32_t, message: const std::string& | `void` | WebUI 上下文 |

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


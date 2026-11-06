# init

> 模块文件：`include/rhi/webui/init.h`（声明） / 无独立 `.cpp`
> 职责：定义 WebUIConfig、WebUIManager 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/init.h` 的职责是：定义 WebUIConfig、WebUIManager 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `WebUIConfig` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `WebUIManager` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/init.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `websocket_server.h` | 由源码声明引入 |
| `#include` | `http_server.h` | 由源码声明引入 |
| `#include` | `web_rhi_bridge.h` | 由源码声明引入 |
| `#include` | `webui_context.h` | 由源码声明引入 |
| `#include` | `webui_resources.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct WebUIConfig`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `http_port` | `uint16_t` | `8080` | 未提供说明 |
| `websocket_port` | `uint16_t` | `8081` | 未提供说明 |
| `static_directory` | `std::string` | `"res/webui"` | 未提供说明 |
| `auto_open_browser` | `bool` | `true` | 未提供说明 |
| `canvas_width` | `int` | `800` | 未提供说明 |
| `canvas_height` | `int` | `600` | 未提供说明 |

### `class WebUIManager`

无公开字段。

## 4. API 参考

### `WebUIManager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool initialize(const WebUIConfig& config = WebUIConfig()) { config_ = config; if (!webui::initialize()) { return false; } auto ctx = get_context(); if (!ctx) { return false; } ctx->set_static_directory(config_.static_directory); if (!ctx->start_servers(config_.http_port, config_.websocket_port)) { return false; }` | ctx: const WebUIConfig& config = WebUIConfig()) { config_ = config; if (!webui::initialize()) { return false; } auto = get_context(); if (!ctx) { return false; } ctx->set_static_directory(config_.static_directory); if (!ctx->start_servers(config_.http_port, config_.websocket_port) | `bool` | 未提供说明 |
| `initialized_ = true; print(MES::_inf, "<WebUIManager> WebUI管理器初始化成功"); print(MES::_inf, " 访问地址: http: return true; } void shutdown()` | _inf: MES::, _inf: "<WebUIManager> WebUI管理器初始化成功"); print(MES::, " 访问地址: http: return true; } void shutdown(: " 访问地址: http: return true; } void shutdown( | `initialized_ = true;` | 未提供说明 |
| `public: static WebUIManager& instance() { static WebUIManager mgr; return mgr; }` | 无 | `public: static WebUIManager&` | 未提供说明 |
| `bool initialize(const WebUIConfig& config = WebUIConfig())` | config: const WebUIConfig& = WebUIConfig() | `bool` | 未提供说明 |
| `auto ctx = get_context()` | 无 | `auto ctx =` | 未提供说明 |
| `ctx->set_static_directory(config_.static_directory)` | static_directory: config_. | `ctx->` | 未提供说明 |
| `print(MES::_inf, "<WebUIManager> WebUI管理器初始化成功")` | _inf: MES::, "<WebUIManager> WebUI管理器初始化成功": "<WebUIManager> WebUI管理器初始化成功" | `构造` | 未提供说明 |
| `void shutdown() { if (!initialized_) return; stop_servers(); webui::shutdown(); initialized_ = false; print(MES::_inf, "<WebUIManager> WebUI管理器已关闭"); }` | initialized_: ) { if (!initialized_) return; stop_servers(); webui::shutdown(); = false; print(MES::_inf, "<WebUIManager> WebUI管理器已关闭": "<WebUIManager> WebUI管理器已关闭" | `void` | 未提供说明 |
| `stop_servers()` | 无 | `构造` | 未提供说明 |
| `webui::shutdown()` | 无 | `构造` | 未提供说明 |
| `print(MES::_inf, "<WebUIManager> WebUI管理器已关闭")` | _inf: MES::, "<WebUIManager> WebUI管理器已关闭": "<WebUIManager> WebUI管理器已关闭" | `构造` | 未提供说明 |
| `bool is_initialized() const { return initialized_; }` | 无 | `bool` | 未提供说明 |
| `const WebUIConfig& get_config() const { return config_; }` | 无 | `const WebUIConfig&` | 未提供说明 |
| `webui_context* get_context() { return webui::get_context(); }` | ) { return webui::get_context(: ) { return webui::get_context( | `webui_context*` | 未提供说明 |
| `return webui::get_context()` | 无 | `return` | 未提供说明 |
| `void broadcast(const json& command) { webui::broadcast_command(command); }` | command: const json& command) { webui::broadcast_command( | `void` | 未提供说明 |
| `webui::broadcast_command(command)` | command: command | `构造` | 未提供说明 |
| `void send(int client_id, const json& command) { webui::send_command(client_id, command); }` | client_id: int, client_id: const json& command) { webui::send_command(, command: command | `void` | 未提供说明 |
| `webui::send_command(client_id, command)` | client_id: client_id, command: command | `构造` | 未提供说明 |
| `size_t client_count() const { return webui::get_client_count(); }` | ) const { return webui::get_client_count(: ) const { return webui::get_client_count( | `size_t` | 未提供说明 |
| `return webui::get_client_count()` | 无 | `return` | 未提供说明 |
| `private: WebUIManager() : initialized_(false) {}` | false: ) : initialized_( | `private:` | 未提供说明 |
| `~WebUIManager() { shutdown(); }` | 无 | `析构` | 未提供说明 |
| `shutdown()` | 无 | `构造` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool initialize()` | 无 | `bool` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(context_mutex)` | context_mutex: context_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `void shutdown()` | 无 | `void` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(context_mutex)` | context_mutex: context_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `bool is_initialized()` | 无 | `bool` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(context_mutex)` | context_mutex: context_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `webui_context* get_context()` | 无 | `webui_context*` | 未提供说明 |
| `std::lock_guard<std::mutex> lock(context_mutex)` | context_mutex: context_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `bool start_servers(uint16_t http_port = 8080, uint16_t websocket_port = 8081)` | http_port: uint16_t = 8080, websocket_port: uint16_t = 8081 | `bool` | 未提供说明 |
| `void stop_servers()` | 无 | `void` | 未提供说明 |
| `void set_static_directory(const std::string& directory)` | directory: const std::string& | `void` | 未提供说明 |
| `void broadcast_command(const json& command)` | command: const json& | `void` | 未提供说明 |
| `void send_command(int client_id, const json& command)` | client_id: int, command: const json& | `void` | 未提供说明 |
| `size_t get_client_count()` | 无 | `size_t` | 未提供说明 |
| `std::vector<int> get_connected_clients()` | 无 | `std::vector<int>` | 未提供说明 |
| `void set_on_client_connected(std::function<void(int)> callback)` | callback: std::function<void(int)> | `void` | 未提供说明 |
| `void set_on_client_disconnected(std::function<void(int)> callback)` | callback: std::function<void(int)> | `void` | 未提供说明 |
| `void set_on_message(std::function<void(int, const std::string&)> callback)` | callback: std::function<void(int, const std::string&)> | `void` | 未提供说明 |
| `public: static WebUIManager& instance()` | 无 | `public: static WebUIManager&` | 未提供说明 |
| `bool initialize(const WebUIConfig& config = WebUIConfig())` | config: const WebUIConfig& = WebUIConfig() | `bool` | 未提供说明 |
| `void shutdown()` | 无 | `void` | 未提供说明 |
| `bool is_initialized()` | 无 | `bool` | 未提供说明 |
| `const WebUIConfig& get_config()` | 无 | `const WebUIConfig&` | 未提供说明 |
| `webui_context* get_context()` | 无 | `webui_context*` | 未提供说明 |
| `void broadcast(const json& command)` | command: const json& | `void` | 未提供说明 |
| `void send(int client_id, const json& command)` | client_id: int, command: const json& | `void` | 未提供说明 |
| `size_t client_count()` | 无 | `size_t` | 未提供说明 |
| `private: WebUIManager() : initialized_(false)` | false: ) : initialized_( | `private:` | 未提供说明 |
| `bool initialize_with_config(const WebUIConfig& config = WebUIConfig())` | config: const WebUIConfig& = WebUIConfig() | `bool` | 未提供说明 |
| `void shutdown_manager()` | 无 | `void` | 未提供说明 |
| `WebUIManager& get_manager()` | 无 | `WebUIManager&` | 未提供说明 |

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


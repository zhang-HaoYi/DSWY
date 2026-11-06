# webui_context

> 模块文件：`include/rhi/webui/webui_context.h`（声明） / 无独立 `.cpp`
> 职责：定义 webui_context、webui_device 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/webui_context.h` 的职责是：定义 webui_context、webui_device 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `webui_context` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `webui_device` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/webui_context.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../context.h` | 由源码声明引入 |
| `#include` | `../device.h` | 由源码声明引入 |
| `#include` | `websocket_server.h` | 由源码声明引入 |
| `#include` | `http_server.h` | 由源码声明引入 |
| `#include` | `web_rhi_bridge.h` | 由源码声明引入 |
| `#include` | `webui_resources.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `thread` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `condition_variable` | 由源码声明引入 |
| `#include` | `queue` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class webui_context`

无公开字段。

### `class webui_device`

无公开字段。

## 4. API 参考

### `webui_context`

继承关系：`public context`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_context() override` | 无 | `析构` | 未提供说明 |
| `bool initialize() override` | 无 | `bool` | 未提供说明 |
| `void shutdown() override` | 无 | `void` | 未提供说明 |
| `std::unique_ptr<device> get_device() override` | 无 | `std::unique_ptr<device>` | 未提供说明 |
| `backend_type get_backend_type() const override` | 无 | `backend_type` | 未提供说明 |
| `bool is_valid() const override` | 无 | `bool` | 未提供说明 |
| `void stop_servers()` | 无 | `void` | 未提供说明 |
| `void set_static_directory(const std::string& directory)` | directory: const std::string& | `void` | 未提供说明 |
| `WebSocketServer* get_websocket_server()` | 无 | `WebSocketServer*` | 未提供说明 |
| `HttpServer* get_http_server()` | 无 | `HttpServer*` | 未提供说明 |
| `public: webui_context()` | 无 | `public:` | 未提供说明 |
| `bool is_valid() const override { return initialized_ && http_server_ && http_server_->is_running(); }` | ) const override { return initialized_ && http_server_ && http_server_->is_running(: ) const override { return initialized_ && http_server_ && http_server_->is_running( | `bool` | 未提供说明 |
| `return initialized_ && http_server_ && http_server_->is_running()` | 无 | `return initialized_ && http_server_ && http_server_->` | 未提供说明 |
| `bool start_servers(uint16_t http_port = 8080, uint16_t websocket_port = 8081)` | http_port: uint16_t = 8080, websocket_port: uint16_t = 8081 | `bool` | 未提供说明 |
| `WebSocketServer* get_websocket_server() { return websocket_server_.get(); }` | ) { return websocket_server_.get(: ) { return websocket_server_.get( | `WebSocketServer*` | 未提供说明 |
| `return websocket_server_.get()` | 无 | `return websocket_server_.` | 未提供说明 |
| `HttpServer* get_http_server() { return http_server_.get(); }` | ) { return http_server_.get(: ) { return http_server_.get( | `HttpServer*` | 未提供说明 |
| `WebRHIBridge* get_bridge() { return bridge_.get(); }` | ) { return bridge_.get(: ) { return bridge_.get( | `WebRHIBridge*` | 未提供说明 |
| `void broadcast_command(const json& command)` | command: const json& | `void` | 未提供说明 |
| `void send_command(int client_id, const json& command)` | client_id: int, command: const json& | `void` | 未提供说明 |
| `void set_on_client_connected(std::function<void(int)> callback)` | callback: std::function<void(int)> | `void` | 未提供说明 |
| `void set_on_client_disconnected(std::function<void(int)> callback)` | callback: std::function<void(int)> | `void` | 未提供说明 |
| `void set_on_message(std::function<void(int, const std::string&)> callback)` | callback: std::function<void(int, const std::string&)> | `void` | 未提供说明 |
| `size_t get_client_count() const` | 无 | `size_t` | 未提供说明 |
| `std::vector<int> get_connected_clients() const` | 无 | `std::vector<int>` | 未提供说明 |
| `private: void handle_websocket_message(int client_id, const std::string& message)` | client_id: int, message: const std::string& | `private: void` | 未提供说明 |
| `void handle_websocket_binary(int client_id, const std::vector<uint8_t>& data)` | client_id: int, data: const std::vector<uint8_t>& | `void` | 未提供说明 |

### `webui_device`

继承关系：`public device`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_device() override` | 无 | `析构` | 未提供说明 |
| `std::unique_ptr<buffer> create_buffer( size_t size, buffer_type type, buffer_usage usage, memory_property properties ) override` | size: size_t, type: buffer_type, usage: buffer_usage, properties: memory_property | `std::unique_ptr<buffer>` | 未提供说明 |
| `std::unique_ptr<texture> create_texture( texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage ) override` | type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, usage: texture_usage | `std::unique_ptr<texture>` | 未提供说明 |
| `std::unique_ptr<sampler> create_sampler( filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op = compare_op::never ) override` | mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, compare_op: compare_op = compare_op::never | `std::unique_ptr<sampler>` | 未提供说明 |
| `std::unique_ptr<shader> create_shader( const std::string& shader_code, const std::string& entry_point ) override` | shader_code: const std::string&, entry_point: const std::string& | `std::unique_ptr<shader>` | 未提供说明 |
| `std::unique_ptr<pipeline_layout> create_pipeline_layout() override` | 无 | `std::unique_ptr<pipeline_layout>` | 未提供说明 |
| `std::unique_ptr<graphics_pipeline> create_graphics_pipeline( const std::unique_ptr<pipeline_layout>& layout, const std::unique_ptr<render_pass>& render_pass ) override` | layout: const std::unique_ptr<pipeline_layout>&, render_pass: const std::unique_ptr<render_pass>& | `std::unique_ptr<graphics_pipeline>` | 未提供说明 |
| `std::unique_ptr<compute_pipeline> create_compute_pipeline( const std::unique_ptr<pipeline_layout>& layout ) override` | layout: const std::unique_ptr<pipeline_layout>& | `std::unique_ptr<compute_pipeline>` | 未提供说明 |
| `std::unique_ptr<command_pool> create_command_pool() override` | 无 | `std::unique_ptr<command_pool>` | 未提供说明 |
| `std::unique_ptr<fence> create_fence(bool signaled = false) override` | signaled: bool = false | `std::unique_ptr<fence>` | 未提供说明 |
| `std::unique_ptr<semaphore> create_semaphore() override` | 无 | `std::unique_ptr<semaphore>` | 未提供说明 |
| `std::unique_ptr<swapchain> create_swapchain( void* window_handle, extents2d extents ) override` | window_handle: void*, extents: extents2d | `std::unique_ptr<swapchain>` | 未提供说明 |
| `std::unique_ptr<render_pass> create_render_pass() override` | 无 | `std::unique_ptr<render_pass>` | 未提供说明 |
| `std::unique_ptr<framebuffer> create_framebuffer( const std::unique_ptr<render_pass>& render_pass, extents2d extents ) override` | render_pass: const std::unique_ptr<render_pass>&, extents: extents2d | `std::unique_ptr<framebuffer>` | 未提供说明 |
| `backend_type get_backend_type() const override` | 无 | `backend_type` | 未提供说明 |
| `bool supports_feature(const std::string& feature) const override; WebRHIBridge* get_bridge()` | const std::string& feature) const override; WebRHIBridge* get_bridge(: const std::string& feature) const override; WebRHIBridge* get_bridge( | `bool` | 未提供说明 |
| `public: explicit webui_device(webui_context* context)` | context: webui_context* | `public: explicit` | 未提供说明 |
| `bool supports_feature(const std::string& feature) const override` | feature: const std::string& | `bool` | 未提供说明 |
| `WebRHIBridge* get_bridge() { return bridge_; }` | 无 | `WebRHIBridge*` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `webui_context::webui_context() : initialized_(false)` | false: ) : initialized_( | `构造` | 未提供说明 |
| `webui_context::~webui_context()` | 无 | `webui_context::~` | 未提供说明 |
| `bool webui_context::initialize()` | 无 | `bool` | 未提供说明 |
| `void webui_context::shutdown()` | 无 | `void` | 未提供说明 |
| `std::unique_ptr<device> webui_context::get_device()` | 无 | `std::unique_ptr<device>` | 未提供说明 |
| `bool webui_context::start_servers(uint16_t http_port, uint16_t websocket_port)` | http_port: uint16_t, websocket_port: uint16_t | `bool` | 未提供说明 |
| `void webui_context::stop_servers()` | 无 | `void` | 未提供说明 |
| `void webui_context::set_static_directory(const std::string& directory)` | directory: const std::string& | `void` | 未提供说明 |
| `void webui_context::broadcast_command(const json& command)` | command: const json& | `void` | 未提供说明 |
| `void webui_context::send_command(int client_id, const json& command)` | client_id: int, command: const json& | `void` | 未提供说明 |
| `void webui_context::set_on_client_connected(std::function<void(int)> callback)` | callback: std::function<void(int)> | `void` | 未提供说明 |
| `void webui_context::set_on_client_disconnected(std::function<void(int)> callback)` | callback: std::function<void(int)> | `void` | 未提供说明 |
| `void webui_context::set_on_message(std::function<void(int, const std::string&)> callback)` | callback: std::function<void(int, const std::string&)> | `void` | 未提供说明 |
| `size_t webui_context::get_client_count()` | 无 | `size_t` | 未提供说明 |
| `std::vector<int> webui_context::get_connected_clients()` | 无 | `std::vector<int>` | 未提供说明 |
| `void webui_context::handle_websocket_message(int client_id, const std::string& message)` | client_id: int, message: const std::string& | `void` | 未提供说明 |
| `void webui_context::handle_websocket_binary(int client_id, const std::vector<uint8_t>& data)` | client_id: int, data: const std::vector<uint8_t>& | `void` | 未提供说明 |
| `webui_device::webui_device(webui_context* context) : context_(context) , bridge_(context ? context->get_bridge() : nullptr)` | nullptr: webui_context* context) : context_(context) , bridge_(context ? context->get_bridge() : | `构造` | 未提供说明 |
| `webui_device::~webui_device()` | 无 | `webui_device::~` | 未提供说明 |
| `std::unique_ptr<buffer> webui_device::create_buffer( size_t size, buffer_type type, buffer_usage usage, [[maybe_unused]] memory_property properties )` | size: size_t, type: buffer_type, usage: buffer_usage, properties: [[maybe_unused]] memory_property | `std::unique_ptr<buffer>` | 未提供说明 |
| `throw rhi_error("WebUI设备未初始化")` | "WebUI设备未初始化": "WebUI设备未初始化" | `throw` | 未提供说明 |
| `std::unique_ptr<texture> webui_device::create_texture( texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, [[maybe_unused]] texture_usage usage )` | type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, usage: [[maybe_unused]] texture_usage | `std::unique_ptr<texture>` | 未提供说明 |
| `throw rhi_error("WebUI设备未初始化")` | "WebUI设备未初始化": "WebUI设备未初始化" | `throw` | 未提供说明 |
| `std::unique_ptr<sampler> webui_device::create_sampler( filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op )` | mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, compare_op: compare_op | `std::unique_ptr<sampler>` | 未提供说明 |
| `std::unique_ptr<shader> webui_device::create_shader( const std::string& shader_code, const std::string& entry_point )` | shader_code: const std::string&, entry_point: const std::string& | `std::unique_ptr<shader>` | 未提供说明 |
| `throw rhi_error("WebUI设备未初始化")` | "WebUI设备未初始化": "WebUI设备未初始化" | `throw` | 未提供说明 |
| `std::unique_ptr<pipeline_layout> webui_device::create_pipeline_layout()` | 无 | `std::unique_ptr<pipeline_layout>` | 未提供说明 |
| `std::unique_ptr<graphics_pipeline> webui_device::create_graphics_pipeline( [[maybe_unused]] const std::unique_ptr<pipeline_layout>& layout, [[maybe_unused]] const std::unique_ptr<render_pass>& render_pass )` | layout: [[maybe_unused]] const std::unique_ptr<pipeline_layout>&, render_pass: [[maybe_unused]] const std::unique_ptr<render_pass>& | `std::unique_ptr<graphics_pipeline>` | 未提供说明 |
| `throw rhi_error("WebUI设备未初始化")` | "WebUI设备未初始化": "WebUI设备未初始化" | `throw` | 未提供说明 |
| `std::unique_ptr<compute_pipeline> webui_device::create_compute_pipeline( [[maybe_unused]] const std::unique_ptr<pipeline_layout>& layout )` | layout: [[maybe_unused]] const std::unique_ptr<pipeline_layout>& | `std::unique_ptr<compute_pipeline>` | 未提供说明 |
| `throw rhi_error("WebUI设备未初始化")` | "WebUI设备未初始化": "WebUI设备未初始化" | `throw` | 未提供说明 |
| `std::unique_ptr<command_pool> webui_device::create_command_pool()` | 无 | `std::unique_ptr<command_pool>` | 未提供说明 |
| `std::unique_ptr<fence> webui_device::create_fence(bool signaled)` | signaled: bool | `std::unique_ptr<fence>` | 未提供说明 |
| `std::unique_ptr<semaphore> webui_device::create_semaphore()` | 无 | `std::unique_ptr<semaphore>` | 未提供说明 |
| `std::unique_ptr<swapchain> webui_device::create_swapchain( [[maybe_unused]] void* window_handle, extents2d extents )` | window_handle: [[maybe_unused]] void*, extents: extents2d | `std::unique_ptr<swapchain>` | 未提供说明 |
| `std::unique_ptr<render_pass> webui_device::create_render_pass()` | 无 | `std::unique_ptr<render_pass>` | 未提供说明 |
| `std::unique_ptr<framebuffer> webui_device::create_framebuffer( [[maybe_unused]] const std::unique_ptr<render_pass>& render_pass, extents2d extents )` | render_pass: [[maybe_unused]] const std::unique_ptr<render_pass>&, extents: extents2d | `std::unique_ptr<framebuffer>` | 未提供说明 |
| `bool webui_device::supports_feature(const std::string& feature)` | feature: const std::string& | `bool` | 未提供说明 |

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


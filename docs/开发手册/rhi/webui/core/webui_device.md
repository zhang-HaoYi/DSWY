# webui_device

> 模块文件：`include/rhi/webui/core/webui_device.h`（声明） / 无独立 `.cpp`
> 职责：定义 webui_device 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/core/webui_device.h` 的职责是：定义 webui_device 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `webui_device` | webui_device.h * @brief WebUI 设备实现 * * 实现 WebGL 设备，管理资源创建和命令队列 | 具体后端或调用方按接口使用 |

设计要点：

- `webui_device`：webui_device.h * @brief WebUI 设备实现 * * 实现 WebGL 设备，管理资源创建和命令队列

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/core/webui_device.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `webui_types.h` | 由源码声明引入 |
| `#include` | `resource_manager.h` | 由源码声明引入 |
| `#include` | `../bridge/command_bridge.h` | 由源码声明引入 |
| `#include` | `../bridge/command_queue.h` | 由源码声明引入 |
| `#include` | `../resources/webui_buffer.h` | 由源码声明引入 |
| `#include` | `../resources/webui_texture.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class webui_device`

webui_device.h * @brief WebUI 设备实现 * * 实现 WebGL 设备，管理资源创建和命令队列

无公开字段。

## 4. API 参考

### `webui_device`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_device()` | 无 | `析构` | 未提供说明 |
| `webui_device(const webui_device&) = delete` | const webui_device&: const webui_device& | `构造` | 未提供说明 |
| `webui_device& operator=(const webui_device&) = delete` | 无 | `见签名` | 未提供说明 |
| `buffer_handle create_buffer(size_t size, const std::string& target, const std::string& usage)` | size: size_t, target: const std::string&, usage: const std::string& | `buffer_handle` | 资源创建 |
| `texture_handle create_texture(int width, int height, const std::string& format)` | width: int, height: int, format: const std::string& | `texture_handle` | 未提供说明 |
| `shader_handle create_shader(const std::string& type)` | type: const std::string& | `shader_handle` | 未提供说明 |
| `pipeline_handle create_program()` | 无 | `pipeline_handle` | 未提供说明 |
| `command_buffer_handle create_command_buffer()` | 无 | `command_buffer_handle` | 未提供说明 |
| `void destroy_buffer(buffer_handle handle)` | handle: buffer_handle | `void` | 资源销毁 |
| `void destroy_texture(texture_handle handle)` | handle: texture_handle | `void` | 未提供说明 |
| `void destroy_shader(shader_handle handle)` | handle: shader_handle | `void` | 未提供说明 |
| `void destroy_program(pipeline_handle handle)` | handle: pipeline_handle | `void` | 未提供说明 |
| `void destroy_command_buffer(command_buffer_handle handle)` | handle: command_buffer_handle | `void` | 未提供说明 |
| `webui_buffer* get_buffer(buffer_handle handle)` | handle: buffer_handle | `webui_buffer*` | 资源查询 |
| `webui_texture* get_texture(texture_handle handle)` | handle: texture_handle | `webui_texture*` | 未提供说明 |
| `size_t get_resource_count() const` | 无 | `size_t` | 未提供说明 |
| `command_queue& get_command_queue()` | 无 | `command_queue&` | 命令队列 |
| `void flush_commands(); resource_manager resources_; command_bridge bridge_; command_queue cmd_queue_; std::unordered_map<uint32_t, std::unique_ptr<webui_buffer>> buffers_; std::unordered_map<uint32_t, std::unique_ptr<webui_texture>> textures_; uint32_t next_id_` | 无 | `void` | 未提供说明 |
| `public: webui_device()` | 无 | `public:` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `webui_device::webui_device()` | 无 | `构造` | WebUI 设备实现 |
| `webui_device::~webui_device()` | 无 | `webui_device::~` | WebUI 设备实现 |
| `buffer_handle webui_device::create_buffer(size_t size, const std::string& target, const std::string& usage)` | size: size_t, target: const std::string&, usage: const std::string& | `buffer_handle` | WebUI 设备实现 |
| `texture_handle webui_device::create_texture(int width, int height, const std::string& format)` | width: int, height: int, format: const std::string& | `texture_handle` | WebUI 设备实现 |
| `shader_handle webui_device::create_shader(const std::string& type)` | type: const std::string& | `shader_handle` | WebUI 设备实现 |
| `pipeline_handle webui_device::create_program()` | 无 | `pipeline_handle` | WebUI 设备实现 |
| `command_buffer_handle webui_device::create_command_buffer()` | 无 | `command_buffer_handle` | WebUI 设备实现 |
| `void webui_device::destroy_buffer(buffer_handle handle)` | handle: buffer_handle | `void` | WebUI 设备实现 |
| `void webui_device::destroy_texture(texture_handle handle)` | handle: texture_handle | `void` | WebUI 设备实现 |
| `void webui_device::destroy_shader(shader_handle handle)` | handle: shader_handle | `void` | WebUI 设备实现 |
| `void webui_device::destroy_program(pipeline_handle handle)` | handle: pipeline_handle | `void` | WebUI 设备实现 |
| `void webui_device::destroy_command_buffer(command_buffer_handle handle)` | handle: command_buffer_handle | `void` | WebUI 设备实现 |
| `webui_buffer* webui_device::get_buffer(buffer_handle handle)` | handle: buffer_handle | `webui_buffer*` | WebUI 设备实现 |
| `webui_texture* webui_device::get_texture(texture_handle handle)` | handle: texture_handle | `webui_texture*` | WebUI 设备实现 |
| `size_t webui_device::get_resource_count()` | 无 | `size_t` | WebUI 设备实现 |
| `void webui_device::flush_commands()` | 无 | `void` | WebUI 设备实现 |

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


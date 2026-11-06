# debug_layer

> 模块文件：`include/rhi/debug/debug_layer.h`（声明） / 无独立 `.cpp`
> 职责：定义 debug_context、debug_layer 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/debug/debug_layer.h` 的职责是：定义 debug_context、debug_layer 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `debug_context` | 调试上下文包装器 | 具体后端或调用方按接口使用 |
| `debug_layer` | 调试层工厂类 | 具体后端或调用方按接口使用 |

设计要点：

- `debug_context`：调试上下文包装器
- `debug_layer`：调试层工厂类

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/debug_layer.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `debug_device.h` | 由源码声明引入 |
| `#include` | `debug_resource.h` | 由源码声明引入 |
| `#include` | `debug_macros.h` | 由源码声明引入 |
| `#include` | `../context.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class debug_context`

调试上下文包装器

无公开字段。

### `class debug_layer`

调试层工厂类

无公开字段。

## 4. API 参考

### `debug_context`

继承关系：`public context`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_context() override` | 无 | `析构` | 未提供说明 |
| `std::unique_ptr<device> get_device() override` | 无 | `std::unique_ptr<device>` | 未提供说明 |
| `bool is_valid() const override` | 无 | `bool` | 未提供说明 |
| `public: debug_context(std::unique_ptr<context> inner_context) : inner(std::move(inner_context)) { RHI_DEBUG_INFO("调试上下文已创建"); }` | std::unique_ptr<context> inner_context) : inner(std::move(inner_context)) { RHI_DEBUG_INFO("调试上下文已创建": std::unique_ptr<context> inner_context) : inner(std::move(inner_context)) { RHI_DEBUG_INFO("调试上下文已创建" | `public:` | 未提供说明 |
| `RHI_DEBUG_INFO("调试上下文已创建")` | "调试上下文已创建": "调试上下文已创建" | `构造` | 未提供说明 |
| `RHI_DEBUG_INFO("调试上下文已销毁")` | "调试上下文已销毁": "调试上下文已销毁" | `构造` | 未提供说明 |
| `bool initialize() override { RHI_DEBUG_API_CALL("context::initialize"); try { bool result = inner->initialize(); if (result) { RHI_DEBUG_INFO("上下文初始化成功"); } else { RHI_DEBUG_ERROR("上下文初始化失败"); } return result; } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("上下文初始化异常: ") + e.what()); throw; } }` | result: ) override { RHI_DEBUG_API_CALL("context::initialize"); try { bool = inner->initialize(); if (result) { RHI_DEBUG_INFO("上下文初始化成功"); } else { RHI_DEBUG_ERROR("上下文初始化失败"); } return result; } catch (const std::exception& e) { (void)e; RHI_DEBUG_ERROR(std::string("上下文初始化异常: ") + e.what() | `bool` | 未提供说明 |
| `RHI_DEBUG_API_CALL("context::initialize")` | "context::initialize": "context::initialize" | `构造` | 未提供说明 |
| `bool result = inner->initialize()` | 无 | `bool result = inner->` | 未提供说明 |
| `RHI_DEBUG_INFO("上下文初始化成功")` | "上下文初始化成功": "上下文初始化成功" | `构造` | 未提供说明 |
| `RHI_DEBUG_ERROR("上下文初始化失败")` | "上下文初始化失败": "上下文初始化失败" | `构造` | 未提供说明 |
| `RHI_DEBUG_ERROR(std::string("上下文初始化异常: ") + e.what())` | std::string("上下文初始化异常: ") + e.what(): std::string("上下文初始化异常: ") + e.what() | `构造` | 未提供说明 |
| `void shutdown() override { RHI_DEBUG_API_CALL("context::shutdown"); RHI_DEBUG_INFO("检查资源泄漏..."); resource_tracker::get_instance().check_leaks(); inner->shutdown(); RHI_DEBUG_INFO("上下文已关闭"); }` | ) override { RHI_DEBUG_API_CALL("context::shutdown"); RHI_DEBUG_INFO("检查资源泄漏..."); resource_tracker::get_instance().check_leaks(); inner->shutdown(); RHI_DEBUG_INFO("上下文已关闭": ) override { RHI_DEBUG_API_CALL("context::shutdown"); RHI_DEBUG_INFO("检查资源泄漏..."); resource_tracker::get_instance().check_leaks(); inner->shutdown(); RHI_DEBUG_INFO("上下文已关闭" | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("context::shutdown")` | "context::shutdown": "context::shutdown" | `构造` | 未提供说明 |
| `RHI_DEBUG_INFO("检查资源泄漏...")` | "检查资源泄漏...": "检查资源泄漏..." | `构造` | 在关闭前检查资源泄漏 |
| `resource_tracker::get_instance().check_leaks()` | ).check_leaks(: ).check_leaks( | `构造` | 未提供说明 |
| `inner->shutdown()` | 无 | `inner->` | 未提供说明 |
| `RHI_DEBUG_INFO("上下文已关闭")` | "上下文已关闭": "上下文已关闭" | `构造` | 未提供说明 |
| `std::unique_ptr<device> get_device() override { RHI_DEBUG_API_CALL("context::get_device"); auto inner_device = inner->get_device(); return std::make_unique<debug_device>(std::move(inner_device)); }` | inner_device: ) override { RHI_DEBUG_API_CALL("context::get_device"); auto = inner->get_device(); return std::make_unique<debug_device>(std::move(inner_device) | `std::unique_ptr<device>` | 未提供说明 |
| `RHI_DEBUG_API_CALL("context::get_device")` | "context::get_device": "context::get_device" | `构造` | 未提供说明 |
| `backend_type get_backend_type() const override { return inner->get_backend_type(); }` | ) const override { return inner->get_backend_type(: ) const override { return inner->get_backend_type( | `backend_type` | 未提供说明 |
| `return inner->get_backend_type()` | 无 | `return inner->` | 未提供说明 |
| `bool is_valid() const override { return inner->is_valid(); }` | ) const override { return inner->is_valid(: ) const override { return inner->is_valid( | `bool` | 未提供说明 |
| `context* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `context*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_layer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static std::unique_ptr<context> wrap_context(std::unique_ptr<context> ctx)` | ctx: std::unique_ptr<context> | `std::unique_ptr<context>` | 包装现有上下文 |
| `public: static std::unique_ptr<context> create_debug_context(backend_type type) { RHI_DEBUG_INFO("创建调试上下文 - 后端类型: " + backend_type_to_string(type)); auto inner_context = context_factory::create(type); return std::make_unique<debug_context>(std::move(inner_context)); }` | inner_context: backend_type type) { RHI_DEBUG_INFO("创建调试上下文 - 后端类型: " + backend_type_to_string(type)); auto = context_factory::create(type); return std::make_unique<debug_context>(std::move(inner_context) | `public: static std::unique_ptr<context>` | 创建调试上下文 |
| `RHI_DEBUG_INFO("创建调试上下文 - 后端类型: " + backend_type_to_string(type))` | "创建调试上下文 - 后端类型: " + backend_type_to_string(type): "创建调试上下文 - 后端类型: " + backend_type_to_string(type) | `构造` | 未提供说明 |
| `auto inner_context = context_factory::create(type)` | type: type | `auto inner_context =` | 未提供说明 |
| `static std::unique_ptr<context> wrap_context(std::unique_ptr<context> ctx) { RHI_DEBUG_INFO("包装现有上下文"); return std::make_unique<debug_context>(std::move(ctx)); }` | std::unique_ptr<context> ctx) { RHI_DEBUG_INFO("包装现有上下文"); return std::make_unique<debug_context>(std::move(ctx): std::unique_ptr<context> ctx) { RHI_DEBUG_INFO("包装现有上下文"); return std::make_unique<debug_context>(std::move(ctx) | `std::unique_ptr<context>` | 包装现有上下文 |
| `RHI_DEBUG_INFO("包装现有上下文")` | "包装现有上下文": "包装现有上下文" | `构造` | 未提供说明 |
| `static std::unique_ptr<device> wrap_device(std::unique_ptr<device> dev) { RHI_DEBUG_INFO("包装现有设备"); return std::make_unique<debug_device>(std::move(dev)); }` | std::unique_ptr<device> dev) { RHI_DEBUG_INFO("包装现有设备"); return std::make_unique<debug_device>(std::move(dev): std::unique_ptr<device> dev) { RHI_DEBUG_INFO("包装现有设备"); return std::make_unique<debug_device>(std::move(dev) | `std::unique_ptr<device>` | 包装现有设备 |
| `RHI_DEBUG_INFO("包装现有设备")` | "包装现有设备": "包装现有设备" | `构造` | 未提供说明 |
| `static resource_tracker& get_resource_tracker() { return resource_tracker::get_instance(); }` | ) { return resource_tracker::get_instance(: ) { return resource_tracker::get_instance( | `resource_tracker&` | 获取资源追踪器 |
| `return resource_tracker::get_instance()` | 无 | `return` | 未提供说明 |
| `static void check_resource_leaks() { resource_tracker::get_instance().check_leaks(); }` | ) { resource_tracker::get_instance().check_leaks(: ) { resource_tracker::get_instance().check_leaks( | `void` | 检查资源泄漏 |
| `resource_tracker::get_instance().check_leaks()` | ).check_leaks(: ).check_leaks( | `构造` | 未提供说明 |
| `static resource_tracker::resource_statistics get_resource_statistics() { return resource_tracker::get_instance().get_statistics(); }` | ) { return resource_tracker::get_instance().get_statistics(: ) { return resource_tracker::get_instance().get_statistics( | `resource_tracker::resource_statistics` | 获取资源统计信息 |
| `return resource_tracker::get_instance().get_statistics()` | ).get_statistics(: ).get_statistics( | `return` | 未提供说明 |
| `static void clear_resource_tracking() { resource_tracker::get_instance().clear(); }` | ) { resource_tracker::get_instance().clear(: ) { resource_tracker::get_instance().clear( | `void` | 清空资源追踪记录 |
| `resource_tracker::get_instance().clear()` | ).clear(: ).clear( | `构造` | 未提供说明 |
| `static void set_debug_level(debug_level level) { rhi::debug::set_debug_level(level); }` | level: debug_level level) { rhi::debug::set_debug_level( | `void` | 设置调试级别 |
| `rhi::debug::set_debug_level(level)` | level: level | `构造` | 未提供说明 |
| `static debug_level get_debug_level() { return rhi::debug::get_debug_level(); }` | ) { return rhi::debug::get_debug_level(: ) { return rhi::debug::get_debug_level( | `debug_level` | 获取调试级别 |
| `return rhi::debug::get_debug_level()` | 无 | `return` | 未提供说明 |
| `static bool is_debug_enabled() { return rhi::debug::is_debug_enabled(); }` | ) { return rhi::debug::is_debug_enabled(: ) { return rhi::debug::is_debug_enabled( | `bool` | 检查调试模式是否启用 |
| `return rhi::debug::is_debug_enabled()` | 无 | `return` | 未提供说明 |
| `private: static std::string backend_type_to_string(backend_type type) { switch (type) { case backend_type::opengl: return "OpenGL"; case backend_type::vulkan: return "Vulkan"; case backend_type::directx12: return "DirectX12"; case backend_type::metal: return "Metal"; case backend_type::webui: return "WebUI"; default: return "Unknown"; } }` | type: backend_type type) { switch ( | `private: static std::string` | 后端类型转字符串 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::unique_ptr<context> create_debug_context(backend_type type)` | type: backend_type | `std::unique_ptr<context>` | RHI调试层包装器 |
| `void check_rhi_resource_leaks()` | 无 | `void` | RHI调试层包装器 |
| `resource_tracker::resource_statistics get_rhi_resource_statistics()` | 无 | `resource_tracker::resource_statistics` | RHI调试层包装器 |
| `void set_rhi_debug_level(debug_level level)` | level: debug_level | `void` | RHI调试层包装器 |
| `debug_level get_rhi_debug_level()` | 无 | `debug_level` | RHI调试层包装器 |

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


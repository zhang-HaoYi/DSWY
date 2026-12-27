# debug_layer

> 模块文件：`include/rhi/debug/debug_layer.h`（声明） / 无独立 `.cpp`
> 职责：定义 debug_context、debug_layer 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

> **R1b 起：关闭态整头消失。** 本头受整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 —— `DSWY_RHI_DEBUG_ENABLE=0` 时
> 本模块的类型 / 函数 / 字符串**全部不存在**（C3 关闭态零成本），包含本头的 TU 在关闭态下只拿到宏层。
> 例外：`perf_timeline.h` **不做**整头包裹，它由自有开关 `DSWY_PERF_TIMELINE` 控制（T1 契约，且被
> `dx12_perf_timeline.h` / `dx12_backend_register.cpp` / `profile_layer.cpp` 真实包含）。
> 运行期级别 `debug_level` 与 `RHI_TRACE` 宏在**两态都存在**，定义点见 [rhi_debug_config](rhi_debug_config.md)。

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

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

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

### 5.1 R2 接线：`context_factory::create` 是唯一收敛点

方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md` §6 R2 任务 1。调试层**默认不生效**，必须显式开启：

```cpp
#include "rhi/debug/debug_layer.h"

rhi::debug::debug_layer::enable();                       // 装包装槽位
auto ctx = rhi::context_factory::create(rhi::backend_type::directx12);
// ctx 实际是 rhi::debug::debug_context（已包装）
ctx->initialize();
auto dev = ctx->get_device();                            // 见 5.2：默认返回原生 device
```

关闭态（`DSWY_RHI_DEBUG_ENABLE == 0`）：`debug_hook.h` 整体为空，`context.h` 的包装段整段被 `#if` 剔除 ⇒ `create()` 与基线逐位一致。

**为什么不无条件包装**：`debug_context` 会让所有 `dynamic_cast<dx12_context*>` / `<gl_context*>` 失败（实测调用点 `src/CV/gpu/gpu_backend.cpp:98`、`src/ai_network_gpu/gpu_backend.cpp:98`、`src/AI/neural_network/compute/compute_context_vram.cpp:96`、`tests/rhi/test_dx12_buffer_pool.cpp:52` 等 8 处），DX12 缓冲池会退化成「直接创建」分支，改变行为。

### 5.2 `get_device()` 的两种模式与 active device 解析（C7）

| 模式 | 开关 | 返回值 | 用途 |
|---|---|---|---|
| 透明（缺省） | `set_device_wrapping(false)` | 原生 device | 产品路径。保住后端 RTTI 分派 |
| 包装 | `set_device_wrapping(true)` | `debug_device` | 调试用途。设备 API 追踪 + 资源登记生效 |

两种模式下 `get_device()` 都会**先**执行 `rhi::set_active_device(inner.get())`，**再**返回。因此：

- `rhi::get_active_device()` **恒指向 inner**，不是 wrapper；
- `dynamic_cast<dx12_device*>(rhi::get_active_device())` 与基线一致（`src/rhi/dx12/dx12_backend_register.cpp:36` 的 `resolve_active_dx12_target` 因此不断，`perf_timeline` 仍可用）。

**`debug_device` 为什么默认关闭**：它把 `create_buffer` / `create_texture` 的返回值换成 `debug_buffer` / `debug_texture`，而后端分派全靠 RTTI（`include/rhi/directx12/dx12_command.h:155/746`、`dx12_descriptor_set.h:111/124/136`、`include/rhi/opengl/gl_command.h:277+`），包装后这些 cast 全返回 null ⇒ 抛 `rhi_error("无效的缓冲区对象")`。

需要拿回真实类型时用逃生口：

```cpp
rhi::device* real = rhi::debug::debug_context::get_inner_device(maybe_wrapped);
```

### 5.3 退出报告（C6：直接 I/O，不走 message）

`debug_context` 析构或显式 `shutdown()` 时输出一次退出报告（幂等静态闸门，先到者落地）。见 [debug_exit_report.md](debug_exit_report.md)。

### 5.4 边界与并发约定

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用。包装槽位是 `atomic`，安装/卸载与读取无数据竞争 |
| 资源 | 指针或句柄的生命周期由创建方管理 |
| 退出期 | 析构/`shutdown` 路径**不调用** `print` / `MES`（C6：历史 0xC0000409 / 0xC00005 退出竞态） |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

**包装后 `dynamic_cast<dx12_context*>` 为什么返回 null？**  
`debug_context` 是包装器，不是后端类型。用 `get_inner()` 取回原生 context 再 cast。产品路径默认不包装，因此这个坑只在显式 `enable()` 后出现。

**`debug_device` 开了之后为什么创建缓冲就抛「无效的缓冲区对象」？**  
见 5.2：资源也被包装，后端 RTTI 分派失效。调试用途下可接受，产品路径保持默认关闭。

## 待确认清单

- **`debug_device` 包装的实际可用性**：默认关闭意味着「设备 API 追踪 + 资源登记」在产品路径上不生效。若要求生效，需先解决资源包装破坏 RTTI 的问题（方案 §5 风险条目）。
- 其余项当前未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


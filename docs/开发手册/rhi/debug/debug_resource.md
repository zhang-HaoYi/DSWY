# debug_resource

> 模块文件：`include/rhi/debug/debug_resource.h`（声明） / 无独立 `.cpp`
> 职责：定义 resource_tracker、resource_statistics、debug_buffer、debug_texture、debug_sampler 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

> **R1b 起：关闭态整头消失。** 本头受整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 —— `DSWY_RHI_DEBUG_ENABLE=0` 时
> 本模块的类型 / 函数 / 字符串**全部不存在**（C3 关闭态零成本），包含本头的 TU 在关闭态下只拿到宏层。
> 例外：`perf_timeline.h` **不做**整头包裹，它由自有开关 `DSWY_PERF_TIMELINE` 控制（T1 契约，且被
> `dx12_perf_timeline.h` / `dx12_backend_register.cpp` / `profile_layer.cpp` 真实包含）。
> 运行期级别 `debug_level` 与 `RHI_TRACE` 宏在**两态都存在**，定义点见 [rhi_debug_config](rhi_debug_config.md)。
>
> **T4 起泄漏报告带分配点栈**：`resource_tracker` 在注册资源时用 `debug::stack_trace` 捕获一次分配点栈并保存，`check_leaks()` 的每个泄漏条目都附带该栈；符号解析在捕获时完成，退出期只打印已存字符串。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/debug/debug_resource.h` 的职责是：定义 resource_tracker、resource_statistics、debug_buffer、debug_texture、debug_sampler 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `resource_tracker` | 资源追踪器（单例模式） | 具体后端或调用方按接口使用 |
| `resource_statistics` | 获取资源统计信息 | 具体后端或调用方按接口使用 |
| `debug_buffer` | 调试缓冲区包装器 | 具体后端或调用方按接口使用 |
| `debug_texture` | 调试纹理包装器 | 具体后端或调用方按接口使用 |
| `debug_sampler` | 调试采样器包装器 | 具体后端或调用方按接口使用 |
| `debug_shader` | 调试着色器包装器 | 具体后端或调用方按接口使用 |

设计要点：

- `resource_tracker`：资源追踪器（单例模式）
- `resource_statistics`：获取资源统计信息
- `debug_buffer`：调试缓冲区包装器
- `debug_texture`：调试纹理包装器

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/debug_resource.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `debug_macros.h` | 由源码声明引入 |
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../descriptor_set.h` | 由源码声明引入 |
| `#include` | `unordered_set` | 由源码声明引入 |
| `#include` | `unordered_map` | T4：资源键到分配点栈的映射 |
| `#include` | `debug/stacktrace.hpp` | T4：分配点栈捕获（复用 debug 主分支） |
| `#include` | `sstream` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `class resource_tracker`

资源追踪器（单例模式）

无公开字段。

### `struct resource_statistics`

获取资源统计信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `total_count` | `size_t` | `见定义` | 未提供说明 |
| `buffer_count` | `size_t` | `见定义` | 未提供说明 |
| `texture_count` | `size_t` | `见定义` | 未提供说明 |
| `shader_count` | `size_t` | `见定义` | 未提供说明 |
| `pipeline_count` | `size_t` | `见定义` | 未提供说明 |
| `other_count` | `size_t` | `见定义` | 未提供说明 |

### `class debug_buffer`

调试缓冲区包装器

无公开字段。

### `class debug_texture`

调试纹理包装器

无公开字段。

### `class debug_sampler`

调试采样器包装器

无公开字段。

### `class debug_shader`

调试着色器包装器

无公开字段。

### `class debug_pipeline_layout`

调试管线布局包装器

无公开字段。

### `class debug_graphics_pipeline`

调试图形管线包装器

无公开字段。

### `class debug_compute_pipeline`

调试计算管线包装器

无公开字段。

### `class debug_command_buffer`

调试命令缓冲区包装器

无公开字段。

### `class debug_command_pool`

调试命令池包装器

无公开字段。

### `class debug_fence`

调试围栏包装器

无公开字段。

### `class debug_semaphore`

调试信号量包装器

无公开字段。

### `class debug_swapchain`

调试交换链包装器

无公开字段。

### `class debug_render_pass`

调试渲染通道包装器

无公开字段。

### `class debug_framebuffer`

调试帧缓冲区包装器

无公开字段。

### `class debug_descriptor_set_layout`

调试描述符集布局包装器

无公开字段。

### `class debug_descriptor_set`

调试描述符集包装器

无公开字段。

### `class debug_descriptor_pool`

调试描述符池包装器

无公开字段。

## 4. API 参考

### `resource_tracker`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void register_resource(const std::string& type, void* ptr)` | type: const std::string&, ptr: void* | `void` | 注册资源 |
| `public: static resource_tracker& get_instance() { static resource_tracker instance; return instance; }` | 无 | `public: static resource_tracker&` | 未提供说明 |
| `void register_resource(const std::string& type, void* ptr) { std::lock_guard<std::mutex> lock(tracker_mutex); std::ostringstream oss; oss << type << "_" << ptr; std::string key = oss.str(); allocated_resources.insert(key); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { std::ostringstream msg; msg << "资源注册: " << key << " (当前总数: " << allocated_resources.size() << ")"; print(MES::_log, msg.str()); } #endif }` | type: const std::string&, key: void* ptr) { std::lock_guard<std::mutex> lock(tracker_mutex); std::ostringstream oss; oss << type << "_" << ptr; std::string = oss.str(); allocated_resources.insert(key); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { std::ostringstream msg; msg << "资源注册: " << key << " (当前总数: " << allocated_resources.size() << ")"; print(MES::_log, msg.str() | `void` | 注册资源 |
| `std::lock_guard<std::mutex> lock(tracker_mutex)` | tracker_mutex: tracker_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `std::string key = oss.str()` | 无 | `std::string key = oss.` | 未提供说明 |
| `allocated_resources.insert(key)` | key: key | `allocated_resources.` | 未提供说明 |
| `print(MES::_log, msg.str())` | _log: MES::, msg.str(): msg.str() | `构造` | 未提供说明 |
| `void unregister_resource(const std::string& type, void* ptr) { std::lock_guard<std::mutex> lock(tracker_mutex); std::ostringstream oss; oss << type << "_" << ptr; std::string key = oss.str(); auto it = allocated_resources.find(key); if (it != allocated_resources.end()) { allocated_resources.erase(it); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { std::ostringstream msg; msg << "资源注销: " << key << " (剩余总数: " << allocated_resources.size() << ")"; print(MES::_log, msg.str()); } #endif } else { RHI_DEBUG_WARN("尝试注销未注册的资源: " + key); } }` | type: const std::string&, void* ptr) { std::lock_guard<std::mutex> lock(tracker_mutex); std::ostringstream oss; oss << type << "_" << ptr; std::string key = oss.str(); auto it = allocated_resources.find(key); if (it !: void* ptr) { std::lock_guard<std::mutex> lock(tracker_mutex); std::ostringstream oss; oss << type << "_" << ptr; std::string key = oss.str(); auto it = allocated_resources.find(key); if (it ! = allocated_resources.end()) { allocated_resources.erase(it); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { std::ostringstream msg; msg << "资源注销: " << key << " (剩余总数: " << allocated_resources.size() << ")"; print(MES::_log, msg.str()); } #endif } else { RHI_DEBUG_WARN("尝试注销未注册的资源: " + key | `void` | 注销资源 |
| `auto it = allocated_resources.find(key)` | key: key | `auto it = allocated_resources.` | 未提供说明 |
| `allocated_resources.erase(it)` | it: it | `allocated_resources.` | 未提供说明 |
| `RHI_DEBUG_WARN("尝试注销未注册的资源: " + key)` | key: "尝试注销未注册的资源: " + | `构造` | 未提供说明 |
| `void check_leaks() { std::lock_guard<std::mutex> lock(tracker_mutex); if (!allocated_resources.empty()) { std::ostringstream oss; oss << "检测到 " << allocated_resources.size() << " 个资源未释放！"; RHI_DEBUG_ERROR(oss.str()); int count = 0; for (const auto& resource : allocated_resources) { if (count++ >= 10) { print(MES::_err, "... 还有 " + std::to_string(allocated_resources.size() - 10) + " 个未显示"); break; } print(MES::_err, " - " + resource); } } else { RHI_DEBUG_INFO("所有资源已正确释放，无内存泄漏"); } }` | ) { std::lock_guard<std::mutex> lock(tracker_mutex); if (!allocated_resources.empty()) { std::ostringstream oss; oss << "检测到 " << allocated_resources.size() << " 个资源未释放！"; RHI_DEBUG_ERROR(oss.str()); int count = 0; for (const auto& resource : allocated_resources) { if (count++ >: ) { std::lock_guard<std::mutex> lock(tracker_mutex); if (!allocated_resources.empty()) { std::ostringstream oss; oss << "检测到 " << allocated_resources.size() << " 个资源未释放！"; RHI_DEBUG_ERROR(oss.str()); int count = 0; for (const auto& resource : allocated_resources) { if (count++ > = 10) { print(MES::_err, "... 还有 " + std::to_string(allocated_resources.size() - 10) + " 个未显示"); break; } print(MES::_err, " - " + resource); } } else { RHI_DEBUG_INFO("所有资源已正确释放，无内存泄漏" | `void` | 检查资源泄漏 |
| `RHI_DEBUG_ERROR(oss.str())` | oss.str(): oss.str() | `构造` | 未提供说明 |
| `print(MES::_err, "... 还有 " + std::to_string(allocated_resources.size() - 10) + " 个未显示")` | _err: MES::, "... 还有 " + std::to_string(allocated_resources.size() - 10) + " 个未显示": "... 还有 " + std::to_string(allocated_resources.size() - 10) + " 个未显示" | `构造` | 未提供说明 |
| `print(MES::_err, " - " + resource)` | _err: MES::, resource: " - " + | `构造` | 未提供说明 |
| `RHI_DEBUG_INFO("所有资源已正确释放，无内存泄漏")` | "所有资源已正确释放，无内存泄漏": "所有资源已正确释放，无内存泄漏" | `构造` | 未提供说明 |
| `resource_statistics get_statistics() { std::lock_guard<std::mutex> lock(tracker_mutex); resource_statistics stats = {}; stats.total_count = allocated_resources.size(); for (const auto& resource : allocated_resources) { if (resource.find("buffer") != std::string::npos) { stats.buffer_count++; } else if (resource.find("texture") != std::string::npos) { stats.texture_count++; } else if (resource.find("shader") != std::string::npos) { stats.shader_count++; } else if (resource.find("pipeline") != std::string::npos) { stats.pipeline_count++; } else { stats.other_count++; } } return stats; }` | ) { std::lock_guard<std::mutex> lock(tracker_mutex); resource_statistics stats = {}; stats.total_count = allocated_resources.size(); for (const auto& resource : allocated_resources) { if (resource.find("buffer") != std::string::npos) { stats.buffer_count++; } else if (resource.find("texture") != std::string::npos) { stats.texture_count++; } else if (resource.find("shader") != std::string::npos) { stats.shader_count++; } else if (resource.find("pipeline") !: ) { std::lock_guard<std::mutex> lock(tracker_mutex); resource_statistics stats = {}; stats.total_count = allocated_resources.size(); for (const auto& resource : allocated_resources) { if (resource.find("buffer") != std::string::npos) { stats.buffer_count++; } else if (resource.find("texture") != std::string::npos) { stats.texture_count++; } else if (resource.find("shader") != std::string::npos) { stats.shader_count++; } else if (resource.find("pipeline") ! = std::string::npos | `resource_statistics` | 未提供说明 |
| `stats.total_count = allocated_resources.size()` | 无 | `stats.total_count = allocated_resources.` | 未提供说明 |
| `void clear() { std::lock_guard<std::mutex> lock(tracker_mutex); allocated_resources.clear(); RHI_DEBUG_INFO("资源追踪记录已清空"); }` | ) { std::lock_guard<std::mutex> lock(tracker_mutex); allocated_resources.clear(); RHI_DEBUG_INFO("资源追踪记录已清空": ) { std::lock_guard<std::mutex> lock(tracker_mutex); allocated_resources.clear(); RHI_DEBUG_INFO("资源追踪记录已清空" | `void` | 清空追踪记录（用于重置） |
| `allocated_resources.clear()` | 无 | `allocated_resources.` | 未提供说明 |
| `RHI_DEBUG_INFO("资源追踪记录已清空")` | "资源追踪记录已清空": "资源追踪记录已清空" | `构造` | 未提供说明 |
| `private: resource_tracker() = default` | 无 | `private:` | 未提供说明 |
| `~resource_tracker() { check_leaks(); }` | 无 | `析构` | 未提供说明 |
| `check_leaks()` | 无 | `构造` | 未提供说明 |
| `std::string allocation_stack_of(const std::string& type, void* ptr)` | type: const std::string&, ptr: void* | `std::string` | T4：返回该资源注册时捕获的分配点栈，未注册返回空串；供泄漏取证与测试断言 |

### `debug_buffer`

继承关系：`public buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_buffer() override` | 无 | `析构` | 未提供说明 |
| `size_t get_size() const override` | 无 | `size_t` | 未提供说明 |
| `buffer* get_inner() const` | 无 | `buffer*` | 未提供说明 |
| `public: debug_buffer(std::unique_ptr<buffer> inner_buffer) : inner(std::move(inner_buffer)) { resource_tracker::get_instance().register_resource("buffer", this); RHI_DEBUG_RESOURCE_CREATE("buffer", this); }` | std::unique_ptr<buffer> inner_buffer) : inner(std::move(inner_buffer)) { resource_tracker::get_instance().register_resource("buffer": std::unique_ptr<buffer> inner_buffer) : inner(std::move(inner_buffer)) { resource_tracker::get_instance().register_resource("buffer", this); RHI_DEBUG_RESOURCE_CREATE("buffer": this); RHI_DEBUG_RESOURCE_CREATE("buffer", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("buffer", this)` | ).register_resource("buffer": ).register_resource("buffer", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("buffer", this)` | "buffer": "buffer", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("buffer", this)` | ).unregister_resource("buffer": ).unregister_resource("buffer", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("buffer", this)` | "buffer": "buffer", this: this | `构造` | 未提供说明 |
| `void* map() override { RHI_DEBUG_API_CALL("buffer::map"); return inner->map(); }` | ) override { RHI_DEBUG_API_CALL("buffer::map"); return inner->map(: ) override { RHI_DEBUG_API_CALL("buffer::map"); return inner->map( | `void*` | 未提供说明 |
| `RHI_DEBUG_API_CALL("buffer::map")` | "buffer::map": "buffer::map" | `构造` | 未提供说明 |
| `return inner->map()` | 无 | `return inner->` | 未提供说明 |
| `void unmap() override { RHI_DEBUG_API_CALL("buffer::unmap"); inner->unmap(); }` | ) override { RHI_DEBUG_API_CALL("buffer::unmap"); inner->unmap(: ) override { RHI_DEBUG_API_CALL("buffer::unmap"); inner->unmap( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("buffer::unmap")` | "buffer::unmap": "buffer::unmap" | `构造` | 未提供说明 |
| `inner->unmap()` | 无 | `inner->` | 未提供说明 |
| `size_t get_size() const override { return inner->get_size(); }` | ) const override { return inner->get_size(: ) const override { return inner->get_size( | `size_t` | 未提供说明 |
| `buffer_type get_type() const override { return inner->get_type(); }` | ) const override { return inner->get_type(: ) const override { return inner->get_type( | `buffer_type` | 未提供说明 |
| `return inner->get_type()` | 无 | `return inner->` | 未提供说明 |
| `buffer* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `buffer*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_texture`

继承关系：`public texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_texture() override` | 无 | `析构` | 未提供说明 |
| `extents3d get_extents() const override` | 无 | `extents3d` | 未提供说明 |
| `uint32_t get_array_layers() const override` | 无 | `uint32_t` | 未提供说明 |
| `void* get_native_handle() const override` | 无 | `void*` | 未提供说明 |
| `public: debug_texture(std::unique_ptr<texture> inner_texture) : inner(std::move(inner_texture)) { resource_tracker::get_instance().register_resource("texture", this); RHI_DEBUG_RESOURCE_CREATE("texture", this); }` | std::unique_ptr<texture> inner_texture) : inner(std::move(inner_texture)) { resource_tracker::get_instance().register_resource("texture": std::unique_ptr<texture> inner_texture) : inner(std::move(inner_texture)) { resource_tracker::get_instance().register_resource("texture", this); RHI_DEBUG_RESOURCE_CREATE("texture": this); RHI_DEBUG_RESOURCE_CREATE("texture", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("texture", this)` | ).register_resource("texture": ).register_resource("texture", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("texture", this)` | "texture": "texture", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("texture", this)` | ).unregister_resource("texture": ).unregister_resource("texture", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("texture", this)` | "texture": "texture", this: this | `构造` | 未提供说明 |
| `texture_type get_type() const override { return inner->get_type(); }` | ) const override { return inner->get_type(: ) const override { return inner->get_type( | `texture_type` | 未提供说明 |
| `return inner->get_type()` | 无 | `return inner->` | 未提供说明 |
| `texture_format get_format() const override { return inner->get_format(); }` | ) const override { return inner->get_format(: ) const override { return inner->get_format( | `texture_format` | 未提供说明 |
| `return inner->get_format()` | 无 | `return inner->` | 未提供说明 |
| `extents3d get_extents() const override { return inner->get_extents(); }` | ) const override { return inner->get_extents(: ) const override { return inner->get_extents( | `extents3d` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return inner->get_mip_levels(); }` | ) const override { return inner->get_mip_levels(: ) const override { return inner->get_mip_levels( | `uint32_t` | 未提供说明 |
| `return inner->get_mip_levels()` | 无 | `return inner->` | 未提供说明 |
| `uint32_t get_array_layers() const override { return inner->get_array_layers(); }` | ) const override { return inner->get_array_layers(: ) const override { return inner->get_array_layers( | `uint32_t` | 未提供说明 |
| `void upload_data(const void* data, uint32_t mip_level) override { inner->upload_data(data, mip_level); }` | data: const void*, mip_level: uint32_t mip_level) override { inner->upload_data(data, | `void` | 未提供说明 |
| `inner->upload_data(data, mip_level)` | data: data, mip_level: mip_level | `inner->` | 未提供说明 |
| `void* get_native_handle() const override { return inner->get_native_handle(); }` | ) const override { return inner->get_native_handle(: ) const override { return inner->get_native_handle( | `void*` | 未提供说明 |
| `texture* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `texture*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_sampler`

继承关系：`public sampler`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_sampler() override` | 无 | `析构` | 未提供说明 |
| `public: debug_sampler(std::unique_ptr<sampler> inner_sampler) : inner(std::move(inner_sampler)) { resource_tracker::get_instance().register_resource("sampler", this); RHI_DEBUG_RESOURCE_CREATE("sampler", this); }` | std::unique_ptr<sampler> inner_sampler) : inner(std::move(inner_sampler)) { resource_tracker::get_instance().register_resource("sampler": std::unique_ptr<sampler> inner_sampler) : inner(std::move(inner_sampler)) { resource_tracker::get_instance().register_resource("sampler", this); RHI_DEBUG_RESOURCE_CREATE("sampler": this); RHI_DEBUG_RESOURCE_CREATE("sampler", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("sampler", this)` | ).register_resource("sampler": ).register_resource("sampler", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("sampler", this)` | "sampler": "sampler", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("sampler", this)` | ).unregister_resource("sampler": ).unregister_resource("sampler", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("sampler", this)` | "sampler": "sampler", this: this | `构造` | 未提供说明 |
| `sampler* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `sampler*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_shader`

继承关系：`public shader`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_shader() override` | 无 | `析构` | 未提供说明 |
| `public: debug_shader(std::unique_ptr<shader> inner_shader) : inner(std::move(inner_shader)) { resource_tracker::get_instance().register_resource("shader", this); RHI_DEBUG_RESOURCE_CREATE("shader", this); }` | std::unique_ptr<shader> inner_shader) : inner(std::move(inner_shader)) { resource_tracker::get_instance().register_resource("shader": std::unique_ptr<shader> inner_shader) : inner(std::move(inner_shader)) { resource_tracker::get_instance().register_resource("shader", this); RHI_DEBUG_RESOURCE_CREATE("shader": this); RHI_DEBUG_RESOURCE_CREATE("shader", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("shader", this)` | ).register_resource("shader": ).register_resource("shader", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("shader", this)` | "shader": "shader", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("shader", this)` | ).unregister_resource("shader": ).unregister_resource("shader", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("shader", this)` | "shader": "shader", this: this | `构造` | 未提供说明 |
| `shader* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `shader*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_pipeline_layout`

继承关系：`public pipeline_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_pipeline_layout() override` | 无 | `析构` | 未提供说明 |
| `pipeline_layout* get_inner() const` | 无 | `pipeline_layout*` | 未提供说明 |
| `public: debug_pipeline_layout(std::unique_ptr<pipeline_layout> inner_layout) : inner(std::move(inner_layout)) { resource_tracker::get_instance().register_resource("pipeline_layout", this); RHI_DEBUG_RESOURCE_CREATE("pipeline_layout", this); }` | std::unique_ptr<pipeline_layout> inner_layout) : inner(std::move(inner_layout)) { resource_tracker::get_instance().register_resource("pipeline_layout": std::unique_ptr<pipeline_layout> inner_layout) : inner(std::move(inner_layout)) { resource_tracker::get_instance().register_resource("pipeline_layout", this); RHI_DEBUG_RESOURCE_CREATE("pipeline_layout": this); RHI_DEBUG_RESOURCE_CREATE("pipeline_layout", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("pipeline_layout", this)` | ).register_resource("pipeline_layout": ).register_resource("pipeline_layout", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("pipeline_layout", this)` | "pipeline_layout": "pipeline_layout", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("pipeline_layout", this)` | ).unregister_resource("pipeline_layout": ).unregister_resource("pipeline_layout", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("pipeline_layout", this)` | "pipeline_layout": "pipeline_layout", this: this | `构造` | 未提供说明 |
| `void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) override { RHI_DEBUG_API_CALL("pipeline_layout::bind_descriptor_set"); inner->bind_descriptor_set(set, set_index); }` | set: descriptor_set*, set_index: uint32_t = 0) override { RHI_DEBUG_API_CALL("pipeline_layout::bind_descriptor_set"); inner->bind_descriptor_set(set, set_index | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("pipeline_layout::bind_descriptor_set")` | "pipeline_layout::bind_descriptor_set": "pipeline_layout::bind_descriptor_set" | `构造` | 未提供说明 |
| `inner->bind_descriptor_set(set, set_index)` | set: set, set_index: set_index | `inner->` | 未提供说明 |
| `descriptor_set* get_descriptor_set(uint32_t set_index = 0) const override { RHI_DEBUG_API_CALL("pipeline_layout::get_descriptor_set"); return inner->get_descriptor_set(set_index); }` | set_index: uint32_t = 0) const override { RHI_DEBUG_API_CALL("pipeline_layout::get_descriptor_set"); return inner->get_descriptor_set(set_index | `descriptor_set*` | 未提供说明 |
| `RHI_DEBUG_API_CALL("pipeline_layout::get_descriptor_set")` | "pipeline_layout::get_descriptor_set": "pipeline_layout::get_descriptor_set" | `构造` | 未提供说明 |
| `return inner->get_descriptor_set(set_index)` | set_index: set_index | `return inner->` | 未提供说明 |
| `pipeline_layout* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `pipeline_layout*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_graphics_pipeline`

继承关系：`public graphics_pipeline`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_graphics_pipeline() override` | 无 | `析构` | 未提供说明 |
| `public: debug_graphics_pipeline(std::unique_ptr<graphics_pipeline> inner_pipeline) : inner(std::move(inner_pipeline)) { resource_tracker::get_instance().register_resource("graphics_pipeline", this); RHI_DEBUG_RESOURCE_CREATE("graphics_pipeline", this); }` | std::unique_ptr<graphics_pipeline> inner_pipeline) : inner(std::move(inner_pipeline)) { resource_tracker::get_instance().register_resource("graphics_pipeline": std::unique_ptr<graphics_pipeline> inner_pipeline) : inner(std::move(inner_pipeline)) { resource_tracker::get_instance().register_resource("graphics_pipeline", this); RHI_DEBUG_RESOURCE_CREATE("graphics_pipeline": this); RHI_DEBUG_RESOURCE_CREATE("graphics_pipeline", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("graphics_pipeline", this)` | ).register_resource("graphics_pipeline": ).register_resource("graphics_pipeline", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("graphics_pipeline", this)` | "graphics_pipeline": "graphics_pipeline", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("graphics_pipeline", this)` | ).unregister_resource("graphics_pipeline": ).unregister_resource("graphics_pipeline", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("graphics_pipeline", this)` | "graphics_pipeline": "graphics_pipeline", this: this | `构造` | 未提供说明 |
| `graphics_pipeline* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `graphics_pipeline*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_compute_pipeline`

继承关系：`public compute_pipeline`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_compute_pipeline() override` | 无 | `析构` | 未提供说明 |
| `public: debug_compute_pipeline(std::unique_ptr<compute_pipeline> inner_pipeline) : inner(std::move(inner_pipeline)) { resource_tracker::get_instance().register_resource("compute_pipeline", this); RHI_DEBUG_RESOURCE_CREATE("compute_pipeline", this); }` | std::unique_ptr<compute_pipeline> inner_pipeline) : inner(std::move(inner_pipeline)) { resource_tracker::get_instance().register_resource("compute_pipeline": std::unique_ptr<compute_pipeline> inner_pipeline) : inner(std::move(inner_pipeline)) { resource_tracker::get_instance().register_resource("compute_pipeline", this); RHI_DEBUG_RESOURCE_CREATE("compute_pipeline": this); RHI_DEBUG_RESOURCE_CREATE("compute_pipeline", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("compute_pipeline", this)` | ).register_resource("compute_pipeline": ).register_resource("compute_pipeline", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("compute_pipeline", this)` | "compute_pipeline": "compute_pipeline", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("compute_pipeline", this)` | ).unregister_resource("compute_pipeline": ).unregister_resource("compute_pipeline", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("compute_pipeline", this)` | "compute_pipeline": "compute_pipeline", this: this | `构造` | 未提供说明 |
| `compute_pipeline* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `compute_pipeline*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_command_buffer`

继承关系：`public command_buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_command_buffer() override` | 无 | `析构` | 未提供说明 |
| `void resource_barrier() override` | 无 | `void` | 未提供说明 |
| `void draw_indexed(uint32_t index_count, uint32_t instance_count = 1) override` | index_count: uint32_t, instance_count: uint32_t = 1 | `void` | 未提供说明 |
| `void copy_buffer(const buffer& src, const buffer& dst, size_t size) override` | src: const buffer&, dst: const buffer&, size: size_t | `void` | 未提供说明 |
| `void clear_color(texture& texture, const clear_value& value) override` | texture: texture&, value: const clear_value& | `void` | 未提供说明 |
| `void begin_render_pass(const render_pass& render_pass, const framebuffer& framebuffer) override` | render_pass: const render_pass&, framebuffer: const framebuffer& | `void` | 未提供说明 |
| `void transition_resource( texture& tex, resource_state old_state, resource_state new_state ) override` | tex: texture&, old_state: resource_state, new_state: resource_state | `void` | 未提供说明 |
| `command_buffer* get_inner() const` | 无 | `command_buffer*` | 未提供说明 |
| `public: debug_command_buffer(std::unique_ptr<command_buffer> inner_cmd_buffer) : inner(std::move(inner_cmd_buffer)) { resource_tracker::get_instance().register_resource("command_buffer", this); RHI_DEBUG_RESOURCE_CREATE("command_buffer", this); }` | std::unique_ptr<command_buffer> inner_cmd_buffer) : inner(std::move(inner_cmd_buffer)) { resource_tracker::get_instance().register_resource("command_buffer": std::unique_ptr<command_buffer> inner_cmd_buffer) : inner(std::move(inner_cmd_buffer)) { resource_tracker::get_instance().register_resource("command_buffer", this); RHI_DEBUG_RESOURCE_CREATE("command_buffer": this); RHI_DEBUG_RESOURCE_CREATE("command_buffer", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("command_buffer", this)` | ).register_resource("command_buffer": ).register_resource("command_buffer", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("command_buffer", this)` | "command_buffer": "command_buffer", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("command_buffer", this)` | ).unregister_resource("command_buffer": ).unregister_resource("command_buffer", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("command_buffer", this)` | "command_buffer": "command_buffer", this: this | `构造` | 未提供说明 |
| `void begin() override { RHI_DEBUG_API_CALL("command_buffer::begin"); inner->begin(); }` | ) override { RHI_DEBUG_API_CALL("command_buffer::begin"); inner->begin(: ) override { RHI_DEBUG_API_CALL("command_buffer::begin"); inner->begin( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::begin")` | "command_buffer::begin": "command_buffer::begin" | `构造` | 未提供说明 |
| `inner->begin()` | 无 | `inner->` | 未提供说明 |
| `void end() override { RHI_DEBUG_API_CALL("command_buffer::end"); inner->end(); }` | ) override { RHI_DEBUG_API_CALL("command_buffer::end"); inner->end(: ) override { RHI_DEBUG_API_CALL("command_buffer::end"); inner->end( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::end")` | "command_buffer::end": "command_buffer::end" | `构造` | 未提供说明 |
| `inner->end()` | 无 | `inner->` | 未提供说明 |
| `void resource_barrier() override { RHI_DEBUG_API_CALL("command_buffer::resource_barrier"); inner->resource_barrier(); }` | ) override { RHI_DEBUG_API_CALL("command_buffer::resource_barrier"); inner->resource_barrier(: ) override { RHI_DEBUG_API_CALL("command_buffer::resource_barrier"); inner->resource_barrier( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::resource_barrier")` | "command_buffer::resource_barrier": "command_buffer::resource_barrier" | `构造` | 未提供说明 |
| `void draw(uint32_t vertex_count, uint32_t instance_count = 1) override { RHI_DEBUG_API_CALL("command_buffer::draw"); inner->draw(vertex_count, instance_count); }` | vertex_count: uint32_t, instance_count: uint32_t = 1) override { RHI_DEBUG_API_CALL("command_buffer::draw"); inner->draw(vertex_count, instance_count | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::draw")` | "command_buffer::draw": "command_buffer::draw" | `构造` | 未提供说明 |
| `inner->draw(vertex_count, instance_count)` | vertex_count: vertex_count, instance_count: instance_count | `inner->` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::draw_indexed")` | "command_buffer::draw_indexed": "command_buffer::draw_indexed" | `构造` | 未提供说明 |
| `inner->draw_indexed(index_count, instance_count)` | index_count: index_count, instance_count: instance_count | `inner->` | 未提供说明 |
| `void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override { RHI_DEBUG_API_CALL("command_buffer::dispatch"); inner->dispatch(group_count_x, group_count_y, group_count_z); }` | group_count_x: uint32_t, group_count_y: uint32_t, group_count_z: uint32_t group_count_z) override { RHI_DEBUG_API_CALL("command_buffer::dispatch"); inner->dispatch(group_count_x, group_count_y, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::dispatch")` | "command_buffer::dispatch": "command_buffer::dispatch" | `构造` | 未提供说明 |
| `inner->dispatch(group_count_x, group_count_y, group_count_z)` | group_count_x: group_count_x, group_count_y: group_count_y, group_count_z: group_count_z | `inner->` | 未提供说明 |
| `void copy_buffer(const buffer& src, const buffer& dst, size_t size) override { RHI_DEBUG_API_CALL("command_buffer::copy_buffer"); inner->copy_buffer(src, dst, size); }` | src: const buffer&, dst: const buffer&, size: size_t size) override { RHI_DEBUG_API_CALL("command_buffer::copy_buffer"); inner->copy_buffer(src, dst, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::copy_buffer")` | "command_buffer::copy_buffer": "command_buffer::copy_buffer" | `构造` | 未提供说明 |
| `inner->copy_buffer(src, dst, size)` | src: src, dst: dst, size: size | `inner->` | 未提供说明 |
| `void copy_buffer_to_texture(const buffer& src, texture& dst) override { RHI_DEBUG_API_CALL("command_buffer::copy_buffer_to_texture"); inner->copy_buffer_to_texture(src, dst); }` | src: const buffer&, dst: texture& dst) override { RHI_DEBUG_API_CALL("command_buffer::copy_buffer_to_texture"); inner->copy_buffer_to_texture(src, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::copy_buffer_to_texture")` | "command_buffer::copy_buffer_to_texture": "command_buffer::copy_buffer_to_texture" | `构造` | 未提供说明 |
| `inner->copy_buffer_to_texture(src, dst)` | src: src, dst: dst | `inner->` | 未提供说明 |
| `void clear_color(texture& texture, const clear_value& value) override { RHI_DEBUG_API_CALL("command_buffer::clear_color"); inner->clear_color(texture, value); }` | texture: texture&, value: const clear_value& value) override { RHI_DEBUG_API_CALL("command_buffer::clear_color"); inner->clear_color(texture, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::clear_color")` | "command_buffer::clear_color": "command_buffer::clear_color" | `构造` | 未提供说明 |
| `inner->clear_color(texture, value)` | texture: texture, value: value | `inner->` | 未提供说明 |
| `void clear_depth_stencil(texture& texture, float depth, uint32_t stencil) override { RHI_DEBUG_API_CALL("command_buffer::clear_depth_stencil"); inner->clear_depth_stencil(texture, depth, stencil); }` | texture: texture&, depth: float, stencil: uint32_t stencil) override { RHI_DEBUG_API_CALL("command_buffer::clear_depth_stencil"); inner->clear_depth_stencil(texture, depth, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::clear_depth_stencil")` | "command_buffer::clear_depth_stencil": "command_buffer::clear_depth_stencil" | `构造` | 未提供说明 |
| `inner->clear_depth_stencil(texture, depth, stencil)` | texture: texture, depth: depth, stencil: stencil | `inner->` | 未提供说明 |
| `void begin_render_pass(const render_pass& render_pass, const framebuffer& framebuffer) override { RHI_DEBUG_API_CALL("command_buffer::begin_render_pass"); inner->begin_render_pass(render_pass, framebuffer); }` | render_pass: const render_pass&, framebuffer: const framebuffer& framebuffer) override { RHI_DEBUG_API_CALL("command_buffer::begin_render_pass"); inner->begin_render_pass(render_pass, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::begin_render_pass")` | "command_buffer::begin_render_pass": "command_buffer::begin_render_pass" | `构造` | 未提供说明 |
| `inner->begin_render_pass(render_pass, framebuffer)` | render_pass: render_pass, framebuffer: framebuffer | `inner->` | 未提供说明 |
| `void end_render_pass() override { RHI_DEBUG_API_CALL("command_buffer::end_render_pass"); inner->end_render_pass(); }` | ) override { RHI_DEBUG_API_CALL("command_buffer::end_render_pass"); inner->end_render_pass(: ) override { RHI_DEBUG_API_CALL("command_buffer::end_render_pass"); inner->end_render_pass( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::end_render_pass")` | "command_buffer::end_render_pass": "command_buffer::end_render_pass" | `构造` | 未提供说明 |
| `inner->end_render_pass()` | 无 | `inner->` | 未提供说明 |
| `void transition_resource( texture& tex, resource_state old_state, resource_state new_state ) override { RHI_DEBUG_API_CALL("command_buffer::transition_resource(texture)"); inner->transition_resource(tex, old_state, new_state); }` | tex: texture&, old_state: resource_state, new_state: resource_state new_state ) override { RHI_DEBUG_API_CALL("command_buffer::transition_resource(texture)"); inner->transition_resource(tex, old_state, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::transition_resource(texture)")` | "command_buffer::transition_resource(texture)": "command_buffer::transition_resource(texture)" | `构造` | 未提供说明 |
| `inner->transition_resource(tex, old_state, new_state)` | tex: tex, old_state: old_state, new_state: new_state | `inner->` | 未提供说明 |
| `void transition_resource( buffer& buf, resource_state old_state, resource_state new_state ) override { RHI_DEBUG_API_CALL("command_buffer::transition_resource(buffer)"); inner->transition_resource(buf, old_state, new_state); }` | buf: buffer&, old_state: resource_state, new_state: resource_state new_state ) override { RHI_DEBUG_API_CALL("command_buffer::transition_resource(buffer)"); inner->transition_resource(buf, old_state, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_buffer::transition_resource(buffer)")` | "command_buffer::transition_resource(buffer)": "command_buffer::transition_resource(buffer)" | `构造` | 未提供说明 |
| `inner->transition_resource(buf, old_state, new_state)` | buf: buf, old_state: old_state, new_state: new_state | `inner->` | 未提供说明 |
| `command_buffer* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `command_buffer*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_command_pool`

继承关系：`public command_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_command_pool() override` | 无 | `析构` | 未提供说明 |
| `public: debug_command_pool(std::unique_ptr<command_pool> inner_pool) : inner(std::move(inner_pool)) { resource_tracker::get_instance().register_resource("command_pool", this); RHI_DEBUG_RESOURCE_CREATE("command_pool", this); }` | std::unique_ptr<command_pool> inner_pool) : inner(std::move(inner_pool)) { resource_tracker::get_instance().register_resource("command_pool": std::unique_ptr<command_pool> inner_pool) : inner(std::move(inner_pool)) { resource_tracker::get_instance().register_resource("command_pool", this); RHI_DEBUG_RESOURCE_CREATE("command_pool": this); RHI_DEBUG_RESOURCE_CREATE("command_pool", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("command_pool", this)` | ).register_resource("command_pool": ).register_resource("command_pool", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("command_pool", this)` | "command_pool": "command_pool", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("command_pool", this)` | ).unregister_resource("command_pool": ).unregister_resource("command_pool", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("command_pool", this)` | "command_pool": "command_pool", this: this | `构造` | 未提供说明 |
| `std::unique_ptr<command_buffer> create_command_buffer() override { RHI_DEBUG_API_CALL("command_pool::create_command_buffer"); auto inner_buffer = inner->create_command_buffer(); return std::make_unique<debug_command_buffer>(std::move(inner_buffer)); }` | inner_buffer: ) override { RHI_DEBUG_API_CALL("command_pool::create_command_buffer"); auto = inner->create_command_buffer(); return std::make_unique<debug_command_buffer>(std::move(inner_buffer) | `std::unique_ptr<command_buffer>` | 未提供说明 |
| `RHI_DEBUG_API_CALL("command_pool::create_command_buffer")` | "command_pool::create_command_buffer": "command_pool::create_command_buffer" | `构造` | 未提供说明 |
| `auto inner_buffer = inner->create_command_buffer()` | 无 | `auto inner_buffer = inner->` | 未提供说明 |
| `command_pool* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `command_pool*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_fence`

继承关系：`public fence`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_fence() override` | 无 | `析构` | 未提供说明 |
| `bool is_signaled() override` | 无 | `bool` | 未提供说明 |
| `public: debug_fence(std::unique_ptr<fence> inner_fence) : inner(std::move(inner_fence)) { resource_tracker::get_instance().register_resource("fence", this); RHI_DEBUG_RESOURCE_CREATE("fence", this); }` | std::unique_ptr<fence> inner_fence) : inner(std::move(inner_fence)) { resource_tracker::get_instance().register_resource("fence": std::unique_ptr<fence> inner_fence) : inner(std::move(inner_fence)) { resource_tracker::get_instance().register_resource("fence", this); RHI_DEBUG_RESOURCE_CREATE("fence": this); RHI_DEBUG_RESOURCE_CREATE("fence", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("fence", this)` | ).register_resource("fence": ).register_resource("fence", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("fence", this)` | "fence": "fence", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("fence", this)` | ).unregister_resource("fence": ).unregister_resource("fence", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("fence", this)` | "fence": "fence", this: this | `构造` | 未提供说明 |
| `void wait() override { RHI_DEBUG_API_CALL("fence::wait"); inner->wait(); }` | ) override { RHI_DEBUG_API_CALL("fence::wait"); inner->wait(: ) override { RHI_DEBUG_API_CALL("fence::wait"); inner->wait( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("fence::wait")` | "fence::wait": "fence::wait" | `构造` | 未提供说明 |
| `inner->wait()` | 无 | `inner->` | 未提供说明 |
| `void reset() override { RHI_DEBUG_API_CALL("fence::reset"); inner->reset(); }` | ) override { RHI_DEBUG_API_CALL("fence::reset"); inner->reset(: ) override { RHI_DEBUG_API_CALL("fence::reset"); inner->reset( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("fence::reset")` | "fence::reset": "fence::reset" | `构造` | 未提供说明 |
| `inner->reset()` | 无 | `inner->` | 未提供说明 |
| `bool is_signaled() override { return inner->is_signaled(); }` | ) override { return inner->is_signaled(: ) override { return inner->is_signaled( | `bool` | 未提供说明 |
| `fence* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `fence*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_semaphore`

继承关系：`public semaphore`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_semaphore() override` | 无 | `析构` | 未提供说明 |
| `public: debug_semaphore(std::unique_ptr<semaphore> inner_semaphore) : inner(std::move(inner_semaphore)) { resource_tracker::get_instance().register_resource("semaphore", this); RHI_DEBUG_RESOURCE_CREATE("semaphore", this); }` | std::unique_ptr<semaphore> inner_semaphore) : inner(std::move(inner_semaphore)) { resource_tracker::get_instance().register_resource("semaphore": std::unique_ptr<semaphore> inner_semaphore) : inner(std::move(inner_semaphore)) { resource_tracker::get_instance().register_resource("semaphore", this); RHI_DEBUG_RESOURCE_CREATE("semaphore": this); RHI_DEBUG_RESOURCE_CREATE("semaphore", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("semaphore", this)` | ).register_resource("semaphore": ).register_resource("semaphore", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("semaphore", this)` | "semaphore": "semaphore", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("semaphore", this)` | ).unregister_resource("semaphore": ).unregister_resource("semaphore", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("semaphore", this)` | "semaphore": "semaphore", this: this | `构造` | 未提供说明 |
| `semaphore* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `semaphore*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_swapchain`

继承关系：`public swapchain`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_swapchain() override` | 无 | `析构` | 未提供说明 |
| `extents2d get_extents() const override` | 无 | `extents2d` | 未提供说明 |
| `std::unique_ptr<texture> get_image(uint32_t index) override` | index: uint32_t | `std::unique_ptr<texture>` | 未提供说明 |
| `public: debug_swapchain(std::unique_ptr<swapchain> inner_swapchain) : inner(std::move(inner_swapchain)) { resource_tracker::get_instance().register_resource("swapchain", this); RHI_DEBUG_RESOURCE_CREATE("swapchain", this); }` | std::unique_ptr<swapchain> inner_swapchain) : inner(std::move(inner_swapchain)) { resource_tracker::get_instance().register_resource("swapchain": std::unique_ptr<swapchain> inner_swapchain) : inner(std::move(inner_swapchain)) { resource_tracker::get_instance().register_resource("swapchain", this); RHI_DEBUG_RESOURCE_CREATE("swapchain": this); RHI_DEBUG_RESOURCE_CREATE("swapchain", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("swapchain", this)` | ).register_resource("swapchain": ).register_resource("swapchain", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("swapchain", this)` | "swapchain": "swapchain", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("swapchain", this)` | ).unregister_resource("swapchain": ).unregister_resource("swapchain", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("swapchain", this)` | "swapchain": "swapchain", this: this | `构造` | 未提供说明 |
| `uint32_t acquire_next_image() override { RHI_DEBUG_API_CALL("swapchain::acquire_next_image"); return inner->acquire_next_image(); }` | ) override { RHI_DEBUG_API_CALL("swapchain::acquire_next_image"); return inner->acquire_next_image(: ) override { RHI_DEBUG_API_CALL("swapchain::acquire_next_image"); return inner->acquire_next_image( | `uint32_t` | 未提供说明 |
| `RHI_DEBUG_API_CALL("swapchain::acquire_next_image")` | "swapchain::acquire_next_image": "swapchain::acquire_next_image" | `构造` | 未提供说明 |
| `return inner->acquire_next_image()` | 无 | `return inner->` | 未提供说明 |
| `void present(uint32_t image_index) override { RHI_DEBUG_API_CALL("swapchain::present"); inner->present(image_index); }` | image_index: uint32_t image_index) override { RHI_DEBUG_API_CALL("swapchain::present"); inner->present( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("swapchain::present")` | "swapchain::present": "swapchain::present" | `构造` | 未提供说明 |
| `inner->present(image_index)` | image_index: image_index | `inner->` | 未提供说明 |
| `extents2d get_extents() const override { return inner->get_extents(); }` | ) const override { return inner->get_extents(: ) const override { return inner->get_extents( | `extents2d` | 未提供说明 |
| `uint32_t get_image_count() const override { return inner->get_image_count(); }` | ) const override { return inner->get_image_count(: ) const override { return inner->get_image_count( | `uint32_t` | 未提供说明 |
| `return inner->get_image_count()` | 无 | `return inner->` | 未提供说明 |
| `std::unique_ptr<texture> get_image(uint32_t index) override { RHI_DEBUG_API_CALL("swapchain::get_image"); auto inner_texture = inner->get_image(index); return std::make_unique<debug_texture>(std::move(inner_texture)); }` | inner_texture: uint32_t index) override { RHI_DEBUG_API_CALL("swapchain::get_image"); auto = inner->get_image(index); return std::make_unique<debug_texture>(std::move(inner_texture) | `std::unique_ptr<texture>` | 未提供说明 |
| `RHI_DEBUG_API_CALL("swapchain::get_image")` | "swapchain::get_image": "swapchain::get_image" | `构造` | 未提供说明 |
| `auto inner_texture = inner->get_image(index)` | index: index | `auto inner_texture = inner->` | 未提供说明 |
| `swapchain* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `swapchain*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_render_pass`

继承关系：`public render_pass`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_render_pass() override` | 无 | `析构` | 未提供说明 |
| `public: debug_render_pass(std::unique_ptr<render_pass> inner_render_pass) : inner(std::move(inner_render_pass)) { resource_tracker::get_instance().register_resource("render_pass", this); RHI_DEBUG_RESOURCE_CREATE("render_pass", this); }` | std::unique_ptr<render_pass> inner_render_pass) : inner(std::move(inner_render_pass)) { resource_tracker::get_instance().register_resource("render_pass": std::unique_ptr<render_pass> inner_render_pass) : inner(std::move(inner_render_pass)) { resource_tracker::get_instance().register_resource("render_pass", this); RHI_DEBUG_RESOURCE_CREATE("render_pass": this); RHI_DEBUG_RESOURCE_CREATE("render_pass", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("render_pass", this)` | ).register_resource("render_pass": ).register_resource("render_pass", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("render_pass", this)` | "render_pass": "render_pass", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("render_pass", this)` | ).unregister_resource("render_pass": ).unregister_resource("render_pass", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("render_pass", this)` | "render_pass": "render_pass", this: this | `构造` | 未提供说明 |
| `render_pass* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `render_pass*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_framebuffer`

继承关系：`public framebuffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_framebuffer() override` | 无 | `析构` | 未提供说明 |
| `public: debug_framebuffer(std::unique_ptr<framebuffer> inner_framebuffer) : inner(std::move(inner_framebuffer)) { resource_tracker::get_instance().register_resource("framebuffer", this); RHI_DEBUG_RESOURCE_CREATE("framebuffer", this); }` | std::unique_ptr<framebuffer> inner_framebuffer) : inner(std::move(inner_framebuffer)) { resource_tracker::get_instance().register_resource("framebuffer": std::unique_ptr<framebuffer> inner_framebuffer) : inner(std::move(inner_framebuffer)) { resource_tracker::get_instance().register_resource("framebuffer", this); RHI_DEBUG_RESOURCE_CREATE("framebuffer": this); RHI_DEBUG_RESOURCE_CREATE("framebuffer", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("framebuffer", this)` | ).register_resource("framebuffer": ).register_resource("framebuffer", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("framebuffer", this)` | "framebuffer": "framebuffer", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("framebuffer", this)` | ).unregister_resource("framebuffer": ).unregister_resource("framebuffer", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("framebuffer", this)` | "framebuffer": "framebuffer", this: this | `构造` | 未提供说明 |
| `extents2d get_extents() const override { return inner->get_extents(); }` | ) const override { return inner->get_extents(: ) const override { return inner->get_extents( | `extents2d` | 未提供说明 |
| `return inner->get_extents()` | 无 | `return inner->` | 未提供说明 |
| `framebuffer* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `framebuffer*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_descriptor_set_layout`

继承关系：`public descriptor_set_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_descriptor_set_layout() override` | 无 | `析构` | 未提供说明 |
| `public: debug_descriptor_set_layout(std::unique_ptr<descriptor_set_layout> inner_layout) : inner(std::move(inner_layout)) { resource_tracker::get_instance().register_resource("descriptor_set_layout", this); RHI_DEBUG_RESOURCE_CREATE("descriptor_set_layout", this); }` | std::unique_ptr<descriptor_set_layout> inner_layout) : inner(std::move(inner_layout)) { resource_tracker::get_instance().register_resource("descriptor_set_layout": std::unique_ptr<descriptor_set_layout> inner_layout) : inner(std::move(inner_layout)) { resource_tracker::get_instance().register_resource("descriptor_set_layout", this); RHI_DEBUG_RESOURCE_CREATE("descriptor_set_layout": this); RHI_DEBUG_RESOURCE_CREATE("descriptor_set_layout", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("descriptor_set_layout", this)` | ).register_resource("descriptor_set_layout": ).register_resource("descriptor_set_layout", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("descriptor_set_layout", this)` | "descriptor_set_layout": "descriptor_set_layout", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("descriptor_set_layout", this)` | ).unregister_resource("descriptor_set_layout": ).unregister_resource("descriptor_set_layout", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("descriptor_set_layout", this)` | "descriptor_set_layout": "descriptor_set_layout", this: this | `构造` | 未提供说明 |
| `const descriptor_set_layout_create_info& get_create_info() const override { return inner->get_create_info(); }` | ) const override { return inner->get_create_info(: ) const override { return inner->get_create_info( | `const descriptor_set_layout_create_info&` | 未提供说明 |
| `return inner->get_create_info()` | 无 | `return inner->` | 未提供说明 |
| `descriptor_set_layout* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `descriptor_set_layout*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_descriptor_set`

继承关系：`public descriptor_set`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_descriptor_set() override` | 无 | `析构` | 未提供说明 |
| `descriptor_set_layout* get_layout() const override` | 无 | `descriptor_set_layout*` | 未提供说明 |
| `public: debug_descriptor_set(std::unique_ptr<descriptor_set> inner_set) : inner(std::move(inner_set)) { resource_tracker::get_instance().register_resource("descriptor_set", this); RHI_DEBUG_RESOURCE_CREATE("descriptor_set", this); }` | std::unique_ptr<descriptor_set> inner_set) : inner(std::move(inner_set)) { resource_tracker::get_instance().register_resource("descriptor_set": std::unique_ptr<descriptor_set> inner_set) : inner(std::move(inner_set)) { resource_tracker::get_instance().register_resource("descriptor_set", this); RHI_DEBUG_RESOURCE_CREATE("descriptor_set": this); RHI_DEBUG_RESOURCE_CREATE("descriptor_set", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("descriptor_set", this)` | ).register_resource("descriptor_set": ).register_resource("descriptor_set", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("descriptor_set", this)` | "descriptor_set": "descriptor_set", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("descriptor_set", this)` | ).unregister_resource("descriptor_set": ).unregister_resource("descriptor_set", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("descriptor_set", this)` | "descriptor_set": "descriptor_set", this: this | `构造` | 未提供说明 |
| `void write(const std::vector<descriptor_write>& writes) override { RHI_DEBUG_API_CALL("descriptor_set::write"); inner->write(writes); }` | writes: const std::vector<descriptor_write>& writes) override { RHI_DEBUG_API_CALL("descriptor_set::write"); inner->write( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("descriptor_set::write")` | "descriptor_set::write": "descriptor_set::write" | `构造` | 未提供说明 |
| `inner->write(writes)` | writes: writes | `inner->` | 未提供说明 |
| `void copy_from(const descriptor_set& src, const std::vector<descriptor_copy>& copies) override { RHI_DEBUG_API_CALL("descriptor_set::copy_from"); inner->copy_from(*static_cast<const debug_descriptor_set*>(&src)->inner, copies); }` | src: const descriptor_set&, copies: const std::vector<descriptor_copy>& copies) override { RHI_DEBUG_API_CALL("descriptor_set::copy_from"); inner->copy_from(*static_cast<const debug_descriptor_set*>(&src)->inner, | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("descriptor_set::copy_from")` | "descriptor_set::copy_from": "descriptor_set::copy_from" | `构造` | 未提供说明 |
| `inner->copy_from(*static_cast<const debug_descriptor_set*>(&src)->inner, copies)` | copies: *static_cast<const debug_descriptor_set*>(&src)->inner, | `inner->` | 未提供说明 |
| `descriptor_set_layout* get_layout() const override { return inner->get_layout(); }` | ) const override { return inner->get_layout(: ) const override { return inner->get_layout( | `descriptor_set_layout*` | 未提供说明 |
| `descriptor_set* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `descriptor_set*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

### `debug_descriptor_pool`

继承关系：`public descriptor_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~debug_descriptor_pool() override` | 无 | `析构` | 未提供说明 |
| `descriptor_pool* get_inner() const` | 无 | `descriptor_pool*` | 未提供说明 |
| `public: debug_descriptor_pool(std::unique_ptr<descriptor_pool> inner_pool) : inner(std::move(inner_pool)) { resource_tracker::get_instance().register_resource("descriptor_pool", this); RHI_DEBUG_RESOURCE_CREATE("descriptor_pool", this); }` | std::unique_ptr<descriptor_pool> inner_pool) : inner(std::move(inner_pool)) { resource_tracker::get_instance().register_resource("descriptor_pool": std::unique_ptr<descriptor_pool> inner_pool) : inner(std::move(inner_pool)) { resource_tracker::get_instance().register_resource("descriptor_pool", this); RHI_DEBUG_RESOURCE_CREATE("descriptor_pool": this); RHI_DEBUG_RESOURCE_CREATE("descriptor_pool", this: this | `public:` | 未提供说明 |
| `resource_tracker::get_instance().register_resource("descriptor_pool", this)` | ).register_resource("descriptor_pool": ).register_resource("descriptor_pool", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_CREATE("descriptor_pool", this)` | "descriptor_pool": "descriptor_pool", this: this | `构造` | 未提供说明 |
| `resource_tracker::get_instance().unregister_resource("descriptor_pool", this)` | ).unregister_resource("descriptor_pool": ).unregister_resource("descriptor_pool", this: this | `构造` | 未提供说明 |
| `RHI_DEBUG_RESOURCE_DESTROY("descriptor_pool", this)` | "descriptor_pool": "descriptor_pool", this: this | `构造` | 未提供说明 |
| `std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) override { RHI_DEBUG_API_CALL("descriptor_pool::allocate"); auto inner_set = inner->allocate(layout); return std::make_unique<debug_descriptor_set>(std::move(inner_set)); }` | inner_set: descriptor_set_layout* layout) override { RHI_DEBUG_API_CALL("descriptor_pool::allocate"); auto = inner->allocate(layout); return std::make_unique<debug_descriptor_set>(std::move(inner_set) | `std::unique_ptr<descriptor_set>` | 未提供说明 |
| `RHI_DEBUG_API_CALL("descriptor_pool::allocate")` | "descriptor_pool::allocate": "descriptor_pool::allocate" | `构造` | 未提供说明 |
| `auto inner_set = inner->allocate(layout)` | layout: layout | `auto inner_set = inner->` | 未提供说明 |
| `void reset() override { RHI_DEBUG_API_CALL("descriptor_pool::reset"); inner->reset(); }` | ) override { RHI_DEBUG_API_CALL("descriptor_pool::reset"); inner->reset(: ) override { RHI_DEBUG_API_CALL("descriptor_pool::reset"); inner->reset( | `void` | 未提供说明 |
| `RHI_DEBUG_API_CALL("descriptor_pool::reset")` | "descriptor_pool::reset": "descriptor_pool::reset" | `构造` | 未提供说明 |
| `inner->reset()` | 无 | `inner->` | 未提供说明 |
| `descriptor_pool* get_inner() const { return inner.get(); }` | ) const { return inner.get(: ) const { return inner.get( | `descriptor_pool*` | 未提供说明 |
| `return inner.get()` | 无 | `return inner.` | 未提供说明 |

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


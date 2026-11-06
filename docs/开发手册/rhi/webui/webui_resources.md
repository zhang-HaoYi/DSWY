# webui_resources

> 模块文件：`include/rhi/webui/webui_resources.h`（声明） / 无独立 `.cpp`
> 职责：定义 webui_buffer、webui_texture、webui_sampler、webui_shader、webui_pipeline_layout 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/webui_resources.h` 的职责是：定义 webui_buffer、webui_texture、webui_sampler、webui_shader、webui_pipeline_layout 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `webui_buffer` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `webui_texture` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `webui_sampler` | mip_level | 具体后端或调用方按接口使用 |
| `webui_shader` | mip_level | 具体后端或调用方按接口使用 |
| `webui_pipeline_layout` | mip_level | 具体后端或调用方按接口使用 |
| `webui_graphics_pipeline` | mip_level | 具体后端或调用方按接口使用 |

设计要点：

- `webui_sampler`：mip_level
- `webui_shader`：mip_level

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/webui_resources.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `web_rhi_bridge.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class webui_buffer`

无公开字段。

### `class webui_texture`

无公开字段。

### `class webui_sampler`

mip_level

无公开字段。

### `class webui_shader`

mip_level

无公开字段。

### `class webui_pipeline_layout`

mip_level

无公开字段。

### `class webui_graphics_pipeline`

mip_level

无公开字段。

### `class webui_compute_pipeline`

mip_level

无公开字段。

### `class webui_command_buffer`

mip_level

无公开字段。

### `class webui_command_pool`

mip_level

无公开字段。

### `class webui_fence`

mip_level

无公开字段。

### `class webui_semaphore`

mip_level

无公开字段。

### `class webui_swapchain`

mip_level

无公开字段。

### `class webui_render_pass`

mip_level

无公开字段。

### `class webui_framebuffer`

mip_level

无公开字段。

## 4. API 参考

### `webui_buffer`

继承关系：`public buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_buffer() override` | 无 | `析构` | 未提供说明 |
| `void unmap() override` | 无 | `void` | 未提供说明 |
| `} buffer_type get_type() const override { return type_` | 无 | `} buffer_type` | 未提供说明 |
| `} uint32_t get_id() const { return id_` | 无 | `} uint32_t` | 未提供说明 |
| `public: webui_buffer(uint32_t id, size_t size, buffer_type type, WebRHIBridge* bridge) : id_(id) , size_(size) , type_(type) , bridge_(bridge) , mapped_data_(nullptr) { print(MES::_log, "<WebUI_Buffer> 创建缓冲区: " + std::to_string(id)); }` | id: uint32_t, size: size_t, type: buffer_type, _log: WebRHIBridge* bridge) : id_(id) , size_(size) , type_(type) , bridge_(bridge) , mapped_data_(nullptr) { print(MES::, "<WebUI_Buffer> 创建缓冲区: " + std::to_string(id): "<WebUI_Buffer> 创建缓冲区: " + std::to_string(id) | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_Buffer> 创建缓冲区: " + std::to_string(id))` | _log: MES::, "<WebUI_Buffer> 创建缓冲区: " + std::to_string(id): "<WebUI_Buffer> 创建缓冲区: " + std::to_string(id) | `构造` | 未提供说明 |
| `bridge_->unregister_resource(id_)` | id_: id_ | `bridge_->` | 未提供说明 |
| `print(MES::_log, "<WebUI_Buffer> 销毁缓冲区: " + std::to_string(id_))` | _log: MES::, "<WebUI_Buffer> 销毁缓冲区: " + std::to_string(id_): "<WebUI_Buffer> 销毁缓冲区: " + std::to_string(id_) | `构造` | 未提供说明 |
| `void* map() override { if (!mapped_data_) { mapped_data_ = new uint8_t[size_]; } return mapped_data_; }` | mapped_data_: ) override { if (! | `void*` | 未提供说明 |
| `void unmap() override { if (mapped_data_ && bridge_) { std::vector<uint8_t> data(mapped_data_, mapped_data_ + size_); std::string target = "ARRAY_BUFFER"; if (type_ == buffer_type::index) { target = "ELEMENT_ARRAY_BUFFER"; } auto cmd = bridge_->buffer_data_command(id_, target, data, "STATIC_DRAW"); bridge_->send_command(cmd); } }` | mapped_data_: ) override { if (mapped_data_ && bridge_) { std::vector<uint8_t> data(, cmd: mapped_data_ + size_); std::string target = "ARRAY_BUFFER"; if (type_ == buffer_type::index) { target = "ELEMENT_ARRAY_BUFFER"; } auto = bridge_->buffer_data_command(id_, target, data, "STATIC_DRAW"); bridge_->send_command(cmd | `void` | 未提供说明 |
| `std::vector<uint8_t> data(mapped_data_, mapped_data_ + size_)` | mapped_data_: mapped_data_, size_: mapped_data_ + | `std::vector<uint8_t>` | 未提供说明 |
| `auto cmd = bridge_->buffer_data_command(id_, target, data, "STATIC_DRAW")` | id_: id_, target: target, data: data, "STATIC_DRAW": "STATIC_DRAW" | `auto cmd = bridge_->` | 未提供说明 |
| `bridge_->send_command(cmd)` | cmd: cmd | `bridge_->` | 未提供说明 |
| `size_t get_size() const override { return size_; }` | 无 | `size_t` | 未提供说明 |

### `webui_texture`

继承关系：`public texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_texture() override` | 无 | `析构` | 未提供说明 |
| `texture_format get_format() const override` | 无 | `texture_format` | 未提供说明 |
| `public: webui_texture(uint32_t id, texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, WebRHIBridge* bridge) : id_(id) , type_(type) , format_(format) , extents_(extents) , mip_levels_(mip_levels) , array_layers_(array_layers) , bridge_(bridge) { print(MES::_log, "<WebUI_Texture> 创建纹理: " + std::to_string(id)); }` | id: uint32_t, type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, _log: WebRHIBridge* bridge) : id_(id) , type_(type) , format_(format) , extents_(extents) , mip_levels_(mip_levels) , array_layers_(array_layers) , bridge_(bridge) { print(MES::, "<WebUI_Texture> 创建纹理: " + std::to_string(id): "<WebUI_Texture> 创建纹理: " + std::to_string(id) | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_Texture> 创建纹理: " + std::to_string(id))` | _log: MES::, "<WebUI_Texture> 创建纹理: " + std::to_string(id): "<WebUI_Texture> 创建纹理: " + std::to_string(id) | `构造` | 未提供说明 |
| `bridge_->unregister_resource(id_)` | id_: id_ | `bridge_->` | 未提供说明 |
| `print(MES::_log, "<WebUI_Texture> 销毁纹理: " + std::to_string(id_))` | _log: MES::, "<WebUI_Texture> 销毁纹理: " + std::to_string(id_): "<WebUI_Texture> 销毁纹理: " + std::to_string(id_) | `构造` | 未提供说明 |
| `texture_type get_type() const override { return type_; }` | 无 | `texture_type` | 未提供说明 |
| `extents3d get_extents() const override { return extents_; }` | 无 | `extents3d` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return mip_levels_; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_array_layers() const override { return array_layers_; }` | 无 | `uint32_t` | 未提供说明 |
| `void upload_data(const void* , uint32_t ) override { print(MES::_war, "<WebUI_Texture> upload_data: webui 纹理需通过桥接协议上传数据"); }` | const void*: const void*, _war: uint32_t ) override { print(MES::, "<WebUI_Texture> upload_data: webui 纹理需通过桥接协议上传数据": "<WebUI_Texture> upload_data: webui 纹理需通过桥接协议上传数据" | `void` | webui 纹理通过 JSON 协议上传，本地直接操作为空实现 |
| `print(MES::_war, "<WebUI_Texture> upload_data: webui 纹理需通过桥接协议上传数据")` | _war: MES::, "<WebUI_Texture> upload_data: webui 纹理需通过桥接协议上传数据": "<WebUI_Texture> upload_data: webui 纹理需通过桥接协议上传数据" | `构造` | 未提供说明 |
| `void* get_native_handle() const override { return reinterpret_cast<void*>(static_cast<uintptr_t>(id_)); }` | ) const override { return reinterpret_cast<void*>(static_cast<uintptr_t>(id_): ) const override { return reinterpret_cast<void*>(static_cast<uintptr_t>(id_) | `void*` | 未提供说明 |
| `uint32_t get_id() const { return id_; }` | 无 | `uint32_t` | 未提供说明 |

### `webui_sampler`

继承关系：`public sampler`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_sampler() override` | 无 | `析构` | 未提供说明 |
| `public: webui_sampler(filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op) : mag_filter_(mag_filter) , min_filter_(min_filter) , address_u_(address_u) , address_v_(address_v) , address_w_(address_w) , compare_op_(compare_op) { print(MES::_log, "<WebUI_Sampler> 创建采样器"); }` | mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, _log: compare_op compare_op) : mag_filter_(mag_filter) , min_filter_(min_filter) , address_u_(address_u) , address_v_(address_v) , address_w_(address_w) , compare_op_(compare_op) { print(MES::, "<WebUI_Sampler> 创建采样器": "<WebUI_Sampler> 创建采样器" | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_Sampler> 创建采样器")` | _log: MES::, "<WebUI_Sampler> 创建采样器": "<WebUI_Sampler> 创建采样器" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_Sampler> 销毁采样器")` | _log: MES::, "<WebUI_Sampler> 销毁采样器": "<WebUI_Sampler> 销毁采样器" | `构造` | 未提供说明 |

### `webui_shader`

继承关系：`public shader`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_shader() override` | 无 | `析构` | 未提供说明 |
| `const std::string& get_code() const` | 无 | `const std::string&` | 未提供说明 |
| `public: webui_shader(uint32_t id, const std::string& code, const std::string& entry_point, WebRHIBridge* bridge) : id_(id) , code_(code) , entry_point_(entry_point) , bridge_(bridge) { print(MES::_log, "<WebUI_Shader> 创建着色器: " + std::to_string(id)); }` | id: uint32_t, code: const std::string&, entry_point: const std::string&, _log: WebRHIBridge* bridge) : id_(id) , code_(code) , entry_point_(entry_point) , bridge_(bridge) { print(MES::, "<WebUI_Shader> 创建着色器: " + std::to_string(id): "<WebUI_Shader> 创建着色器: " + std::to_string(id) | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_Shader> 创建着色器: " + std::to_string(id))` | _log: MES::, "<WebUI_Shader> 创建着色器: " + std::to_string(id): "<WebUI_Shader> 创建着色器: " + std::to_string(id) | `构造` | 未提供说明 |
| `bridge_->unregister_resource(id_)` | id_: id_ | `bridge_->` | 未提供说明 |
| `print(MES::_log, "<WebUI_Shader> 销毁着色器: " + std::to_string(id_))` | _log: MES::, "<WebUI_Shader> 销毁着色器: " + std::to_string(id_): "<WebUI_Shader> 销毁着色器: " + std::to_string(id_) | `构造` | 未提供说明 |
| `uint32_t get_id() const { return id_; }` | 无 | `uint32_t` | 未提供说明 |
| `const std::string& get_entry_point() const { return entry_point_; }` | 无 | `const std::string&` | 未提供说明 |

### `webui_pipeline_layout`

继承关系：`public pipeline_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_pipeline_layout() override` | 无 | `析构` | 未提供说明 |
| `public: webui_pipeline_layout() { print(MES::_log, "<WebUI_PipelineLayout> 创建管线布局"); }` | _log: ) { print(MES::, "<WebUI_PipelineLayout> 创建管线布局": "<WebUI_PipelineLayout> 创建管线布局" | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_PipelineLayout> 创建管线布局")` | _log: MES::, "<WebUI_PipelineLayout> 创建管线布局": "<WebUI_PipelineLayout> 创建管线布局" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_PipelineLayout> 销毁管线布局")` | _log: MES::, "<WebUI_PipelineLayout> 销毁管线布局": "<WebUI_PipelineLayout> 销毁管线布局" | `构造` | 未提供说明 |

### `webui_graphics_pipeline`

继承关系：`public graphics_pipeline`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_graphics_pipeline() override` | 无 | `析构` | 未提供说明 |
| `public: webui_graphics_pipeline(uint32_t id, WebRHIBridge* bridge) : id_(id) , bridge_(bridge) { print(MES::_log, "<WebUI_GraphicsPipeline> 创建图形管线: " + std::to_string(id)); }` | id: uint32_t, _log: WebRHIBridge* bridge) : id_(id) , bridge_(bridge) { print(MES::, "<WebUI_GraphicsPipeline> 创建图形管线: " + std::to_string(id): "<WebUI_GraphicsPipeline> 创建图形管线: " + std::to_string(id) | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_GraphicsPipeline> 创建图形管线: " + std::to_string(id))` | _log: MES::, "<WebUI_GraphicsPipeline> 创建图形管线: " + std::to_string(id): "<WebUI_GraphicsPipeline> 创建图形管线: " + std::to_string(id) | `构造` | 未提供说明 |
| `bridge_->unregister_resource(id_)` | id_: id_ | `bridge_->` | 未提供说明 |
| `print(MES::_log, "<WebUI_GraphicsPipeline> 销毁图形管线: " + std::to_string(id_))` | _log: MES::, "<WebUI_GraphicsPipeline> 销毁图形管线: " + std::to_string(id_): "<WebUI_GraphicsPipeline> 销毁图形管线: " + std::to_string(id_) | `构造` | 未提供说明 |
| `uint32_t get_id() const { return id_; }` | 无 | `uint32_t` | 未提供说明 |

### `webui_compute_pipeline`

继承关系：`public compute_pipeline`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_compute_pipeline() override` | 无 | `析构` | 未提供说明 |
| `public: webui_compute_pipeline(uint32_t id, WebRHIBridge* bridge) : id_(id) , bridge_(bridge) { print(MES::_log, "<WebUI_ComputePipeline> 创建计算管线: " + std::to_string(id)); }` | id: uint32_t, _log: WebRHIBridge* bridge) : id_(id) , bridge_(bridge) { print(MES::, "<WebUI_ComputePipeline> 创建计算管线: " + std::to_string(id): "<WebUI_ComputePipeline> 创建计算管线: " + std::to_string(id) | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_ComputePipeline> 创建计算管线: " + std::to_string(id))` | _log: MES::, "<WebUI_ComputePipeline> 创建计算管线: " + std::to_string(id): "<WebUI_ComputePipeline> 创建计算管线: " + std::to_string(id) | `构造` | 未提供说明 |
| `bridge_->unregister_resource(id_)` | id_: id_ | `bridge_->` | 未提供说明 |
| `print(MES::_log, "<WebUI_ComputePipeline> 销毁计算管线: " + std::to_string(id_))` | _log: MES::, "<WebUI_ComputePipeline> 销毁计算管线: " + std::to_string(id_): "<WebUI_ComputePipeline> 销毁计算管线: " + std::to_string(id_) | `构造` | 未提供说明 |
| `uint32_t get_id() const { return id_; }` | 无 | `uint32_t` | 未提供说明 |

### `webui_command_buffer`

继承关系：`public command_buffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_command_buffer() override` | 无 | `析构` | 未提供说明 |
| `} void draw_indexed(uint32_t index_count, [[maybe_unused]] uint32_t instance_count = 1) override { if (!recording_ \|\| !bridge_) return` | index_count: uint32_t, instance_count: [[maybe_unused]] uint32_t = 1) override { if (!recording_ \|\| !bridge_ | `} void` | 未提供说明 |
| `auto cmd = bridge_->draw_elements_command("TRIANGLES", index_count, "UNSIGNED_INT", 0); bridge_->send_command(cmd); } void dispatch([[maybe_unused]] uint32_t group_count_x, [[maybe_unused]] uint32_t group_count_y, [[maybe_unused]] uint32_t group_count_z) override` | "TRIANGLES": "TRIANGLES", index_count: index_count, "UNSIGNED_INT": "UNSIGNED_INT", group_count_z: 0); bridge_->send_command(cmd); } void dispatch([[maybe_unused]] uint32_t group_count_x, [[maybe_unused]] uint32_t group_count_y, [[maybe_unused]] uint32_t | `auto cmd = bridge_->` | 未提供说明 |
| `public: explicit webui_command_buffer(WebRHIBridge* bridge) : bridge_(bridge) , recording_(false) { print(MES::_log, "<WebUI_CommandBuffer> 创建命令缓冲区"); }` | _log: WebRHIBridge* bridge) : bridge_(bridge) , recording_(false) { print(MES::, "<WebUI_CommandBuffer> 创建命令缓冲区": "<WebUI_CommandBuffer> 创建命令缓冲区" | `public: explicit` | 未提供说明 |
| `print(MES::_log, "<WebUI_CommandBuffer> 创建命令缓冲区")` | _log: MES::, "<WebUI_CommandBuffer> 创建命令缓冲区": "<WebUI_CommandBuffer> 创建命令缓冲区" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_CommandBuffer> 销毁命令缓冲区")` | _log: MES::, "<WebUI_CommandBuffer> 销毁命令缓冲区": "<WebUI_CommandBuffer> 销毁命令缓冲区" | `构造` | 未提供说明 |
| `void begin() override { recording_ = true; commands_.clear(); }` | recording_: ) override { = true; commands_.clear( | `void` | 未提供说明 |
| `commands_.clear()` | 无 | `commands_.` | 未提供说明 |
| `void end() override { recording_ = false; }` | 无 | `void` | 未提供说明 |
| `void resource_barrier() override { }` | 无 | `void` | 未提供说明 |
| `void draw(uint32_t vertex_count, [[maybe_unused]] uint32_t instance_count = 1) override { if (!recording_ \|\| !bridge_) return; auto cmd = bridge_->draw_arrays_command("TRIANGLES", 0, vertex_count); bridge_->send_command(cmd); }` | vertex_count: uint32_t, cmd: [[maybe_unused]] uint32_t instance_count = 1) override { if (!recording_ \|\| !bridge_) return; auto = bridge_->draw_arrays_command("TRIANGLES", 0, vertex_count); bridge_->send_command(cmd | `void` | 未提供说明 |
| `auto cmd = bridge_->draw_arrays_command("TRIANGLES", 0, vertex_count)` | "TRIANGLES": "TRIANGLES", 0: 0, vertex_count: vertex_count | `auto cmd = bridge_->` | 未提供说明 |
| `bridge_->send_command(cmd)` | cmd: cmd | `bridge_->` | 未提供说明 |
| `void draw_indexed(uint32_t index_count, [[maybe_unused]] uint32_t instance_count = 1) override { if (!recording_ \|\| !bridge_) return; auto cmd = bridge_->draw_elements_command("TRIANGLES", index_count, "UNSIGNED_INT", 0); bridge_->send_command(cmd); }` | index_count: uint32_t, cmd: [[maybe_unused]] uint32_t instance_count = 1) override { if (!recording_ \|\| !bridge_) return; auto = bridge_->draw_elements_command("TRIANGLES", index_count, "UNSIGNED_INT", 0); bridge_->send_command(cmd | `void` | 未提供说明 |
| `auto cmd = bridge_->draw_elements_command("TRIANGLES", index_count, "UNSIGNED_INT", 0)` | "TRIANGLES": "TRIANGLES", index_count: index_count, "UNSIGNED_INT": "UNSIGNED_INT", 0: 0 | `auto cmd = bridge_->` | 未提供说明 |
| `void dispatch([[maybe_unused]] uint32_t group_count_x, [[maybe_unused]] uint32_t group_count_y, [[maybe_unused]] uint32_t group_count_z) override { if (!recording_ \|\| !bridge_) return; }` | group_count_x: [[maybe_unused]] uint32_t, group_count_y: [[maybe_unused]] uint32_t, bridge_: [[maybe_unused]] uint32_t group_count_z) override { if (!recording_ \|\| ! | `void` | 未提供说明 |
| `void copy_buffer([[maybe_unused]] const buffer& src, [[maybe_unused]] const buffer& dst, [[maybe_unused]] size_t size) override { }` | src: [[maybe_unused]] const buffer&, dst: [[maybe_unused]] const buffer&, size: [[maybe_unused]] size_t | `void` | 未提供说明 |
| `void copy_buffer_to_texture([[maybe_unused]] const buffer& src, [[maybe_unused]] texture& dst) override { }` | src: [[maybe_unused]] const buffer&, dst: [[maybe_unused]] texture& | `void` | 未提供说明 |
| `void clear_color([[maybe_unused]] texture& texture, const clear_value& value) override { if (!bridge_) return; auto cmd = bridge_->clear_color_command( value.value.color[0], value.value.color[1], value.value.color[2], value.value.color[3] ); bridge_->send_command(cmd); }` | texture: [[maybe_unused]] texture&, cmd: const clear_value& value) override { if (!bridge_) return; auto = bridge_->clear_color_command( value.value.color[0], value.value.color[1], value.value.color[2], value.value.color[3] ); bridge_->send_command(cmd | `void` | 未提供说明 |
| `auto cmd = bridge_->clear_color_command( value.value.color[0], value.value.color[1], value.value.color[2], value.value.color[3] )` | color: value.value.color[0], color: value.value.color[1], color: value.value.color[2], color: value.value.color[3] | `auto cmd = bridge_->` | 未提供说明 |
| `void clear_depth_stencil([[maybe_unused]] texture& texture, [[maybe_unused]] float depth, [[maybe_unused]] uint32_t stencil) override { }` | texture: [[maybe_unused]] texture&, depth: [[maybe_unused]] float, stencil: [[maybe_unused]] uint32_t | `void` | 未提供说明 |
| `void begin_render_pass([[maybe_unused]] const render_pass& render_pass, [[maybe_unused]] const framebuffer& framebuffer) override { }` | render_pass: [[maybe_unused]] const render_pass&, framebuffer: [[maybe_unused]] const framebuffer& | `void` | 未提供说明 |
| `void end_render_pass() override { }` | 无 | `void` | 未提供说明 |

### `webui_command_pool`

继承关系：`public command_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_command_pool() override` | 无 | `析构` | 未提供说明 |
| `public: explicit webui_command_pool(WebRHIBridge* bridge) : bridge_(bridge) { print(MES::_log, "<WebUI_CommandPool> 创建命令池"); }` | _log: WebRHIBridge* bridge) : bridge_(bridge) { print(MES::, "<WebUI_CommandPool> 创建命令池": "<WebUI_CommandPool> 创建命令池" | `public: explicit` | 未提供说明 |
| `print(MES::_log, "<WebUI_CommandPool> 创建命令池")` | _log: MES::, "<WebUI_CommandPool> 创建命令池": "<WebUI_CommandPool> 创建命令池" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_CommandPool> 销毁命令池")` | _log: MES::, "<WebUI_CommandPool> 销毁命令池": "<WebUI_CommandPool> 销毁命令池" | `构造` | 未提供说明 |
| `std::unique_ptr<command_buffer> create_command_buffer() override { return std::make_unique<webui_command_buffer>(bridge_); }` | bridge_: ) override { return std::make_unique<webui_command_buffer>( | `std::unique_ptr<command_buffer>` | 未提供说明 |

### `webui_fence`

继承关系：`public fence`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_fence() override` | 无 | `析构` | 未提供说明 |
| `public: explicit webui_fence(bool signaled = false) : signaled_(signaled) { print(MES::_log, "<WebUI_Fence> 创建栅栏"); }` | signaled: bool = false) : signaled_(signaled) { print(MES::_log, "<WebUI_Fence> 创建栅栏": "<WebUI_Fence> 创建栅栏" | `public: explicit` | 未提供说明 |
| `print(MES::_log, "<WebUI_Fence> 创建栅栏")` | _log: MES::, "<WebUI_Fence> 创建栅栏": "<WebUI_Fence> 创建栅栏" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_Fence> 销毁栅栏")` | _log: MES::, "<WebUI_Fence> 销毁栅栏": "<WebUI_Fence> 销毁栅栏" | `构造` | 未提供说明 |
| `void wait() override { while (!signaled_) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); } }` | ) override { while (!signaled_) { std::this_thread::sleep_for(std::chrono::milliseconds(1): ) override { while (!signaled_) { std::this_thread::sleep_for(std::chrono::milliseconds(1) | `void` | 未提供说明 |
| `std::this_thread::sleep_for(std::chrono::milliseconds(1))` | std::chrono::milliseconds(1): std::chrono::milliseconds(1) | `构造` | 未提供说明 |
| `void reset() override { signaled_ = false; }` | 无 | `void` | 未提供说明 |
| `bool is_signaled() override { return signaled_; }` | 无 | `bool` | 未提供说明 |
| `void signal() { signaled_ = true; }` | 无 | `void` | 未提供说明 |

### `webui_semaphore`

继承关系：`public semaphore`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_semaphore() override` | 无 | `析构` | 未提供说明 |
| `public: webui_semaphore() { print(MES::_log, "<WebUI_Semaphore> 创建信号量"); }` | _log: ) { print(MES::, "<WebUI_Semaphore> 创建信号量": "<WebUI_Semaphore> 创建信号量" | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_Semaphore> 创建信号量")` | _log: MES::, "<WebUI_Semaphore> 创建信号量": "<WebUI_Semaphore> 创建信号量" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_Semaphore> 销毁信号量")` | _log: MES::, "<WebUI_Semaphore> 销毁信号量": "<WebUI_Semaphore> 销毁信号量" | `构造` | 未提供说明 |

### `webui_swapchain`

继承关系：`public swapchain`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_swapchain() override` | 无 | `析构` | 未提供说明 |
| `} uint32_t get_image_count() const override { return 1` | 无 | `} uint32_t` | 未提供说明 |
| `} std::unique_ptr<texture> get_image([[maybe_unused]] uint32_t index) override { return nullptr` | index: [[maybe_unused]] uint32_t | `} std::unique_ptr<texture>` | 未提供说明 |
| `public: webui_swapchain(extents2d extents, WebRHIBridge* bridge) : extents_(extents) , bridge_(bridge) , current_image_(0) { print(MES::_log, "<WebUI_Swapchain> 创建交换链"); }` | extents: extents2d, _log: WebRHIBridge* bridge) : extents_(extents) , bridge_(bridge) , current_image_(0) { print(MES::, "<WebUI_Swapchain> 创建交换链": "<WebUI_Swapchain> 创建交换链" | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_Swapchain> 创建交换链")` | _log: MES::, "<WebUI_Swapchain> 创建交换链": "<WebUI_Swapchain> 创建交换链" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_Swapchain> 销毁交换链")` | _log: MES::, "<WebUI_Swapchain> 销毁交换链": "<WebUI_Swapchain> 销毁交换链" | `构造` | 未提供说明 |
| `uint32_t acquire_next_image() override { return current_image_; }` | 无 | `uint32_t` | 未提供说明 |
| `void present([[maybe_unused]] uint32_t image_index) override { if (bridge_) { auto cmd = bridge_->finish_command(); bridge_->send_command(cmd); } }` | cmd: [[maybe_unused]] uint32_t image_index) override { if (bridge_) { auto = bridge_->finish_command(); bridge_->send_command(cmd | `void` | 未提供说明 |
| `auto cmd = bridge_->finish_command()` | 无 | `auto cmd = bridge_->` | 未提供说明 |
| `bridge_->send_command(cmd)` | cmd: cmd | `bridge_->` | 未提供说明 |
| `extents2d get_extents() const override { return extents_; }` | 无 | `extents2d` | 未提供说明 |

### `webui_render_pass`

继承关系：`public render_pass`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_render_pass() override` | 无 | `析构` | 未提供说明 |
| `public: webui_render_pass() { print(MES::_log, "<WebUI_RenderPass> 创建渲染通道"); }` | _log: ) { print(MES::, "<WebUI_RenderPass> 创建渲染通道": "<WebUI_RenderPass> 创建渲染通道" | `public:` | 未提供说明 |
| `print(MES::_log, "<WebUI_RenderPass> 创建渲染通道")` | _log: MES::, "<WebUI_RenderPass> 创建渲染通道": "<WebUI_RenderPass> 创建渲染通道" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_RenderPass> 销毁渲染通道")` | _log: MES::, "<WebUI_RenderPass> 销毁渲染通道": "<WebUI_RenderPass> 销毁渲染通道" | `构造` | 未提供说明 |

### `webui_framebuffer`

继承关系：`public framebuffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_framebuffer() override` | 无 | `析构` | 未提供说明 |
| `public: explicit webui_framebuffer(extents2d extents) : extents_(extents) { print(MES::_log, "<WebUI_Framebuffer> 创建帧缓冲区"); }` | _log: extents2d extents) : extents_(extents) { print(MES::, "<WebUI_Framebuffer> 创建帧缓冲区": "<WebUI_Framebuffer> 创建帧缓冲区" | `public: explicit` | 未提供说明 |
| `print(MES::_log, "<WebUI_Framebuffer> 创建帧缓冲区")` | _log: MES::, "<WebUI_Framebuffer> 创建帧缓冲区": "<WebUI_Framebuffer> 创建帧缓冲区" | `构造` | 未提供说明 |
| `print(MES::_log, "<WebUI_Framebuffer> 销毁帧缓冲区")` | _log: MES::, "<WebUI_Framebuffer> 销毁帧缓冲区": "<WebUI_Framebuffer> 销毁帧缓冲区" | `构造` | 未提供说明 |
| `extents2d get_extents() const override { return extents_; }` | 无 | `extents2d` | 未提供说明 |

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


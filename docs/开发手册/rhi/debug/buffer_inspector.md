# buffer_inspector

> 模块文件：`include/rhi/debug/buffer_inspector.h`（声明） / 无独立 `.cpp`
> 职责：定义 buffer_meta_info、buffer_data_view、buffer_inspector_config、buffer_inspector 等接口。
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

`include/rhi/debug/buffer_inspector.h` 的职责是：定义 buffer_meta_info、buffer_data_view、buffer_inspector_config、buffer_inspector 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `buffer_meta_info` | 缓冲区元数据 | 具体后端或调用方按接口使用 |
| `buffer_data_view` | 缓冲区数据视图（十六进制显示用） | 具体后端或调用方按接口使用 |
| `buffer_inspector_config` | 缓冲区查看器配置 | 具体后端或调用方按接口使用 |
| `buffer_inspector` | 缓冲区检查器（单例模式） | 具体后端或调用方按接口使用 |

设计要点：

- `buffer_meta_info`：缓冲区元数据
- `buffer_data_view`：缓冲区数据视图（十六进制显示用）
- `buffer_inspector_config`：缓冲区查看器配置
- `buffer_inspector`：缓冲区检查器（单例模式）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/buffer_inspector.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `resource_viewer.h` | 由源码声明引入 |
| `#include` | `debug_macros.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `sstream` | 由源码声明引入 |
| `#include` | `fstream` | 由源码声明引入 |
| `#include` | `iomanip` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |
| `#include` | `cctype` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `struct buffer_meta_info`

缓冲区元数据

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 缓冲区名称 |
| `ptr` | `void*` | `见定义` | 缓冲区指针 |
| `size` | `size_t` | `见定义` | 缓冲区大小（字节） |
| `type` | `buffer_type` | `见定义` | 缓冲区类型 |
| `usage` | `buffer_usage` | `见定义` | 缓冲区用途 |
| `memory` | `memory_property` | `见定义` | 内存属性 |
| `is_mapped` | `bool` | `见定义` | 是否已映射 |
| `is_valid` | `bool` | `见定义` | 是否有效 |

### `struct buffer_data_view`

缓冲区数据视图（十六进制显示用）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `offset` | `size_t` | `见定义` | 数据偏移量 |
| `hex_data` | `std::string` | `见定义` | 十六进制数据 |
| `ascii_data` | `std::string` | `见定义` | ASCII可读数据 |
| `type_hint` | `std::string` | `见定义` | 类型提示（float/int/uint） |
| `value_preview` | `std::string` | `见定义` | 值预览 |

### `struct buffer_inspector_config`

缓冲区查看器配置

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `bytes_per_line` | `size_t` | `16` | 每行显示字节数 |
| `max_preview_size` | `size_t` | `1024` | 最大预览大小（字节） |
| `show_ascii` | `bool` | `true` | 显示ASCII侧 |
| `show_offset` | `bool` | `true` | 显示偏移量 |
| `group_by_type` | `bool` | `false` | 按类型分组 |

### `class buffer_inspector`

缓冲区检查器（单例模式）

无公开字段。

## 4. API 参考

### `buffer_meta_info`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::string get_type_str() const` | 无 | `std::string` | 获取缓冲区类型字符串 |
| `std::string get_memory_str() const` | 无 | `std::string` | 获取内存属性字符串 |
| `std::string get_type_str() const { switch (type) { case buffer_type::vertex: return "Vertex"; case buffer_type::index: return "Index"; case buffer_type::uniform: return "Uniform"; case buffer_type::storage: return "Storage"; case buffer_type::staging: return "Staging"; default: return "Unknown"; } }` | type: ) const { switch ( | `std::string` | 获取缓冲区类型字符串 |
| `std::string get_memory_str() const { std::string result; if (static_cast<int>(memory) == 0) { result = "DeviceLocal"; } else { if (static_cast<int>(memory) & static_cast<int>(memory_property::host_visible)) { result += "HostVisible "; } if (static_cast<int>(memory) & static_cast<int>(memory_property::host_coherent)) { result += "HostCoherent "; } if (static_cast<int>(memory) & static_cast<int>(memory_property::device_local)) { result += "DeviceLocal"; } if (result.empty()) result = "Unknown"; } return result; }` | ) const { std::string result; if (static_cast<int>(memory) == 0) { result = "DeviceLocal"; } else { if (static_cast<int>(memory) & static_cast<int>(memory_property::host_visible)) { result += "HostVisible "; } if (static_cast<int>(memory) & static_cast<int>(memory_property::host_coherent)) { result += "HostCoherent "; } if (static_cast<int>(memory) & static_cast<int>(memory_property::device_local)) { result +: ) const { std::string result; if (static_cast<int>(memory) == 0) { result = "DeviceLocal"; } else { if (static_cast<int>(memory) & static_cast<int>(memory_property::host_visible)) { result += "HostVisible "; } if (static_cast<int>(memory) & static_cast<int>(memory_property::host_coherent)) { result += "HostCoherent "; } if (static_cast<int>(memory) & static_cast<int>(memory_property::device_local)) { result + = "DeviceLocal"; } if (result.empty() | `std::string` | 获取内存属性字符串 |
| `std::string get_size_str() const { if (size == 0) return "0 B"; if (size < 1024) return std::to_string(size) + " B"; if (size < 1024 * 1024) { return std::to_string(size / 1024) + " KB (" + std::to_string(size) + " B)"; } return std::to_string(size / (1024 * 1024)) + " MB (" + std::to_string(size / 1024) + " KB)"; }` | ) const { if (size =: ) const { if (size = = 0) return "0 B"; if (size < 1024) return std::to_string(size) + " B"; if (size < 1024 * 1024) { return std::to_string(size / 1024) + " KB (" + std::to_string(size) + " B)"; } return std::to_string(size / (1024 * 1024)) + " MB (" + std::to_string(size / 1024) + " KB | `std::string` | 获取大小字符串 |
| `std::string to_string() const { std::ostringstream oss; oss << "[" << get_type_str() << "] " << name << " \| 大小: " << get_size_str() << " \| 内存: " << get_memory_str() << " \| " << (is_mapped ? "已映射" : "未映射"); return oss.str(); }` | ) const { std::ostringstream oss; oss << "[" << get_type_str() << "] " << name << " \| 大小: " << get_size_str() << " \| 内存: " << get_memory_str() << " \| " << (is_mapped ? "已映射" : "未映射"); return oss.str(: ) const { std::ostringstream oss; oss << "[" << get_type_str() << "] " << name << " \| 大小: " << get_size_str() << " \| 内存: " << get_memory_str() << " \| " << (is_mapped ? "已映射" : "未映射"); return oss.str( | `std::string` | 生成完整描述字符串 |
| `return oss.str()` | 无 | `return oss.` | 未提供说明 |
| `std::string to_json() const { std::ostringstream oss; oss << " {\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"type\": \"" << get_type_str() << "\",\n"; oss << " \"size_bytes\": " << size << ",\n"; oss << " \"memory_property\": \"" << get_memory_str() << "\",\n"; oss << " \"is_mapped\": " << (is_mapped ? "true" : "false") << ",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str(); }` | ) const { std::ostringstream oss; oss << " {\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"type\": \"" << get_type_str() << "\",\n"; oss << " \"size_bytes\": " << size << ",\n"; oss << " \"memory_property\": \"" << get_memory_str() << "\",\n"; oss << " \"is_mapped\": " << (is_mapped ? "true" : "false") << ",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str(: ) const { std::ostringstream oss; oss << " {\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"type\": \"" << get_type_str() << "\",\n"; oss << " \"size_bytes\": " << size << ",\n"; oss << " \"memory_property\": \"" << get_memory_str() << "\",\n"; oss << " \"is_mapped\": " << (is_mapped ? "true" : "false") << ",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str( | `std::string` | 转换为JSON格式 |

### `buffer_data_view`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `buffer_data_view() : offset(0)` | ) : offset(0: ) : offset(0 | `构造` | 未提供说明 |

### `buffer_inspector`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void register_buffer( void* ptr, const std::string& name, size_t size, buffer_type type, buffer_usage usage, memory_property memory )` | ptr: void*, name: const std::string&, size: size_t, type: buffer_type, usage: buffer_usage, memory: memory_property | `void` | 注册缓冲区 |
| `void mark_unmapped(void* ptr)` | ptr: void* | `void` | 标记缓冲区为未映射 |
| `std::vector<buffer_meta_info> get_buffers_by_type(buffer_type type) const` | type: buffer_type | `std::vector<buffer_meta_info>` | 按类型获取缓冲区 |
| `std::vector<buffer_data_view> generate_hex_view( const void* data, size_t data_size, const buffer_inspector_config& config = buffer_inspector_config() ) const` | data: const void*, data_size: size_t, config: const buffer_inspector_config& = buffer_inspector_config() | `std::vector<buffer_data_view>` | 生成十六进制数据视图（需传入已映射的数据指针） |
| `public: static buffer_inspector& get_instance() { static buffer_inspector instance; return instance; }` | 无 | `public: static buffer_inspector&` | 未提供说明 |
| `void register_buffer( void* ptr, const std::string& name, size_t size, buffer_type type, buffer_usage usage, memory_property memory ) { std::lock_guard<std::mutex> lock(inspector_mutex); buffer_meta_info info; info.ptr = ptr; info.name = name.empty() ? ("buffer_" + ptr_to_str(ptr)) : name; info.size = size; info.type = type; info.usage = usage; info.memory = memory; info.is_mapped = false; info.is_valid = true; buffer_map[ptr_to_str(ptr)] = info; resource_viewer::get_instance().register_resource( resource_kind::buffer, ptr, info.name, info.size, info.to_string() ); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { print(MES::_log, "缓冲区检查器注册: " + info.to_string()); } #endif }` | ptr: void*, name: const std::string&, size: size_t, type: buffer_type, usage: buffer_usage, buffer_map: memory_property memory ) { std::lock_guard<std::mutex> lock(inspector_mutex); buffer_meta_info info; info.ptr = ptr; info.name = name.empty() ? ("buffer_" + ptr_to_str(ptr)) : name; info.size = size; info.type = type; info.usage = usage; info.memory = memory; info.is_mapped = false; info.is_valid = true; buffer_map[ptr_to_str(ptr)] = info; resource_viewer::get_instance().register_resource( resource_kind::buffer, ptr: ptr, name: info., size: info., _log: info.to_string() ); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { print(MES::, "缓冲区检查器注册: " + info.to_string(): "缓冲区检查器注册: " + info.to_string() | `void` | 注册缓冲区 |
| `std::lock_guard<std::mutex> lock(inspector_mutex)` | inspector_mutex: inspector_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `resource_viewer::get_instance().register_resource( resource_kind::buffer, ptr, info.name, info.size, info.to_string() )` | buffer: ).register_resource( resource_kind::, ptr: ptr, name: info., size: info., info.to_string(): info.to_string() | `构造` | 同时注册到资源查看器 |
| `print(MES::_log, "缓冲区检查器注册: " + info.to_string())` | _log: MES::, "缓冲区检查器注册: " + info.to_string(): "缓冲区检查器注册: " + info.to_string() | `构造` | 未提供说明 |
| `void unregister_buffer(void* ptr) { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it != buffer_map.end()) { it->second.is_valid = false; resource_viewer::get_instance().unregister_resource(ptr); } }` | is_valid: void* ptr) { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it != buffer_map.end()) { it->second. = false; resource_viewer::get_instance().unregister_resource(ptr | `void` | 注销缓冲区 |
| `std::string key = ptr_to_str(ptr)` | ptr: ptr | `std::string key =` | 未提供说明 |
| `auto it = buffer_map.find(key)` | key: key | `auto it = buffer_map.` | 未提供说明 |
| `resource_viewer::get_instance().unregister_resource(ptr)` | ptr: ).unregister_resource( | `构造` | 未提供说明 |
| `void mark_mapped(void* ptr) { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it != buffer_map.end()) { it->second.is_mapped = true; } }` | void* ptr) { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it !: void* ptr) { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it ! = buffer_map.end() | `void` | 标记缓冲区为已映射 |
| `void mark_unmapped(void* ptr) { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it != buffer_map.end()) { it->second.is_mapped = false; } }` | void* ptr) { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it !: void* ptr) { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it ! = buffer_map.end() | `void` | 标记缓冲区为未映射 |
| `std::vector<buffer_meta_info> get_all_buffers() const { std::lock_guard<std::mutex> lock(inspector_mutex); std::vector<buffer_meta_info> result; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid) { result.push_back(info); } } return result; }` | info: ) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::vector<buffer_meta_info> result; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid) { result.push_back( | `std::vector<buffer_meta_info>` | 获取所有缓冲区元数据 |
| `result.push_back(info)` | info: info | `result.` | 未提供说明 |
| `std::vector<buffer_meta_info> get_buffers_by_type(buffer_type type) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::vector<buffer_meta_info> result; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid && info.type == type) { result.push_back(info); } } return result; }` | buffer_type type) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::vector<buffer_meta_info> result; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid && info.type =: buffer_type type) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::vector<buffer_meta_info> result; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid && info.type = = type) { result.push_back(info | `std::vector<buffer_meta_info>` | 按类型获取缓冲区 |
| `size_t get_buffer_count() const { std::lock_guard<std::mutex> lock(inspector_mutex); size_t count = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid) count++; } return count; }` | count: ) const { std::lock_guard<std::mutex> lock(inspector_mutex); size_t = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid | `size_t` | 获取缓冲区计数 |
| `size_t get_total_buffer_memory() const { std::lock_guard<std::mutex> lock(inspector_mutex); size_t total = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid) { total += info.size; } } return total; }` | total: ) const { std::lock_guard<std::mutex> lock(inspector_mutex); size_t = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (info.is_valid | `size_t` | 获取缓冲区总内存 |
| `bool has_buffer(void* ptr) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); return it != buffer_map.end() && it->second.is_valid; }` | void* ptr) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); return it !: void* ptr) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); return it ! = buffer_map.end( | `bool` | 检查缓冲区是否存在 |
| `std::optional<buffer_meta_info> get_buffer_info(void* ptr) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it != buffer_map.end() && it->second.is_valid) { return it->second; } return std::nullopt; }` | void* ptr) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it !: void* ptr) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::string key = ptr_to_str(ptr); auto it = buffer_map.find(key); if (it ! = buffer_map.end() && it->second.is_valid | `std::optional<buffer_meta_info>` | 获取缓冲区信息 |
| `std::vector<buffer_data_view> generate_hex_view( const void* data, size_t data_size, const buffer_inspector_config& config = buffer_inspector_config() ) const { std::vector<buffer_data_view> views; if (!data \|\| data_size == 0) return views; size_t preview_size = std::min(data_size, config.max_preview_size); const uint8_t* bytes = static_cast<const uint8_t*>(data); for (size_t offset = 0; offset < preview_size; offset += config.bytes_per_line) { buffer_data_view view; view.offset = offset; size_t line_size = std::min(config.bytes_per_line, preview_size - offset); std::ostringstream hex_oss; std::ostringstream ascii_oss; for (size_t i = 0; i < line_size; ++i) { if (i > 0 && i % 4 == 0) { hex_oss << " "; } hex_oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(bytes[offset + i]) << " "; char c = static_cast<char>(bytes[offset + i]); ascii_oss << (std::isprint(static_cast<unsigned char>(c)) ? c : '.'); } size_t remaining = config.bytes_per_line - line_size; for (size_t i = 0; i < remaining; ++i) { if (i > 0 && (line_size + i) % 4 == 0) { hex_oss << " "; } hex_oss << " "; } view.hex_data = hex_oss.str(); view.ascii_data = ascii_oss.str(); if (line_size >= 4) { float float_val; std::memcpy(&float_val, &bytes[offset], sizeof(float)); view.type_hint = "float"; view.value_preview = std::to_string(float_val); } views.push_back(view); } if (preview_size < data_size) { buffer_data_view trunc_view; trunc_view.offset = preview_size; trunc_view.hex_data = "... (剩余 " + std::to_string(data_size - preview_size) + " 字节未显示)"; views.push_back(trunc_view); } return views; }` | data: const void*, data_size: size_t, preview_size: const buffer_inspector_config& config = buffer_inspector_config() ) const { std::vector<buffer_data_view> views; if (!data \|\| data_size == 0) return views; size_t = std::min(data_size, hex_data: config.max_preview_size); const uint8_t* bytes = static_cast<const uint8_t*>(data); for (size_t offset = 0; offset < preview_size; offset += config.bytes_per_line) { buffer_data_view view; view.offset = offset; size_t line_size = std::min(config.bytes_per_line, preview_size - offset); std::ostringstream hex_oss; std::ostringstream ascii_oss; for (size_t i = 0; i < line_size; ++i) { if (i > 0 && i % 4 == 0) { hex_oss << " "; } hex_oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(bytes[offset + i]) << " "; char c = static_cast<char>(bytes[offset + i]); ascii_oss << (std::isprint(static_cast<unsigned char>(c)) ? c : '.'); } size_t remaining = config.bytes_per_line - line_size; for (size_t i = 0; i < remaining; ++i) { if (i > 0 && (line_size + i) % 4 == 0) { hex_oss << " "; } hex_oss << " "; } view.hex_data = hex_oss.str(); view.ascii_data = ascii_oss.str(); if (line_size >= 4) { float float_val; std::memcpy(&float_val, &bytes[offset], sizeof(float)); view.type_hint = "float"; view.value_preview = std::to_string(float_val); } views.push_back(view); } if (preview_size < data_size) { buffer_data_view trunc_view; trunc_view.offset = preview_size; trunc_view. = "... (剩余 " + std::to_string(data_size - preview_size) + " 字节未显示)"; views.push_back(trunc_view | `std::vector<buffer_data_view>` | 生成十六进制数据视图（需传入已映射的数据指针） |
| `size_t preview_size = std::min(data_size, config.max_preview_size)` | data_size: data_size, max_preview_size: config. | `size_t preview_size =` | 未提供说明 |
| `size_t line_size = std::min(config.bytes_per_line, preview_size - offset)` | bytes_per_line: config., offset: preview_size - | `size_t line_size =` | 未提供说明 |
| `view.hex_data = hex_oss.str()` | 无 | `view.hex_data = hex_oss.` | 未提供说明 |
| `std::memcpy(&float_val, &bytes[offset], sizeof(float))` | float_val: &, bytes: &bytes[offset], sizeof(float): sizeof(float) | `构造` | 未提供说明 |
| `view.value_preview = std::to_string(float_val)` | float_val: float_val | `view.value_preview =` | 未提供说明 |
| `views.push_back(view)` | view: view | `views.` | 未提供说明 |
| `views.push_back(trunc_view)` | trunc_view: trunc_view | `views.` | 未提供说明 |
| `std::string generate_report() const { std::lock_guard<std::mutex> lock(inspector_mutex); size_t count = get_buffer_count(); size_t total_mem = get_total_buffer_memory(); size_t vertex_count = 0, index_count = 0, uniform_count = 0, storage_count = 0, staging_count = 0; size_t vertex_mem = 0, index_mem = 0, uniform_mem = 0, storage_mem = 0, staging_mem = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; switch (info.type) { case buffer_type::vertex: vertex_count++; vertex_mem += info.size; break; case buffer_type::index: index_count++; index_mem += info.size; break; case buffer_type::uniform: uniform_count++; uniform_mem += info.size; break; case buffer_type::storage: storage_count++; storage_mem += info.size; break; case buffer_type::staging: staging_count++; staging_mem += info.size; break; } } std::ostringstream oss; oss << "========== 缓冲区检查报告 ==========\n"; oss << "缓冲区总数: " << count << "\n"; oss << "总内存: " << format_bytes(total_mem) << "\n"; oss << "\n--- 按类型统计 ---\n"; oss << " Vertex: " << vertex_count << " (" << format_bytes(vertex_mem) << ")\n"; oss << " Index: " << index_count << " (" << format_bytes(index_mem) << ")\n"; oss << " Uniform: " << uniform_count << " (" << format_bytes(uniform_mem) << ")\n"; oss << " Storage: " << storage_count << " (" << format_bytes(storage_mem) << ")\n"; oss << " Staging: " << staging_count << " (" << format_bytes(staging_mem) << ")\n"; oss << "\n--- 缓冲区详情 ---\n"; if (buffer_map.empty()) { oss << " (无缓冲区)\n"; } else { int index = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; oss << " [" << (++index) << "] " << info.to_string() << "\n"; } } oss << "=====================================\n"; return oss.str(); }` | ) const { std::lock_guard<std::mutex> lock(inspector_mutex); size_t count = get_buffer_count(); size_t total_mem = get_total_buffer_memory(); size_t vertex_count = 0, index_count = 0, uniform_count = 0, storage_count = 0, staging_count = 0; size_t vertex_mem = 0, index_mem = 0, uniform_mem = 0, storage_mem = 0, staging_mem = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; switch (info.type) { case buffer_type::vertex: vertex_count++; vertex_mem += info.size; break; case buffer_type::index: index_count++; index_mem += info.size; break; case buffer_type::uniform: uniform_count++; uniform_mem += info.size; break; case buffer_type::storage: storage_count++; storage_mem += info.size; break; case buffer_type::staging: staging_count++; staging_mem += info.size; break; } } std::ostringstream oss; oss << "========== 缓冲区检查报告 ==========\n"; oss << "缓冲区总数: " << count << "\n"; oss << "总内存: " << format_bytes(total_mem) << "\n"; oss << "\n--- 按类型统计 ---\n"; oss << " Vertex: " << vertex_count << " (" << format_bytes(vertex_mem) << ")\n"; oss << " Index: " << index_count << " (" << format_bytes(index_mem) << ")\n"; oss << " Uniform: " << uniform_count << " (" << format_bytes(uniform_mem) << ")\n"; oss << " Storage: " << storage_count << " (" << format_bytes(storage_mem) << ")\n"; oss << " Staging: " << staging_count << " (" << format_bytes(staging_mem) << ")\n"; oss << "\n--- 缓冲区详情 ---\n"; if (buffer_map.empty()) { oss << " (无缓冲区)\n"; } else { int index = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; oss << " [" << (++index) << "] " << info.to_string() << "\n"; } } oss << "====================================: ) const { std::lock_guard<std::mutex> lock(inspector_mutex); size_t count = get_buffer_count(); size_t total_mem = get_total_buffer_memory(); size_t vertex_count = 0, index_count = 0, uniform_count = 0, storage_count = 0, staging_count = 0; size_t vertex_mem = 0, index_mem = 0, uniform_mem = 0, storage_mem = 0, staging_mem = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; switch (info.type) { case buffer_type::vertex: vertex_count++; vertex_mem += info.size; break; case buffer_type::index: index_count++; index_mem += info.size; break; case buffer_type::uniform: uniform_count++; uniform_mem += info.size; break; case buffer_type::storage: storage_count++; storage_mem += info.size; break; case buffer_type::staging: staging_count++; staging_mem += info.size; break; } } std::ostringstream oss; oss << "========== 缓冲区检查报告 ==========\n"; oss << "缓冲区总数: " << count << "\n"; oss << "总内存: " << format_bytes(total_mem) << "\n"; oss << "\n--- 按类型统计 ---\n"; oss << " Vertex: " << vertex_count << " (" << format_bytes(vertex_mem) << ")\n"; oss << " Index: " << index_count << " (" << format_bytes(index_mem) << ")\n"; oss << " Uniform: " << uniform_count << " (" << format_bytes(uniform_mem) << ")\n"; oss << " Storage: " << storage_count << " (" << format_bytes(storage_mem) << ")\n"; oss << " Staging: " << staging_count << " (" << format_bytes(staging_mem) << ")\n"; oss << "\n--- 缓冲区详情 ---\n"; if (buffer_map.empty()) { oss << " (无缓冲区)\n"; } else { int index = 0; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; oss << " [" << (++index) << "] " << info.to_string() << "\n"; } } oss << "==================================== = \n"; return oss.str( | `std::string` | 生成缓冲区报告 |
| `size_t count = get_buffer_count()` | 无 | `size_t count =` | 未提供说明 |
| `size_t total_mem = get_total_buffer_memory()` | 无 | `size_t total_mem =` | 未提供说明 |
| `bool export_to_json(const std::string& file_path) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << "{\n"; file << " \"buffer_count\": " << get_buffer_count() << ",\n"; file << " \"total_memory_bytes\": " << get_total_buffer_memory() << ",\n"; file << " \"buffers\": [\n"; bool first = true; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; if (!first) file << ",\n"; file << info.to_json(); first = false; } file << "\n ]\n"; file << "}\n"; file.close(); print(MES::_inf, "缓冲区列表已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, first: "无法打开文件: " + file_path); return false; } file << "{\n"; file << " \"buffer_count\": " << get_buffer_count() << ",\n"; file << " \"total_memory_bytes\": " << get_total_buffer_memory() << ",\n"; file << " \"buffers\": [\n"; bool first = true; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; if (!first) file << ",\n"; file << info.to_json(); = false; } file << "\n ]\n"; file << "}\n"; file.close(); print(MES::_inf, "缓冲区列表已导出到: " + file_path | `bool` | 导出缓冲区列表为JSON |
| `std::ofstream file(file_path)` | file_path: file_path | `std::ofstream` | 未提供说明 |
| `print(MES::_err, "无法打开文件: " + file_path)` | _err: MES::, file_path: "无法打开文件: " + | `构造` | 未提供说明 |
| `file << info.to_json()` | 无 | `file << info.` | 未提供说明 |
| `file.close()` | 无 | `file.` | 未提供说明 |
| `print(MES::_inf, "缓冲区列表已导出到: " + file_path)` | _inf: MES::, file_path: "缓冲区列表已导出到: " + | `构造` | 未提供说明 |
| `bool export_to_csv(const std::string& file_path) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << "name,type,size_bytes,memory_property,is_mapped\n"; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; file << "\"" << info.name << "\"," << info.get_type_str() << "," << info.size << "," << info.get_memory_str() << "," << (info.is_mapped ? "true" : "false") << "\n"; } file.close(); print(MES::_inf, "缓冲区列表已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(inspector_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, file_path: "无法打开文件: " + file_path); return false; } file << "name,type,size_bytes,memory_property,is_mapped\n"; for (const auto& [key, info] : buffer_map) { (void)key; if (!info.is_valid) continue; file << "\"" << info.name << "\"," << info.get_type_str() << "," << info.size << "," << info.get_memory_str() << "," << (info.is_mapped ? "true" : "false") << "\n"; } file.close(); print(MES::_inf, "缓冲区列表已导出到: " + | `bool` | 导出缓冲区列表为CSV |
| `bool export_hex_data( const void* data, size_t data_size, const std::string& file_path, const buffer_inspector_config& config = buffer_inspector_config() ) const { std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } auto views = generate_hex_view(data, data_size, config); for (const auto& view : views) { if (config.show_offset) { file << std::hex << std::setw(8) << std::setfill('0') << view.offset << " "; } file << "\| " << view.hex_data << " \|"; if (config.show_ascii) { file << " " << view.ascii_data; } file << "\n"; } file.close(); print(MES::_inf, "缓冲区数据已导出到: " + file_path); return true; }` | data: const void*, data_size: size_t, file_path: const std::string&, config: const buffer_inspector_config& = buffer_inspector_config() ) const { std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, views: "无法打开文件: " + file_path); return false; } auto = generate_hex_view(data, data_size: data_size, file_path: config); for (const auto& view : views) { if (config.show_offset) { file << std::hex << std::setw(8) << std::setfill('0') << view.offset << " "; } file << "\| " << view.hex_data << " \|"; if (config.show_ascii) { file << " " << view.ascii_data; } file << "\n"; } file.close(); print(MES::_inf, "缓冲区数据已导出到: " + | `bool` | 导出十六进制数据到文本文件 |
| `auto views = generate_hex_view(data, data_size, config)` | data: data, data_size: data_size, config: config | `auto views =` | 未提供说明 |
| `print(MES::_inf, "缓冲区数据已导出到: " + file_path)` | _inf: MES::, file_path: "缓冲区数据已导出到: " + | `构造` | 未提供说明 |
| `void print_report() const { print(MES::_inf, generate_report()); }` | _inf: ) const { print(MES::, generate_report(): generate_report() | `void` | 打印缓冲区报告 |
| `print(MES::_inf, generate_report())` | _inf: MES::, generate_report(): generate_report() | `构造` | 未提供说明 |
| `void clear() { std::lock_guard<std::mutex> lock(inspector_mutex); buffer_map.clear(); RHI_DEBUG_INFO("缓冲区检查器已清空"); }` | ) { std::lock_guard<std::mutex> lock(inspector_mutex); buffer_map.clear(); RHI_DEBUG_INFO("缓冲区检查器已清空": ) { std::lock_guard<std::mutex> lock(inspector_mutex); buffer_map.clear(); RHI_DEBUG_INFO("缓冲区检查器已清空" | `void` | 清空检查器 |
| `buffer_map.clear()` | 无 | `buffer_map.` | 未提供说明 |
| `RHI_DEBUG_INFO("缓冲区检查器已清空")` | "缓冲区检查器已清空": "缓冲区检查器已清空" | `构造` | 未提供说明 |
| `private: buffer_inspector() = default` | 无 | `private:` | 未提供说明 |
| `~buffer_inspector() = default` | 无 | `析构` | 未提供说明 |
| `static std::string ptr_to_str(void* ptr) { std::ostringstream oss; oss << ptr; return oss.str(); }` | void* ptr) { std::ostringstream oss; oss << ptr; return oss.str(: void* ptr) { std::ostringstream oss; oss << ptr; return oss.str( | `std::string` | 未提供说明 |
| `static std::string format_bytes(size_t bytes) { if (bytes == 0) return "0 B"; if (bytes < 1024) return std::to_string(bytes) + " B"; if (bytes < 1024 * 1024) { return std::to_string(bytes / 1024) + " KB"; } if (bytes < 1024 * 1024 * 1024) { return std::to_string(bytes / (1024 * 1024)) + " MB"; } return std::to_string(bytes / (1024 * 1024 * 1024)) + " GB"; }` | size_t bytes) { if (bytes =: size_t bytes) { if (bytes = = 0) return "0 B"; if (bytes < 1024) return std::to_string(bytes) + " B"; if (bytes < 1024 * 1024) { return std::to_string(bytes / 1024) + " KB"; } if (bytes < 1024 * 1024 * 1024) { return std::to_string(bytes / (1024 * 1024)) + " MB"; } return std::to_string(bytes / (1024 * 1024 * 1024) | `std::string` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void inspector_register_buffer( void* ptr, const std::string& name, size_t size, buffer_type type, buffer_usage usage, memory_property memory )` | ptr: void*, name: const std::string&, size: size_t, type: buffer_type, usage: buffer_usage, memory: memory_property | `void` | RHI缓冲区检查器 |
| `void inspector_unregister_buffer(void* ptr)` | ptr: void* | `void` | RHI缓冲区检查器 |
| `void inspector_mark_mapped(void* ptr)` | ptr: void* | `void` | RHI缓冲区检查器 |
| `void inspector_mark_unmapped(void* ptr)` | ptr: void* | `void` | RHI缓冲区检查器 |
| `std::vector<buffer_meta_info> inspector_get_all_buffers()` | 无 | `std::vector<buffer_meta_info>` | RHI缓冲区检查器 |
| `size_t inspector_get_buffer_count()` | 无 | `size_t` | RHI缓冲区检查器 |
| `size_t inspector_get_total_buffer_memory()` | 无 | `size_t` | RHI缓冲区检查器 |
| `bool inspector_has_buffer(void* ptr)` | ptr: void* | `bool` | RHI缓冲区检查器 |
| `void inspector_print_report()` | 无 | `void` | RHI缓冲区检查器 |
| `bool inspector_export_json(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI缓冲区检查器 |
| `bool inspector_export_csv(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI缓冲区检查器 |
| `bool inspector_export_hex( const void* data, size_t data_size, const std::string& file_path )` | data: const void*, data_size: size_t, file_path: const std::string& | `bool` | RHI缓冲区检查器 |
| `void inspector_clear()` | 无 | `void` | RHI缓冲区检查器 |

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


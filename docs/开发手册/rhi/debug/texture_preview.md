# texture_preview

> 模块文件：`include/rhi/debug/texture_preview.h`（声明） / 无独立 `.cpp`
> 职责：定义 texture_format_info、texture_meta_info、texture_preview 等接口。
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

`include/rhi/debug/texture_preview.h` 的职责是：定义 texture_format_info、texture_meta_info、texture_preview 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `texture_format_info` | 纹理格式信息 | 具体后端或调用方按接口使用 |
| `texture_meta_info` | 纹理元数据 | 具体后端或调用方按接口使用 |
| `texture_preview` | 纹理预览器（单例模式） | 具体后端或调用方按接口使用 |

设计要点：

- `texture_format_info`：纹理格式信息
- `texture_meta_info`：纹理元数据
- `texture_preview`：纹理预览器（单例模式）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/texture_preview.h>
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
| `#include` | `cmath` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `struct texture_format_info`

纹理格式信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `format` | `texture_format` | `见定义` | 纹理格式枚举 |
| `name` | `std::string` | `见定义` | 格式名称 |
| `bytes_per_pixel` | `size_t` | `见定义` | 每像素字节数 |
| `is_srgb` | `bool` | `见定义` | 是否为sRGB格式 |
| `is_float` | `bool` | `见定义` | 是否为浮点格式 |
| `has_alpha` | `bool` | `见定义` | 是否有Alpha通道 |

### `struct texture_meta_info`

纹理元数据

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 纹理名称 |
| `ptr` | `void*` | `见定义` | 纹理指针 |
| `type` | `texture_type` | `见定义` | 纹理类型 |
| `format` | `texture_format` | `见定义` | 纹理格式 |
| `extents` | `extents3d` | `见定义` | 纹理尺寸 |
| `mip_levels` | `uint32_t` | `见定义` | Mip层级数 |
| `array_layers` | `uint32_t` | `见定义` | 数组层数 |
| `usage` | `texture_usage` | `见定义` | 纹理用途 |
| `estimated_memory` | `size_t` | `见定义` | 估算内存占用（字节） |
| `is_valid` | `bool` | `见定义` | 是否有效 |

### `class texture_preview`

纹理预览器（单例模式）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `usage` | `info.` | `usage` | 未提供说明 |
| `is_valid` | `info.` | `true` | 未提供说明 |

## 4. API 参考

### `texture_meta_info`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::string get_type_str() const` | 无 | `std::string` | 获取纹理类型字符串 |
| `std::string get_format_str() const` | 无 | `std::string` | 获取格式字符串 |
| `std::string get_type_str() const { switch (type) { case texture_type::texture_2d: return "2D"; case texture_type::texture_3d: return "3D"; case texture_type::texture_cube: return "Cube"; default: return "Unknown"; } }` | type: ) const { switch ( | `std::string` | 获取纹理类型字符串 |
| `std::string get_format_str() const { return texture_format_to_name(format); }` | format: ) const { return texture_format_to_name( | `std::string` | 获取格式字符串 |
| `return texture_format_to_name(format)` | format: format | `return` | 未提供说明 |
| `std::string get_extents_str() const { if (type == texture_type::texture_3d) { return std::to_string(extents.width) + "x" + std::to_string(extents.height) + "x" + std::to_string(extents.depth); } return std::to_string(extents.width) + "x" + std::to_string(extents.height); }` | ) const { if (type =: ) const { if (type = = texture_type::texture_3d) { return std::to_string(extents.width) + "x" + std::to_string(extents.height) + "x" + std::to_string(extents.depth); } return std::to_string(extents.width) + "x" + std::to_string(extents.height | `std::string` | 获取尺寸字符串 |
| `return std::to_string(extents.width) + "x" + std::to_string(extents.height) + "x" + std::to_string(extents.depth)` | depth: extents.width) + "x" + std::to_string(extents.height) + "x" + std::to_string(extents. | `return` | 未提供说明 |
| `return std::to_string(extents.width) + "x" + std::to_string(extents.height)` | height: extents.width) + "x" + std::to_string(extents. | `return` | 未提供说明 |
| `std::string get_memory_str() const { if (estimated_memory == 0) return "N/A"; if (estimated_memory < 1024) return std::to_string(estimated_memory) + " B"; if (estimated_memory < 1024 * 1024) { return std::to_string(estimated_memory / 1024) + " KB"; } return std::to_string(estimated_memory / (1024 * 1024)) + " MB"; }` | ) const { if (estimated_memory =: ) const { if (estimated_memory = = 0) return "N/A"; if (estimated_memory < 1024) return std::to_string(estimated_memory) + " B"; if (estimated_memory < 1024 * 1024) { return std::to_string(estimated_memory / 1024) + " KB"; } return std::to_string(estimated_memory / (1024 * 1024) | `std::string` | 获取估算内存的字符串 |
| `std::string to_string() const { std::ostringstream oss; oss << "[" << get_type_str() << "] " << name << " \| 格式: " << get_format_str() << " \| 尺寸: " << get_extents_str() << " \| Mips: " << mip_levels << " \| 层数: " << array_layers << " \| 内存: " << get_memory_str(); return oss.str(); }` | ) const { std::ostringstream oss; oss << "[" << get_type_str() << "] " << name << " \| 格式: " << get_format_str() << " \| 尺寸: " << get_extents_str() << " \| Mips: " << mip_levels << " \| 层数: " << array_layers << " \| 内存: " << get_memory_str(); return oss.str(: ) const { std::ostringstream oss; oss << "[" << get_type_str() << "] " << name << " \| 格式: " << get_format_str() << " \| 尺寸: " << get_extents_str() << " \| Mips: " << mip_levels << " \| 层数: " << array_layers << " \| 内存: " << get_memory_str(); return oss.str( | `std::string` | 生成完整描述字符串 |
| `oss << "[" << get_type_str() << "] " << name << " \| 格式: " << get_format_str() << " \| 尺寸: " << get_extents_str() << " \| Mips: " << mip_levels << " \| 层数: " << array_layers << " \| 内存: " << get_memory_str()` | ) << "] " << name << " \| 格式: " << get_format_str() << " \| 尺寸: " << get_extents_str() << " \| Mips: " << mip_levels << " \| 层数: " << array_layers << " \| 内存: " << get_memory_str(: ) << "] " << name << " \| 格式: " << get_format_str() << " \| 尺寸: " << get_extents_str() << " \| Mips: " << mip_levels << " \| 层数: " << array_layers << " \| 内存: " << get_memory_str( | `oss << "[" <<` | 未提供说明 |
| `return oss.str()` | 无 | `return oss.` | 未提供说明 |
| `std::string to_json() const { std::ostringstream oss; oss << " {\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"type\": \"" << get_type_str() << "\",\n"; oss << " \"format\": \"" << get_format_str() << "\",\n"; oss << " \"width\": " << extents.width << ",\n"; oss << " \"height\": " << extents.height << ",\n"; oss << " \"depth\": " << extents.depth << ",\n"; oss << " \"mip_levels\": " << mip_levels << ",\n"; oss << " \"array_layers\": " << array_layers << ",\n"; oss << " \"estimated_memory_bytes\": " << estimated_memory << ",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str(); }` | ) const { std::ostringstream oss; oss << " {\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"type\": \"" << get_type_str() << "\",\n"; oss << " \"format\": \"" << get_format_str() << "\",\n"; oss << " \"width\": " << extents.width << ",\n"; oss << " \"height\": " << extents.height << ",\n"; oss << " \"depth\": " << extents.depth << ",\n"; oss << " \"mip_levels\": " << mip_levels << ",\n"; oss << " \"array_layers\": " << array_layers << ",\n"; oss << " \"estimated_memory_bytes\": " << estimated_memory << ",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str(: ) const { std::ostringstream oss; oss << " {\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"type\": \"" << get_type_str() << "\",\n"; oss << " \"format\": \"" << get_format_str() << "\",\n"; oss << " \"width\": " << extents.width << ",\n"; oss << " \"height\": " << extents.height << ",\n"; oss << " \"depth\": " << extents.depth << ",\n"; oss << " \"mip_levels\": " << mip_levels << ",\n"; oss << " \"array_layers\": " << array_layers << ",\n"; oss << " \"estimated_memory_bytes\": " << estimated_memory << ",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str( | `std::string` | 转换为JSON格式 |

### `texture_preview`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void register_texture( void* ptr, const std::string& name, texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage ) { std::lock_guard<std::mutex> lock(preview_mutex); texture_meta_info info; info.ptr = ptr; info.name = name.empty() ? ("texture_" + ptr_to_str(ptr)) : name; info.type = type; info.format = format; info.extents = extents; info.mip_levels = mip_levels > 0 ? mip_levels : 1; info.array_layers = array_layers > 0 ? array_layers : 1` | ptr: void*, name: const std::string&, type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, name: texture_usage usage ) { std::lock_guard<std::mutex> lock(preview_mutex); texture_meta_info info; info.ptr = ptr; info. = name.empty() ? ("texture_" + ptr_to_str(ptr) | `void` | 注册纹理元数据 |
| `info.estimated_memory = estimate_texture_memory(format, extents, info.mip_levels, info.array_layers)` | format: format, extents: extents, mip_levels: info., array_layers: info. | `info.estimated_memory =` | 未提供说明 |
| `texture_map[ptr_to_str(ptr)] = info` | ptr: ptr | `texture_map[` | 未提供说明 |
| `resource_viewer::get_instance().register_resource( resource_kind::texture, ptr, info.name, info.estimated_memory, info.to_string() )` | texture: ).register_resource( resource_kind::, ptr: ptr, name: info., estimated_memory: info., info.to_string(): info.to_string() | `构造` | 未提供说明 |
| `#if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose))` | should_log(debug_level::verbose): should_log(debug_level::verbose) | `#if DSWY_RHI_DEBUG_ENABLE` | 未提供说明 |
| `#endif } void unregister_texture(void* ptr)` | ptr: void* | `#endif } void` | 注销纹理 |
| `std::vector<texture_meta_info> get_all_textures() const` | 无 | `std::vector<texture_meta_info>` | 获取所有纹理元数据 |
| `public: static texture_preview& get_instance() { static texture_preview instance; return instance; }` | 无 | `public: static texture_preview&` | 未提供说明 |
| `void register_texture( void* ptr, const std::string& name, texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage ) { std::lock_guard<std::mutex> lock(preview_mutex); texture_meta_info info; info.ptr = ptr; info.name = name.empty() ? ("texture_" + ptr_to_str(ptr)) : name; info.type = type; info.format = format; info.extents = extents; info.mip_levels = mip_levels > 0 ? mip_levels : 1; info.array_layers = array_layers > 0 ? array_layers : 1; info.usage = usage; info.estimated_memory = estimate_texture_memory(format, extents, info.mip_levels, info.array_layers); info.is_valid = true; texture_map[ptr_to_str(ptr)] = info; resource_viewer::get_instance().register_resource( resource_kind::texture, ptr, info.name, info.estimated_memory, info.to_string() ); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { print(MES::_log, "纹理预览器注册: " + info.to_string()); } #endif }` | ptr: void*, name: const std::string&, type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, texture_map: texture_usage usage ) { std::lock_guard<std::mutex> lock(preview_mutex); texture_meta_info info; info.ptr = ptr; info.name = name.empty() ? ("texture_" + ptr_to_str(ptr)) : name; info.type = type; info.format = format; info.extents = extents; info.mip_levels = mip_levels > 0 ? mip_levels : 1; info.array_layers = array_layers > 0 ? array_layers : 1; info.usage = usage; info.estimated_memory = estimate_texture_memory(format, extents, info.mip_levels, info.array_layers); info.is_valid = true; texture_map[ptr_to_str(ptr)] = info; resource_viewer::get_instance().register_resource( resource_kind::texture, ptr, info.name, info.estimated_memory, info.to_string() ); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { print(MES::_log, "纹理预览器注册: " + info.to_string() | `void` | 注册纹理元数据 |
| `std::lock_guard<std::mutex> lock(preview_mutex)` | preview_mutex: preview_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `print(MES::_log, "纹理预览器注册: " + info.to_string())` | _log: MES::, "纹理预览器注册: " + info.to_string(): "纹理预览器注册: " + info.to_string() | `构造` | 未提供说明 |
| `void unregister_texture(void* ptr) { std::lock_guard<std::mutex> lock(preview_mutex); std::string key = ptr_to_str(ptr); auto it = texture_map.find(key); if (it != texture_map.end()) { it->second.is_valid = false; resource_viewer::get_instance().unregister_resource(ptr); } }` | is_valid: void* ptr) { std::lock_guard<std::mutex> lock(preview_mutex); std::string key = ptr_to_str(ptr); auto it = texture_map.find(key); if (it != texture_map.end()) { it->second. = false; resource_viewer::get_instance().unregister_resource(ptr | `void` | 注销纹理 |
| `auto it = texture_map.find(key)` | key: key | `auto it = texture_map.` | 未提供说明 |
| `resource_viewer::get_instance().unregister_resource(ptr)` | ptr: ).unregister_resource( | `构造` | 未提供说明 |
| `std::vector<texture_meta_info> get_all_textures() const { std::lock_guard<std::mutex> lock(preview_mutex); std::vector<texture_meta_info> result; for (const auto& [key, info] : texture_map) { (void)key; if (info.is_valid) { result.push_back(info); } } return result; }` | info: ) const { std::lock_guard<std::mutex> lock(preview_mutex); std::vector<texture_meta_info> result; for (const auto& [key, info] : texture_map) { (void)key; if (info.is_valid) { result.push_back( | `std::vector<texture_meta_info>` | 获取所有纹理元数据 |
| `result.push_back(info)` | info: info | `result.` | 未提供说明 |
| `size_t get_texture_count() const { std::lock_guard<std::mutex> lock(preview_mutex); size_t count = 0; for (const auto& [key, info] : texture_map) { (void)key; if (info.is_valid) count++; } return count; }` | count: ) const { std::lock_guard<std::mutex> lock(preview_mutex); size_t = 0; for (const auto& [key, info] : texture_map) { (void)key; if (info.is_valid | `size_t` | 获取纹理计数 |
| `size_t get_total_texture_memory() const { std::lock_guard<std::mutex> lock(preview_mutex); size_t total = 0; for (const auto& [key, info] : texture_map) { (void)key; if (info.is_valid) { total += info.estimated_memory; } } return total; }` | total: ) const { std::lock_guard<std::mutex> lock(preview_mutex); size_t = 0; for (const auto& [key, info] : texture_map) { (void)key; if (info.is_valid | `size_t` | 获取纹理总内存 |
| `std::string generate_report() const { std::lock_guard<std::mutex> lock(preview_mutex); size_t count = get_texture_count(); size_t total_mem = get_total_texture_memory(); std::ostringstream oss; oss << "========== 纹理预览报告 ==========\n"; oss << "纹理总数: " << count << "\n"; oss << "总内存: " << format_bytes(total_mem) << "\n"; oss << "\n--- 纹理详情 ---\n"; if (texture_map.empty()) { oss << " (无纹理)\n"; } else { int index = 0; for (const auto& [key, info] : texture_map) { (void)key; if (!info.is_valid) continue; oss << " [" << (++index) << "] " << info.to_string() << "\n"; } } oss << "==================================\n"; return oss.str(); }` | ) const { std::lock_guard<std::mutex> lock(preview_mutex); size_t count = get_texture_count(); size_t total_mem = get_total_texture_memory(); std::ostringstream oss; oss << "========== 纹理预览报告 ==========\n"; oss << "纹理总数: " << count << "\n"; oss << "总内存: " << format_bytes(total_mem) << "\n"; oss << "\n--- 纹理详情 ---\n"; if (texture_map.empty()) { oss << " (无纹理)\n"; } else { int index = 0; for (const auto& [key, info] : texture_map) { (void)key; if (!info.is_valid) continue; oss << " [" << (++index) << "] " << info.to_string() << "\n"; } } oss << "=================================: ) const { std::lock_guard<std::mutex> lock(preview_mutex); size_t count = get_texture_count(); size_t total_mem = get_total_texture_memory(); std::ostringstream oss; oss << "========== 纹理预览报告 ==========\n"; oss << "纹理总数: " << count << "\n"; oss << "总内存: " << format_bytes(total_mem) << "\n"; oss << "\n--- 纹理详情 ---\n"; if (texture_map.empty()) { oss << " (无纹理)\n"; } else { int index = 0; for (const auto& [key, info] : texture_map) { (void)key; if (!info.is_valid) continue; oss << " [" << (++index) << "] " << info.to_string() << "\n"; } } oss << "================================= = \n"; return oss.str( | `std::string` | 生成纹理报告 |
| `size_t count = get_texture_count()` | 无 | `size_t count =` | 未提供说明 |
| `size_t total_mem = get_total_texture_memory()` | 无 | `size_t total_mem =` | 未提供说明 |
| `return oss.str()` | 无 | `return oss.` | 未提供说明 |
| `bool export_to_json(const std::string& file_path) const { std::lock_guard<std::mutex> lock(preview_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << "{\n"; file << " \"texture_count\": " << get_texture_count() << ",\n"; file << " \"total_memory_bytes\": " << get_total_texture_memory() << ",\n"; file << " \"textures\": [\n"; bool first = true; for (const auto& [key, info] : texture_map) { (void)key; if (!info.is_valid) continue; if (!first) file << ",\n"; file << info.to_json(); first = false; } file << "\n ]\n"; file << "}\n"; file.close(); print(MES::_inf, "纹理列表已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(preview_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, first: "无法打开文件: " + file_path); return false; } file << "{\n"; file << " \"texture_count\": " << get_texture_count() << ",\n"; file << " \"total_memory_bytes\": " << get_total_texture_memory() << ",\n"; file << " \"textures\": [\n"; bool first = true; for (const auto& [key, info] : texture_map) { (void)key; if (!info.is_valid) continue; if (!first) file << ",\n"; file << info.to_json(); = false; } file << "\n ]\n"; file << "}\n"; file.close(); print(MES::_inf, "纹理列表已导出到: " + file_path | `bool` | 导出纹理列表为JSON |
| `std::ofstream file(file_path)` | file_path: file_path | `std::ofstream` | 未提供说明 |
| `print(MES::_err, "无法打开文件: " + file_path)` | _err: MES::, file_path: "无法打开文件: " + | `构造` | 未提供说明 |
| `file << info.to_json()` | 无 | `file << info.` | 未提供说明 |
| `file.close()` | 无 | `file.` | 未提供说明 |
| `print(MES::_inf, "纹理列表已导出到: " + file_path)` | _inf: MES::, file_path: "纹理列表已导出到: " + | `构造` | 未提供说明 |
| `bool export_to_csv(const std::string& file_path) const { std::lock_guard<std::mutex> lock(preview_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << "name,type,format,width,height,depth,mip_levels,array_layers," << "estimated_memory_bytes\n"; for (const auto& [key, info] : texture_map) { (void)key; if (!info.is_valid) continue; file << "\"" << info.name << "\"," << info.get_type_str() << "," << info.get_format_str() << "," << info.extents.width << "," << info.extents.height << "," << info.extents.depth << "," << info.mip_levels << "," << info.array_layers << "," << info.estimated_memory << "\n"; } file.close(); print(MES::_inf, "纹理列表已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(preview_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, file_path: "无法打开文件: " + file_path); return false; } file << "name,type,format,width,height,depth,mip_levels,array_layers," << "estimated_memory_bytes\n"; for (const auto& [key, info] : texture_map) { (void)key; if (!info.is_valid) continue; file << "\"" << info.name << "\"," << info.get_type_str() << "," << info.get_format_str() << "," << info.extents.width << "," << info.extents.height << "," << info.extents.depth << "," << info.mip_levels << "," << info.array_layers << "," << info.estimated_memory << "\n"; } file.close(); print(MES::_inf, "纹理列表已导出到: " + | `bool` | 导出纹理列表为CSV |
| `void print_report() const { print(MES::_inf, generate_report()); }` | _inf: ) const { print(MES::, generate_report(): generate_report() | `void` | 打印纹理报告 |
| `print(MES::_inf, generate_report())` | _inf: MES::, generate_report(): generate_report() | `构造` | 未提供说明 |
| `void clear() { std::lock_guard<std::mutex> lock(preview_mutex); texture_map.clear(); RHI_DEBUG_INFO("纹理预览器已清空"); }` | ) { std::lock_guard<std::mutex> lock(preview_mutex); texture_map.clear(); RHI_DEBUG_INFO("纹理预览器已清空": ) { std::lock_guard<std::mutex> lock(preview_mutex); texture_map.clear(); RHI_DEBUG_INFO("纹理预览器已清空" | `void` | 清空预览器 |
| `texture_map.clear()` | 无 | `texture_map.` | 未提供说明 |
| `RHI_DEBUG_INFO("纹理预览器已清空")` | "纹理预览器已清空": "纹理预览器已清空" | `构造` | 未提供说明 |
| `static std::string texture_format_to_name(texture_format format) { switch (format) { case texture_format::r8g8b8a8_unorm: return "RGBA8_UNORM"; case texture_format::r8g8b8a8_srgb: return "RGBA8_SRGB"; case texture_format::b8g8r8a8_unorm: return "BGRA8_UNORM"; case texture_format::b8g8r8a8_srgb: return "BGRA8_SRGB"; case texture_format::r32g32b32a32_float: return "RGBA32_FLOAT"; case texture_format::r32g32_float: return "RG32_FLOAT"; case texture_format::r32_float: return "R32_FLOAT"; default: return "NONE"; } }` | format: texture_format format) { switch ( | `std::string` | 纹理格式转名称 |
| `static size_t get_format_bytes_per_pixel(texture_format format) { switch (format) { case texture_format::r8g8b8a8_unorm: case texture_format::r8g8b8a8_srgb: case texture_format::b8g8r8a8_unorm: case texture_format::b8g8r8a8_srgb: return 4; case texture_format::r32g32b32a32_float: return 16; case texture_format::r32g32_float: return 8; case texture_format::r32_float: return 4; default: return 0; } }` | format: texture_format format) { switch ( | `size_t` | 获取格式的每像素字节数 |
| `static texture_format_info get_format_info(texture_format format) { texture_format_info info; info.format = format; info.name = texture_format_to_name(format); info.bytes_per_pixel = get_format_bytes_per_pixel(format); switch (format) { case texture_format::r8g8b8a8_srgb: case texture_format::b8g8r8a8_srgb: info.is_srgb = true; info.is_float = false; info.has_alpha = true; break; case texture_format::r8g8b8a8_unorm: case texture_format::b8g8r8a8_unorm: info.is_srgb = false; info.is_float = false; info.has_alpha = true; break; case texture_format::r32g32b32a32_float: info.is_srgb = false; info.is_float = true; info.has_alpha = true; break; case texture_format::r32g32_float: case texture_format::r32_float: info.is_srgb = false; info.is_float = true; info.has_alpha = false; break; default: info.is_srgb = false; info.is_float = false; info.has_alpha = false; break; } return info; }` | bytes_per_pixel: texture_format format) { texture_format_info info; info.format = format; info.name = texture_format_to_name(format); info. = get_format_bytes_per_pixel(format); switch (format | `texture_format_info` | 获取格式信息 |
| `info.name = texture_format_to_name(format)` | format: format | `info.name =` | 未提供说明 |
| `info.bytes_per_pixel = get_format_bytes_per_pixel(format)` | format: format | `info.bytes_per_pixel =` | 未提供说明 |
| `static size_t estimate_texture_memory( texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers ) { size_t bpp = get_format_bytes_per_pixel(format); if (bpp == 0) return 0; size_t total = 0; uint32_t w = extents.width; uint32_t h = extents.height; uint32_t d = std::max(extents.depth, 1u); for (uint32_t mip = 0; mip < mip_levels; ++mip) { size_t mip_size = static_cast<size_t>(w) * h * d * bpp * array_layers; total += mip_size; if (w > 1) w /= 2; if (h > 1) h /= 2; if (d > 1) d /= 2; } return total; }` | format: texture_format, extents: extents3d, mip_levels: uint32_t, d: uint32_t array_layers ) { size_t bpp = get_format_bytes_per_pixel(format); if (bpp == 0) return 0; size_t total = 0; uint32_t w = extents.width; uint32_t h = extents.height; uint32_t = std::max(extents.depth, 1u); for (uint32_t mip = 0; mip < mip_levels; ++mip) { size_t mip_size = static_cast<size_t>(w) * h * d * bpp * array_layers; total += mip_size; if (w > 1) w /= 2; if (h > 1) h /: 1u); for (uint32_t mip = 0; mip < mip_levels; ++mip) { size_t mip_size = static_cast<size_t>(w) * h * d * bpp * array_layers; total += mip_size; if (w > 1) w /= 2; if (h > 1) h / = 2; if (d > 1 | `size_t` | 估算纹理内存（考虑Mip链） |
| `uint32_t d = std::max(extents.depth, 1u)` | depth: extents., u: 1 | `uint32_t d =` | 未提供说明 |
| `private: texture_preview() = default` | 无 | `private:` | 未提供说明 |
| `~texture_preview() = default` | 无 | `析构` | 未提供说明 |
| `static std::string ptr_to_str(void* ptr) { std::ostringstream oss; oss << ptr; return oss.str(); }` | void* ptr) { std::ostringstream oss; oss << ptr; return oss.str(: void* ptr) { std::ostringstream oss; oss << ptr; return oss.str( | `std::string` | 未提供说明 |
| `static std::string format_bytes(size_t bytes) { if (bytes == 0) return "0 B"; if (bytes < 1024) return std::to_string(bytes) + " B"; if (bytes < 1024 * 1024) { return std::to_string(bytes / 1024) + " KB"; } if (bytes < 1024 * 1024 * 1024) { return std::to_string(bytes / (1024 * 1024)) + " MB"; } return std::to_string(bytes / (1024 * 1024 * 1024)) + " GB"; }` | size_t bytes) { if (bytes =: size_t bytes) { if (bytes = = 0) return "0 B"; if (bytes < 1024) return std::to_string(bytes) + " B"; if (bytes < 1024 * 1024) { return std::to_string(bytes / 1024) + " KB"; } if (bytes < 1024 * 1024 * 1024) { return std::to_string(bytes / (1024 * 1024)) + " MB"; } return std::to_string(bytes / (1024 * 1024 * 1024) | `std::string` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void preview_register_texture( void* ptr, const std::string& name, texture_type type, texture_format format, extents3d extents, uint32_t mip_levels = 1, uint32_t array_layers = 1, texture_usage usage = texture_usage::sampled )` | ptr: void*, name: const std::string&, type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t = 1, array_layers: uint32_t = 1, usage: texture_usage = texture_usage::sampled | `void` | RHI纹理预览器 |
| `void preview_unregister_texture(void* ptr)` | ptr: void* | `void` | RHI纹理预览器 |
| `std::vector<texture_meta_info> preview_get_all_textures()` | 无 | `std::vector<texture_meta_info>` | RHI纹理预览器 |
| `size_t preview_get_texture_count()` | 无 | `size_t` | RHI纹理预览器 |
| `size_t preview_get_total_texture_memory()` | 无 | `size_t` | RHI纹理预览器 |
| `void preview_print_report()` | 无 | `void` | RHI纹理预览器 |
| `bool preview_export_json(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI纹理预览器 |
| `bool preview_export_csv(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI纹理预览器 |
| `void preview_clear()` | 无 | `void` | RHI纹理预览器 |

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


# resource_viewer

> 模块文件：`include/rhi/debug/resource_viewer.h`（声明） / 无独立 `.cpp`
> 职责：定义 resource_entry、resource_filter、resource_viewer、kind_statistics 等接口。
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

`include/rhi/debug/resource_viewer.h` 的职责是：定义 resource_entry、resource_filter、resource_viewer、kind_statistics 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `resource_entry` | 资源条目信息 | 具体后端或调用方按接口使用 |
| `resource_filter` | 资源过滤器 | 具体后端或调用方按接口使用 |
| `resource_viewer` | 资源查看器（单例模式） | 具体后端或调用方按接口使用 |
| `kind_statistics` | 获取按类型分组的统计信息 | 具体后端或调用方按接口使用 |

设计要点：

- `resource_entry`：资源条目信息
- `resource_filter`：资源过滤器
- `resource_viewer`：资源查看器（单例模式）
- `kind_statistics`：获取按类型分组的统计信息

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/resource_viewer.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `debug_macros.h` | 由源码声明引入 |
| `#include` | `debug_resource.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `sstream` | 由源码声明引入 |
| `#include` | `fstream` | 由源码声明引入 |
| `#include` | `chrono` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `limits` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `resource_kind`

资源类型枚举（用于过滤和分类）

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `all` | `0` | 所有资源 |
| `buffer` | `1` | 缓冲区 |
| `texture` | `2` | 纹理 |
| `sampler` | `3` | 采样器 |
| `shader` | `4` | 着色器 |
| `pipeline_layout` | `5` | 管线布局 |
| `graphics_pipeline` | `6` | 图形管线 |
| `compute_pipeline` | `7` | 计算管线 |
| `command_pool` | `8` | 命令池 |
| `command_buffer` | `9` | 命令缓冲区 |
| `fence` | `10` | 围栏 |
| `semaphore` | `11` | 信号量 |
| `swapchain` | `12` | 交换链 |
| `render_pass` | `13` | 渲染通道 |
| `framebuffer` | `14` | 帧缓冲区 |

### `struct resource_entry`

资源条目信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `kind` | `resource_kind` | `见定义` | 资源类型 |
| `kind_name` | `std::string` | `见定义` | 类型名称（字符串） |
| `ptr` | `void*` | `见定义` | 资源指针 |
| `name` | `std::string` | `见定义` | 资源名称（可选） |
| `memory_size` | `size_t` | `见定义` | 内存大小（字节） |
| `additional_info` | `std::string` | `见定义` | 附加信息（格式、尺寸等） |
| `create_time` | `std::chrono::system_clock::time_point` | `见定义` | 创建时间 |
| `last_access` | `std::chrono::system_clock::time_point` | `见定义` | 最后访问时间 |
| `is_valid` | `bool` | `见定义` | 是否有效 |

### `struct resource_filter`

资源过滤器

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `kind_filter` | `resource_kind` | `resource_kind::all` | 类型过滤 |
| `name_search` | `std::string` | `见定义` | 名称搜索关键字 |
| `min_memory` | `size_t` | `0` | 最小内存过滤 |
| `show_invalid` | `bool` | `false` | 是否显示无效资源 |
| `sort_by_memory` | `bool` | `false` | 按内存大小排序 |
| `sort_descending` | `bool` | `true` | 是否降序排序 |

### `class resource_viewer`

资源查看器（单例模式）

无公开字段。

### `struct kind_statistics`

获取按类型分组的统计信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `buffer_count` | `size_t` | `0` | 未提供说明 |
| `texture_count` | `size_t` | `0` | 未提供说明 |
| `sampler_count` | `size_t` | `0` | 未提供说明 |
| `shader_count` | `size_t` | `0` | 未提供说明 |
| `pipeline_count` | `size_t` | `0` | 未提供说明 |
| `other_count` | `size_t` | `0` | 未提供说明 |
| `buffer_memory` | `size_t` | `0` | 未提供说明 |
| `texture_memory` | `size_t` | `0` | 未提供说明 |
| `total_memory` | `size_t` | `0` | 未提供说明 |

## 4. API 参考

### `resource_entry`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `resource_entry() : kind(resource_kind::all) , ptr(nullptr) , memory_size(0) , is_valid(true) , create_time(std::chrono::system_clock::now()) , last_access(std::chrono::system_clock::now())` | ) : kind(resource_kind::all) , ptr(nullptr) , memory_size(0) , is_valid(true) , create_time(std::chrono::system_clock::now()) , last_access(std::chrono::system_clock::now(): ) : kind(resource_kind::all) , ptr(nullptr) , memory_size(0) , is_valid(true) , create_time(std::chrono::system_clock::now()) , last_access(std::chrono::system_clock::now() | `构造` | 未提供说明 |
| `std::string get_create_time_str() const` | 无 | `std::string` | 获取创建时间的格式化字符串 |
| `std::string get_create_time_str() const { auto time_t = std::chrono::system_clock::to_time_t(create_time); std::tm tm{}; localtime_s(&tm, &time_t); char buf[32]; strftime(buf, sizeof(buf), "%H:%M:%S", &tm); return std::string(buf); }` | time_t: ) const { auto = std::chrono::system_clock::to_time_t(create_time); std::tm tm{}; localtime_s(&tm, buf: &time_t); char buf[32]; strftime(, sizeof(buf): sizeof(buf), "%H:%M:%S": "%H:%M:%S", buf: &tm); return std::string( | `std::string` | 获取创建时间的格式化字符串 |
| `auto time_t = std::chrono::system_clock::to_time_t(create_time)` | create_time: create_time | `auto time_t =` | 未提供说明 |
| `localtime_s(&tm, &time_t)` | tm: &, time_t: & | `构造` | 未提供说明 |
| `strftime(buf, sizeof(buf), "%H:%M:%S", &tm)` | buf: buf, sizeof(buf): sizeof(buf), "%H:%M:%S": "%H:%M:%S", tm: & | `构造` | 未提供说明 |
| `return std::string(buf)` | buf: buf | `return` | 未提供说明 |
| `std::string get_memory_str() const { if (memory_size == 0) return "N/A"; if (memory_size < 1024) return std::to_string(memory_size) + " B"; if (memory_size < 1024 * 1024) { return std::to_string(memory_size / 1024) + " KB"; } return std::to_string(memory_size / (1024 * 1024)) + " MB"; }` | ) const { if (memory_size =: ) const { if (memory_size = = 0) return "N/A"; if (memory_size < 1024) return std::to_string(memory_size) + " B"; if (memory_size < 1024 * 1024) { return std::to_string(memory_size / 1024) + " KB"; } return std::to_string(memory_size / (1024 * 1024) | `std::string` | 获取内存大小的可读字符串 |
| `std::string to_json() const { std::ostringstream oss; oss << " {\n"; oss << " \"kind\": \"" << kind_name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"memory_size\": " << memory_size << ",\n"; oss << " \"additional_info\": \"" << additional_info << "\",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str(); }` | ) const { std::ostringstream oss; oss << " {\n"; oss << " \"kind\": \"" << kind_name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"memory_size\": " << memory_size << ",\n"; oss << " \"additional_info\": \"" << additional_info << "\",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str(: ) const { std::ostringstream oss; oss << " {\n"; oss << " \"kind\": \"" << kind_name << "\",\n"; oss << " \"ptr\": \"" << ptr << "\",\n"; oss << " \"name\": \"" << name << "\",\n"; oss << " \"memory_size\": " << memory_size << ",\n"; oss << " \"additional_info\": \"" << additional_info << "\",\n"; oss << " \"is_valid\": " << (is_valid ? "true" : "false") << "\n"; oss << " }"; return oss.str( | `std::string` | 转换为JSON格式 |
| `return oss.str()` | 无 | `return oss.` | 未提供说明 |

### `resource_filter`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `size_t max_memory = (std::numeric_limits<size_t>::max)()` | 无 | `见签名` | 未提供说明 |

### `resource_viewer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void register_resource( resource_kind kind, void* ptr, const std::string& name = "", size_t memory_size = 0, const std::string& additional_info = "" )` | kind: resource_kind, ptr: void*, name: const std::string& = "", memory_size: size_t = 0, additional_info: const std::string& = "" | `void` | 注册资源到查看器 |
| `public: static resource_viewer& get_instance() { static resource_viewer instance; return instance; }` | 无 | `public: static resource_viewer&` | 未提供说明 |
| `void register_resource( resource_kind kind, void* ptr, const std::string& name = "", size_t memory_size = 0, const std::string& additional_info = "" ) { std::lock_guard<std::mutex> lock(viewer_mutex); resource_entry entry; entry.kind = kind; entry.kind_name = kind_to_string(kind); entry.ptr = ptr; entry.name = name.empty() ? (kind_to_string(kind) + "_" + ptr_to_str(ptr)) : name; entry.memory_size = memory_size; entry.additional_info = additional_info; entry.create_time = std::chrono::system_clock::now(); entry.last_access = std::chrono::system_clock::now(); entry.is_valid = true; std::string key = ptr_to_str(ptr); resource_map[key] = entry; resource_list.push_back(entry); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { std::ostringstream oss; oss << "资源查看器注册: " << entry.name << " (内存: " << entry.get_memory_str() << ")"; print(MES::_log, oss.str()); } #endif }` | kind: resource_kind, ptr: void*, name: const std::string& = "", memory_size: size_t = 0, resource_map: const std::string& additional_info = "" ) { std::lock_guard<std::mutex> lock(viewer_mutex); resource_entry entry; entry.kind = kind; entry.kind_name = kind_to_string(kind); entry.ptr = ptr; entry.name = name.empty() ? (kind_to_string(kind) + "_" + ptr_to_str(ptr)) : name; entry.memory_size = memory_size; entry.additional_info = additional_info; entry.create_time = std::chrono::system_clock::now(); entry.last_access = std::chrono::system_clock::now(); entry.is_valid = true; std::string key = ptr_to_str(ptr); resource_map[key] = entry; resource_list.push_back(entry); #if DSWY_RHI_DEBUG_ENABLE if (should_log(debug_level::verbose)) { std::ostringstream oss; oss << "资源查看器注册: " << entry.name << " (内存: " << entry.get_memory_str() << ")"; print(MES::_log, oss.str() | `void` | 注册资源到查看器 |
| `std::lock_guard<std::mutex> lock(viewer_mutex)` | viewer_mutex: viewer_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `entry.kind_name = kind_to_string(kind)` | kind: kind | `entry.kind_name =` | 未提供说明 |
| `entry.create_time = std::chrono::system_clock::now()` | 无 | `entry.create_time =` | 未提供说明 |
| `std::string key = ptr_to_str(ptr)` | ptr: ptr | `std::string key =` | 未提供说明 |
| `resource_list.push_back(entry)` | entry: entry | `resource_list.` | 未提供说明 |
| `print(MES::_log, oss.str())` | _log: MES::, oss.str(): oss.str() | `构造` | 未提供说明 |
| `void unregister_resource(void* ptr) { std::lock_guard<std::mutex> lock(viewer_mutex); std::string key = ptr_to_str(ptr); auto it = resource_map.find(key); if (it != resource_map.end()) { it->second.is_valid = false; it->second.last_access = std::chrono::system_clock::now(); } }` | last_access: void* ptr) { std::lock_guard<std::mutex> lock(viewer_mutex); std::string key = ptr_to_str(ptr); auto it = resource_map.find(key); if (it != resource_map.end()) { it->second.is_valid = false; it->second. = std::chrono::system_clock::now( | `void` | 注销资源 |
| `auto it = resource_map.find(key)` | key: key | `auto it = resource_map.` | 未提供说明 |
| `void update_resource(void* ptr, const std::string& name, size_t memory_size, const std::string& additional_info) { std::lock_guard<std::mutex> lock(viewer_mutex); std::string key = ptr_to_str(ptr); auto it = resource_map.find(key); if (it != resource_map.end()) { if (!name.empty()) it->second.name = name; if (memory_size > 0) it->second.memory_size = memory_size; if (!additional_info.empty()) it->second.additional_info = additional_info; it->second.last_access = std::chrono::system_clock::now(); } }` | ptr: void*, name: const std::string&, memory_size: size_t, last_access: const std::string& additional_info) { std::lock_guard<std::mutex> lock(viewer_mutex); std::string key = ptr_to_str(ptr); auto it = resource_map.find(key); if (it != resource_map.end()) { if (!name.empty()) it->second.name = name; if (memory_size > 0) it->second.memory_size = memory_size; if (!additional_info.empty()) it->second.additional_info = additional_info; it->second. = std::chrono::system_clock::now( | `void` | 更新资源信息 |
| `std::vector<resource_entry> get_all_resources() const { std::lock_guard<std::mutex> lock(viewer_mutex); return resource_list; }` | viewer_mutex: ) const { std::lock_guard<std::mutex> lock( | `std::vector<resource_entry>` | 获取所有资源列表 |
| `std::vector<resource_entry> get_valid_resources() const { std::lock_guard<std::mutex> lock(viewer_mutex); std::vector<resource_entry> result; for (const auto& entry : resource_list) { if (entry.is_valid) { result.push_back(entry); } } return result; }` | entry: ) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::vector<resource_entry> result; for (const auto& entry : resource_list) { if (entry.is_valid) { result.push_back( | `std::vector<resource_entry>` | 获取有效资源列表 |
| `std::vector<resource_entry> get_resources_by_kind(resource_kind kind) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::vector<resource_entry> result; for (const auto& entry : resource_list) { if (entry.is_valid && entry.kind == kind) { result.push_back(entry); } } return result; }` | resource_kind kind) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::vector<resource_entry> result; for (const auto& entry : resource_list) { if (entry.is_valid && entry.kind =: resource_kind kind) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::vector<resource_entry> result; for (const auto& entry : resource_list) { if (entry.is_valid && entry.kind = = kind) { result.push_back(entry | `std::vector<resource_entry>` | 按类型获取资源列表 |
| `std::vector<resource_entry> query_resources(const resource_filter& filter) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::vector<resource_entry> result; for (const auto& entry : resource_list) { if (!filter.show_invalid && !entry.is_valid) continue; if (filter.kind_filter != resource_kind::all && entry.kind != filter.kind_filter) continue; if (!filter.name_search.empty()) { std::string search_lower = filter.name_search; std::string name_lower = entry.name; std::transform(search_lower.begin(), search_lower.end(), search_lower.begin(), ::tolower); std::transform(name_lower.begin(), name_lower.end(), name_lower.begin(), ::tolower); if (name_lower.find(search_lower) == std::string::npos) continue; } if (entry.memory_size < filter.min_memory \|\| entry.memory_size > filter.max_memory) continue; result.push_back(entry); } if (filter.sort_by_memory) { if (filter.sort_descending) { std::sort(result.begin(), result.end(), [](const resource_entry& a, const resource_entry& b) { return a.memory_size > b.memory_size; }); } else { std::sort(result.begin(), result.end(), [](const resource_entry& a, const resource_entry& b) { return a.memory_size < b.memory_size; }); } } return result; }` | name_lower: const resource_filter& filter) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::vector<resource_entry> result; for (const auto& entry : resource_list) { if (!filter.show_invalid && !entry.is_valid) continue; if (filter.kind_filter != resource_kind::all && entry.kind != filter.kind_filter) continue; if (!filter.name_search.empty()) { std::string search_lower = filter.name_search; std::string = entry.name; std::transform(search_lower.begin(), search_lower.end(): search_lower.end(), search_lower.begin(): search_lower.begin(), ::tolower); std::transform(name_lower.begin(): ::tolower); std::transform(name_lower.begin(), name_lower.end(): name_lower.end(), name_lower.begin(): name_lower.begin(), ::tolower); if (name_lower.find(search_lower) =: ::tolower); if (name_lower.find(search_lower) = = std::string::npos) continue; } if (entry.memory_size < filter.min_memory \|\| entry.memory_size > filter.max_memory) continue; result.push_back(entry); } if (filter.sort_by_memory) { if (filter.sort_descending) { std::sort(result.begin(), result.end(): result.end(), a: [](const resource_entry& a, const resource_entry& b) { return a.memory_size > b.memory_size; }); } else { std::sort(result.begin(), result.end(), [](const resource_entry&, const resource_entry& b) { return a.memory_size < b.memory_size; }: const resource_entry& b) { return a.memory_size < b.memory_size; } | `std::vector<resource_entry>` | 使用过滤器查询资源 |
| `std::transform(search_lower.begin(), search_lower.end(), search_lower.begin(), ::tolower)` | search_lower.begin(): search_lower.begin(), search_lower.end(): search_lower.end(), search_lower.begin(): search_lower.begin(), tolower: :: | `构造` | 未提供说明 |
| `std::transform(name_lower.begin(), name_lower.end(), name_lower.begin(), ::tolower)` | name_lower.begin(): name_lower.begin(), name_lower.end(): name_lower.end(), name_lower.begin(): name_lower.begin(), tolower: :: | `构造` | 未提供说明 |
| `std::sort(result.begin(), result.end(), [](const resource_entry& a, const resource_entry& b) { return a.memory_size > b.memory_size; })` | result.begin(): result.begin(), result.end(): result.end(), [](const resource_entry& a, const resource_entry& b) { return a.memory_size > b.memory_size; }: [](const resource_entry& a, const resource_entry& b) { return a.memory_size > b.memory_size; } | `构造` | 未提供说明 |
| `std::sort(result.begin(), result.end(), [](const resource_entry& a, const resource_entry& b) { return a.memory_size < b.memory_size; })` | result.begin(): result.begin(), result.end(): result.end(), [](const resource_entry& a, const resource_entry& b) { return a.memory_size < b.memory_size; }: [](const resource_entry& a, const resource_entry& b) { return a.memory_size < b.memory_size; } | `构造` | 未提供说明 |
| `size_t get_resource_count() const { std::lock_guard<std::mutex> lock(viewer_mutex); size_t count = 0; for (const auto& entry : resource_list) { if (entry.is_valid) count++; } return count; }` | count: ) const { std::lock_guard<std::mutex> lock(viewer_mutex); size_t = 0; for (const auto& entry : resource_list) { if (entry.is_valid | `size_t` | 获取资源总数 |
| `size_t get_resource_count_by_kind(resource_kind kind) const { std::lock_guard<std::mutex> lock(viewer_mutex); size_t count = 0; for (const auto& entry : resource_list) { if (entry.is_valid && entry.kind == kind) count++; } return count; }` | resource_kind kind) const { std::lock_guard<std::mutex> lock(viewer_mutex); size_t count = 0; for (const auto& entry : resource_list) { if (entry.is_valid && entry.kind =: resource_kind kind) const { std::lock_guard<std::mutex> lock(viewer_mutex); size_t count = 0; for (const auto& entry : resource_list) { if (entry.is_valid && entry.kind = = kind | `size_t` | 获取特定类型的资源数量 |
| `size_t get_total_memory() const { std::lock_guard<std::mutex> lock(viewer_mutex); size_t total = 0; for (const auto& entry : resource_list) { if (entry.is_valid) { total += entry.memory_size; } } return total; }` | total: ) const { std::lock_guard<std::mutex> lock(viewer_mutex); size_t = 0; for (const auto& entry : resource_list) { if (entry.is_valid | `size_t` | 获取总内存使用量 |
| `kind_statistics get_kind_statistics() const { std::lock_guard<std::mutex> lock(viewer_mutex); kind_statistics stats; for (const auto& entry : resource_list) { if (!entry.is_valid) continue; switch (entry.kind) { case resource_kind::buffer: stats.buffer_count++; stats.buffer_memory += entry.memory_size; break; case resource_kind::texture: stats.texture_count++; stats.texture_memory += entry.memory_size; break; case resource_kind::sampler: stats.sampler_count++; break; case resource_kind::shader: stats.shader_count++; break; case resource_kind::graphics_pipeline: case resource_kind::compute_pipeline: case resource_kind::pipeline_layout: stats.pipeline_count++; break; default: stats.other_count++; break; } } stats.total_memory = stats.buffer_memory + stats.texture_memory; return stats; }` | kind: ) const { std::lock_guard<std::mutex> lock(viewer_mutex); kind_statistics stats; for (const auto& entry : resource_list) { if (!entry.is_valid) continue; switch (entry. | `kind_statistics` | 未提供说明 |
| `std::string generate_report() const { std::lock_guard<std::mutex> lock(viewer_mutex); auto stats = get_kind_statistics(); size_t valid_count = get_resource_count(); std::ostringstream oss; oss << "========== 资源查看报告 ==========\n"; oss << "总资源数: " << valid_count << " (已销毁: " << (resource_list.size() - valid_count) << ")\n"; oss << "\n--- 按类型统计 ---\n"; oss << " 缓冲区: " << stats.buffer_count << " (内存: " << format_bytes(stats.buffer_memory) << ")\n"; oss << " 纹理: " << stats.texture_count << " (内存: " << format_bytes(stats.texture_memory) << ")\n"; oss << " 采样器: " << stats.sampler_count << "\n"; oss << " 着色器: " << stats.shader_count << "\n"; oss << " 管线: " << stats.pipeline_count << "\n"; oss << " 其他: " << stats.other_count << "\n"; oss << " 总内存: " << format_bytes(stats.total_memory) << "\n"; oss << "\n--- 资源详情 ---\n"; if (resource_list.empty()) { oss << " (无资源)\n"; } else { for (const auto& entry : resource_list) { if (!entry.is_valid) continue; oss << " [" << entry.kind_name << "] " << entry.name << " \| 内存: " << entry.get_memory_str() << " \| 创建: " << entry.get_create_time_str() << " \| " << entry.additional_info << "\n"; } } oss << "==================================\n"; return oss.str(); }` | ) const { std::lock_guard<std::mutex> lock(viewer_mutex); auto stats = get_kind_statistics(); size_t valid_count = get_resource_count(); std::ostringstream oss; oss << "========== 资源查看报告 ==========\n"; oss << "总资源数: " << valid_count << " (已销毁: " << (resource_list.size() - valid_count) << ")\n"; oss << "\n--- 按类型统计 ---\n"; oss << " 缓冲区: " << stats.buffer_count << " (内存: " << format_bytes(stats.buffer_memory) << ")\n"; oss << " 纹理: " << stats.texture_count << " (内存: " << format_bytes(stats.texture_memory) << ")\n"; oss << " 采样器: " << stats.sampler_count << "\n"; oss << " 着色器: " << stats.shader_count << "\n"; oss << " 管线: " << stats.pipeline_count << "\n"; oss << " 其他: " << stats.other_count << "\n"; oss << " 总内存: " << format_bytes(stats.total_memory) << "\n"; oss << "\n--- 资源详情 ---\n"; if (resource_list.empty()) { oss << " (无资源)\n"; } else { for (const auto& entry : resource_list) { if (!entry.is_valid) continue; oss << " [" << entry.kind_name << "] " << entry.name << " \| 内存: " << entry.get_memory_str() << " \| 创建: " << entry.get_create_time_str() << " \| " << entry.additional_info << "\n"; } } oss << "=================================: ) const { std::lock_guard<std::mutex> lock(viewer_mutex); auto stats = get_kind_statistics(); size_t valid_count = get_resource_count(); std::ostringstream oss; oss << "========== 资源查看报告 ==========\n"; oss << "总资源数: " << valid_count << " (已销毁: " << (resource_list.size() - valid_count) << ")\n"; oss << "\n--- 按类型统计 ---\n"; oss << " 缓冲区: " << stats.buffer_count << " (内存: " << format_bytes(stats.buffer_memory) << ")\n"; oss << " 纹理: " << stats.texture_count << " (内存: " << format_bytes(stats.texture_memory) << ")\n"; oss << " 采样器: " << stats.sampler_count << "\n"; oss << " 着色器: " << stats.shader_count << "\n"; oss << " 管线: " << stats.pipeline_count << "\n"; oss << " 其他: " << stats.other_count << "\n"; oss << " 总内存: " << format_bytes(stats.total_memory) << "\n"; oss << "\n--- 资源详情 ---\n"; if (resource_list.empty()) { oss << " (无资源)\n"; } else { for (const auto& entry : resource_list) { if (!entry.is_valid) continue; oss << " [" << entry.kind_name << "] " << entry.name << " \| 内存: " << entry.get_memory_str() << " \| 创建: " << entry.get_create_time_str() << " \| " << entry.additional_info << "\n"; } } oss << "================================= = \n"; return oss.str( | `std::string` | 生成资源报告文本 |
| `auto stats = get_kind_statistics()` | 无 | `auto stats =` | 未提供说明 |
| `size_t valid_count = get_resource_count()` | 无 | `size_t valid_count =` | 未提供说明 |
| `return oss.str()` | 无 | `return oss.` | 未提供说明 |
| `bool export_to_json(const std::string& file_path) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } auto stats = get_kind_statistics(); file << "{\n"; file << " \"export_time\": \"" << get_current_time_str() << "\",\n"; file << " \"summary\": {\n"; file << " \"total_resources\": " << get_resource_count() << ",\n"; file << " " << json_key_value("buffer_count", stats.buffer_count) << ",\n"; file << " " << json_key_value("texture_count", stats.texture_count) << ",\n"; file << " " << json_key_value("total_memory_bytes", stats.total_memory) << "\n"; file << " },\n"; file << " \"resources\": [\n"; bool first = true; for (const auto& entry : resource_list) { if (!entry.is_valid) continue; if (!first) file << ",\n"; file << entry.to_json(); first = false; } file << "\n ]\n"; file << "}\n"; file.close(); print(MES::_inf, "资源列表已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, first: "无法打开文件: " + file_path); return false; } auto stats = get_kind_statistics(); file << "{\n"; file << " \"export_time\": \"" << get_current_time_str() << "\",\n"; file << " \"summary\": {\n"; file << " \"total_resources\": " << get_resource_count() << ",\n"; file << " " << json_key_value("buffer_count", stats.buffer_count) << ",\n"; file << " " << json_key_value("texture_count", stats.texture_count) << ",\n"; file << " " << json_key_value("total_memory_bytes", stats.total_memory) << "\n"; file << " },\n"; file << " \"resources\": [\n"; bool first = true; for (const auto& entry : resource_list) { if (!entry.is_valid) continue; if (!first) file << ",\n"; file << entry.to_json(); = false; } file << "\n ]\n"; file << "}\n"; file.close(); print(MES::_inf, "资源列表已导出到: " + file_path | `bool` | 导出资源列表为JSON |
| `std::ofstream file(file_path)` | file_path: file_path | `std::ofstream` | 未提供说明 |
| `print(MES::_err, "无法打开文件: " + file_path)` | _err: MES::, file_path: "无法打开文件: " + | `构造` | 未提供说明 |
| `file << entry.to_json()` | 无 | `file << entry.` | 未提供说明 |
| `file.close()` | 无 | `file.` | 未提供说明 |
| `print(MES::_inf, "资源列表已导出到: " + file_path)` | _inf: MES::, file_path: "资源列表已导出到: " + | `构造` | 未提供说明 |
| `bool export_to_csv(const std::string& file_path) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << "kind,name,ptr,memory_size,additional_info,create_time,is_valid\n"; for (const auto& entry : resource_list) { if (!entry.is_valid) continue; file << entry.kind_name << "," << "\"" << entry.name << "\"," << entry.ptr << "," << entry.memory_size << "," << "\"" << entry.additional_info << "\"," << entry.get_create_time_str() << "," << (entry.is_valid ? "true" : "false") << "\n"; } file.close(); print(MES::_inf, "资源列表已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, file_path: "无法打开文件: " + file_path); return false; } file << "kind,name,ptr,memory_size,additional_info,create_time,is_valid\n"; for (const auto& entry : resource_list) { if (!entry.is_valid) continue; file << entry.kind_name << "," << "\"" << entry.name << "\"," << entry.ptr << "," << entry.memory_size << "," << "\"" << entry.additional_info << "\"," << entry.get_create_time_str() << "," << (entry.is_valid ? "true" : "false") << "\n"; } file.close(); print(MES::_inf, "资源列表已导出到: " + | `bool` | 导出资源列表为CSV |
| `bool export_to_text(const std::string& file_path) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << generate_report(); file.close(); print(MES::_inf, "资源报告已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(viewer_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, file_path: "无法打开文件: " + file_path); return false; } file << generate_report(); file.close(); print(MES::_inf, "资源报告已导出到: " + | `bool` | 导出资源列表为文本格式 |
| `file << generate_report()` | 无 | `file <<` | 未提供说明 |
| `print(MES::_inf, "资源报告已导出到: " + file_path)` | _inf: MES::, file_path: "资源报告已导出到: " + | `构造` | 未提供说明 |
| `void clear() { std::lock_guard<std::mutex> lock(viewer_mutex); resource_map.clear(); resource_list.clear(); RHI_DEBUG_INFO("资源查看器已清空"); }` | ) { std::lock_guard<std::mutex> lock(viewer_mutex); resource_map.clear(); resource_list.clear(); RHI_DEBUG_INFO("资源查看器已清空": ) { std::lock_guard<std::mutex> lock(viewer_mutex); resource_map.clear(); resource_list.clear(); RHI_DEBUG_INFO("资源查看器已清空" | `void` | 清空查看器 |
| `resource_map.clear()` | 无 | `resource_map.` | 未提供说明 |
| `RHI_DEBUG_INFO("资源查看器已清空")` | "资源查看器已清空": "资源查看器已清空" | `构造` | 未提供说明 |
| `void refresh_from_tracker() { std::lock_guard<std::mutex> lock(viewer_mutex); auto tracker_stats = resource_tracker::get_instance().get_statistics(); RHI_DEBUG_VERBOSE("资源查看器已从追踪器同步，当前资源数: " + std::to_string(tracker_stats.total_count)); }` | tracker_stats: ) { std::lock_guard<std::mutex> lock(viewer_mutex); auto = resource_tracker::get_instance().get_statistics(); RHI_DEBUG_VERBOSE("资源查看器已从追踪器同步，当前资源数: " + std::to_string(tracker_stats.total_count) | `void` | 刷新统计信息（从 resource_tracker 同步数据） |
| `auto tracker_stats = resource_tracker::get_instance().get_statistics()` | ).get_statistics(: ).get_statistics( | `auto tracker_stats =` | 未提供说明 |
| `RHI_DEBUG_VERBOSE("资源查看器已从追踪器同步，当前资源数: " + std::to_string(tracker_stats.total_count))` | "资源查看器已从追踪器同步，当前资源数: " + std::to_string(tracker_stats.total_count): "资源查看器已从追踪器同步，当前资源数: " + std::to_string(tracker_stats.total_count) | `构造` | 未提供说明 |
| `void print_report() const { print(MES::_inf, generate_report()); }` | _inf: ) const { print(MES::, generate_report(): generate_report() | `void` | 打印资源报告到控制台 |
| `print(MES::_inf, generate_report())` | _inf: MES::, generate_report(): generate_report() | `构造` | 未提供说明 |
| `private: resource_viewer() = default` | 无 | `private:` | 未提供说明 |
| `~resource_viewer() = default` | 无 | `析构` | 未提供说明 |
| `static std::string kind_to_string(resource_kind kind) { switch (kind) { case resource_kind::buffer: return "buffer"; case resource_kind::texture: return "texture"; case resource_kind::sampler: return "sampler"; case resource_kind::shader: return "shader"; case resource_kind::pipeline_layout: return "pipeline_layout"; case resource_kind::graphics_pipeline: return "graphics_pipeline"; case resource_kind::compute_pipeline: return "compute_pipeline"; case resource_kind::command_pool: return "command_pool"; case resource_kind::command_buffer: return "command_buffer"; case resource_kind::fence: return "fence"; case resource_kind::semaphore: return "semaphore"; case resource_kind::swapchain: return "swapchain"; case resource_kind::render_pass: return "render_pass"; case resource_kind::framebuffer: return "framebuffer"; default: return "unknown"; } }` | kind: resource_kind kind) { switch ( | `std::string` | 资源类型转字符串 |
| `static std::string ptr_to_str(void* ptr) { std::ostringstream oss; oss << ptr; return oss.str(); }` | void* ptr) { std::ostringstream oss; oss << ptr; return oss.str(: void* ptr) { std::ostringstream oss; oss << ptr; return oss.str( | `std::string` | 指针转字符串 |
| `static std::string format_bytes(size_t bytes) { if (bytes == 0) return "0 B"; if (bytes < 1024) return std::to_string(bytes) + " B"; if (bytes < 1024 * 1024) { return std::to_string(bytes / 1024) + " KB"; } if (bytes < 1024 * 1024 * 1024) { return std::to_string(bytes / (1024 * 1024)) + " MB"; } return std::to_string(bytes / (1024 * 1024 * 1024)) + " GB"; }` | size_t bytes) { if (bytes =: size_t bytes) { if (bytes = = 0) return "0 B"; if (bytes < 1024) return std::to_string(bytes) + " B"; if (bytes < 1024 * 1024) { return std::to_string(bytes / 1024) + " KB"; } if (bytes < 1024 * 1024 * 1024) { return std::to_string(bytes / (1024 * 1024)) + " MB"; } return std::to_string(bytes / (1024 * 1024 * 1024) | `std::string` | 格式化字节数为可读字符串 |
| `static std::string get_current_time_str() { auto now = std::chrono::system_clock::now(); auto time_t = std::chrono::system_clock::to_time_t(now); std::tm tm{}; localtime_s(&tm, &time_t); char buf[64]; strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm); return std::string(buf); }` | time_t: ) { auto now = std::chrono::system_clock::now(); auto = std::chrono::system_clock::to_time_t(now); std::tm tm{}; localtime_s(&tm, buf: &time_t); char buf[64]; strftime(, sizeof(buf): sizeof(buf), "%Y-%m-%d %H:%M:%S": "%Y-%m-%d %H:%M:%S", buf: &tm); return std::string( | `std::string` | 获取当前时间字符串 |
| `auto time_t = std::chrono::system_clock::to_time_t(now)` | now: now | `auto time_t =` | 未提供说明 |
| `localtime_s(&tm, &time_t)` | tm: &, time_t: & | `构造` | 未提供说明 |
| `strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm)` | buf: buf, sizeof(buf): sizeof(buf), "%Y-%m-%d %H:%M:%S": "%Y-%m-%d %H:%M:%S", tm: & | `构造` | 未提供说明 |
| `return std::string(buf)` | buf: buf | `return` | 未提供说明 |
| `static std::string json_key_value(const std::string& key, size_t value) { return "\"" + key + "\": " + std::to_string(value); }` | key: const std::string&, value: size_t value) { return "\"" + key + "\": " + std::to_string( | `std::string` | JSON键值对（数值） |
| `return "\"" + key + "\": " + std::to_string(value)` | value: value | `return "\"" + key + "\": " +` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void viewer_unregister_resource(void* ptr)` | ptr: void* | `void` | RHI资源查看器 |
| `void viewer_update_resource(void* ptr, const std::string& name, size_t memory_size, const std::string& additional_info)` | ptr: void*, name: const std::string&, memory_size: size_t, additional_info: const std::string& | `void` | RHI资源查看器 |
| `std::vector<resource_entry> viewer_get_all_resources()` | 无 | `std::vector<resource_entry>` | RHI资源查看器 |
| `std::vector<resource_entry> viewer_get_resources_by_kind(resource_kind kind)` | kind: resource_kind | `std::vector<resource_entry>` | RHI资源查看器 |
| `size_t viewer_get_resource_count()` | 无 | `size_t` | RHI资源查看器 |
| `size_t viewer_get_total_memory()` | 无 | `size_t` | RHI资源查看器 |
| `void viewer_print_report()` | 无 | `void` | RHI资源查看器 |
| `bool viewer_export_json(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI资源查看器 |
| `bool viewer_export_csv(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI资源查看器 |
| `bool viewer_export_text(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI资源查看器 |
| `void viewer_clear()` | 无 | `void` | RHI资源查看器 |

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


# asset_manager

> 模块文件：`include/rhi/asset/asset_manager.h`（声明） / 无独立 `.cpp`
> 职责：定义 asset_handle_base、asset_handle、asset_file_info、scan_result、asset_manager_config 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/asset/asset_manager.h` 的职责是：定义 asset_handle_base、asset_handle、asset_file_info、scan_result、asset_manager_config 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `asset_handle_base` | 资源句柄基类 | 具体后端或调用方按接口使用 |
| `asset_handle` | 模板资源句柄 | 具体后端或调用方按接口使用 |
| `asset_file_info` | 资源文件信息 | 具体后端或调用方按接口使用 |
| `scan_result` | 资源目录扫描结果 | 具体后端或调用方按接口使用 |
| `asset_manager_config` | 资源管理器配置 | 具体后端或调用方按接口使用 |
| `asset_manager` | 提供统一的资源加载、缓存、异步加载、引用计数等功能 | 具体后端或调用方按接口使用 |

设计要点：

- `asset_handle_base`：资源句柄基类
- `asset_handle`：模板资源句柄
- `asset_file_info`：资源文件信息
- `scan_result`：资源目录扫描结果

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/asset/asset_manager.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `mesh_data.h` | 由源码声明引入 |
| `#include` | `material_data.h` | 由源码声明引入 |
| `#include` | `gltf_loader.h` | 由源码声明引入 |
| `#include` | `../../file/path.hpp` | 由源码声明引入 |
| `#include` | `../../file/file.hpp` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `future` | 由源码声明引入 |
| `#include` | `queue` | 由源码声明引入 |
| `#include` | `thread` | 由源码声明引入 |
| `#include` | `condition_variable` | 由源码声明引入 |
| `#include` | `filesystem` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `asset_state`

资源状态

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `unloaded` | `0` | 未加载 |
| `loading` | `1` | 加载中 |
| `loaded` | `2` | 已加载 |
| `failed` | `3` | 加载失败 |
| `unloading` | `4` | 卸载中 |

### `asset_type`

资源类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `mesh` | `0` | 网格 |
| `material` | `1` | 材质 |
| `texture` | `2` | 纹理 |
| `model` | `3` | 模型（包含网格和材质） |
| `shader` | `4` | 着色器 |

### `class asset_handle_base`

资源句柄基类

无公开字段。

### `class asset_handle`

模板资源句柄

无公开字段。

### `struct asset_file_info`

资源文件信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `path` | `std::string` | `见定义` | 文件完整路径 |
| `name` | `std::string` | `见定义` | 文件名 |
| `extension` | `std::string` | `见定义` | 扩展名 |
| `type` | `asset_type` | `见定义` | 资源类型 |
| `size` | `uintmax_t` | `见定义` | 文件大小（字节） |
| `is_loaded` | `bool` | `见定义` | 是否已加载 |

### `struct scan_result`

资源目录扫描结果

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `res_directory` | `std::string` | `见定义` | 资源目录路径 |
| `models` | `std::vector<asset_file_info>` | `见定义` | 模型文件列表 |
| `textures` | `std::vector<asset_file_info>` | `见定义` | 纹理文件列表 |
| `shaders` | `std::vector<asset_file_info>` | `见定义` | 着色器文件列表 |
| `total_files` | `size_t` | `见定义` | 总文件数 |
| `total_size` | `size_t` | `见定义` | 总大小 |

### `struct asset_manager_config`

资源管理器配置

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `max_memory_usage` | `size_t` | `见定义` | 最大内存使用量（字节） |
| `max_concurrent_loads` | `size_t` | `见定义` | 最大并发加载数 |
| `enable_hot_reload` | `bool` | `见定义` | 是否启用热重载 |
| `enable_async_loading` | `bool` | `见定义` | 是否启用异步加载 |

### `class asset_manager`

提供统一的资源加载、缓存、异步加载、引用计数等功能

无公开字段。

## 4. API 参考

### `asset_handle_base`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual asset_type get_type() const = 0` | 无 | `asset_type` | 未提供说明 |
| `virtual asset_state get_state() const = 0` | 无 | `asset_state` | 未提供说明 |
| `virtual const std::string& get_path() const = 0` | 无 | `const std::string&` | 未提供说明 |
| `virtual size_t get_memory_usage() const = 0` | 无 | `size_t` | 未提供说明 |
| `public: virtual ~asset_handle_base() = default` | 无 | `public: virtual ~` | 未提供说明 |

### `asset_handle`

继承关系：`public asset_handle_base`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `asset_handle(const std::string& path, asset_type type) : m_path(path) , m_type(type) , m_state(asset_state::unloaded) , m_ref_count(0)` | path: const std::string&, asset_type type) : m_path(path) , m_type(type) , m_state(asset_state::unloaded) , m_ref_count(0: asset_type type) : m_path(path) , m_type(type) , m_state(asset_state::unloaded) , m_ref_count(0 | `构造` | 未提供说明 |
| `~asset_handle() override = default; asset_type get_type() const override` | 无 | `析构` | 未提供说明 |
| `asset_type get_type() const override { return m_type; }` | 无 | `asset_type` | 未提供说明 |
| `asset_state get_state() const override { return m_state; }` | 无 | `asset_state` | 未提供说明 |
| `const std::string& get_path() const override { return m_path; }` | 无 | `const std::string&` | 未提供说明 |
| `size_t get_memory_usage() const override { return m_data ? sizeof(T) : 0; }` | T: ) const override { return m_data ? sizeof( | `size_t` | 未提供说明 |
| `std::shared_ptr<T> get_data() const { std::lock_guard<std::mutex> lock(m_mutex); return m_data; }` | m_mutex: ) const { std::lock_guard<std::mutex> lock( | `std::shared_ptr<T>` | 获取资源数据 |
| `std::lock_guard<std::mutex> lock(m_mutex)` | m_mutex: m_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `void set_data(std::shared_ptr<T> data) { std::lock_guard<std::mutex> lock(m_mutex); m_data = data; m_state = data ? asset_state::loaded : asset_state::failed; }` | m_mutex: std::shared_ptr<T> data) { std::lock_guard<std::mutex> lock( | `void` | 设置资源数据 |
| `void set_state(asset_state state) { std::lock_guard<std::mutex> lock(m_mutex); m_state = state; }` | m_mutex: asset_state state) { std::lock_guard<std::mutex> lock( | `void` | 设置状态 |
| `void add_ref() { ++m_ref_count; }` | 无 | `void` | 引用计数 |
| `void release() { --m_ref_count; }` | 无 | `void` | 未提供说明 |
| `size_t get_ref_count() const { return m_ref_count; }` | 无 | `size_t` | 未提供说明 |

### `asset_file_info`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `asset_file_info() : type(asset_type::mesh) , size(0) , is_loaded(false)` | false: ) : type(asset_type::mesh) , size(0) , is_loaded( | `构造` | 未提供说明 |

### `scan_result`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `scan_result() : total_files(0), total_size(0)` | ) : total_files(0), total_size(0: ) : total_files(0), total_size(0 | `构造` | 未提供说明 |

### `asset_manager_config`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `asset_manager_config() : max_memory_usage(512 * 1024 * 1024) , max_concurrent_loads(4) , enable_hot_reload(false) , enable_async_loading(true)` | true: ) : max_memory_usage(512 * 1024 * 1024) , max_concurrent_loads(4) , enable_hot_reload(false) , enable_async_loading( | `构造` | 未提供说明 |

### `asset_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit asset_manager(const asset_manager_config& config = asset_manager_config()) : m_config(config) , m_total_memory_usage(0) , m_running(true)` | config: const asset_manager_config& = asset_manager_config()) : m_config(config) , m_total_memory_usage(0) , m_running(true | `构造` | 构造函数 |
| `~asset_manager()` | 无 | `析构` | 构造函数 |
| `std::future<std::vector<std::shared_ptr<mesh_data>>> load_gltf_model_async( const std::string& file_path, const gltf_loader::load_config& config = gltf_loader::load_config(), load_progress_callback callback = nullptr )` | file_path: const std::string&, config: const gltf_loader::load_config& = gltf_loader::load_config(), callback: load_progress_callback = nullptr | `std::future<std::vector<std::shared_ptr<mesh_data>>>` | 异步加载模型 |
| `} std::shared_ptr<mesh_data> get_cached_mesh(const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex)` | m_cache_mutex: const std::string& key) { std::lock_guard<std::mutex> lock( | `} std::shared_ptr<mesh_data>` | 检查缓存 |
| `auto it = m_mesh_cache.find(key)` | key: key | `auto it = m_mesh_cache.` | 未提供说明 |
| `if (it != m_mesh_cache.end())` | it !: it ! = m_mesh_cache.end() | `构造` | 未提供说明 |
| `return nullptr; } void cache_material(const std::string& key, std::shared_ptr<material_data> material)` | key: const std::string&, material: std::shared_ptr<material_data> | `return nullptr; } void` | 缓存材质 |
| `std::shared_ptr<material_data> get_cached_material(const std::string& key)` | key: const std::string& | `std::shared_ptr<material_data>` | 获取缓存的材质 |
| `void unload_unused()` | 无 | `void` | 卸载所有未使用的资源 |
| `m_queue_cv.wait(lock, [this]()` | lock: lock, [this](: [this]( | `m_queue_cv.` | 未提供说明 |
| `if (!m_running) break` | m_running: ! | `构造` | 未提供说明 |
| `if (!m_load_queue.empty())` | !m_load_queue.empty(): !m_load_queue.empty() | `构造` | 未提供说明 |
| `} if (task)` | task: task | `}` | 未提供说明 |
| `} }); } } void shutdown()` | 无 | `} }); } } void` | 未提供说明 |
| `start_loader_threads()` | 无 | `构造` | 未提供说明 |
| `std::vector<std::shared_ptr<mesh_data>> load_gltf_model( const std::string& file_path, const gltf_loader::load_config& config = gltf_loader::load_config() ) { gltf_loader loader; auto result = loader.load(file_path, config); if (!result.success) { return {}; } std::vector<std::shared_ptr<mesh_data>> meshes; for (auto& mesh : result.meshes) { auto mesh_ptr = std::make_shared<mesh_data>(std::move(mesh)); meshes.push_back(mesh_ptr); std::string cache_key = file_path + ":" + mesh_ptr->name; cache_mesh(cache_key, mesh_ptr); } return meshes; }` | file_path: const std::string&, result: const gltf_loader::load_config& config = gltf_loader::load_config() ) { gltf_loader loader; auto = loader.load(file_path, cache_key: config); if (!result.success) { return {}; } std::vector<std::shared_ptr<mesh_data>> meshes; for (auto& mesh : result.meshes) { auto mesh_ptr = std::make_shared<mesh_data>(std::move(mesh)); meshes.push_back(mesh_ptr); std::string = file_path + ":" + mesh_ptr->name; cache_mesh(cache_key, mesh_ptr | `std::vector<std::shared_ptr<mesh_data>>` | 加载glTF模型 |
| `auto result = loader.load(file_path, config)` | file_path: file_path, config: config | `auto result = loader.` | 未提供说明 |
| `meshes.push_back(mesh_ptr)` | mesh_ptr: mesh_ptr | `meshes.` | 未提供说明 |
| `cache_mesh(cache_key, mesh_ptr)` | cache_key: cache_key, mesh_ptr: mesh_ptr | `构造` | 未提供说明 |
| `std::shared_ptr<mesh_data> load_mesh(const std::string& file_path) { auto cached = get_cached_mesh(file_path); if (cached) { return cached; } auto meshes = load_gltf_model(file_path); if (!meshes.empty()) { return meshes[0]; } return nullptr; }` | meshes: const std::string& file_path) { auto cached = get_cached_mesh(file_path); if (cached) { return cached; } auto = load_gltf_model(file_path); if (!meshes.empty() | `std::shared_ptr<mesh_data>` | 加载单个网格 |
| `auto cached = get_cached_mesh(file_path)` | file_path: file_path | `auto cached =` | 检查缓存 |
| `auto meshes = load_gltf_model(file_path)` | file_path: file_path | `auto meshes =` | 加载 |
| `std::future<std::vector<std::shared_ptr<mesh_data>>> load_gltf_model_async( const std::string& file_path, const gltf_loader::load_config& config = gltf_loader::load_config(), load_progress_callback callback = nullptr ) { return std::async(std::launch::async, [this, file_path, config, callback]() { if (callback) { callback(0.0f, "开始加载: " + file_path); } auto meshes = load_gltf_model(file_path, config); if (callback) { callback(1.0f, "加载完成: " + file_path); } return meshes; }); }` | file_path: const std::string&, config: const gltf_loader::load_config& = gltf_loader::load_config(), callback: load_progress_callback = nullptr ) { return std::async(std::launch::async, meshes: [this, file_path, config, callback]() { if (callback) { callback(0.0f, "开始加载: " + file_path); } auto = load_gltf_model(file_path, config); if (callback) { callback(1.0f, "加载完成: " + file_path); } return meshes; } | `std::future<std::vector<std::shared_ptr<mesh_data>>>` | 异步加载模型 |
| `return std::async(std::launch::async, [this, file_path, config, callback]() { if (callback) { callback(0.0f, "开始加载: " + file_path); } auto meshes = load_gltf_model(file_path, config); if (callback) { callback(1.0f, "加载完成: " + file_path); } return meshes; })` | async: std::launch::, meshes: [this, file_path, config, callback]() { if (callback) { callback(0.0f, "开始加载: " + file_path); } auto = load_gltf_model(file_path, config); if (callback) { callback(1.0f, "加载完成: " + file_path); } return meshes; } | `return` | 未提供说明 |
| `callback(0.0f, "开始加载: " + file_path)` | f: 0.0, file_path: "开始加载: " + | `构造` | 未提供说明 |
| `auto meshes = load_gltf_model(file_path, config)` | file_path: file_path, config: config | `auto meshes =` | 未提供说明 |
| `callback(1.0f, "加载完成: " + file_path)` | f: 1.0, file_path: "加载完成: " + | `构造` | 未提供说明 |
| `void cache_mesh(const std::string& key, std::shared_ptr<mesh_data> mesh) { std::lock_guard<std::mutex> lock(m_cache_mutex); m_mesh_cache[key] = mesh; m_total_memory_usage += mesh->get_vertex_data_size() + mesh->get_index_data_size(); }` | key: const std::string&, std::shared_ptr<mesh_data> mesh) { std::lock_guard<std::mutex> lock(m_cache_mutex); m_mesh_cache[key] = mesh; m_total_memory_usage +: std::shared_ptr<mesh_data> mesh) { std::lock_guard<std::mutex> lock(m_cache_mutex); m_mesh_cache[key] = mesh; m_total_memory_usage + = mesh->get_vertex_data_size() + mesh->get_index_data_size( | `void` | 缓存网格 |
| `std::lock_guard<std::mutex> lock(m_cache_mutex)` | m_cache_mutex: m_cache_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `m_total_memory_usage += mesh->get_vertex_data_size() + mesh->get_index_data_size()` | ) + mesh->get_index_data_size(: ) + mesh->get_index_data_size( | `m_total_memory_usage += mesh->` | 未提供说明 |
| `std::shared_ptr<mesh_data> get_cached_mesh(const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_mesh_cache.find(key); if (it != m_mesh_cache.end()) { return it->second; } return nullptr; }` | const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_mesh_cache.find(key); if (it !: const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_mesh_cache.find(key); if (it ! = m_mesh_cache.end() | `std::shared_ptr<mesh_data>` | 获取缓存的网格 |
| `void cache_material(const std::string& key, std::shared_ptr<material_data> material) { std::lock_guard<std::mutex> lock(m_cache_mutex); m_material_cache[key] = material; }` | key: const std::string&, m_cache_mutex: std::shared_ptr<material_data> material) { std::lock_guard<std::mutex> lock( | `void` | 缓存材质 |
| `std::shared_ptr<material_data> get_cached_material(const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_material_cache.find(key); if (it != m_material_cache.end()) { return it->second; } return nullptr; }` | const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_material_cache.find(key); if (it !: const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_material_cache.find(key); if (it ! = m_material_cache.end() | `std::shared_ptr<material_data>` | 获取缓存的材质 |
| `void unload_mesh(const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_mesh_cache.find(key); if (it != m_mesh_cache.end()) { m_total_memory_usage -= it->second->get_vertex_data_size() + it->second->get_index_data_size(); m_mesh_cache.erase(it); } }` | const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_mesh_cache.find(key); if (it != m_mesh_cache.end()) { m_total_memory_usage -: const std::string& key) { std::lock_guard<std::mutex> lock(m_cache_mutex); auto it = m_mesh_cache.find(key); if (it != m_mesh_cache.end()) { m_total_memory_usage - = it->second->get_vertex_data_size() + it->second->get_index_data_size(); m_mesh_cache.erase(it | `void` | 卸载指定资源 |
| `m_total_memory_usage -= it->second->get_vertex_data_size() + it->second->get_index_data_size()` | ) + it->second->get_index_data_size(: ) + it->second->get_index_data_size( | `m_total_memory_usage -= it->second->` | 未提供说明 |
| `m_mesh_cache.erase(it)` | it: it | `m_mesh_cache.` | 未提供说明 |
| `void unload_unused() { std::lock_guard<std::mutex> lock(m_cache_mutex); for (auto it = m_mesh_cache.begin(); it != m_mesh_cache.end(); ) { if (it->second.use_count() == 1) { m_total_memory_usage -= it->second->get_vertex_data_size() + it->second->get_index_data_size(); it = m_mesh_cache.erase(it); } else { ++it; } } for (auto it = m_material_cache.begin(); it != m_material_cache.end(); ) { if (it->second.use_count() == 1) { it = m_material_cache.erase(it); } else { ++it; } } }` | it: ) { std::lock_guard<std::mutex> lock(m_cache_mutex); for (auto it = m_mesh_cache.begin(); it != m_mesh_cache.end(); ) { if (it->second.use_count() == 1) { m_total_memory_usage -= it->second->get_vertex_data_size() + it->second->get_index_data_size(); it = m_mesh_cache.erase(it); } else { ++it; } } for (auto it = m_material_cache.begin(); it != m_material_cache.end(); ) { if (it->second.use_count() == 1) { = m_material_cache.erase(it | `void` | 卸载所有未使用的资源 |
| `for (auto it = m_mesh_cache.begin()` | it: auto = m_mesh_cache.begin( | `构造` | 卸载未使用的网格 |
| `it != m_mesh_cache.end()` | 无 | `it != m_mesh_cache.` | 卸载未使用的网格 |
| `void clear_cache() { std::lock_guard<std::mutex> lock(m_cache_mutex); m_mesh_cache.clear(); m_material_cache.clear(); m_total_memory_usage = 0; }` | ) { std::lock_guard<std::mutex> lock(m_cache_mutex); m_mesh_cache.clear(); m_material_cache.clear(: ) { std::lock_guard<std::mutex> lock(m_cache_mutex); m_mesh_cache.clear(); m_material_cache.clear( | `void` | 清空所有缓存 |
| `m_mesh_cache.clear()` | 无 | `m_mesh_cache.` | 未提供说明 |
| `size_t get_memory_usage() const { return m_total_memory_usage; }` | 无 | `size_t` | 获取内存使用量 |
| `size_t get_cached_count() const { return m_mesh_cache.size() + m_material_cache.size(); }` | ) const { return m_mesh_cache.size() + m_material_cache.size(: ) const { return m_mesh_cache.size() + m_material_cache.size( | `size_t` | 获取缓存资源数量 |
| `return m_mesh_cache.size() + m_material_cache.size()` | ) + m_material_cache.size(: ) + m_material_cache.size( | `return m_mesh_cache.` | 未提供说明 |
| `bool has_mesh(const std::string& key) const { std::lock_guard<std::mutex> lock(m_cache_mutex); return m_mesh_cache.find(key) != m_mesh_cache.end(); }` | const std::string& key) const { std::lock_guard<std::mutex> lock(m_cache_mutex); return m_mesh_cache.find(key) !: const std::string& key) const { std::lock_guard<std::mutex> lock(m_cache_mutex); return m_mesh_cache.find(key) ! = m_mesh_cache.end( | `bool` | 检查资源是否存在 |
| `return m_mesh_cache.find(key) != m_mesh_cache.end()` | key) !: key) ! = m_mesh_cache.end( | `return m_mesh_cache.` | 未提供说明 |
| `bool has_material(const std::string& key) const { std::lock_guard<std::mutex> lock(m_cache_mutex); return m_material_cache.find(key) != m_material_cache.end(); }` | const std::string& key) const { std::lock_guard<std::mutex> lock(m_cache_mutex); return m_material_cache.find(key) !: const std::string& key) const { std::lock_guard<std::mutex> lock(m_cache_mutex); return m_material_cache.find(key) ! = m_material_cache.end( | `bool` | 未提供说明 |
| `void preload_models( const std::vector<std::string>& file_paths, load_progress_callback callback = nullptr ) { float total = static_cast<float>(file_paths.size()); float current = 0.0f; for (const auto& path : file_paths) { load_gltf_model(path); current += 1.0f; if (callback) { callback(current / total, "预加载: " + path); } } }` | file_paths: const std::vector<std::string>&, load_progress_callback callback = nullptr ) { float total = static_cast<float>(file_paths.size()); float current = 0.0f; for (const auto& path : file_paths) { load_gltf_model(path); current +: load_progress_callback callback = nullptr ) { float total = static_cast<float>(file_paths.size()); float current = 0.0f; for (const auto& path : file_paths) { load_gltf_model(path); current + = 1.0f; if (callback) { callback(current / total, path: "预加载: " + | `void` | 预加载资源列表 |
| `load_gltf_model(path)` | path: path | `构造` | 未提供说明 |
| `callback(current / total, "预加载: " + path)` | total: current /, path: "预加载: " + | `构造` | 未提供说明 |
| `bool reload_mesh(const std::string& key) { size_t colon_pos = key.find(':'); if (colon_pos == std::string::npos) { return false; } std::string file_path = key.substr(0, colon_pos); unload_mesh(key); auto meshes = load_gltf_model(file_path); return !meshes.empty(); }` | file_path: const std::string& key) { size_t colon_pos = key.find(':'); if (colon_pos == std::string::npos) { return false; } std::string = key.substr(0, meshes: colon_pos); unload_mesh(key); auto = load_gltf_model(file_path); return !meshes.empty( | `bool` | 重新加载资源 |
| `size_t colon_pos = key.find(':')` | ':': ':' | `size_t colon_pos = key.` | 从key中提取文件路径 |
| `std::string file_path = key.substr(0, colon_pos)` | 0: 0, colon_pos: colon_pos | `std::string file_path = key.` | 未提供说明 |
| `unload_mesh(key)` | key: key | `构造` | 先卸载 |
| `return !meshes.empty()` | 无 | `return !meshes.` | 未提供说明 |
| `static std::string get_res_directory() { namespace sf = std::filesystem; sf::path exe_path = file::get_executable_path(); sf::path exe_dir = exe_path.parent_path(); sf::path res_path = exe_dir / "res"; if (sf::exists(res_path) && sf::is_directory(res_path)) { return res_path.string(); } sf::path cwd_res = sf::current_path() / "res"; if (sf::exists(cwd_res) && sf::is_directory(cwd_res)) { return cwd_res.string(); } return ""; }` | cwd_res: ) { namespace sf = std::filesystem; sf::path exe_path = file::get_executable_path(); sf::path exe_dir = exe_path.parent_path(); sf::path res_path = exe_dir / "res"; if (sf::exists(res_path) && sf::is_directory(res_path)) { return res_path.string(); } sf::path = sf::current_path() / "res"; if (sf::exists(cwd_res) && sf::is_directory(cwd_res)) { return cwd_res.string( | `std::string` | 获取程序所在目录下的 res 目录路径 |
| `sf::path exe_path = file::get_executable_path()` | 无 | `sf::path exe_path =` | 获取可执行文件路径 |
| `sf::path exe_dir = exe_path.parent_path()` | 无 | `sf::path exe_dir = exe_path.` | 未提供说明 |
| `return res_path.string()` | 无 | `return res_path.` | 未提供说明 |
| `scan_result scan_res_directory(bool recursive = true) { scan_result result; std::string res_dir = get_res_directory(); if (res_dir.empty()) { print(MES::_inf, "[asset_manager] 未找到 res 目录"); return result; } result.res_directory = res_dir; namespace sf = std::filesystem; static const std::vector<std::string> model_extensions = { ".gltf", ".glb", ".obj", ".fbx", ".dae" }; static const std::vector<std::string> texture_extensions = { ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".hdr" }; static const std::vector<std::string> shader_extensions = { ".vert", ".frag", ".glsl", ".hlsl", ".shader" }; auto check_extension = [](const std::string& ext, const std::vector<std::string>& list) -> bool { std::string lower_ext = ext; for (char& c : lower_ext) c = static_cast<char>(std::tolower(c)); for (const auto& e : list) { if (lower_ext == e) return true; } return false; }; try { if (recursive) { for (const auto& entry : sf::recursive_directory_iterator(res_dir)) { if (!entry.is_regular_file()) continue; asset_file_info info; info.path = entry.path().string(); info.name = entry.path().filename().string(); info.extension = entry.path().extension().string(); info.size = entry.file_size(); info.is_loaded = has_mesh(info.path); if (check_extension(info.extension, model_extensions)) { info.type = asset_type::model; result.models.push_back(info); result.total_size += info.size; } else if (check_extension(info.extension, texture_extensions)) { info.type = asset_type::texture; result.textures.push_back(info); result.total_size += info.size; } else if (check_extension(info.extension, shader_extensions)) { info.type = asset_type::shader; result.shaders.push_back(info); result.total_size += info.size; } } } else { for (const auto& entry : sf::directory_iterator(res_dir)) { if (!entry.is_regular_file()) continue; asset_file_info info; info.path = entry.path().string(); info.name = entry.path().filename().string(); info.extension = entry.path().extension().string(); info.size = entry.file_size(); info.is_loaded = has_mesh(info.path); if (check_extension(info.extension, model_extensions)) { info.type = asset_type::model; result.models.push_back(info); result.total_size += info.size; } else if (check_extension(info.extension, texture_extensions)) { info.type = asset_type::texture; result.textures.push_back(info); result.total_size += info.size; } else if (check_extension(info.extension, shader_extensions)) { info.type = asset_type::shader; result.shaders.push_back(info); result.total_size += info.size; } } } result.total_files = result.models.size() + result.textures.size() + result.shaders.size(); print(MES::_inf, "[asset_manager] 扫描完成: " + std::to_string(result.total_files) + " 个资源文件"); } catch (const std::exception& e) { print(MES::_err, "[asset_manager] 扫描失败: " + std::string(e.what())); } return result; }` | res_dir: bool recursive = true) { scan_result result; std::string = get_res_directory(); if (res_dir.empty()) { print(MES::_inf, check_extension: "[asset_manager] 未找到 res 目录"); return result; } result.res_directory = res_dir; namespace sf = std::filesystem; static const std::vector<std::string> model_extensions = { ".gltf", ".glb", ".obj", ".fbx", ".dae" }; static const std::vector<std::string> texture_extensions = { ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".hdr" }; static const std::vector<std::string> shader_extensions = { ".vert", ".frag", ".glsl", ".hlsl", ".shader" }; auto = [](const std::string& ext, is_loaded: const std::vector<std::string>& list) -> bool { std::string lower_ext = ext; for (char& c : lower_ext) c = static_cast<char>(std::tolower(c)); for (const auto& e : list) { if (lower_ext == e) return true; } return false; }; try { if (recursive) { for (const auto& entry : sf::recursive_directory_iterator(res_dir)) { if (!entry.is_regular_file()) continue; asset_file_info info; info.path = entry.path().string(); info.name = entry.path().filename().string(); info.extension = entry.path().extension().string(); info.size = entry.file_size(); info. = has_mesh(info.path); if (check_extension(info.extension, model_extensions)) { info.type = asset_type::model; result.models.push_back(info); result.total_size +: model_extensions)) { info.type = asset_type::model; result.models.push_back(info); result.total_size + = info.size; } else if (check_extension(info.extension, texture_extensions)) { info.type = asset_type::texture; result.textures.push_back(info); result.total_size +: texture_extensions)) { info.type = asset_type::texture; result.textures.push_back(info); result.total_size + = info.size; } else if (check_extension(info.extension, is_loaded: shader_extensions)) { info.type = asset_type::shader; result.shaders.push_back(info); result.total_size += info.size; } } } else { for (const auto& entry : sf::directory_iterator(res_dir)) { if (!entry.is_regular_file()) continue; asset_file_info info; info.path = entry.path().string(); info.name = entry.path().filename().string(); info.extension = entry.path().extension().string(); info.size = entry.file_size(); info. = has_mesh(info.path); if (check_extension(info.extension, model_extensions)) { info.type = asset_type::model; result.models.push_back(info); result.total_size +: model_extensions)) { info.type = asset_type::model; result.models.push_back(info); result.total_size + = info.size; } else if (check_extension(info.extension, texture_extensions)) { info.type = asset_type::texture; result.textures.push_back(info); result.total_size +: texture_extensions)) { info.type = asset_type::texture; result.textures.push_back(info); result.total_size + = info.size; } else if (check_extension(info.extension, total_files: shader_extensions)) { info.type = asset_type::shader; result.shaders.push_back(info); result.total_size += info.size; } } } result. = result.models.size() + result.textures.size() + result.shaders.size(); print(MES::_inf, "[asset_manager] 扫描完成: " + std::to_string(result.total_files) + " 个资源文件"); } catch (const std::exception& e) { print(MES::_err, "[asset_manager] 扫描失败: " + std::string(e.what()) | `scan_result` | 扫描资源目录 |
| `std::string res_dir = get_res_directory()` | 无 | `std::string res_dir =` | 未提供说明 |
| `print(MES::_inf, "[asset_manager] 未找到 res 目录")` | _inf: MES::, "[asset_manager] 未找到 res 目录": "[asset_manager] 未找到 res 目录" | `构造` | 未提供说明 |
| `info.path = entry.path().string()` | ).string(: ).string( | `info.path = entry.` | 未提供说明 |
| `info.name = entry.path().filename().string()` | ).filename().string(: ).filename().string( | `info.name = entry.` | 未提供说明 |
| `info.extension = entry.path().extension().string()` | ).extension().string(: ).extension().string( | `info.extension = entry.` | 未提供说明 |
| `info.size = entry.file_size()` | 无 | `info.size = entry.` | 未提供说明 |
| `info.is_loaded = has_mesh(info.path)` | path: info. | `info.is_loaded =` | 未提供说明 |
| `result.models.push_back(info)` | info: info | `result.models.` | 未提供说明 |
| `result.total_files = result.models.size() + result.textures.size() + result.shaders.size()` | ) + result.textures.size() + result.shaders.size(: ) + result.textures.size() + result.shaders.size( | `result.total_files = result.models.` | 未提供说明 |
| `print(MES::_inf, "[asset_manager] 扫描完成: " + std::to_string(result.total_files) + " 个资源文件")` | _inf: MES::, "[asset_manager] 扫描完成: " + std::to_string(result.total_files) + " 个资源文件": "[asset_manager] 扫描完成: " + std::to_string(result.total_files) + " 个资源文件" | `构造` | 未提供说明 |
| `print(MES::_err, "[asset_manager] 扫描失败: " + std::string(e.what()))` | _err: MES::, "[asset_manager] 扫描失败: " + std::string(e.what()): "[asset_manager] 扫描失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `void scan_and_preload_models(load_progress_callback callback = nullptr) { auto scan = scan_res_directory(true); if (scan.models.empty()) { print(MES::_inf, "[asset_manager] 未找到模型文件"); return; } std::vector<std::string> model_paths; for (const auto& info : scan.models) { model_paths.push_back(info.path); } preload_models(model_paths, callback); }` | scan: load_progress_callback callback = nullptr) { auto = scan_res_directory(true); if (scan.models.empty()) { print(MES::_inf, model_paths: "[asset_manager] 未找到模型文件"); return; } std::vector<std::string> model_paths; for (const auto& info : scan.models) { model_paths.push_back(info.path); } preload_models(, callback: callback | `void` | 扫描并预加载所有模型 |
| `auto scan = scan_res_directory(true)` | true: true | `auto scan =` | 未提供说明 |
| `print(MES::_inf, "[asset_manager] 未找到模型文件")` | _inf: MES::, "[asset_manager] 未找到模型文件": "[asset_manager] 未找到模型文件" | `构造` | 未提供说明 |
| `model_paths.push_back(info.path)` | path: info. | `model_paths.` | 未提供说明 |
| `preload_models(model_paths, callback)` | model_paths: model_paths, callback: callback | `构造` | 未提供说明 |
| `std::string get_scan_summary(const scan_result& result) const { std::string summary; summary += "资源目录: " + result.res_directory + "\n"; summary += "模型文件: " + std::to_string(result.models.size()) + " 个\n"; summary += "纹理文件: " + std::to_string(result.textures.size()) + " 个\n"; summary += "着色器文件: " + std::to_string(result.shaders.size()) + " 个\n"; summary += "总计: " + std::to_string(result.total_files) + " 个文件, "; double size_mb = static_cast<double>(result.total_size) / (1024.0 * 1024.0); if (size_mb >= 1.0) { summary += std::to_string(static_cast<size_t>(size_mb)) + " MB"; } else { double size_kb = static_cast<double>(result.total_size) / 1024.0; summary += std::to_string(static_cast<size_t>(size_kb)) + " KB"; } return summary; }` | const scan_result& result) const { std::string summary; summary += "资源目录: " + result.res_directory + "\n"; summary += "模型文件: " + std::to_string(result.models.size()) + " 个\n"; summary += "纹理文件: " + std::to_string(result.textures.size()) + " 个\n"; summary += "着色器文件: " + std::to_string(result.shaders.size()) + " 个\n"; summary += "总计: " + std::to_string(result.total_files) + " 个文件, "; double size_mb = static_cast<double>(result.total_size) / (1024.0 * 1024.0); if (size_mb >= 1.0) { summary += std::to_string(static_cast<size_t>(size_mb)) + " MB"; } else { double size_kb = static_cast<double>(result.total_size) / 1024.0; summary +: const scan_result& result) const { std::string summary; summary += "资源目录: " + result.res_directory + "\n"; summary += "模型文件: " + std::to_string(result.models.size()) + " 个\n"; summary += "纹理文件: " + std::to_string(result.textures.size()) + " 个\n"; summary += "着色器文件: " + std::to_string(result.shaders.size()) + " 个\n"; summary += "总计: " + std::to_string(result.total_files) + " 个文件, "; double size_mb = static_cast<double>(result.total_size) / (1024.0 * 1024.0); if (size_mb >= 1.0) { summary += std::to_string(static_cast<size_t>(size_mb)) + " MB"; } else { double size_kb = static_cast<double>(result.total_size) / 1024.0; summary + = std::to_string(static_cast<size_t>(size_kb) | `std::string` | 获取扫描结果摘要 |
| `void start_loader_threads() { for (size_t i = 0; i < m_config.max_concurrent_loads; ++i) { m_loader_threads.emplace_back([this]() { while (m_running) { std::function<void()> task; { std::unique_lock<std::mutex> lock(m_queue_mutex); m_queue_cv.wait(lock, [this]() { return !m_load_queue.empty() \|\| !m_running; }); if (!m_running) break; if (!m_load_queue.empty()) { task = std::move(m_load_queue.front()); m_load_queue.pop(); } } if (task) { task(); } } }); } }` | task: ) { for (size_t i = 0; i < m_config.max_concurrent_loads; ++i) { m_loader_threads.emplace_back([this]() { while (m_running) { std::function<void()> task; { std::unique_lock<std::mutex> lock(m_queue_mutex); m_queue_cv.wait(lock, [this]() { return !m_load_queue.empty() \|\| !m_running; }); if (!m_running) break; if (!m_load_queue.empty()) { = std::move(m_load_queue.front()); m_load_queue.pop(); } } if (task) { task(); } } } | `void` | 启动加载线程 |
| `m_loader_threads.emplace_back([this]() { while (m_running) { std::function<void()> task; { std::unique_lock<std::mutex> lock(m_queue_mutex); m_queue_cv.wait(lock, [this]() { return !m_load_queue.empty() \|\| !m_running; }); if (!m_running) break; if (!m_load_queue.empty()) { task = std::move(m_load_queue.front()); m_load_queue.pop(); } } if (task) { task(); } } })` | task: [this]() { while (m_running) { std::function<void()> task; { std::unique_lock<std::mutex> lock(m_queue_mutex); m_queue_cv.wait(lock, [this]() { return !m_load_queue.empty() \|\| !m_running; }); if (!m_running) break; if (!m_load_queue.empty()) { = std::move(m_load_queue.front()); m_load_queue.pop(); } } if (task) { task(); } } } | `m_loader_threads.` | 未提供说明 |
| `std::unique_lock<std::mutex> lock(m_queue_mutex)` | m_queue_mutex: m_queue_mutex | `std::unique_lock<std::mutex>` | 未提供说明 |
| `m_queue_cv.wait(lock, [this]() { return !m_load_queue.empty() \|\| !m_running; })` | lock: lock, [this]() { return !m_load_queue.empty() \|\| !m_running; }: [this]() { return !m_load_queue.empty() \|\| !m_running; } | `m_queue_cv.` | 未提供说明 |
| `task = std::move(m_load_queue.front())` | m_load_queue.front(): m_load_queue.front() | `task =` | 未提供说明 |
| `m_load_queue.pop()` | 无 | `m_load_queue.` | 未提供说明 |
| `task()` | 无 | `构造` | 未提供说明 |
| `void shutdown() { m_running = false; m_queue_cv.notify_all(); for (auto& thread : m_loader_threads) { if (thread.joinable()) { thread.join(); } } clear_cache(); }` | m_running: ) { = false; m_queue_cv.notify_all(); for (auto& thread : m_loader_threads) { if (thread.joinable()) { thread.join(); } } clear_cache( | `void` | 关闭 |
| `m_queue_cv.notify_all()` | 无 | `m_queue_cv.` | 未提供说明 |
| `thread.join()` | 无 | `thread.` | 未提供说明 |
| `clear_cache()` | 无 | `构造` | 未提供说明 |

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


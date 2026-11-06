# shader_loader

> 模块文件：`include/rhi/shader_loader.h`（声明） / `src/rhi/shader_loader.cpp`
> 职责：定义 shader_load_progress、shader_info、shader_loader_config、shader_load_listener、shader_loader 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/shader_loader.h` 的职责是：定义 shader_load_progress、shader_info、shader_loader_config、shader_load_listener、shader_loader 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `shader_load_progress` | 着色器加载进度信息 | 具体后端或调用方按接口使用 |
| `shader_info` | 着色器信息结构 | 具体后端或调用方按接口使用 |
| `shader_loader_config` | 着色器加载配置 | 具体后端或调用方按接口使用 |
| `shader_load_listener` | 着色器加载监听器接口 | 具体后端或调用方按接口使用 |
| `shader_loader` | 着色器加载器类（单例模式） * * 负责着色器文件的扫描、加载、编译、缓存和热重载 | 具体后端或调用方按接口使用 |
| `load_statistics` | 获取加载统计信息 | 具体后端或调用方按接口使用 |

设计要点：

- `shader_load_progress`：着色器加载进度信息
- `shader_info`：着色器信息结构
- `shader_loader_config`：着色器加载配置
- `shader_load_listener`：着色器加载监听器接口

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/shader_loader.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `device.h` | 由源码声明引入 |
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `shader_validator.h` | 由源码声明引入 |
| `#include` | `../file/file.hpp` | 由源码声明引入 |
| `#include` | `../file/path.hpp` | 由源码声明引入 |
| `#include` | `../message/print.hpp` | 由源码声明引入 |
| `#include` | `../config/config.hpp` | 由源码声明引入 |
| `#include` | `../thread/pool.hpp` | 由源码声明引入 |
| `#include` | `filesystem` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |

实现文件：

- `src/rhi/shader_loader.cpp`

链接目标：`mylib_rhi`。

## 3. 类型定义

### `shader_file_type`

着色器文件类型枚举

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `vertex` | `0` | 顶点着色器 (.vert, .vs) |
| `fragment` | `1` | 片段着色器 (.frag, .fs) |
| `geometry` | `2` | 几何着色器 (.geom, .gs) |
| `compute` | `3` | 计算着色器 (.comp, .cs) |
| `tess_control` | `4` | 曲面细分控制着色器 (.tesc, .tcs) |
| `tess_evaluation` | `5` | 曲面细分求值着色器 (.tese, .tes) |
| `combined` | `6` | 组合着色器 (.glsl, 包含多个阶段) |
| `unknown` | `7` | 未知类型 |

### `shader_load_state`

着色器加载状态

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `pending` | `0` | 等待加载 |
| `loading` | `1` | 正在加载 |
| `compiling` | `2` | 正在编译 |
| `success` | `3` | 加载成功 |
| `failed` | `4` | 加载失败 |
| `unloading` | `5` | 正在卸载 |

### `struct shader_load_progress`

着色器加载进度信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `shader_name` | `std::string` | `见定义` | 着色器名称 |
| `file_path` | `std::string` | `见定义` | 文件路径 |
| `state` | `shader_load_state` | `见定义` | 当前状态 |
| `progress` | `float` | `见定义` | 进度百分比 (0.0 - 1.0) |
| `message` | `std::string` | `见定义` | 状态消息 |
| `error` | `std::string` | `见定义` | 错误信息（如果有） |

### `struct shader_info`

着色器信息结构

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 着色器名称（唯一标识） |
| `file_path` | `std::string` | `见定义` | 文件路径 |
| `file_type` | `shader_file_type` | `见定义` | 文件类型 |
| `stage` | `shader_stage` | `见定义` | 着色器阶段 |
| `entry_point` | `std::string` | `见定义` | 入口点函数名 |
| `source_code` | `std::string` | `见定义` | 源代码 |
| `shader_ptr` | `std::shared_ptr<shader>` | `见定义` | 编译后的着色器对象 |
| `state` | `shader_load_state` | `见定义` | 加载状态 |
| `error_message` | `std::string` | `见定义` | 错误信息 |
| `last_modified` | `std::filesystem::file_time_type` | `见定义` | 最后修改时间 |
| `ref_count` | `size_t` | `见定义` | 引用计数 |
| `auto_reload` | `bool` | `见定义` | 是否自动重载 |

### `struct shader_loader_config`

着色器加载配置

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `shader_directory` | `std::string` | `见定义` | 着色器根目录（默认：res/shader） |
| `enable_hot_reload` | `bool` | `见定义` | 启用热重载（默认：true） |
| `enable_async_load` | `bool` | `见定义` | 启用异步加载（默认：true） |
| `watch_interval_ms` | `int` | `见定义` | 文件监视间隔（毫秒，默认：1000） |
| `max_cache_size` | `size_t` | `见定义` | 最大缓存数量（默认：100） |
| `enable_cache` | `bool` | `见定义` | 启用缓存（默认：true） |

### `class shader_load_listener`

着色器加载监听器接口

无公开字段。

### `class shader_loader`

着色器加载器类（单例模式） * * 负责着色器文件的扫描、加载、编译、缓存和热重载

无公开字段。

### `struct load_statistics`

获取加载统计信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `total_shaders` | `size_t` | `见定义` | 总着色器数 |
| `loaded_shaders` | `size_t` | `见定义` | 已加载数 |
| `failed_shaders` | `size_t` | `见定义` | 失败数 |
| `pending_shaders` | `size_t` | `见定义` | 等待加载数 |
| `cache_size` | `size_t` | `见定义` | 缓存大小 |

## 4. API 参考

### `shader_info`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `shader_info() : file_type(shader_file_type::unknown), stage(shader_stage::vertex), state(shader_load_state::pending), ref_count(0), auto_reload(true)` | true: ) : file_type(shader_file_type::unknown), stage(shader_stage::vertex), state(shader_load_state::pending), ref_count(0), auto_reload( | `构造` | 未提供说明 |

### `shader_loader_config`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `shader_loader_config() : shader_directory("res/shader"), enable_hot_reload(true), enable_async_load(true), watch_interval_ms(1000), max_cache_size(100), enable_cache(true)` | true: ) : shader_directory("res/shader"), enable_hot_reload(true), enable_async_load(true), watch_interval_ms(1000), max_cache_size(100), enable_cache( | `构造` | 未提供说明 |

### `shader_load_listener`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual void on_load_progress([[maybe_unused]] const shader_load_progress& progress)` | progress: [[maybe_unused]] const shader_load_progress& | `void` | 加载进度回调 |
| `virtual void on_load_complete([[maybe_unused]] const std::string& shader_name, [[maybe_unused]] bool success, [[maybe_unused]] const std::string& message)` | shader_name: [[maybe_unused]] const std::string&, success: [[maybe_unused]] bool, message: [[maybe_unused]] const std::string& | `void` | 加载完成回调 |
| `public: virtual ~shader_load_listener() = default` | 无 | `public: virtual ~` | 未提供说明 |
| `virtual void on_shader_reloaded([[maybe_unused]] const std::string& shader_name, [[maybe_unused]] bool success) {}` | shader_name: [[maybe_unused]] const std::string&, success: [[maybe_unused]] bool | `void` | 着色器重载回调 |
| `virtual void on_error([[maybe_unused]] const std::string& shader_name, [[maybe_unused]] const std::string& error) {}` | shader_name: [[maybe_unused]] const std::string&, error: [[maybe_unused]] const std::string& | `void` | 错误回调 |

### `shader_loader`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `shader_loader& operator=(const shader_loader&) = delete` | 无 | `见签名` | 未提供说明 |
| `shader_loader(shader_loader&&) = delete` | shader_loader&&: shader_loader&& | `构造` | 未提供说明 |
| `shader_loader& operator=(shader_loader&&) = delete` | 无 | `见签名` | 未提供说明 |
| `static shader_loader& get_instance()` | 无 | `shader_loader&` | 获取单例实例 |
| `bool initialize(const shader_loader_config& config, std::shared_ptr<device> device); void shutdown(); bool is_initialized() const; bool load_shader_async(const std::string& shader_name, std::function<void(bool, const std::string&)> callback = nullptr); std::shared_ptr<shader> load_shader_sync(const std::string& shader_name); std::shared_ptr<shader> get_shader(const std::string& shader_name); void release_shader(const std::string& shader_name); bool reload_shader(const std::string& shader_name); void reload_all_shaders(); void add_listener(shader_load_listener* listener); void remove_listener(shader_load_listener* listener); std::vector<std::string> get_all_shader_names() const; const shader_info* get_shader_info(const std::string& shader_name) const; struct load_statistics` | config: const shader_loader_config&, shader_name: std::shared_ptr<device> device); void shutdown(); bool is_initialized() const; bool load_shader_async(const std::string&, callback: std::function<void(bool, const std::string&)> = nullptr); std::shared_ptr<shader> load_shader_sync(const std::string& shader_name); std::shared_ptr<shader> get_shader(const std::string& shader_name); void release_shader(const std::string& shader_name); bool reload_shader(const std::string& shader_name); void reload_all_shaders(); void add_listener(shader_load_listener* listener); void remove_listener(shader_load_listener* listener); std::vector<std::string> get_all_shader_names() const; const shader_info* get_shader_info(const std::string& shader_name | `bool` | 初始化着色器加载器 |
| `bool initialize(const shader_loader_config& config, std::shared_ptr<device> device)` | config: const shader_loader_config&, device: std::shared_ptr<device> | `bool` | 初始化着色器加载器 |
| `void shutdown()` | 无 | `void` | 关闭着色器加载器 |
| `bool is_initialized() const` | 无 | `bool` | 检查是否已初始化 |
| `bool load_shader_async(const std::string& shader_name, std::function<void(bool, const std::string&)> callback = nullptr)` | shader_name: const std::string&, callback: std::function<void(bool, const std::string&)> = nullptr | `bool` | 异步加载着色器 |
| `std::shared_ptr<shader> load_shader_sync(const std::string& shader_name)` | shader_name: const std::string& | `std::shared_ptr<shader>` | 同步加载着色器 |
| `std::shared_ptr<shader> get_shader(const std::string& shader_name)` | shader_name: const std::string& | `std::shared_ptr<shader>` | 获取已加载的着色器 |
| `void release_shader(const std::string& shader_name)` | shader_name: const std::string& | `void` | 释放着色器引用 |
| `bool reload_shader(const std::string& shader_name)` | shader_name: const std::string& | `bool` | 重新加载着色器 |
| `void reload_all_shaders()` | 无 | `void` | 重新加载所有着色器 |
| `void add_listener(shader_load_listener* listener)` | listener: shader_load_listener* | `void` | 添加加载监听器 |
| `void remove_listener(shader_load_listener* listener)` | listener: shader_load_listener* | `void` | 移除加载监听器 |
| `std::vector<std::string> get_all_shader_names() const` | 无 | `std::vector<std::string>` | 获取所有着色器名称 |
| `const shader_info* get_shader_info(const std::string& shader_name) const` | shader_name: const std::string& | `const shader_info*` | 获取着色器信息 |
| `load_statistics get_statistics() const` | 无 | `load_statistics` | 获取加载统计信息 |
| `private: shader_loader()` | 无 | `private:` | 获取加载统计信息 |
| `~shader_loader()` | 无 | `析构` | 获取加载统计信息 |

## 5. 行为详解

实现路径：

- `src/rhi/shader_loader.cpp`

实现函数清单：

| 函数 | 返回 | 实现文件 |
|---|---|---|
| `bool shader_loader::initialize(const shader_loader_config& config, std::shared_ptr<device> device)` | `bool` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::shutdown()` | `void` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `bool shader_loader::is_initialized()` | `bool` | `src/rhi/shader_loader.cpp` |
| `std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::shared_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `bool shader_loader::load_shader_async(const std::string& shader_name, std::function<void(bool, const std::string&)> callback)` | `bool` | `src/rhi/shader_loader.cpp` |
| `std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::shared_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `std::shared_ptr<shader> shader_loader::load_shader_sync(const std::string& shader_name)` | `std::shared_ptr<shader>` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `std::shared_ptr<shader> shader_loader::get_shader(const std::string& shader_name)` | `std::shared_ptr<shader>` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::release_shader(const std::string& shader_name)` | `void` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `bool shader_loader::reload_shader(const std::string& shader_name)` | `bool` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::reload_all_shaders()` | `void` | `src/rhi/shader_loader.cpp` |
| `std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::shared_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::add_listener(shader_load_listener* listener)` | `void` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::remove_listener(shader_load_listener* listener)` | `void` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `std::vector<std::string> shader_loader::get_all_shader_names()` | `std::vector<std::string>` | `src/rhi/shader_loader.cpp` |
| `std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::shared_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `const shader_info* shader_loader::get_shader_info(const std::string& shader_name)` | `const shader_info*` | `src/rhi/shader_loader.cpp` |
| `std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::shared_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `shader_loader::load_statistics shader_loader::get_statistics()` | `shader_loader::load_statistics` | `src/rhi/shader_loader.cpp` |
| `std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_)` | `std::shared_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::shutdown_internal()` | `void` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::load_config_from_file()` | `void` | `src/rhi/shader_loader.cpp` |
| `bool shader_loader::impl::scan_shader_directory()` | `bool` | `src/rhi/shader_loader.cpp` |
| `shader_file_type shader_loader::impl::detect_shader_type(const std::string& file_path)` | `shader_file_type` | `src/rhi/shader_loader.cpp` |
| `shader_stage shader_loader::impl::file_type_to_stage(shader_file_type file_type)` | `shader_stage` | `src/rhi/shader_loader.cpp` |
| `std::string shader_loader::impl::generate_shader_name(const std::string& file_path)` | `std::string` | `src/rhi/shader_loader.cpp` |
| `sf::path p(file_path)` | `sf::path` | `src/rhi/shader_loader.cpp` |
| `bool shader_loader::impl::read_shader_file(const std::string& shader_name)` | `bool` | `src/rhi/shader_loader.cpp` |
| `std::ifstream file(it->second.file_path, std::ios::binary)` | `std::ifstream` | `src/rhi/shader_loader.cpp` |
| `bool shader_loader::impl::load_shader_internal(const std::string& shader_name)` | `bool` | `src/rhi/shader_loader.cpp` |
| `bool shader_loader::impl::compile_shader_internal(const std::string& shader_name)` | `bool` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::unload_shader_internal(const std::string& shader_name)` | `void` | `src/rhi/shader_loader.cpp` |
| `bool shader_loader::impl::should_unload_from_cache()` | `bool` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::cache_remove(const std::string& shader_name)` | `void` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::update_cache(const std::string& shader_name)` | `void` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::start_watch_thread()` | `void` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::watch_thread_func()` | `void` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::mutex> lock(watch_mutex_)` | `std::unique_lock<std::mutex>` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::check_file_changes()` | `void` | `src/rhi/shader_loader.cpp` |
| `std::shared_lock<std::shared_mutex> lock(mutex_)` | `std::shared_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `std::unique_lock<std::shared_mutex> lock(mutex_)` | `std::unique_lock<std::shared_mutex>` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::notify_progress(const std::string& shader_name, shader_load_state state, float progress, const std::string& message)` | `void` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::notify_complete(const std::string& shader_name, bool success, const std::string& message)` | `void` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::notify_reloaded(const std::string& shader_name, bool success)` | `void` | `src/rhi/shader_loader.cpp` |
| `void shader_loader::impl::notify_error(const std::string& shader_name, const std::string& error)` | `void` | `src/rhi/shader_loader.cpp` |

实现中的返回值约定：

| 失败点 | 典型返回 | 备注 |
|---|---|---|
| 参数或资源创建失败 | `false`、`nullptr` 或空对象 | 具体分支以实现文件为准 |
| 后端调用失败 | 对应错误返回值 | 后端相关分支保留在实现文件 |
| 同步等待失败 | `false` | 需要调用方检查返回值 |

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 实现使用原子计数或线程局部状态；具体内存序以实现文件为准 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


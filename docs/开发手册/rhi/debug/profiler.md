# profiler

> 模块文件：`include/rhi/debug/profiler.h`（声明） / 无独立 `.cpp`
> 职责：定义 profiler_config、profiler、scoped_frame_timer、scoped_gpu_timer 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

> **R1b 起：关闭态整头消失。** 本头受整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 —— `DSWY_RHI_DEBUG_ENABLE=0` 时
> 本模块的类型 / 函数 / 字符串**全部不存在**（C3 关闭态零成本），包含本头的 TU 在关闭态下只拿到宏层。
> 例外：`perf_timeline.h` **不做**整头包裹，它由自有开关 `DSWY_PERF_TIMELINE` 控制（T1 契约，且被
> `dx12_perf_timeline.h` / `dx12_backend_register.cpp` / `profile_layer.cpp` 真实包含）。
> 运行期级别 `debug_level` 与 `RHI_TRACE` 宏在**两态都存在**，定义点见 [rhi_debug_config](rhi_debug_config.md)。
> 另：GPU 计时（`gpu_timer_pool`）只在 OpenGL 构型下存在 —— `DSWY_RHI_HAS_OPENGL` 为假时本头不包含
> `gpu_timer.h`，`create_gpu_timer`/`begin_gpu_timer`/`end_gpu_timer`/`get_gpu_time_ms` 退化为 no-op。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/debug/profiler.h` 的职责是：定义 profiler_config、profiler、scoped_frame_timer、scoped_gpu_timer 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `profiler_config` | 性能分析器配置 | 具体后端或调用方按接口使用 |
| `profiler` | 性能分析器（单例模式） | 具体后端或调用方按接口使用 |
| `scoped_frame_timer` | RAII风格的帧计时器 | 具体后端或调用方按接口使用 |
| `scoped_gpu_timer` | RAII风格的GPU计时器 | 具体后端或调用方按接口使用 |

设计要点：

- `profiler_config`：性能分析器配置
- `profiler`：性能分析器（单例模式）
- `scoped_frame_timer`：RAII风格的帧计时器
- `scoped_gpu_timer`：RAII风格的GPU计时器

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/profiler.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `gpu_timer.h` | 由源码声明引入 |
| `#include` | `statistics.h` | 由源码声明引入 |
| `#include` | `frame_history.h` | 由源码声明引入 |
| `#include` | `debug_macros.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `sstream` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `struct profiler_config`

性能分析器配置

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `enable_gpu_timing` | `bool` | `true` | 启用GPU计时 |
| `enable_cpu_timing` | `bool` | `true` | 启用CPU计时 |
| `enable_frame_history` | `bool` | `true` | 启用帧历史记录 |
| `enable_draw_call_tracking` | `bool` | `true` | 启用绘制调用追踪 |
| `enable_memory_tracking` | `bool` | `true` | 启用内存追踪 |
| `max_frame_history` | `size_t` | `300` | 最大帧历史记录数 |
| `max_gpu_timers` | `size_t` | `100` | 最大GPU计时器数量 |

### `class profiler`

性能分析器（单例模式）

无公开字段。

### `class scoped_frame_timer`

RAII风格的帧计时器

无公开字段。

### `class scoped_gpu_timer`

RAII风格的GPU计时器

无公开字段。

## 4. API 参考

### `profiler`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void initialize(const profiler_config& config = profiler_config())` | config: const profiler_config& = profiler_config() | `void` | 初始化性能分析器 |
| `void begin_gpu_timer(size_t timer_id)` | timer_id: size_t | `void` | 开始GPU计时 |
| `double get_gpu_time_ms(size_t timer_id)` | timer_id: size_t | `double` | 获取GPU计时结果（毫秒） |
| `void record_indexed_draw(uint32_t index_count, uint32_t instance_count = 1)` | index_count: uint32_t, instance_count: uint32_t = 1 | `void` | 记录索引绘制调用 |
| `void reset()` | 无 | `void` | 未提供说明 |
| `bool export_report_json(const std::string& file_path) const` | file_path: const std::string& | `bool` | 导出性能报告（JSON格式） |
| `const profiler_config& get_config() const` | 无 | `const profiler_config&` | 获取配置 |
| `public: static profiler& get_instance() { static profiler instance; return instance; }` | 无 | `public: static profiler&` | 未提供说明 |
| `void initialize(const profiler_config& config = profiler_config()) { std::lock_guard<std::mutex> lock(profiler_mutex); current_config = config; if (config.enable_gpu_timing) { gpu_timer_pool_ = std::unique_ptr<rhi::debug::gpu_timer_pool>(new rhi::debug::gpu_timer_pool(config.max_gpu_timers)); } if (config.enable_frame_history) { frame_history_recorder = std::make_unique<frame_history>(config.max_frame_history); } is_initialized = true; print(MES::_inf, "[Profiler] 性能分析器已初始化"); }` | is_initialized: const profiler_config& config = profiler_config()) { std::lock_guard<std::mutex> lock(profiler_mutex); current_config = config; if (config.enable_gpu_timing) { gpu_timer_pool_ = std::unique_ptr<rhi::debug::gpu_timer_pool>(new rhi::debug::gpu_timer_pool(config.max_gpu_timers)); } if (config.enable_frame_history) { frame_history_recorder = std::make_unique<frame_history>(config.max_frame_history); } = true; print(MES::_inf, "[Profiler] 性能分析器已初始化": "[Profiler] 性能分析器已初始化" | `void` | 初始化性能分析器 |
| `std::lock_guard<std::mutex> lock(profiler_mutex)` | profiler_mutex: profiler_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `print(MES::_inf, "[Profiler] 性能分析器已初始化")` | _inf: MES::, "[Profiler] 性能分析器已初始化": "[Profiler] 性能分析器已初始化" | `构造` | 未提供说明 |
| `void shutdown() { std::lock_guard<std::mutex> lock(profiler_mutex); gpu_timer_pool_.reset(); frame_history_recorder.reset(); is_initialized = false; print(MES::_inf, "[Profiler] 性能分析器已关闭"); }` | is_initialized: ) { std::lock_guard<std::mutex> lock(profiler_mutex); gpu_timer_pool_.reset(); frame_history_recorder.reset(); = false; print(MES::_inf, "[Profiler] 性能分析器已关闭": "[Profiler] 性能分析器已关闭" | `void` | 关闭性能分析器 |
| `void shutdown(bool quiet = false)`（R2 签名，2026-12-01） | quiet: bool = false | `void` | 关闭性能分析器。`quiet == true` 时**不调用 print**（C6：退出期不得走 message）。`debug_context` 的析构/`shutdown` 走 `quiet=true`；外部显式 `shutdown_profiler()` 仍走默认 `false`，保留既有输出行为 |
| `print(MES::_inf, "[Profiler] 性能分析器已关闭")` | _inf: MES::, "[Profiler] 性能分析器已关闭": "[Profiler] 性能分析器已关闭" | `构造` | 未提供说明 |
| `void begin_frame() { if (!is_initialized) return; statistics_collector::get_instance().begin_frame(); if (current_config.enable_cpu_timing) { frame_cpu_timer.begin(); } }` | ) { if (!is_initialized) return; statistics_collector::get_instance().begin_frame(); if (current_config.enable_cpu_timing) { frame_cpu_timer.begin(: ) { if (!is_initialized) return; statistics_collector::get_instance().begin_frame(); if (current_config.enable_cpu_timing) { frame_cpu_timer.begin( | `void` | 开始帧 |
| `statistics_collector::get_instance().begin_frame()` | ).begin_frame(: ).begin_frame( | `构造` | 未提供说明 |
| `frame_cpu_timer.begin()` | 无 | `frame_cpu_timer.` | 未提供说明 |
| `void end_frame() { if (!is_initialized) return; if (current_config.enable_cpu_timing) { frame_cpu_timer.end(); statistics_collector::get_instance().set_cpu_time( frame_cpu_timer.get_elapsed_time_ms() ); } statistics_collector::get_instance().end_frame(); if (current_config.enable_frame_history) { auto stats = statistics_collector::get_instance().get_statistics(); frame_history_recorder->record_frame(stats); } }` | stats: ) { if (!is_initialized) return; if (current_config.enable_cpu_timing) { frame_cpu_timer.end(); statistics_collector::get_instance().set_cpu_time( frame_cpu_timer.get_elapsed_time_ms() ); } statistics_collector::get_instance().end_frame(); if (current_config.enable_frame_history) { auto = statistics_collector::get_instance().get_statistics(); frame_history_recorder->record_frame(stats | `void` | 结束帧 |
| `frame_cpu_timer.end()` | 无 | `frame_cpu_timer.` | 未提供说明 |
| `statistics_collector::get_instance().set_cpu_time( frame_cpu_timer.get_elapsed_time_ms() )` | ).set_cpu_time( frame_cpu_timer.get_elapsed_time_ms(): ).set_cpu_time( frame_cpu_timer.get_elapsed_time_ms() | `构造` | 未提供说明 |
| `statistics_collector::get_instance().end_frame()` | ).end_frame(: ).end_frame( | `构造` | 未提供说明 |
| `auto stats = statistics_collector::get_instance().get_statistics()` | ).get_statistics(: ).get_statistics( | `auto stats =` | 未提供说明 |
| `frame_history_recorder->record_frame(stats)` | stats: stats | `frame_history_recorder->` | 未提供说明 |
| `size_t create_gpu_timer(const std::string& name) { if (!is_initialized \|\| !gpu_timer_pool_) return 0; return gpu_timer_pool_->create_timer(name); }` | name: const std::string& name) { if (!is_initialized \|\| !gpu_timer_pool_) return 0; return gpu_timer_pool_->create_timer( | `size_t` | 创建GPU计时器 |
| `return gpu_timer_pool_->create_timer(name)` | name: name | `return gpu_timer_pool_->` | 未提供说明 |
| `void begin_gpu_timer(size_t timer_id) { if (!is_initialized \|\| !gpu_timer_pool_) return; gpu_timer_pool_->begin(timer_id); }` | timer_id: size_t timer_id) { if (!is_initialized \|\| !gpu_timer_pool_) return; gpu_timer_pool_->begin( | `void` | 开始GPU计时 |
| `gpu_timer_pool_->begin(timer_id)` | timer_id: timer_id | `gpu_timer_pool_->` | 未提供说明 |
| `void end_gpu_timer(size_t timer_id) { if (!is_initialized \|\| !gpu_timer_pool_) return; gpu_timer_pool_->end(timer_id); }` | timer_id: size_t timer_id) { if (!is_initialized \|\| !gpu_timer_pool_) return; gpu_timer_pool_->end( | `void` | 结束GPU计时 |
| `gpu_timer_pool_->end(timer_id)` | timer_id: timer_id | `gpu_timer_pool_->` | 未提供说明 |
| `double get_gpu_time_ms(size_t timer_id) { if (!is_initialized \|\| !gpu_timer_pool_) return 0.0; return gpu_timer_pool_->get_elapsed_time_ms(timer_id); }` | timer_id: size_t timer_id) { if (!is_initialized \|\| !gpu_timer_pool_) return 0.0; return gpu_timer_pool_->get_elapsed_time_ms( | `double` | 获取GPU计时结果（毫秒） |
| `return gpu_timer_pool_->get_elapsed_time_ms(timer_id)` | timer_id: timer_id | `return gpu_timer_pool_->` | 未提供说明 |
| `void record_draw(uint32_t vertex_count, uint32_t instance_count = 1) { if (!is_initialized \|\| !current_config.enable_draw_call_tracking) return; statistics_collector::get_instance().record_draw_call(vertex_count, instance_count); }` | vertex_count: uint32_t, instance_count: uint32_t = 1) { if (!is_initialized \|\| !current_config.enable_draw_call_tracking) return; statistics_collector::get_instance().record_draw_call(vertex_count, instance_count: instance_count | `void` | 记录绘制调用 |
| `statistics_collector::get_instance().record_draw_call(vertex_count, instance_count)` | vertex_count: ).record_draw_call(, instance_count: instance_count | `构造` | 未提供说明 |
| `void record_indexed_draw(uint32_t index_count, uint32_t instance_count = 1) { if (!is_initialized \|\| !current_config.enable_draw_call_tracking) return; statistics_collector::get_instance().record_indexed_draw_call(index_count, instance_count); }` | index_count: uint32_t, instance_count: uint32_t = 1) { if (!is_initialized \|\| !current_config.enable_draw_call_tracking) return; statistics_collector::get_instance().record_indexed_draw_call(index_count, instance_count: instance_count | `void` | 记录索引绘制调用 |
| `statistics_collector::get_instance().record_indexed_draw_call(index_count, instance_count)` | index_count: ).record_indexed_draw_call(, instance_count: instance_count | `构造` | 未提供说明 |
| `void record_resource_created(const std::string& type, size_t memory = 0) { if (!is_initialized \|\| !current_config.enable_memory_tracking) return; statistics_collector::get_instance().record_resource_created(type, memory); }` | type: const std::string&, memory: size_t = 0) { if (!is_initialized \|\| !current_config.enable_memory_tracking) return; statistics_collector::get_instance().record_resource_created(type, memory: memory | `void` | 记录资源创建 |
| `statistics_collector::get_instance().record_resource_created(type, memory)` | type: ).record_resource_created(, memory: memory | `构造` | 未提供说明 |
| `void record_resource_destroyed(const std::string& type, size_t memory = 0) { if (!is_initialized \|\| !current_config.enable_memory_tracking) return; statistics_collector::get_instance().record_resource_destroyed(type, memory); }` | type: const std::string&, memory: size_t = 0) { if (!is_initialized \|\| !current_config.enable_memory_tracking) return; statistics_collector::get_instance().record_resource_destroyed(type, memory: memory | `void` | 记录资源销毁 |
| `statistics_collector::get_instance().record_resource_destroyed(type, memory)` | type: ).record_resource_destroyed(, memory: memory | `构造` | 未提供说明 |
| `render_statistics get_statistics() const { return statistics_collector::get_instance().get_statistics(); }` | ) const { return statistics_collector::get_instance().get_statistics(: ) const { return statistics_collector::get_instance().get_statistics( | `render_statistics` | 获取当前统计信息 |
| `frame_history::performance_trend get_performance_trend(size_t sample_count = 30) const { if (!is_initialized \|\| !frame_history_recorder) { return frame_history::performance_trend(); } return frame_history_recorder->calculate_trend(sample_count); }` | sample_count: size_t = 30) const { if (!is_initialized \|\| !frame_history_recorder) { return frame_history::performance_trend(); } return frame_history_recorder->calculate_trend(sample_count | `frame_history::performance_trend` | 获取性能趋势 |
| `return frame_history::performance_trend()` | 无 | `return` | 未提供说明 |
| `return frame_history_recorder->calculate_trend(sample_count)` | sample_count: sample_count | `return frame_history_recorder->` | 未提供说明 |
| `std::vector<frame_data> get_recent_frames(size_t count) const { if (!is_initialized \|\| !frame_history_recorder) { return std::vector<frame_data>(); } return frame_history_recorder->get_recent_frames(count); }` | count: size_t count) const { if (!is_initialized \|\| !frame_history_recorder) { return std::vector<frame_data>(); } return frame_history_recorder->get_recent_frames( | `std::vector<frame_data>` | 获取最近的帧历史 |
| `return frame_history_recorder->get_recent_frames(count)` | count: count | `return frame_history_recorder->` | 未提供说明 |
| `void reset() { statistics_collector::get_instance().reset(); if (frame_history_recorder) { frame_history_recorder->clear(); } }` | ) { statistics_collector::get_instance().reset(); if (frame_history_recorder) { frame_history_recorder->clear(: ) { statistics_collector::get_instance().reset(); if (frame_history_recorder) { frame_history_recorder->clear( | `void` | 重置统计信息 |
| `statistics_collector::get_instance().reset()` | ).reset(: ).reset( | `构造` | 未提供说明 |
| `frame_history_recorder->clear()` | 无 | `frame_history_recorder->` | 未提供说明 |
| `void print_report() const { auto stats = get_statistics(); print(MES::_inf, "\n========== 性能分析报告 =========="); print(MES::_inf, stats.to_string()); if (frame_history_recorder) { auto trend = frame_history_recorder->calculate_trend(); print(MES::_inf, "\n性能趋势:"); print(MES::_inf, " FPS趋势: " + std::to_string(trend.fps_trend)); print(MES::_inf, " 帧时间趋势: " + std::to_string(trend.frame_time_trend)); print(MES::_inf, " 绘制调用趋势: " + std::to_string(trend.draw_call_trend)); print(MES::_inf, " 内存趋势: " + std::to_string(trend.memory_trend)); print(MES::_inf, " 性能改善: " + std::string(trend.is_performance_improving ? "是" : "否")); } print(MES::_inf, "==================================\n"); }` | stats: ) const { auto = get_statistics(); print(MES::_inf, "\n========== 性能分析报告 =========: "\n========== 性能分析报告 ========= = "); print(MES::_inf, stats.to_string()); if (frame_history_recorder) { auto trend = frame_history_recorder->calculate_trend(); print(MES::_inf, "\n性能趋势:"); print(MES::_inf, " FPS趋势: " + std::to_string(trend.fps_trend)); print(MES::_inf, " 帧时间趋势: " + std::to_string(trend.frame_time_trend)); print(MES::_inf, " 绘制调用趋势: " + std::to_string(trend.draw_call_trend)); print(MES::_inf, " 内存趋势: " + std::to_string(trend.memory_trend)); print(MES::_inf, " 性能改善: " + std::string(trend.is_performance_improving ? "是" : "否")); } print(MES::_inf, "=================================: stats.to_string()); if (frame_history_recorder) { auto trend = frame_history_recorder->calculate_trend(); print(MES::_inf, "\n性能趋势:"); print(MES::_inf, " FPS趋势: " + std::to_string(trend.fps_trend)); print(MES::_inf, " 帧时间趋势: " + std::to_string(trend.frame_time_trend)); print(MES::_inf, " 绘制调用趋势: " + std::to_string(trend.draw_call_trend)); print(MES::_inf, " 内存趋势: " + std::to_string(trend.memory_trend)); print(MES::_inf, " 性能改善: " + std::string(trend.is_performance_improving ? "是" : "否")); } print(MES::_inf, "================================= = \n" | `void` | 打印性能报告 |
| `auto stats = get_statistics()` | 无 | `auto stats =` | 未提供说明 |
| `print(MES::_inf, "\n========== 性能分析报告 ==========")` | _inf: MES::, "\n========== 性能分析报告 =========: "\n========== 性能分析报告 ========= = " | `构造` | 未提供说明 |
| `print(MES::_inf, stats.to_string())` | _inf: MES::, stats.to_string(): stats.to_string() | `构造` | 未提供说明 |
| `auto trend = frame_history_recorder->calculate_trend()` | 无 | `auto trend = frame_history_recorder->` | 未提供说明 |
| `print(MES::_inf, "\n性能趋势:")` | _inf: MES::, "\n性能趋势:": "\n性能趋势:" | `构造` | 未提供说明 |
| `print(MES::_inf, " FPS趋势: " + std::to_string(trend.fps_trend))` | _inf: MES::, " FPS趋势: " + std::to_string(trend.fps_trend): " FPS趋势: " + std::to_string(trend.fps_trend) | `构造` | 未提供说明 |
| `print(MES::_inf, " 帧时间趋势: " + std::to_string(trend.frame_time_trend))` | _inf: MES::, " 帧时间趋势: " + std::to_string(trend.frame_time_trend): " 帧时间趋势: " + std::to_string(trend.frame_time_trend) | `构造` | 未提供说明 |
| `print(MES::_inf, " 绘制调用趋势: " + std::to_string(trend.draw_call_trend))` | _inf: MES::, " 绘制调用趋势: " + std::to_string(trend.draw_call_trend): " 绘制调用趋势: " + std::to_string(trend.draw_call_trend) | `构造` | 未提供说明 |
| `print(MES::_inf, " 内存趋势: " + std::to_string(trend.memory_trend))` | _inf: MES::, " 内存趋势: " + std::to_string(trend.memory_trend): " 内存趋势: " + std::to_string(trend.memory_trend) | `构造` | 未提供说明 |
| `print(MES::_inf, " 性能改善: " + std::string(trend.is_performance_improving ? "是" : "否"))` | _inf: MES::, " 性能改善: " + std::string(trend.is_performance_improving ? "是" : "否"): " 性能改善: " + std::string(trend.is_performance_improving ? "是" : "否") | `构造` | 未提供说明 |
| `print(MES::_inf, "==================================\n")` | _inf: MES::, "=================================: "================================= = \n" | `构造` | 未提供说明 |
| `bool export_report_json(const std::string& file_path) const { bool success = true; success &= statistics_collector::get_instance().export_to_json(file_path); if (frame_history_recorder) { std::string history_path = file_path; size_t dot_pos = history_path.rfind('.'); if (dot_pos != std::string::npos) { history_path.insert(dot_pos, "_history"); } else { history_path += "_history.json"; } success &= frame_history_recorder->export_to_json(history_path); } return success; }` | const std::string& file_path) const { bool success = true; success &= statistics_collector::get_instance().export_to_json(file_path); if (frame_history_recorder) { std::string history_path = file_path; size_t dot_pos = history_path.rfind('.'); if (dot_pos !: const std::string& file_path) const { bool success = true; success &= statistics_collector::get_instance().export_to_json(file_path); if (frame_history_recorder) { std::string history_path = file_path; size_t dot_pos = history_path.rfind('.'); if (dot_pos ! = std::string::npos) { history_path.insert(dot_pos, "_history"); } else { history_path += "_history.json"; } success &: "_history"); } else { history_path += "_history.json"; } success & = frame_history_recorder->export_to_json(history_path | `bool` | 导出性能报告（JSON格式） |
| `success &= statistics_collector::get_instance().export_to_json(file_path)` | file_path: ).export_to_json( | `success &=` | 未提供说明 |
| `size_t dot_pos = history_path.rfind('.')` | '.': '.' | `size_t dot_pos = history_path.` | 未提供说明 |
| `history_path.insert(dot_pos, "_history")` | dot_pos: dot_pos, "_history": "_history" | `history_path.` | 未提供说明 |
| `success &= frame_history_recorder->export_to_json(history_path)` | history_path: history_path | `success &= frame_history_recorder->` | 未提供说明 |
| `bool export_report_csv(const std::string& file_path) const { bool success = true; success &= statistics_collector::get_instance().export_to_csv(file_path); if (frame_history_recorder) { std::string history_path = file_path; size_t dot_pos = history_path.rfind('.'); if (dot_pos != std::string::npos) { history_path.insert(dot_pos, "_history"); } else { history_path += "_history.csv"; } success &= frame_history_recorder->export_to_csv(history_path); } return success; }` | const std::string& file_path) const { bool success = true; success &= statistics_collector::get_instance().export_to_csv(file_path); if (frame_history_recorder) { std::string history_path = file_path; size_t dot_pos = history_path.rfind('.'); if (dot_pos !: const std::string& file_path) const { bool success = true; success &= statistics_collector::get_instance().export_to_csv(file_path); if (frame_history_recorder) { std::string history_path = file_path; size_t dot_pos = history_path.rfind('.'); if (dot_pos ! = std::string::npos) { history_path.insert(dot_pos, "_history"); } else { history_path += "_history.csv"; } success &: "_history"); } else { history_path += "_history.csv"; } success & = frame_history_recorder->export_to_csv(history_path | `bool` | 导出性能报告（CSV格式） |
| `success &= statistics_collector::get_instance().export_to_csv(file_path)` | file_path: ).export_to_csv( | `success &=` | 未提供说明 |
| `success &= frame_history_recorder->export_to_csv(history_path)` | history_path: history_path | `success &= frame_history_recorder->` | 未提供说明 |
| `bool is_ready() const { return is_initialized; }` | 无 | `bool` | 检查是否已初始化 |
| `private: profiler() = default` | 无 | `private:` | 未提供说明 |
| `~profiler() = default` | 无 | `析构` | 未提供说明 |

### `scoped_frame_timer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~scoped_frame_timer()` | 无 | `析构` | 未提供说明 |
| `public: scoped_frame_timer() { profiler_begin_frame(); }` | ) { profiler_begin_frame(: ) { profiler_begin_frame( | `public:` | 未提供说明 |
| `profiler_begin_frame()` | 无 | `构造` | 未提供说明 |
| `profiler_end_frame()` | 无 | `构造` | 未提供说明 |

### `scoped_gpu_timer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~scoped_gpu_timer()` | 无 | `析构` | 未提供说明 |
| `public: scoped_gpu_timer(size_t timer_id) : timer_id(timer_id) { profiler_begin_gpu_timer(timer_id); }` | timer_id: size_t timer_id) : timer_id(timer_id) { profiler_begin_gpu_timer( | `public:` | 未提供说明 |
| `profiler_begin_gpu_timer(timer_id)` | timer_id: timer_id | `构造` | 未提供说明 |
| `profiler_end_gpu_timer(timer_id)` | timer_id: timer_id | `构造` | 未提供说明 |
| `double get_time_ms() const { return get_gpu_timer_result(timer_id); }` | timer_id: ) const { return get_gpu_timer_result( | `double` | 未提供说明 |
| `return get_gpu_timer_result(timer_id)` | timer_id: timer_id | `return` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void init_profiler(const profiler_config& config = profiler_config())` | config: const profiler_config& = profiler_config() | `void` | RHI性能分析器主头文件 |
| `void shutdown_profiler()` | 无 | `void` | RHI性能分析器主头文件 |
| `void profiler_begin_frame()` | 无 | `void` | RHI性能分析器主头文件 |
| `void profiler_end_frame()` | 无 | `void` | RHI性能分析器主头文件 |
| `size_t create_gpu_timer(const std::string& name)` | name: const std::string& | `size_t` | RHI性能分析器主头文件 |
| `void profiler_begin_gpu_timer(size_t timer_id)` | timer_id: size_t | `void` | RHI性能分析器主头文件 |
| `void profiler_end_gpu_timer(size_t timer_id)` | timer_id: size_t | `void` | RHI性能分析器主头文件 |
| `double get_gpu_timer_result(size_t timer_id)` | timer_id: size_t | `double` | RHI性能分析器主头文件 |
| `void profiler_record_draw(uint32_t vertex_count, uint32_t instance_count = 1)` | vertex_count: uint32_t, instance_count: uint32_t = 1 | `void` | RHI性能分析器主头文件 |
| `void profiler_record_indexed_draw(uint32_t index_count, uint32_t instance_count = 1)` | index_count: uint32_t, instance_count: uint32_t = 1 | `void` | RHI性能分析器主头文件 |
| `render_statistics get_profiler_stats()` | 无 | `render_statistics` | RHI性能分析器主头文件 |
| `void print_profiler_report()` | 无 | `void` | RHI性能分析器主头文件 |
| `void reset_profiler()` | 无 | `void` | RHI性能分析器主头文件 |
| `bool export_profiler_json(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI性能分析器主头文件 |
| `bool export_profiler_csv(const std::string& file_path)` | file_path: const std::string& | `bool` | RHI性能分析器主头文件 |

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


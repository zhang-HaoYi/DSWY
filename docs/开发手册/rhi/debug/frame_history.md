# frame_history

> 模块文件：`include/rhi/debug/frame_history.h`（声明） / 无独立 `.cpp`
> 职责：定义 frame_data、frame_history、performance_trend 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

> **R1b 起：关闭态整头消失。** 本头受整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 —— `DSWY_RHI_DEBUG_ENABLE=0` 时
> 本模块的类型 / 函数 / 字符串**全部不存在**（C3 关闭态零成本），包含本头的 TU 在关闭态下只拿到宏层。
> 例外：`perf_timeline.h` **不做**整头包裹，它由自有开关 `DSWY_PERF_TIMELINE` 控制（T1 契约，且被
> `dx12_perf_timeline.h` / `dx12_backend_register.cpp` / `profile_layer.cpp` 真实包含）。
> 运行期级别 `debug_level` 与 `RHI_TRACE` 宏在**两态都存在**，定义点见 [rhi_debug_config](rhi_debug_config.md)。
> **R1b 依赖修正：** 本头经 `statistics.h` 使用 `cpu_timer` / `frame_time_recorder`，来源是
> [metrics_timer](metrics_timer.md)（无 GL 依赖），不再经 `gpu_timer.h` 拖进 `GL/glew.h`。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/debug/frame_history.h` 的职责是：定义 frame_data、frame_history、performance_trend 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `frame_data` | 单帧数据 | 具体后端或调用方按接口使用 |
| `frame_history` | 帧历史记录器 | 具体后端或调用方按接口使用 |
| `performance_trend` | 计算性能趋势 | 具体后端或调用方按接口使用 |

设计要点：

- `frame_data`：单帧数据
- `frame_history`：帧历史记录器
- `performance_trend`：计算性能趋势

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/frame_history.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `statistics.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `deque` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `sstream` | 由源码声明引入 |
| `#include` | `fstream` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `chrono` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `struct frame_data`

单帧数据

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `frame_index` | `uint64_t` | `见定义` | 未提供说明 |
| `frame_time_ms` | `double` | `见定义` | 未提供说明 |
| `gpu_time_ms` | `double` | `见定义` | 未提供说明 |
| `cpu_time_ms` | `double` | `见定义` | 未提供说明 |
| `draw_calls` | `uint64_t` | `见定义` | 未提供说明 |
| `triangle_count` | `uint64_t` | `见定义` | 未提供说明 |
| `memory_bytes` | `uint64_t` | `见定义` | 未提供说明 |
| `timestamp` | `std::chrono::system_clock::time_point` | `见定义` | 未提供说明 |

### `class frame_history`

帧历史记录器

无公开字段。

### `struct performance_trend`

计算性能趋势

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `fps_trend` | `double` | `见定义` | FPS趋势（正数表示上升，负数表示下降） |
| `frame_time_trend` | `double` | `见定义` | 帧时间趋势 |
| `draw_call_trend` | `double` | `见定义` | 绘制调用趋势 |
| `memory_trend` | `double` | `见定义` | 内存使用趋势 |
| `is_performance_improving` | `bool` | `见定义` | 性能是否在改善 |

## 4. API 参考

### `frame_data`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `frame_data() : frame_index(0) , frame_time_ms(0.0) , gpu_time_ms(0.0) , cpu_time_ms(0.0) , draw_calls(0) , triangle_count(0) , memory_bytes(0) , timestamp(std::chrono::system_clock::now())` | ) : frame_index(0) , frame_time_ms(0.0) , gpu_time_ms(0.0) , cpu_time_ms(0.0) , draw_calls(0) , triangle_count(0) , memory_bytes(0) , timestamp(std::chrono::system_clock::now(): ) : frame_index(0) , frame_time_ms(0.0) , gpu_time_ms(0.0) , cpu_time_ms(0.0) , draw_calls(0) , triangle_count(0) , memory_bytes(0) , timestamp(std::chrono::system_clock::now() | `构造` | 未提供说明 |
| `std::string to_json() const` | 无 | `std::string` | 转换为JSON格式 |
| `std::string to_json() const { auto time_t = std::chrono::system_clock::to_time_t(timestamp); std::tm tm{}; #ifdef _WIN32 localtime_s(&tm, &time_t); #else localtime_r(&time_t, &tm); #endif char time_str[64]; strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm); std::ostringstream oss; oss << " {\n"; oss << " \"frame_index\": " << frame_index << ",\n"; oss << " \"frame_time_ms\": " << frame_time_ms << ",\n"; oss << " \"gpu_time_ms\": " << gpu_time_ms << ",\n"; oss << " \"cpu_time_ms\": " << cpu_time_ms << ",\n"; oss << " \"draw_calls\": " << draw_calls << ",\n"; oss << " \"triangle_count\": " << triangle_count << ",\n"; oss << " \"memory_bytes\": " << memory_bytes << ",\n"; oss << " \"timestamp\": \"" << time_str << "\"\n"; oss << " }"; return oss.str(); }` | time_t: ) const { auto = std::chrono::system_clock::to_time_t(timestamp); std::tm tm{}; #ifdef _WIN32 localtime_s(&tm, time_t: &time_t); #else localtime_r(&, time_str: &tm); #endif char time_str[64]; strftime(, sizeof(time_str): sizeof(time_str), "%Y-%m-%d %H:%M:%S": "%Y-%m-%d %H:%M:%S", &tm); std::ostringstream oss; oss << " {\n"; oss << " \"frame_index\": " << frame_index << ",\n"; oss << " \"frame_time_ms\": " << frame_time_ms << ",\n"; oss << " \"gpu_time_ms\": " << gpu_time_ms << ",\n"; oss << " \"cpu_time_ms\": " << cpu_time_ms << ",\n"; oss << " \"draw_calls\": " << draw_calls << ",\n"; oss << " \"triangle_count\": " << triangle_count << ",\n"; oss << " \"memory_bytes\": " << memory_bytes << ",\n"; oss << " \"timestamp\": \"" << time_str << "\"\n"; oss << " }"; return oss.str(: &tm); std::ostringstream oss; oss << " {\n"; oss << " \"frame_index\": " << frame_index << ",\n"; oss << " \"frame_time_ms\": " << frame_time_ms << ",\n"; oss << " \"gpu_time_ms\": " << gpu_time_ms << ",\n"; oss << " \"cpu_time_ms\": " << cpu_time_ms << ",\n"; oss << " \"draw_calls\": " << draw_calls << ",\n"; oss << " \"triangle_count\": " << triangle_count << ",\n"; oss << " \"memory_bytes\": " << memory_bytes << ",\n"; oss << " \"timestamp\": \"" << time_str << "\"\n"; oss << " }"; return oss.str( | `std::string` | 转换为JSON格式 |
| `auto time_t = std::chrono::system_clock::to_time_t(timestamp)` | timestamp: timestamp | `auto time_t =` | 未提供说明 |
| `#ifdef _WIN32 localtime_s(&tm, &time_t)` | tm: &, time_t: & | `#ifdef _WIN32` | 未提供说明 |
| `#else localtime_r(&time_t, &tm)` | time_t: &, tm: & | `#else` | 未提供说明 |
| `strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm)` | time_str: time_str, sizeof(time_str): sizeof(time_str), "%Y-%m-%d %H:%M:%S": "%Y-%m-%d %H:%M:%S", tm: & | `构造` | 未提供说明 |
| `return oss.str()` | 无 | `return oss.` | 未提供说明 |

### `frame_history`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void record_frame(const render_statistics& stats)` | stats: const render_statistics& | `void` | 记录一帧 |
| `std::vector<frame_data> get_all_frames() const` | 无 | `std::vector<frame_data>` | 获取所有帧数据 |
| `public: frame_history(size_t max_frames = 300) : max_frame_count(max_frames) , current_frame_index(0) {}` | max_frames: size_t = 300) : max_frame_count(max_frames) , current_frame_index(0 | `public:` | 未提供说明 |
| `void record_frame(const render_statistics& stats) { std::lock_guard<std::mutex> lock(history_mutex); frame_data frame; frame.frame_index = current_frame_index++; frame.frame_time_ms = stats.average_frame_time_ms; frame.gpu_time_ms = stats.gpu_time_ms; frame.cpu_time_ms = stats.cpu_time_ms; frame.draw_calls = stats.draw_calls_per_frame; frame.triangle_count = stats.triangle_count; frame.memory_bytes = stats.total_memory; frame.timestamp = std::chrono::system_clock::now(); frames.push_back(frame); if (frames.size() > max_frame_count) { frames.pop_front(); } }` | timestamp: const render_statistics& stats) { std::lock_guard<std::mutex> lock(history_mutex); frame_data frame; frame.frame_index = current_frame_index++; frame.frame_time_ms = stats.average_frame_time_ms; frame.gpu_time_ms = stats.gpu_time_ms; frame.cpu_time_ms = stats.cpu_time_ms; frame.draw_calls = stats.draw_calls_per_frame; frame.triangle_count = stats.triangle_count; frame.memory_bytes = stats.total_memory; frame. = std::chrono::system_clock::now(); frames.push_back(frame); if (frames.size() > max_frame_count) { frames.pop_front( | `void` | 记录一帧 |
| `std::lock_guard<std::mutex> lock(history_mutex)` | history_mutex: history_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `frame.timestamp = std::chrono::system_clock::now()` | 无 | `frame.timestamp =` | 未提供说明 |
| `frames.push_back(frame)` | frame: frame | `frames.` | 未提供说明 |
| `frames.pop_front()` | 无 | `frames.` | 未提供说明 |
| `std::vector<frame_data> get_recent_frames(size_t count) const { std::lock_guard<std::mutex> lock(history_mutex); std::vector<frame_data> result; size_t start_index = (frames.size() > count) ? (frames.size() - count) : 0; for (size_t i = start_index; i < frames.size(); ++i) { result.push_back(frames[i]); } return result; }` | i: size_t count) const { std::lock_guard<std::mutex> lock(history_mutex); std::vector<frame_data> result; size_t start_index = (frames.size() > count) ? (frames.size() - count) : 0; for (size_t = start_index; i < frames.size(); ++i) { result.push_back(frames[i] | `std::vector<frame_data>` | 获取最近的帧数据 |
| `i < frames.size()` | 无 | `i < frames.` | 未提供说明 |
| `result.push_back(frames[i])` | frames: frames[i] | `result.` | 未提供说明 |
| `std::vector<frame_data> get_all_frames() const { std::lock_guard<std::mutex> lock(history_mutex); return std::vector<frame_data>(frames.begin(), frames.end()); }` | ) const { std::lock_guard<std::mutex> lock(history_mutex); return std::vector<frame_data>(frames.begin(): ) const { std::lock_guard<std::mutex> lock(history_mutex); return std::vector<frame_data>(frames.begin(), frames.end(): frames.end() | `std::vector<frame_data>` | 获取所有帧数据 |
| `size_t get_frame_count() const { std::lock_guard<std::mutex> lock(history_mutex); return frames.size(); }` | ) const { std::lock_guard<std::mutex> lock(history_mutex); return frames.size(: ) const { std::lock_guard<std::mutex> lock(history_mutex); return frames.size( | `size_t` | 获取帧数量 |
| `void clear() { std::lock_guard<std::mutex> lock(history_mutex); frames.clear(); current_frame_index = 0; }` | ) { std::lock_guard<std::mutex> lock(history_mutex); frames.clear(: ) { std::lock_guard<std::mutex> lock(history_mutex); frames.clear( | `void` | 清空历史记录 |
| `frames.clear()` | 无 | `frames.` | 未提供说明 |
| `bool export_to_json(const std::string& file_path) const { std::lock_guard<std::mutex> lock(history_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << "{\n"; file << " \"frame_history\": [\n"; for (size_t i = 0; i < frames.size(); ++i) { file << frames[i].to_json(); if (i < frames.size() - 1) { file << ","; } file << "\n"; } file << " ]\n"; file << "}\n"; file.close(); print(MES::_inf, "帧历史已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(history_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, i: "无法打开文件: " + file_path); return false; } file << "{\n"; file << " \"frame_history\": [\n"; for (size_t = 0; i < frames.size(); ++i) { file << frames[i].to_json(); if (i < frames.size() - 1) { file << ","; } file << "\n"; } file << " ]\n"; file << "}\n"; file.close(); print(MES::_inf, "帧历史已导出到: " + file_path | `bool` | 导出为JSON文件 |
| `std::ofstream file(file_path)` | file_path: file_path | `std::ofstream` | 未提供说明 |
| `print(MES::_err, "无法打开文件: " + file_path)` | _err: MES::, file_path: "无法打开文件: " + | `构造` | 未提供说明 |
| `file << frames[i].to_json()` | 无 | `file << frames[i].` | 未提供说明 |
| `file.close()` | 无 | `file.` | 未提供说明 |
| `print(MES::_inf, "帧历史已导出到: " + file_path)` | _inf: MES::, file_path: "帧历史已导出到: " + | `构造` | 未提供说明 |
| `bool export_to_csv(const std::string& file_path) const { std::lock_guard<std::mutex> lock(history_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << "frame_index,frame_time_ms,gpu_time_ms,cpu_time_ms," << "draw_calls,triangle_count,memory_bytes,timestamp\n"; for (const auto& frame : frames) { auto time_t = std::chrono::system_clock::to_time_t(frame.timestamp); std::tm tm{}; #ifdef _WIN32 localtime_s(&tm, &time_t); #else localtime_r(&time_t, &tm); #endif char time_str[64]; strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm); file << frame.frame_index << "," << frame.frame_time_ms << "," << frame.gpu_time_ms << "," << frame.cpu_time_ms << "," << frame.draw_calls << "," << frame.triangle_count << "," << frame.memory_bytes << "," << time_str << "\n"; } file.close(); print(MES::_inf, "帧历史已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(history_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, time_t: "无法打开文件: " + file_path); return false; } file << "frame_index,frame_time_ms,gpu_time_ms,cpu_time_ms," << "draw_calls,triangle_count,memory_bytes,timestamp\n"; for (const auto& frame : frames) { auto = std::chrono::system_clock::to_time_t(frame.timestamp); std::tm tm{}; #ifdef _WIN32 localtime_s(&tm, &time_t); #else localtime_r(&time_t, &tm); #endif char time_str[64]; strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm); file << frame.frame_index << "," << frame.frame_time_ms << "," << frame.gpu_time_ms << "," << frame.cpu_time_ms << "," << frame.draw_calls << "," << frame.triangle_count << "," << frame.memory_bytes << "," << time_str << "\n"; } file.close(); print(MES::_inf, "帧历史已导出到: " + file_path | `bool` | 导出为CSV文件 |
| `auto time_t = std::chrono::system_clock::to_time_t(frame.timestamp)` | timestamp: frame. | `auto time_t =` | 未提供说明 |
| `#ifdef _WIN32 localtime_s(&tm, &time_t)` | tm: &, time_t: & | `#ifdef _WIN32` | 未提供说明 |
| `#else localtime_r(&time_t, &tm)` | time_t: &, tm: & | `#else` | 未提供说明 |
| `strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm)` | time_str: time_str, sizeof(time_str): sizeof(time_str), "%Y-%m-%d %H:%M:%S": "%Y-%m-%d %H:%M:%S", tm: & | `构造` | 未提供说明 |
| `performance_trend calculate_trend(size_t sample_count = 30) const { std::lock_guard<std::mutex> lock(history_mutex); performance_trend trend = {}; if (frames.size() < 2) { return trend; } size_t start_index = (frames.size() > sample_count) ? (frames.size() - sample_count) : 0; size_t count = frames.size() - start_index; if (count < 2) { return trend; } size_t mid = start_index + count / 2; double first_half_fps = 0.0; double second_half_fps = 0.0; double first_half_frame_time = 0.0; double second_half_frame_time = 0.0; double first_half_draw_calls = 0.0; double second_half_draw_calls = 0.0; double first_half_memory = 0.0; double second_half_memory = 0.0; size_t first_count = 0; size_t second_count = 0; for (size_t i = start_index; i < frames.size(); ++i) { double fps = (frames[i].frame_time_ms > 0.0) ? (1000.0 / frames[i].frame_time_ms) : 0.0; if (i < mid) { first_half_fps += fps; first_half_frame_time += frames[i].frame_time_ms; first_half_draw_calls += static_cast<double>(frames[i].draw_calls); first_half_memory += static_cast<double>(frames[i].memory_bytes); first_count++; } else { second_half_fps += fps; second_half_frame_time += frames[i].frame_time_ms; second_half_draw_calls += static_cast<double>(frames[i].draw_calls); second_half_memory += static_cast<double>(frames[i].memory_bytes); second_count++; } } if (first_count > 0 && second_count > 0) { first_half_fps /= first_count; second_half_fps /= first_count; first_half_frame_time /= first_count; second_half_frame_time /= second_count; first_half_draw_calls /= first_count; second_half_draw_calls /= second_count; first_half_memory /= first_count; second_half_memory /= second_count; trend.fps_trend = second_half_fps - first_half_fps; trend.frame_time_trend = second_half_frame_time - first_half_frame_time; trend.draw_call_trend = second_half_draw_calls - first_half_draw_calls; trend.memory_trend = second_half_memory - first_half_memory; trend.is_performance_improving = (trend.fps_trend > 0) && (trend.frame_time_trend < 0); } return trend; }` | is_performance_improving: size_t sample_count = 30) const { std::lock_guard<std::mutex> lock(history_mutex); performance_trend trend = {}; if (frames.size() < 2) { return trend; } size_t start_index = (frames.size() > sample_count) ? (frames.size() - sample_count) : 0; size_t count = frames.size() - start_index; if (count < 2) { return trend; } size_t mid = start_index + count / 2; double first_half_fps = 0.0; double second_half_fps = 0.0; double first_half_frame_time = 0.0; double second_half_frame_time = 0.0; double first_half_draw_calls = 0.0; double second_half_draw_calls = 0.0; double first_half_memory = 0.0; double second_half_memory = 0.0; size_t first_count = 0; size_t second_count = 0; for (size_t i = start_index; i < frames.size(); ++i) { double fps = (frames[i].frame_time_ms > 0.0) ? (1000.0 / frames[i].frame_time_ms) : 0.0; if (i < mid) { first_half_fps += fps; first_half_frame_time += frames[i].frame_time_ms; first_half_draw_calls += static_cast<double>(frames[i].draw_calls); first_half_memory += static_cast<double>(frames[i].memory_bytes); first_count++; } else { second_half_fps += fps; second_half_frame_time += frames[i].frame_time_ms; second_half_draw_calls += static_cast<double>(frames[i].draw_calls); second_half_memory += static_cast<double>(frames[i].memory_bytes); second_count++; } } if (first_count > 0 && second_count > 0) { first_half_fps /= first_count; second_half_fps /= first_count; first_half_frame_time /= first_count; second_half_frame_time /= second_count; first_half_draw_calls /= first_count; second_half_draw_calls /= second_count; first_half_memory /= first_count; second_half_memory /= second_count; trend.fps_trend = second_half_fps - first_half_fps; trend.frame_time_trend = second_half_frame_time - first_half_frame_time; trend.draw_call_trend = second_half_draw_calls - first_half_draw_calls; trend.memory_trend = second_half_memory - first_half_memory; trend. = (trend.fps_trend > 0) && (trend.frame_time_trend < 0 | `performance_trend` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void record_frame_to_history(const render_statistics& stats)` | stats: const render_statistics& | `void` | 帧历史记录 |
| `void export_frame_history_json(const std::string& file_path)` | file_path: const std::string& | `void` | 帧历史记录 |
| `void export_frame_history_csv(const std::string& file_path)` | file_path: const std::string& | `void` | 帧历史记录 |
| `void clear_frame_history()` | 无 | `void` | 帧历史记录 |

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


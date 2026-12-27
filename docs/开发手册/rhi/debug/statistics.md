# statistics

> 模块文件：`include/rhi/debug/statistics.h`（声明） / 无独立 `.cpp`
> 职责：定义 render_statistics、statistics_collector 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

> **R1b 起：关闭态整头消失。** 本头受整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 —— `DSWY_RHI_DEBUG_ENABLE=0` 时
> 本模块的类型 / 函数 / 字符串**全部不存在**（C3 关闭态零成本），包含本头的 TU 在关闭态下只拿到宏层。
> 例外：`perf_timeline.h` **不做**整头包裹，它由自有开关 `DSWY_PERF_TIMELINE` 控制（T1 契约，且被
> `dx12_perf_timeline.h` / `dx12_backend_register.cpp` / `profile_layer.cpp` 真实包含）。
> 运行期级别 `debug_level` 与 `RHI_TRACE` 宏在**两态都存在**，定义点见 [rhi_debug_config](rhi_debug_config.md)。
> **R1b 依赖修正：** `cpu_timer` / `frame_time_recorder` 现来自 [metrics_timer](metrics_timer.md)
> （原先缺失 ⇒ 实测 `C3646 frame_timer` 等 13 条错误；直接补 `gpu_timer.h` 会把 GL 依赖传染进统计类）。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/debug/statistics.h` 的职责是：定义 render_statistics、statistics_collector 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `render_statistics` | 渲染统计信息 | 具体后端或调用方按接口使用 |
| `statistics_collector` | 统计数据收集器（单例模式） | 具体后端或调用方按接口使用 |

设计要点：

- `render_statistics`：渲染统计信息
- `statistics_collector`：统计数据收集器（单例模式）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/statistics.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `sstream` | 由源码声明引入 |
| `#include` | `fstream` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `struct render_statistics`

渲染统计信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `frame_count` | `uint64_t` | `0` | 帧统计 |
| `current_fps` | `double` | `0.0` | 未提供说明 |
| `average_fps` | `double` | `0.0` | 未提供说明 |
| `min_frame_time_ms` | `double` | `0.0` | 未提供说明 |
| `max_frame_time_ms` | `double` | `0.0` | 未提供说明 |
| `average_frame_time_ms` | `double` | `0.0` | 未提供说明 |
| `draw_calls` | `uint64_t` | `0` | 绘制调用统计 |
| `draw_calls_per_frame` | `uint64_t` | `0` | 未提供说明 |
| `indexed_draw_calls` | `uint64_t` | `0` | 未提供说明 |
| `instanced_draw_calls` | `uint64_t` | `0` | 未提供说明 |
| `triangle_count` | `uint64_t` | `0` | 几何统计 |
| `vertex_count` | `uint64_t` | `0` | 未提供说明 |
| `index_count` | `uint64_t` | `0` | 未提供说明 |
| `buffer_count` | `uint64_t` | `0` | 资源统计 |
| `texture_count` | `uint64_t` | `0` | 未提供说明 |
| `shader_count` | `uint64_t` | `0` | 未提供说明 |
| `pipeline_count` | `uint64_t` | `0` | 未提供说明 |
| `framebuffer_count` | `uint64_t` | `0` | 未提供说明 |
| `buffer_memory` | `uint64_t` | `0` | 内存统计（字节） |
| `texture_memory` | `uint64_t` | `0` | 未提供说明 |
| `total_memory` | `uint64_t` | `0` | 未提供说明 |
| `gpu_time_ms` | `double` | `0.0` | GPU时间统计 |
| `cpu_time_ms` | `double` | `0.0` | 未提供说明 |

### `class statistics_collector`

统计数据收集器（单例模式）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `gpu_time_ms` | `current_stats.` | `time_ms` | 未提供说明 |
| `cpu_time_ms` | `current_stats.` | `time_ms` | 未提供说明 |
| `current_stats` | `return` | `见定义` | 重置每帧统计 |

## 4. API 参考

### `render_statistics`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void reset()` | 无 | `void` | 重置统计 |
| `std::string to_string() const` | 无 | `std::string` | 转换为字符串 |
| `std::string to_string() const { std::ostringstream oss; oss << "=== 渲染统计信息 ===\n"; oss << "帧统计:\n"; oss << " 总帧数: " << frame_count << "\n"; oss << " 当前FPS: " << current_fps << "\n"; oss << " 平均FPS: " << average_fps << "\n"; oss << " 帧时间: " << average_frame_time_ms << " ms\n"; oss << " 最小帧时间: " << min_frame_time_ms << " ms\n"; oss << " 最大帧时间: " << max_frame_time_ms << " ms\n"; oss << "\n绘制调用:\n"; oss << " 总绘制调用: " << draw_calls << "\n"; oss << " 每帧绘制调用: " << draw_calls_per_frame << "\n"; oss << " 索引绘制调用: " << indexed_draw_calls << "\n"; oss << " 实例绘制调用: " << instanced_draw_calls << "\n"; oss << "\n几何统计:\n"; oss << " 三角形数量: " << triangle_count << "\n"; oss << " 顶点数量: " << vertex_count << "\n"; oss << " 索引数量: " << index_count << "\n"; oss << "\n资源统计:\n"; oss << " 缓冲区: " << buffer_count << "\n"; oss << " 纹理: " << texture_count << "\n"; oss << " 着色器: " << shader_count << "\n"; oss << " 管线: " << pipeline_count << "\n"; oss << " 帧缓冲区: " << framebuffer_count << "\n"; oss << "\n内存统计:\n"; oss << " 缓冲区内存: " << (buffer_memory / 1024.0 / 1024.0) << " MB\n"; oss << " 纹理内存: " << (texture_memory / 1024.0 / 1024.0) << " MB\n"; oss << " 总内存: " << (total_memory / 1024.0 / 1024.0) << " MB\n"; oss << "\n时间统计:\n"; oss << " GPU时间: " << gpu_time_ms << " ms\n"; oss << " CPU时间: " << cpu_time_ms << " ms\n"; return oss.str(); }` | ) const { std::ostringstream oss; oss << "=== 渲染统计信息 ==: ) const { std::ostringstream oss; oss << "=== 渲染统计信息 == = \n"; oss << "帧统计:\n"; oss << " 总帧数: " << frame_count << "\n"; oss << " 当前FPS: " << current_fps << "\n"; oss << " 平均FPS: " << average_fps << "\n"; oss << " 帧时间: " << average_frame_time_ms << " ms\n"; oss << " 最小帧时间: " << min_frame_time_ms << " ms\n"; oss << " 最大帧时间: " << max_frame_time_ms << " ms\n"; oss << "\n绘制调用:\n"; oss << " 总绘制调用: " << draw_calls << "\n"; oss << " 每帧绘制调用: " << draw_calls_per_frame << "\n"; oss << " 索引绘制调用: " << indexed_draw_calls << "\n"; oss << " 实例绘制调用: " << instanced_draw_calls << "\n"; oss << "\n几何统计:\n"; oss << " 三角形数量: " << triangle_count << "\n"; oss << " 顶点数量: " << vertex_count << "\n"; oss << " 索引数量: " << index_count << "\n"; oss << "\n资源统计:\n"; oss << " 缓冲区: " << buffer_count << "\n"; oss << " 纹理: " << texture_count << "\n"; oss << " 着色器: " << shader_count << "\n"; oss << " 管线: " << pipeline_count << "\n"; oss << " 帧缓冲区: " << framebuffer_count << "\n"; oss << "\n内存统计:\n"; oss << " 缓冲区内存: " << (buffer_memory / 1024.0 / 1024.0) << " MB\n"; oss << " 纹理内存: " << (texture_memory / 1024.0 / 1024.0) << " MB\n"; oss << " 总内存: " << (total_memory / 1024.0 / 1024.0) << " MB\n"; oss << "\n时间统计:\n"; oss << " GPU时间: " << gpu_time_ms << " ms\n"; oss << " CPU时间: " << cpu_time_ms << " ms\n"; return oss.str( | `std::string` | 转换为字符串 |
| `return oss.str()` | 无 | `return oss.` | 未提供说明 |
| `std::string to_json() const { std::ostringstream oss; oss << "{\n"; oss << " \"frame_statistics\": {\n"; oss << " \"frame_count\": " << frame_count << ",\n"; oss << " \"current_fps\": " << current_fps << ",\n"; oss << " \"average_fps\": " << average_fps << ",\n"; oss << " \"average_frame_time_ms\": " << average_frame_time_ms << ",\n"; oss << " \"min_frame_time_ms\": " << min_frame_time_ms << ",\n"; oss << " \"max_frame_time_ms\": " << max_frame_time_ms << "\n"; oss << " },\n"; oss << " \"draw_statistics\": {\n"; oss << " \"draw_calls\": " << draw_calls << ",\n"; oss << " \"draw_calls_per_frame\": " << draw_calls_per_frame << ",\n"; oss << " \"indexed_draw_calls\": " << indexed_draw_calls << ",\n"; oss << " \"instanced_draw_calls\": " << instanced_draw_calls << "\n"; oss << " },\n"; oss << " \"geometry_statistics\": {\n"; oss << " \"triangle_count\": " << triangle_count << ",\n"; oss << " \"vertex_count\": " << vertex_count << ",\n"; oss << " \"index_count\": " << index_count << "\n"; oss << " },\n"; oss << " \"resource_statistics\": {\n"; oss << " \"buffer_count\": " << buffer_count << ",\n"; oss << " \"texture_count\": " << texture_count << ",\n"; oss << " \"shader_count\": " << shader_count << ",\n"; oss << " \"pipeline_count\": " << pipeline_count << ",\n"; oss << " \"framebuffer_count\": " << framebuffer_count << "\n"; oss << " },\n"; oss << " \"memory_statistics\": {\n"; oss << " \"buffer_memory_bytes\": " << buffer_memory << ",\n"; oss << " \"texture_memory_bytes\": " << texture_memory << ",\n"; oss << " \"total_memory_bytes\": " << total_memory << "\n"; oss << " },\n"; oss << " \"time_statistics\": {\n"; oss << " \"gpu_time_ms\": " << gpu_time_ms << ",\n"; oss << " \"cpu_time_ms\": " << cpu_time_ms << "\n"; oss << " }\n"; oss << "}"; return oss.str(); }` | ) const { std::ostringstream oss; oss << "{\n"; oss << " \"frame_statistics\": {\n"; oss << " \"frame_count\": " << frame_count << ",\n"; oss << " \"current_fps\": " << current_fps << ",\n"; oss << " \"average_fps\": " << average_fps << ",\n"; oss << " \"average_frame_time_ms\": " << average_frame_time_ms << ",\n"; oss << " \"min_frame_time_ms\": " << min_frame_time_ms << ",\n"; oss << " \"max_frame_time_ms\": " << max_frame_time_ms << "\n"; oss << " },\n"; oss << " \"draw_statistics\": {\n"; oss << " \"draw_calls\": " << draw_calls << ",\n"; oss << " \"draw_calls_per_frame\": " << draw_calls_per_frame << ",\n"; oss << " \"indexed_draw_calls\": " << indexed_draw_calls << ",\n"; oss << " \"instanced_draw_calls\": " << instanced_draw_calls << "\n"; oss << " },\n"; oss << " \"geometry_statistics\": {\n"; oss << " \"triangle_count\": " << triangle_count << ",\n"; oss << " \"vertex_count\": " << vertex_count << ",\n"; oss << " \"index_count\": " << index_count << "\n"; oss << " },\n"; oss << " \"resource_statistics\": {\n"; oss << " \"buffer_count\": " << buffer_count << ",\n"; oss << " \"texture_count\": " << texture_count << ",\n"; oss << " \"shader_count\": " << shader_count << ",\n"; oss << " \"pipeline_count\": " << pipeline_count << ",\n"; oss << " \"framebuffer_count\": " << framebuffer_count << "\n"; oss << " },\n"; oss << " \"memory_statistics\": {\n"; oss << " \"buffer_memory_bytes\": " << buffer_memory << ",\n"; oss << " \"texture_memory_bytes\": " << texture_memory << ",\n"; oss << " \"total_memory_bytes\": " << total_memory << "\n"; oss << " },\n"; oss << " \"time_statistics\": {\n"; oss << " \"gpu_time_ms\": " << gpu_time_ms << ",\n"; oss << " \"cpu_time_ms\": " << cpu_time_ms << "\n"; oss << " }\n"; oss << "}"; return oss.str(: ) const { std::ostringstream oss; oss << "{\n"; oss << " \"frame_statistics\": {\n"; oss << " \"frame_count\": " << frame_count << ",\n"; oss << " \"current_fps\": " << current_fps << ",\n"; oss << " \"average_fps\": " << average_fps << ",\n"; oss << " \"average_frame_time_ms\": " << average_frame_time_ms << ",\n"; oss << " \"min_frame_time_ms\": " << min_frame_time_ms << ",\n"; oss << " \"max_frame_time_ms\": " << max_frame_time_ms << "\n"; oss << " },\n"; oss << " \"draw_statistics\": {\n"; oss << " \"draw_calls\": " << draw_calls << ",\n"; oss << " \"draw_calls_per_frame\": " << draw_calls_per_frame << ",\n"; oss << " \"indexed_draw_calls\": " << indexed_draw_calls << ",\n"; oss << " \"instanced_draw_calls\": " << instanced_draw_calls << "\n"; oss << " },\n"; oss << " \"geometry_statistics\": {\n"; oss << " \"triangle_count\": " << triangle_count << ",\n"; oss << " \"vertex_count\": " << vertex_count << ",\n"; oss << " \"index_count\": " << index_count << "\n"; oss << " },\n"; oss << " \"resource_statistics\": {\n"; oss << " \"buffer_count\": " << buffer_count << ",\n"; oss << " \"texture_count\": " << texture_count << ",\n"; oss << " \"shader_count\": " << shader_count << ",\n"; oss << " \"pipeline_count\": " << pipeline_count << ",\n"; oss << " \"framebuffer_count\": " << framebuffer_count << "\n"; oss << " },\n"; oss << " \"memory_statistics\": {\n"; oss << " \"buffer_memory_bytes\": " << buffer_memory << ",\n"; oss << " \"texture_memory_bytes\": " << texture_memory << ",\n"; oss << " \"total_memory_bytes\": " << total_memory << "\n"; oss << " },\n"; oss << " \"time_statistics\": {\n"; oss << " \"gpu_time_ms\": " << gpu_time_ms << ",\n"; oss << " \"cpu_time_ms\": " << cpu_time_ms << "\n"; oss << " }\n"; oss << "}"; return oss.str( | `std::string` | 转换为JSON格式 |
| `std::string to_csv() const { std::ostringstream oss; oss << "frame_count,current_fps,average_fps,average_frame_time_ms," << "min_frame_time_ms,max_frame_time_ms,draw_calls,draw_calls_per_frame," << "indexed_draw_calls,instanced_draw_calls,triangle_count,vertex_count," << "index_count,buffer_count,texture_count,shader_count,pipeline_count," << "framebuffer_count,buffer_memory,texture_memory,total_memory," << "gpu_time_ms,cpu_time_ms\n"; oss << frame_count << "," << current_fps << "," << average_fps << "," << average_frame_time_ms << "," << min_frame_time_ms << "," << max_frame_time_ms << "," << draw_calls << "," << draw_calls_per_frame << "," << indexed_draw_calls << "," << instanced_draw_calls << "," << triangle_count << "," << vertex_count << "," << index_count << "," << buffer_count << "," << texture_count << "," << shader_count << "," << pipeline_count << "," << framebuffer_count << "," << buffer_memory << "," << texture_memory << "," << total_memory << "," << gpu_time_ms << "," << cpu_time_ms << "\n"; return oss.str(); }` | ) const { std::ostringstream oss; oss << "frame_count,current_fps,average_fps,average_frame_time_ms," << "min_frame_time_ms,max_frame_time_ms,draw_calls,draw_calls_per_frame," << "indexed_draw_calls,instanced_draw_calls,triangle_count,vertex_count," << "index_count,buffer_count,texture_count,shader_count,pipeline_count," << "framebuffer_count,buffer_memory,texture_memory,total_memory," << "gpu_time_ms,cpu_time_ms\n"; oss << frame_count << "," << current_fps << "," << average_fps << "," << average_frame_time_ms << "," << min_frame_time_ms << "," << max_frame_time_ms << "," << draw_calls << "," << draw_calls_per_frame << "," << indexed_draw_calls << "," << instanced_draw_calls << "," << triangle_count << "," << vertex_count << "," << index_count << "," << buffer_count << "," << texture_count << "," << shader_count << "," << pipeline_count << "," << framebuffer_count << "," << buffer_memory << "," << texture_memory << "," << total_memory << "," << gpu_time_ms << "," << cpu_time_ms << "\n"; return oss.str(: ) const { std::ostringstream oss; oss << "frame_count,current_fps,average_fps,average_frame_time_ms," << "min_frame_time_ms,max_frame_time_ms,draw_calls,draw_calls_per_frame," << "indexed_draw_calls,instanced_draw_calls,triangle_count,vertex_count," << "index_count,buffer_count,texture_count,shader_count,pipeline_count," << "framebuffer_count,buffer_memory,texture_memory,total_memory," << "gpu_time_ms,cpu_time_ms\n"; oss << frame_count << "," << current_fps << "," << average_fps << "," << average_frame_time_ms << "," << min_frame_time_ms << "," << max_frame_time_ms << "," << draw_calls << "," << draw_calls_per_frame << "," << indexed_draw_calls << "," << instanced_draw_calls << "," << triangle_count << "," << vertex_count << "," << index_count << "," << buffer_count << "," << texture_count << "," << shader_count << "," << pipeline_count << "," << framebuffer_count << "," << buffer_memory << "," << texture_memory << "," << total_memory << "," << gpu_time_ms << "," << cpu_time_ms << "\n"; return oss.str( | `std::string` | 转换为CSV格式 |

### `statistics_collector`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void begin_frame()` | 无 | `void` | 开始新帧 |
| `void record_indexed_draw_call(uint32_t index_count, uint32_t instance_count = 1)` | index_count: uint32_t, instance_count: uint32_t = 1 | `void` | 记录索引绘制调用 |
| `void record_resource_destroyed(const std::string& resource_type, size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { if (current_stats.buffer_count > 0) current_stats.buffer_count--; if (current_stats.buffer_memory >= memory_size) { current_stats.buffer_memory -= memory_size; } } else if (resource_type == "texture") { if (current_stats.texture_count > 0) current_stats.texture_count--; if (current_stats.texture_memory >= memory_size) { current_stats.texture_memory -= memory_size; } }` | resource_type: const std::string&, size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { if (current_stats.buffer_count > 0) current_stats.buffer_count--; if (current_stats.buffer_memory >= memory_size) { current_stats.buffer_memory -= memory_size; } } else if (resource_type == "texture") { if (current_stats.texture_count > 0) current_stats.texture_count--; if (current_stats.texture_memory >: size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { if (current_stats.buffer_count > 0) current_stats.buffer_count--; if (current_stats.buffer_memory >= memory_size) { current_stats.buffer_memory -= memory_size; } } else if (resource_type == "texture") { if (current_stats.texture_count > 0) current_stats.texture_count--; if (current_stats.texture_memory > = memory_size | `void` | 记录资源销毁 |
| `else if (resource_type == "shader")` | resource_type =: resource_type = = "shader" | `else` | 未提供说明 |
| `else if (resource_type == "framebuffer")` | resource_type =: resource_type = = "framebuffer" | `else` | 未提供说明 |
| `} void set_gpu_time(double time_ms) { std::lock_guard<std::mutex> lock(collector_mutex)` | collector_mutex: double time_ms) { std::lock_guard<std::mutex> lock( | `} void` | 设置GPU时间 |
| `} void set_cpu_time(double time_ms) { std::lock_guard<std::mutex> lock(collector_mutex)` | collector_mutex: double time_ms) { std::lock_guard<std::mutex> lock( | `} void` | 设置CPU时间 |
| `} render_statistics get_statistics() const { std::lock_guard<std::mutex> lock(collector_mutex)` | collector_mutex: ) const { std::lock_guard<std::mutex> lock( | `} render_statistics` | 获取当前统计信息 |
| `} void reset() { std::lock_guard<std::mutex> lock(collector_mutex)` | collector_mutex: ) { std::lock_guard<std::mutex> lock( | `} void` | 重置统计信息 |
| `current_stats.reset()` | 无 | `current_stats.` | 重置统计信息 |
| `frame_recorder.clear()` | 无 | `frame_recorder.` | 未提供说明 |
| `} bool export_to_json(const std::string& file_path) const { std::lock_guard<std::mutex> lock(collector_mutex)` | collector_mutex: const std::string& file_path) const { std::lock_guard<std::mutex> lock( | `} bool` | 导出为JSON文件 |
| `std::ofstream file(file_path)` | file_path: file_path | `std::ofstream` | 未提供说明 |
| `if (!file.is_open())` | !file.is_open(): !file.is_open() | `构造` | 未提供说明 |
| `file << current_stats.to_json(); file.close(); print(MES::_inf, "统计数据已导出到: " + file_path); return true; } bool export_to_csv(const std::string& file_path) const` | _inf: ); file.close(); print(MES::, file_path: "统计数据已导出到: " + file_path); return true; } bool export_to_csv(const std::string& | `file << current_stats.` | 未提供说明 |
| `public: static statistics_collector& get_instance() { static statistics_collector instance; return instance; }` | 无 | `public: static statistics_collector&` | 未提供说明 |
| `void begin_frame() { std::lock_guard<std::mutex> lock(collector_mutex); frame_timer.begin(); current_stats.draw_calls_per_frame = 0; }` | ) { std::lock_guard<std::mutex> lock(collector_mutex); frame_timer.begin(: ) { std::lock_guard<std::mutex> lock(collector_mutex); frame_timer.begin( | `void` | 开始新帧 |
| `std::lock_guard<std::mutex> lock(collector_mutex)` | collector_mutex: collector_mutex | `std::lock_guard<std::mutex>` | 未提供说明 |
| `frame_timer.begin()` | 无 | `frame_timer.` | 未提供说明 |
| `void end_frame() { std::lock_guard<std::mutex> lock(collector_mutex); frame_timer.end(); double frame_time = frame_timer.get_elapsed_time_ms(); frame_recorder.record_frame(frame_time); current_stats.frame_count++; current_stats.current_fps = (frame_time > 0.0) ? (1000.0 / frame_time) : 0.0; current_stats.average_fps = frame_recorder.get_average_fps(); current_stats.average_frame_time_ms = frame_recorder.get_average_frame_time(); current_stats.min_frame_time_ms = frame_recorder.get_min_frame_time(); current_stats.max_frame_time_ms = frame_recorder.get_max_frame_time(); }` | max_frame_time_ms: ) { std::lock_guard<std::mutex> lock(collector_mutex); frame_timer.end(); double frame_time = frame_timer.get_elapsed_time_ms(); frame_recorder.record_frame(frame_time); current_stats.frame_count++; current_stats.current_fps = (frame_time > 0.0) ? (1000.0 / frame_time) : 0.0; current_stats.average_fps = frame_recorder.get_average_fps(); current_stats.average_frame_time_ms = frame_recorder.get_average_frame_time(); current_stats.min_frame_time_ms = frame_recorder.get_min_frame_time(); current_stats. = frame_recorder.get_max_frame_time( | `void` | 结束当前帧 |
| `frame_timer.end()` | 无 | `frame_timer.` | 未提供说明 |
| `double frame_time = frame_timer.get_elapsed_time_ms()` | 无 | `double frame_time = frame_timer.` | 未提供说明 |
| `frame_recorder.record_frame(frame_time)` | frame_time: frame_time | `frame_recorder.` | 未提供说明 |
| `current_stats.average_fps = frame_recorder.get_average_fps()` | 无 | `current_stats.average_fps = frame_recorder.` | 未提供说明 |
| `current_stats.average_frame_time_ms = frame_recorder.get_average_frame_time()` | 无 | `current_stats.average_frame_time_ms = frame_recorder.` | 未提供说明 |
| `current_stats.min_frame_time_ms = frame_recorder.get_min_frame_time()` | 无 | `current_stats.min_frame_time_ms = frame_recorder.` | 未提供说明 |
| `current_stats.max_frame_time_ms = frame_recorder.get_max_frame_time()` | 无 | `current_stats.max_frame_time_ms = frame_recorder.` | 未提供说明 |
| `void record_draw_call(uint32_t vertex_count, uint32_t instance_count = 1) { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.draw_calls++; current_stats.draw_calls_per_frame++; current_stats.vertex_count += vertex_count; if (instance_count > 1) { current_stats.instanced_draw_calls++; } current_stats.triangle_count += vertex_count / 3; }` | vertex_count: uint32_t, uint32_t instance_count = 1) { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.draw_calls++; current_stats.draw_calls_per_frame++; current_stats.vertex_count +: uint32_t instance_count = 1) { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.draw_calls++; current_stats.draw_calls_per_frame++; current_stats.vertex_count + = vertex_count; if (instance_count > 1 | `void` | 记录绘制调用 |
| `void record_indexed_draw_call(uint32_t index_count, uint32_t instance_count = 1) { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.draw_calls++; current_stats.draw_calls_per_frame++; current_stats.indexed_draw_calls++; current_stats.index_count += index_count; if (instance_count > 1) { current_stats.instanced_draw_calls++; } current_stats.triangle_count += index_count / 3; }` | index_count: uint32_t, uint32_t instance_count = 1) { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.draw_calls++; current_stats.draw_calls_per_frame++; current_stats.indexed_draw_calls++; current_stats.index_count +: uint32_t instance_count = 1) { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.draw_calls++; current_stats.draw_calls_per_frame++; current_stats.indexed_draw_calls++; current_stats.index_count + = index_count; if (instance_count > 1 | `void` | 记录索引绘制调用 |
| `void record_resource_created(const std::string& resource_type, size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { current_stats.buffer_count++; current_stats.buffer_memory += memory_size; } else if (resource_type == "texture") { current_stats.texture_count++; current_stats.texture_memory += memory_size; } else if (resource_type == "shader") { current_stats.shader_count++; } else if (resource_type == "pipeline") { current_stats.pipeline_count++; } else if (resource_type == "framebuffer") { current_stats.framebuffer_count++; } current_stats.total_memory = current_stats.buffer_memory + current_stats.texture_memory; }` | resource_type: const std::string&, size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { current_stats.buffer_count++; current_stats.buffer_memory += memory_size; } else if (resource_type == "texture") { current_stats.texture_count++; current_stats.texture_memory += memory_size; } else if (resource_type == "shader") { current_stats.shader_count++; } else if (resource_type == "pipeline") { current_stats.pipeline_count++; } else if (resource_type =: size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { current_stats.buffer_count++; current_stats.buffer_memory += memory_size; } else if (resource_type == "texture") { current_stats.texture_count++; current_stats.texture_memory += memory_size; } else if (resource_type == "shader") { current_stats.shader_count++; } else if (resource_type == "pipeline") { current_stats.pipeline_count++; } else if (resource_type = = "framebuffer" | `void` | 记录资源创建 |
| `void record_resource_destroyed(const std::string& resource_type, size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { if (current_stats.buffer_count > 0) current_stats.buffer_count--; if (current_stats.buffer_memory >= memory_size) { current_stats.buffer_memory -= memory_size; } } else if (resource_type == "texture") { if (current_stats.texture_count > 0) current_stats.texture_count--; if (current_stats.texture_memory >= memory_size) { current_stats.texture_memory -= memory_size; } } else if (resource_type == "shader") { if (current_stats.shader_count > 0) current_stats.shader_count--; } else if (resource_type == "pipeline") { if (current_stats.pipeline_count > 0) current_stats.pipeline_count--; } else if (resource_type == "framebuffer") { if (current_stats.framebuffer_count > 0) current_stats.framebuffer_count--; } current_stats.total_memory = current_stats.buffer_memory + current_stats.texture_memory; }` | resource_type: const std::string&, size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { if (current_stats.buffer_count > 0) current_stats.buffer_count--; if (current_stats.buffer_memory >= memory_size) { current_stats.buffer_memory -= memory_size; } } else if (resource_type == "texture") { if (current_stats.texture_count > 0) current_stats.texture_count--; if (current_stats.texture_memory >= memory_size) { current_stats.texture_memory -= memory_size; } } else if (resource_type == "shader") { if (current_stats.shader_count > 0) current_stats.shader_count--; } else if (resource_type == "pipeline") { if (current_stats.pipeline_count > 0) current_stats.pipeline_count--; } else if (resource_type =: size_t memory_size = 0) { std::lock_guard<std::mutex> lock(collector_mutex); if (resource_type == "buffer") { if (current_stats.buffer_count > 0) current_stats.buffer_count--; if (current_stats.buffer_memory >= memory_size) { current_stats.buffer_memory -= memory_size; } } else if (resource_type == "texture") { if (current_stats.texture_count > 0) current_stats.texture_count--; if (current_stats.texture_memory >= memory_size) { current_stats.texture_memory -= memory_size; } } else if (resource_type == "shader") { if (current_stats.shader_count > 0) current_stats.shader_count--; } else if (resource_type == "pipeline") { if (current_stats.pipeline_count > 0) current_stats.pipeline_count--; } else if (resource_type = = "framebuffer") { if (current_stats.framebuffer_count > 0 | `void` | 记录资源销毁 |
| `void reset() { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.reset(); frame_recorder.clear(); }` | ) { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.reset(); frame_recorder.clear(: ) { std::lock_guard<std::mutex> lock(collector_mutex); current_stats.reset(); frame_recorder.clear( | `void` | 重置统计信息 |
| `bool export_to_json(const std::string& file_path) const { std::lock_guard<std::mutex> lock(collector_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << current_stats.to_json(); file.close(); print(MES::_inf, "统计数据已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(collector_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, file_path: "无法打开文件: " + file_path); return false; } file << current_stats.to_json(); file.close(); print(MES::_inf, "统计数据已导出到: " + | `bool` | 导出为JSON文件 |
| `print(MES::_err, "无法打开文件: " + file_path)` | _err: MES::, file_path: "无法打开文件: " + | `构造` | 未提供说明 |
| `file << current_stats.to_json()` | 无 | `file << current_stats.` | 未提供说明 |
| `file.close()` | 无 | `file.` | 未提供说明 |
| `print(MES::_inf, "统计数据已导出到: " + file_path)` | _inf: MES::, file_path: "统计数据已导出到: " + | `构造` | 未提供说明 |
| `bool export_to_csv(const std::string& file_path) const { std::lock_guard<std::mutex> lock(collector_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::_err, "无法打开文件: " + file_path); return false; } file << current_stats.to_csv(); file.close(); print(MES::_inf, "统计数据已导出到: " + file_path); return true; }` | _err: const std::string& file_path) const { std::lock_guard<std::mutex> lock(collector_mutex); std::ofstream file(file_path); if (!file.is_open()) { print(MES::, file_path: "无法打开文件: " + file_path); return false; } file << current_stats.to_csv(); file.close(); print(MES::_inf, "统计数据已导出到: " + | `bool` | 导出为CSV文件 |
| `file << current_stats.to_csv()` | 无 | `file << current_stats.` | 未提供说明 |
| `void print_statistics() const { std::lock_guard<std::mutex> lock(collector_mutex); print(MES::_inf, current_stats.to_string()); }` | _inf: ) const { std::lock_guard<std::mutex> lock(collector_mutex); print(MES::, current_stats.to_string(): current_stats.to_string() | `void` | 打印统计信息 |
| `print(MES::_inf, current_stats.to_string())` | _inf: MES::, current_stats.to_string(): current_stats.to_string() | `构造` | 未提供说明 |
| `private: statistics_collector() = default` | 无 | `private:` | 未提供说明 |
| `~statistics_collector() = default` | 无 | `析构` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void begin_frame_stats()` | 无 | `void` | 统计数据收集 |
| `void end_frame_stats()` | 无 | `void` | 统计数据收集 |
| `void record_draw(uint32_t vertex_count, uint32_t instance_count = 1)` | vertex_count: uint32_t, instance_count: uint32_t = 1 | `void` | 统计数据收集 |
| `void record_indexed_draw(uint32_t index_count, uint32_t instance_count = 1)` | index_count: uint32_t, instance_count: uint32_t = 1 | `void` | 统计数据收集 |
| `render_statistics get_render_stats()` | 无 | `render_statistics` | 统计数据收集 |
| `void print_render_stats()` | 无 | `void` | 统计数据收集 |
| `void reset_render_stats()` | 无 | `void` | 统计数据收集 |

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


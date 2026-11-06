# gpu_timer

> 模块文件：`include/rhi/debug/gpu_timer.h`（声明） / 无独立 `.cpp`
> 职责：定义 gpu_timer、gpu_timer_pool、cpu_timer、frame_time_recorder 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/debug/gpu_timer.h` 的职责是：定义 gpu_timer、gpu_timer_pool、cpu_timer、frame_time_recorder 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gpu_timer` | GPU计时器类（基于OpenGL Timer Query） | 具体后端或调用方按接口使用 |
| `gpu_timer_pool` | GPU计时器池（用于管理多个计时器） | 具体后端或调用方按接口使用 |
| `cpu_timer` | CPU计时器（用于测量CPU时间） | 具体后端或调用方按接口使用 |
| `frame_time_recorder` | 帧时间记录器 | 具体后端或调用方按接口使用 |

设计要点：

- `gpu_timer`：GPU计时器类（基于OpenGL Timer Query）
- `gpu_timer_pool`：GPU计时器池（用于管理多个计时器）
- `cpu_timer`：CPU计时器（用于测量CPU时间）
- `frame_time_recorder`：帧时间记录器

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/gpu_timer.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../opengl/gl_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `GL/glew.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `chrono` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `deque` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gpu_timer`

GPU计时器类（基于OpenGL Timer Query）

无公开字段。

### `class gpu_timer_pool`

GPU计时器池（用于管理多个计时器）

无公开字段。

### `class cpu_timer`

CPU计时器（用于测量CPU时间）

无公开字段。

### `class frame_time_recorder`

帧时间记录器

无公开字段。

## 4. API 参考

### `gpu_timer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `, started(false)` | false: false | `,` | 未提供说明 |
| `, started(false) { glGenQueries(2, query_ids); }` | false) { glGenQueries(2: false) { glGenQueries(2, query_ids: query_ids | `,` | 未提供说明 |
| `glGenQueries(2, query_ids)` | 2: 2, query_ids: query_ids | `构造` | 未提供说明 |
| `~gpu_timer() { if (query_ids[0] != 0) { glDeleteQueries(2, query_ids); } }` | 无 | `析构` | 未提供说明 |
| `glDeleteQueries(2, query_ids)` | 2: 2, query_ids: query_ids | `构造` | 未提供说明 |
| `void begin() { if (!started) { glBeginQuery(GL_TIME_ELAPSED, query_ids[0]); started = true; } }` | GL_TIME_ELAPSED: ) { if (!started) { glBeginQuery(, query_ids: query_ids[0] | `void` | 开始计时 |
| `glBeginQuery(GL_TIME_ELAPSED, query_ids[0])` | GL_TIME_ELAPSED: GL_TIME_ELAPSED, query_ids: query_ids[0] | `构造` | 未提供说明 |
| `void end() { if (started) { glEndQuery(GL_TIME_ELAPSED); started = false; } }` | GL_TIME_ELAPSED: ) { if (started) { glEndQuery( | `void` | 结束计时 |
| `glEndQuery(GL_TIME_ELAPSED)` | GL_TIME_ELAPSED: GL_TIME_ELAPSED | `构造` | 未提供说明 |
| `uint64_t get_elapsed_time_ns() { GLuint64 time_ns = 0; glGetQueryObjectui64v(query_ids[0], GL_QUERY_RESULT, &time_ns); return time_ns; }` | time_ns: ) { GLuint64 = 0; glGetQueryObjectui64v(query_ids[0], GL_QUERY_RESULT: GL_QUERY_RESULT, time_ns: & | `uint64_t` | 获取耗时（纳秒） 注意：这个调用会阻塞CPU等待GPU完成 |
| `glGetQueryObjectui64v(query_ids[0], GL_QUERY_RESULT, &time_ns)` | query_ids: query_ids[0], GL_QUERY_RESULT: GL_QUERY_RESULT, time_ns: & | `构造` | 未提供说明 |
| `double get_elapsed_time_ms() { return get_elapsed_time_ns() / 1000000.0; }` | ) { return get_elapsed_time_ns(: ) { return get_elapsed_time_ns( | `double` | 获取耗时（毫秒） |
| `bool is_result_available() { GLint available = 0; glGetQueryObjectiv(query_ids[0], GL_QUERY_RESULT_AVAILABLE, &available); return available == GL_TRUE; }` | available: ) { GLint = 0; glGetQueryObjectiv(query_ids[0], GL_QUERY_RESULT_AVAILABLE: GL_QUERY_RESULT_AVAILABLE, available: & | `bool` | 检查结果是否可用（非阻塞） |
| `glGetQueryObjectiv(query_ids[0], GL_QUERY_RESULT_AVAILABLE, &available)` | query_ids: query_ids[0], GL_QUERY_RESULT_AVAILABLE: GL_QUERY_RESULT_AVAILABLE, available: & | `构造` | 未提供说明 |
| `bool try_get_result(uint64_t& time_ns) { if (is_result_available()) { time_ns = get_elapsed_time_ns(); return true; } return false; }` | time_ns: uint64_t& time_ns) { if (is_result_available()) { = get_elapsed_time_ns( | `bool` | 尝试获取结果（非阻塞） 如果结果可用，返回true并填充time_ns |
| `time_ns = get_elapsed_time_ns()` | 无 | `time_ns =` | 未提供说明 |

### `gpu_timer_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `size_t create_timer(const std::string& name)` | name: const std::string& | `size_t` | 创建或获取一个计时器 |
| `public: gpu_timer_pool(size_t max_timers = 100) : max_count(max_timers) {}` | max_timers: size_t = 100) : max_count(max_timers | `public:` | 未提供说明 |
| `size_t create_timer(const std::string& name) { size_t index = timers.size(); timers.emplace_back(std::make_unique<gpu_timer>()); timer_names.push_back(name); return index; }` | index: const std::string& name) { size_t = timers.size(); timers.emplace_back(std::make_unique<gpu_timer>()); timer_names.push_back(name | `size_t` | 创建或获取一个计时器 |
| `size_t index = timers.size()` | 无 | `size_t index = timers.` | 未提供说明 |
| `timers.emplace_back(std::make_unique<gpu_timer>())` | std::make_unique<gpu_timer>(): std::make_unique<gpu_timer>() | `timers.` | 未提供说明 |
| `timer_names.push_back(name)` | name: name | `timer_names.` | 未提供说明 |
| `void begin(size_t index) { if (index < timers.size()) { timers[index]->begin(); } }` | size_t index) { if (index < timers.size()) { timers[index]->begin(: size_t index) { if (index < timers.size()) { timers[index]->begin( | `void` | 开始计时 |
| `timers[index]->begin()` | 无 | `timers[index]->` | 未提供说明 |
| `void end(size_t index) { if (index < timers.size()) { timers[index]->end(); } }` | size_t index) { if (index < timers.size()) { timers[index]->end(: size_t index) { if (index < timers.size()) { timers[index]->end( | `void` | 结束计时 |
| `timers[index]->end()` | 无 | `timers[index]->` | 未提供说明 |
| `double get_elapsed_time_ms(size_t index) { if (index < timers.size()) { return timers[index]->get_elapsed_time_ms(); } return 0.0; }` | size_t index) { if (index < timers.size()) { return timers[index]->get_elapsed_time_ms(: size_t index) { if (index < timers.size()) { return timers[index]->get_elapsed_time_ms( | `double` | 获取耗时（毫秒） |
| `return timers[index]->get_elapsed_time_ms()` | 无 | `return timers[index]->` | 未提供说明 |
| `const std::string& get_timer_name(size_t index) const { static const std::string empty; if (index < timer_names.size()) { return timer_names[index]; } return empty; }` | size_t index) const { static const std::string empty; if (index < timer_names.size(): size_t index) const { static const std::string empty; if (index < timer_names.size() | `const std::string&` | 获取计时器名称 |
| `size_t get_timer_count() const { return timers.size(); }` | ) const { return timers.size(: ) const { return timers.size( | `size_t` | 获取计时器数量 |
| `void clear() { timers.clear(); timer_names.clear(); }` | ) { timers.clear(); timer_names.clear(: ) { timers.clear(); timer_names.clear( | `void` | 清空所有计时器 |
| `timers.clear()` | 无 | `timers.` | 未提供说明 |

### `cpu_timer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void begin()` | 无 | `void` | 开始计时 |
| `public: cpu_timer() : started(false) {}` | false: ) : started( | `public:` | 未提供说明 |
| `void begin() { start_time = std::chrono::high_resolution_clock::now(); started = true; }` | start_time: ) { = std::chrono::high_resolution_clock::now( | `void` | 开始计时 |
| `start_time = std::chrono::high_resolution_clock::now()` | 无 | `start_time =` | 未提供说明 |
| `void end() { if (started) { end_time = std::chrono::high_resolution_clock::now(); started = false; } }` | end_time: ) { if (started) { = std::chrono::high_resolution_clock::now( | `void` | 结束计时 |
| `uint64_t get_elapsed_time_ns() const { if (started) { return 0; } auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(end_time - start_time); return duration.count(); }` | duration: ) const { if (started) { return 0; } auto = std::chrono::duration_cast<std::chrono::nanoseconds>(end_time - start_time); return duration.count( | `uint64_t` | 获取耗时（纳秒） |
| `return duration.count()` | 无 | `return duration.` | 未提供说明 |
| `double get_elapsed_time_ms() const { return get_elapsed_time_ns() / 1000000.0; }` | ) const { return get_elapsed_time_ns(: ) const { return get_elapsed_time_ns( | `double` | 获取耗时（毫秒） |
| `double get_elapsed_time_us() const { return get_elapsed_time_ns() / 1000.0; }` | ) const { return get_elapsed_time_ns(: ) const { return get_elapsed_time_ns( | `double` | 获取耗时（微秒） |

### `frame_time_recorder`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void record_frame(double frame_time_ms)` | frame_time_ms: double | `void` | 记录一帧 |
| `double get_average_fps() const` | 无 | `double` | 获取平均FPS |
| `double get_max_frame_time() const` | 无 | `double` | 获取最大帧时间 |
| `void clear()` | 无 | `void` | 清空历史记录 |
| `public: frame_time_recorder(size_t max_frames = 60) : max_frame_count(max_frames) {}` | max_frames: size_t = 60) : max_frame_count(max_frames | `public:` | 未提供说明 |
| `void record_frame(double frame_time_ms) { frame_times.push_back(frame_time_ms); if (frame_times.size() > max_frame_count) { frame_times.pop_front(); } }` | double frame_time_ms) { frame_times.push_back(frame_time_ms); if (frame_times.size() > max_frame_count) { frame_times.pop_front(: double frame_time_ms) { frame_times.push_back(frame_time_ms); if (frame_times.size() > max_frame_count) { frame_times.pop_front( | `void` | 记录一帧 |
| `frame_times.push_back(frame_time_ms)` | frame_time_ms: frame_time_ms | `frame_times.` | 未提供说明 |
| `frame_times.pop_front()` | 无 | `frame_times.` | 未提供说明 |
| `double get_average_frame_time() const { if (frame_times.empty()) return 0.0; double sum = 0.0; for (double time : frame_times) { sum += time; } return sum / frame_times.size(); }` | ) const { if (frame_times.empty()) return 0.0; double sum = 0.0; for (double time : frame_times) { sum +: ) const { if (frame_times.empty()) return 0.0; double sum = 0.0; for (double time : frame_times) { sum + = time; } return sum / frame_times.size( | `double` | 获取平均帧时间 |
| `return sum / frame_times.size()` | 无 | `return sum / frame_times.` | 未提供说明 |
| `double get_average_fps() const { double avg_time = get_average_frame_time(); if (avg_time > 0.0) { return 1000.0 / avg_time; } return 0.0; }` | avg_time: ) const { double = get_average_frame_time(); if (avg_time > 0.0 | `double` | 获取平均FPS |
| `double avg_time = get_average_frame_time()` | 无 | `double avg_time =` | 未提供说明 |
| `double get_min_frame_time() const { if (frame_times.empty()) return 0.0; double min_time = frame_times[0]; for (double time : frame_times) { if (time < min_time) min_time = time; } return min_time; }` | min_time: ) const { if (frame_times.empty()) return 0.0; double = frame_times[0]; for (double time : frame_times) { if (time < min_time | `double` | 获取最小帧时间 |
| `double get_max_frame_time() const { if (frame_times.empty()) return 0.0; double max_time = frame_times[0]; for (double time : frame_times) { if (time > max_time) max_time = time; } return max_time; }` | max_time: ) const { if (frame_times.empty()) return 0.0; double = frame_times[0]; for (double time : frame_times) { if (time > max_time | `double` | 获取最大帧时间 |
| `const std::deque<double>& get_frame_times() const { return frame_times; }` | 无 | `const std::deque<double>&` | 获取帧时间历史 |
| `void clear() { frame_times.clear(); }` | ) { frame_times.clear(: ) { frame_times.clear( | `void` | 清空历史记录 |
| `size_t get_frame_count() const { return frame_times.size(); }` | ) const { return frame_times.size(: ) const { return frame_times.size( | `size_t` | 获取记录的帧数 |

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


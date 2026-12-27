# gpu_timer

> 模块文件：`include/rhi/debug/gpu_timer.h`（声明） / 无独立 `.cpp`
> 职责：定义 GL 专用的 `gpu_timer`、`gpu_timer_pool`（基于 OpenGL Timer Query）。
> 交叉链接：[rhi 分支总览](../README.md) · [metrics_timer](metrics_timer.md)（`cpu_timer` / `frame_time_recorder` 已迁入该头） · [rhi_debug_config](rhi_debug_config.md)

> **R1b 起：关闭态整头消失。** 本头受整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹 —— `DSWY_RHI_DEBUG_ENABLE=0` 时
> 本模块的类型 / 函数 / 字符串**全部不存在**（C3 关闭态零成本），包含本头的 TU 在关闭态下只拿到宏层。
> 例外：`perf_timeline.h` **不做**整头包裹，它由自有开关 `DSWY_PERF_TIMELINE` 控制（T1 契约，且被
> `dx12_perf_timeline.h` / `dx12_backend_register.cpp` / `profile_layer.cpp` 真实包含）。
> 运行期级别 `debug_level` 与 `RHI_TRACE` 宏在**两态都存在**，定义点见 [rhi_debug_config](rhi_debug_config.md)。
> **R1b 拆分：** `cpu_timer` / `frame_time_recorder` 已移入同目录 [metrics_timer](metrics_timer.md)，
> 本头只剩 GL 专用的 `gpu_timer` / `gpu_timer_pool`（`#include <GL/glew.h>` 与 `../opengl/gl_utils.h`），
> 因此本头**只在 OpenGL 构型可用**；不要把两个类搬回来（两处各留一份会在合并 TU 炸 C2011）。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/debug/gpu_timer.h` 的职责是：定义 GL 专用的 `gpu_timer`、`gpu_timer_pool` 接口。

`cpu_timer` / `frame_time_recorder` **不是本头成员**，它们在 R1b 拆分时迁到了
[metrics_timer](metrics_timer.md)（纯标准库、零 GL 依赖），见页首引用块。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gpu_timer` | GPU计时器类（基于OpenGL Timer Query） | 具体后端或调用方按接口使用 |
| `gpu_timer_pool` | GPU计时器池（用于管理多个计时器） | 具体后端或调用方按接口使用 |
| `cpu_timer` | **不在本头**，见 [metrics_timer](metrics_timer.md) | 由 `metrics_timer.h` 定义；本头 `#include "metrics_timer.h"` 仅为兼容旧包含者 |
| `frame_time_recorder` | **不在本头**，见 [metrics_timer](metrics_timer.md) | 同上 |

设计要点：

- `gpu_timer`：GPU计时器类（基于OpenGL Timer Query），`get_elapsed_time_ns()` 会阻塞 CPU 等待 GPU 完成
- `gpu_timer_pool`：GPU计时器池（用于管理多个计时器）
- 本头**只在 OpenGL 构型可用**：硬依赖 `<GL/glew.h>` 与 `../opengl/gl_utils.h`，无 GL 构型下包含它会在 `rhi/opengl/glew_init.h:7` 报 C1083（方案 §4 维持 GL 专用、不纳入 DX12 路径）
- `cpu_timer` / `frame_time_recorder` 已迁出本头，不要在 GL 专用头里重新定义它们（两处各留一份会在合并 TU 炸 C2011）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/debug/gpu_timer.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../opengl/gl_utils.h` | 由源码声明引入（GL 专用，本头的可用性门禁） |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `GL/glew.h` | 由源码声明引入（无 GL 构型 C1083 的根因） |
| `#include` | `metrics_timer.h` | 兼容旧包含者：`cpu_timer` / `frame_time_recorder` 的实际定义点，见 [metrics_timer](metrics_timer.md) |
| `#include` | `rhi_debug_config.h` | 宏层（`DSWY_RHI_DEBUG_ENABLE` 的唯一定义点，须在 `#if` 之前） |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `class gpu_timer`

GPU计时器类（基于OpenGL Timer Query）

无公开字段。

### `class gpu_timer_pool`

GPU计时器池（用于管理多个计时器）

无公开字段。

> `cpu_timer` / `frame_time_recorder` 的类型定义见 [metrics_timer §3](metrics_timer.md#3-类型定义)；
> R1b 拆分后它们已不属于本头，本节不再重复记录。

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

### `cpu_timer` / `frame_time_recorder`

R1b 拆分后这两个类**不属于本头**，定义与 API 参考见 [metrics_timer](metrics_timer.md)。
本节仅保留迁移说明，不重复记录签名，避免手册与代码两处漂移。

| 类 | 现定义位置 | 迁移依据 |
|---|---|---|
| `cpu_timer` | `include/rhi/debug/metrics_timer.h` | 方案 §7.1 偏差台账（119 行纯标准库内容拆出） |
| `frame_time_recorder` | `include/rhi/debug/metrics_timer.h` | 同上 |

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


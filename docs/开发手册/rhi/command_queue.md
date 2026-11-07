# command_queue

> 模块文件：`include/rhi/command_queue.h`（声明） / 无独立 `.cpp`
> 职责：定义 recorded_command、command_recorder、command_batch、queue_statistics、submitter 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/command_queue.h` 的职责是：定义 recorded_command、command_recorder、command_batch、queue_statistics、submitter 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `recorded_command` | 已录制的命令 * * 表示一条已录制的 GPU 命令，包含命令类型、参数及调试信息 | 具体后端或调用方按接口使用 |
| `command_recorder` | 命令缓冲录制器 * * 提供线程独占的命令录制接口 | 具体后端或调用方按接口使用 |
| `command_batch` | 命令提交批次 * * 将一组已录制的命令封装为一个批次，附带优先级和调试信息， * 提交到 command_queue 后按优先级和提交顺序执行 | 具体后端或调用方按接口使用 |
| `queue_statistics` | 队列统计信息（独立为顶层类型，供 submitter 接口与 command_queue 共用） | 具体后端或调用方按接口使用 |
| `submitter` | 提交者（提交通道）抽象基类 * * 语义 = 「提交一批命令并交由后端执行」 | 具体后端或调用方按接口使用 |
| `gl_submitter` | 软实现提交者（GL 端 / 后端无关默认实现） * * 继承自原 command_queue 的纯 CPU 异步命令队列：线程安全、优先级 + FIFO 排序、 * batch_id 自动分配、批次提交回调（缓冲池退役联动） | 具体后端或调用方按接口使用 |

设计要点：

- `recorded_command`：已录制的命令 * * 表示一条已录制的 GPU 命令，包含命令类型、参数及调试信息
- `command_recorder`：命令缓冲录制器 * * 提供线程独占的命令录制接口
- `command_batch`：命令提交批次 * * 将一组已录制的命令封装为一个批次，附带优先级和调试信息， * 提交到 command_queue 后按优先级和提交顺序执行
- `queue_statistics`：队列统计信息（独立为顶层类型，供 submitter 接口与 command_queue 共用）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/command_queue.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `resources.h` | 由源码声明引入 |
| `#include` | `../message/print.hpp` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `queue` | 由源码声明引入 |
| `#include` | `deque` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `future` | 由源码声明引入 |
| `#include` | `chrono` | 由源码声明引入 |
| `#include` | `condition_variable` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `command_type`

命令类型枚举 * * 定义所有支持的 GPU 命令类型，涵盖图形绘制、计算调度、 * 资源管理及自定义扩展

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `draw` | `0` | /< 绘制（非索引） |
| `draw_indexed` | `1` | /< 索引绘制 |
| `dispatch` | `2` | /< 计算调度 |
| `bind_pipeline` | `3` | /< 绑定管线 |
| `bind_vertex_buffer` | `4` | /< 绑定顶点缓冲 |
| `bind_index_buffer` | `5` | /< 绑定索引缓冲 |
| `set_viewport` | `6` | /< 设置视口 |
| `set_scissor` | `7` | /< 设置裁剪矩形 |
| `push_constants` | `8` | /< 推送常量 |
| `resource_barrier` | `9` | /< 资源屏障 |
| `copy_buffer` | `10` | /< 复制缓冲 |
| `clear_color` | `11` | /< 清除颜色 |
| `begin_render_pass` | `12` | /< 开始渲染通道 |
| `end_render_pass` | `13` | /< 结束渲染通道 |
| `custom` | `14` | /< 自定义命令 |

### `struct recorded_command`

已录制的命令 * * 表示一条已录制的 GPU 命令，包含命令类型、参数及调试信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `command_type` | `见定义` | < 命令类型 |
| `name` | `#ifndef NDEBUG std::string` | `见定义` | 字符串构造/拷贝（record_custom 的调试名多数超 SSO，逐条堆分配） |
| `timestamp` | `#endif uint64_t` | `0` | < 录制时间戳 |
| `vertex_count` | `uint32_t` | `0` | < draw 命令的顶点数 |
| `index_count` | `uint32_t` | `0` | < draw_indexed 命令的索引数 |
| `instance_count` | `uint32_t` | `1` | < 实例数 |
| `group_z` | `uint32_t group_x = 1, group_y = 1,` | `1` | < dispatch 命令的工作组 |

### `class command_recorder`

命令缓冲录制器 * * 提供线程独占的命令录制接口

无公开字段。

### `struct command_batch`

命令提交批次 * * 将一组已录制的命令封装为一个批次，附带优先级和调试信息， * 提交到 command_queue 后按优先级和提交顺序执行

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `batch_id` | `uint64_t` | `见定义` | < 批次 ID（自动分配） |
| `commands` | `std::vector<recorded_command>` | `见定义` | < 命令列表 |
| `label` | `std::string` | `见定义` | < 批次标签（调试用） |
| `priority` | `int` | `0` | < 优先级（值越小优先级越高） |
| `submit_time` | `std::chrono::steady_clock::time_point` | `见定义` | < 提交时间 |

### `struct queue_statistics`

队列统计信息（独立为顶层类型，供 submitter 接口与 command_queue 共用）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `pending_count` | `size_t` | `见定义` | < 待处理批次数 |
| `total_submitted` | `uint64_t` | `见定义` | < 累计提交数 |
| `total_executed` | `uint64_t` | `见定义` | < 累计执行数 |
| `next_batch_id` | `uint64_t` | `见定义` | < 下一个批次 ID |

### `class submitter`

提交者（提交通道）抽象基类 * * 语义 = 「提交一批命令并交由后端执行」

无公开字段。

### `class gl_submitter`

软实现提交者（GL 端 / 后端无关默认实现） * * 继承自原 command_queue 的纯 CPU 异步命令队列：线程安全、优先级 + FIFO 排序、 * batch_id 自动分配、批次提交回调（缓冲池退役联动）

无公开字段。

### `class command_queue`

命令队列（抽象门面） * * 升级自原"纯软件异步命令队列"

无公开字段。

### `class command_executor`

命令执行器 * * 负责从 command_queue 中取出命令批次， * 并在实际的 command_buffer 上逐条执行

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `break` | `break` | `见定义` | 未提供说明 |

### `class threaded_renderer`

多线程渲染辅助类 * * 封装工作线程录制 + 主线程执行的双线程渲染模式： * * 1. 工作线程调用 begin_frame_work() 开始录制 * 2. 录制所需命令（draw、dispatch 等） * 3. 调用 submit_work() 提交到主线程的命令队列 * 4. 主线程定期调用 execute_all() 或 execute_one() 执行 * * @note 若需要更灵活的多线程模型，可直接使用 command_recorder、 * command_queue 和 command_executor 自行组合

无公开字段。

## 4. API 参考

### `recorded_command`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::function<void()> custom_executor` | 无 | `构造` | 未提供说明 |

### `command_recorder`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void begin()` | 无 | `void` | 开始录制 |
| `void end()` | 无 | `void` | 结束录制 |
| `public: command_recorder() = default` | 无 | `public:` | 未提供说明 |
| `void begin() { is_recording_ = true; commands_.clear(); }` | is_recording_: ) { = true; commands_.clear( | `void` | 开始录制 |
| `commands_.clear()` | 无 | `commands_.` | 开始录制 |
| `bool is_recording() const { return is_recording_; }` | 无 | `bool` | 检查是否正在录制 |
| `size_t get_command_count() const { return commands_.size(); }` | ) const { return commands_.size(: ) const { return commands_.size( | `size_t` | 获取已录制的命令数量 |
| `return commands_.size()` | 无 | `return commands_.` | 获取已录制的命令数量 |
| `void record_draw(uint32_t vertex_count, uint32_t instance_count = 1) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::draw; #ifndef NDEBUG cmd.name = "draw"; #endif cmd.vertex_count = vertex_count; cmd.instance_count = instance_count; commands_.push_back(std::move(cmd)); }` | vertex_count: uint32_t, instance_count: uint32_t instance_count = 1) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::draw; #ifndef NDEBUG cmd.name = "draw"; #endif cmd.vertex_count = vertex_count; cmd. = instance_count; commands_.push_back(std::move(cmd) | `void` | 录制绘制命令（非索引） |
| `commands_.push_back(std::move(cmd))` | std::move(cmd): std::move(cmd) | `commands_.` | 录制绘制命令（非索引） |
| `void record_draw_indexed(uint32_t index_count, uint32_t instance_count = 1) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::draw_indexed; #ifndef NDEBUG cmd.name = "draw_indexed"; #endif cmd.index_count = index_count; cmd.instance_count = instance_count; commands_.push_back(std::move(cmd)); }` | index_count: uint32_t, instance_count: uint32_t instance_count = 1) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::draw_indexed; #ifndef NDEBUG cmd.name = "draw_indexed"; #endif cmd.index_count = index_count; cmd. = instance_count; commands_.push_back(std::move(cmd) | `void` | 录制索引绘制命令 |
| `void record_dispatch(uint32_t group_x, uint32_t group_y = 1, uint32_t group_z = 1) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::dispatch; #ifndef NDEBUG cmd.name = "dispatch"; #endif cmd.group_x = group_x; cmd.group_y = group_y; cmd.group_z = group_z; commands_.push_back(std::move(cmd)); }` | group_x: uint32_t, group_y: uint32_t = 1, group_z: uint32_t group_z = 1) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::dispatch; #ifndef NDEBUG cmd.name = "dispatch"; #endif cmd.group_x = group_x; cmd.group_y = group_y; cmd. = group_z; commands_.push_back(std::move(cmd) | `void` | 录制计算调度命令 |
| `void record_barrier() { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::resource_barrier; #ifndef NDEBUG cmd.name = "barrier"; #endif commands_.push_back(std::move(cmd)); }` | name: ) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::resource_barrier; #ifndef NDEBUG cmd. = "barrier"; #endif commands_.push_back(std::move(cmd) | `void` | 录制资源屏障命令 |
| `void record_custom(const std::string& name, std::function<void()> executor) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::custom; #ifndef NDEBUG cmd.name = name; #else (void)name; #endif cmd.custom_executor = std::move(executor); commands_.push_back(std::move(cmd)); }` | name: const std::string&, custom_executor: std::function<void()> executor) { if (!is_recording_) return; recorded_command cmd; cmd.type = command_type::custom; #ifndef NDEBUG cmd.name = name; #else (void)name; #endif cmd. = std::move(executor); commands_.push_back(std::move(cmd) | `void` | 录制自定义命令 |
| `#endif cmd.custom_executor = std::move(executor)` | executor: executor | `#endif cmd.custom_executor =` | 录制自定义命令 |
| `std::vector<recorded_command> extract_commands() { is_recording_ = false; return std::move(commands_); }` | is_recording_: ) { = false; return std::move(commands_ | `std::vector<recorded_command>` | 取出已录制的命令列表（转移所有权） |
| `return std::move(commands_)` | commands_: commands_ | `return` | 取出已录制的命令列表（转移所有权） |
| `const std::vector<recorded_command>& get_commands() const { return commands_; }` | 无 | `const std::vector<recorded_command>&` | 获取只读命令列表 |
| `void reset() { commands_.clear(); is_recording_ = false; }` | ) { commands_.clear(: ) { commands_.clear( | `void` | 清空所有已录制的命令并重置状态 |

### `command_batch`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `size_t get_command_count() const` | 无 | `size_t` | 获取批次中的命令数 |
| `size_t get_command_count() const { return commands.size(); }` | ) const { return commands.size(: ) const { return commands.size( | `size_t` | 获取批次中的命令数 |
| `return commands.size()` | 无 | `return commands.` | 获取批次中的命令数 |

### `submitter`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~submitter() = default` | 无 | `析构` | 未提供说明 |
| `submitter(const submitter&) = delete` | const submitter&: const submitter& | `构造` | 未提供说明 |
| `submitter& operator=(const submitter&) = delete` | 无 | `见签名` | 未提供说明 |
| `virtual bool submit(command_batch batch) = 0` | batch: command_batch | `bool` | 提交命令批次（线程安全） |
| `virtual bool submit_recorder(command_recorder& recorder, const std::string& label = "", int priority = 0) = 0` | recorder: command_recorder&, label: const std::string& = "", priority: int = 0 | `bool` | 便捷方法：提交录制器中的命令为一批次 |
| `virtual std::optional<command_batch> try_dequeue() = 0` | 无 | `std::optional<command_batch>` | 尝试获取下一个待执行的批次（非阻塞） |
| `virtual std::optional<command_batch> wait_dequeue( std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) = 0` | timeout: std::chrono::milliseconds = std::chrono::milliseconds(100) | `std::optional<command_batch>` | 阻塞等待并获取下一个待执行的批次 |
| `virtual void clear() = 0` | 无 | `void` | 清空队列中所有待处理的批次 |
| `virtual size_t get_pending_count() const = 0` | 无 | `size_t` | 获取待处理批次数 |
| `virtual queue_statistics get_statistics() const = 0` | 无 | `queue_statistics` | 获取队列统计信息（线程安全） |
| `virtual void wait_all() = 0` | 无 | `void` | 等待所有已提交的批次执行完毕 |
| `virtual void set_batch_submit_callback(std::function<void()> cb) = 0` | cb: std::function<void()> | `void` | 注册"批次已提交"回调（Task 10 与 buffer_pool 退役联动） |
| `public: submitter() = default` | 无 | `public:` | 未提供说明 |

### `gl_submitter`

继承关系：`public submitter`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void set_batch_submit_callback(std::function<void()> cb) override` | cb: std::function<void()> | `void` | 注册"批次已提交"回调（Task 10 与 buffer_pool 退役联动） |
| `std::optional<command_batch> try_dequeue() override` | 无 | `std::optional<command_batch>` | 尝试获取下一个待执行的批次（非阻塞） |
| `public: gl_submitter(size_t max_pending = 64) : max_pending_batches_(max_pending) {}` | max_pending: size_t = 64) : max_pending_batches_(max_pending | `public:` | 未提供说明 |
| `void set_batch_submit_callback(std::function<void()> cb) override { std::lock_guard lock(mutex_); batch_submit_cb_ = std::move(cb); }` | batch_submit_cb_: std::function<void()> cb) override { std::lock_guard lock(mutex_); = std::move(cb | `void` | 注册"批次已提交"回调（Task 10 与 buffer_pool 退役联动） |
| `std::lock_guard lock(mutex_)` | mutex_: mutex_ | `std::lock_guard` | 注册"批次已提交"回调（Task 10 与 buffer_pool 退役联动） |
| `batch_submit_cb_ = std::move(cb)` | cb: cb | `batch_submit_cb_ =` | 注册"批次已提交"回调（Task 10 与 buffer_pool 退役联动） |
| `bool submit(command_batch batch) override { std::lock_guard lock(mutex_); if (pending_batches_.size() >= max_pending_batches_) { print(MES::_war, "<GL_CommandQueue> 队列已满，丢弃批次: " + batch.label); return false; } batch.batch_id = next_batch_id_++; batch.submit_time = std::chrono::steady_clock::now(); insert_batch_locked(std::move(batch)); total_submitted_++; cv_.notify_one(); if (batch_submit_cb_) batch_submit_cb_(); return true; }` | submit_time: command_batch batch) override { std::lock_guard lock(mutex_); if (pending_batches_.size() >= max_pending_batches_) { print(MES::_war, "<GL_CommandQueue> 队列已满，丢弃批次: " + batch.label); return false; } batch.batch_id = next_batch_id_++; batch. = std::chrono::steady_clock::now(); insert_batch_locked(std::move(batch)); total_submitted_++; cv_.notify_one(); if (batch_submit_cb_) batch_submit_cb_( | `bool` | 提交命令批次（线程安全） |
| `print(MES::_war, "<GL_CommandQueue> 队列已满，丢弃批次: " + batch.label)` | _war: MES::, label: "<GL_CommandQueue> 队列已满，丢弃批次: " + batch. | `构造` | 提交命令批次（线程安全） |
| `batch.submit_time = std::chrono::steady_clock::now()` | 无 | `batch.submit_time =` | 提交命令批次（线程安全） |
| `insert_batch_locked(std::move(batch))` | std::move(batch): std::move(batch) | `构造` | 提交命令批次（线程安全） |
| `cv_.notify_one()` | 无 | `cv_.` | 提交命令批次（线程安全） |
| `if (batch_submit_cb_) batch_submit_cb_()` | batch_submit_cb_) batch_submit_cb_(: batch_submit_cb_) batch_submit_cb_( | `构造` | 提交命令批次（线程安全） |
| `bool submit_recorder(command_recorder& recorder, const std::string& label = "", int priority = 0) override { command_batch batch; batch.commands = recorder.extract_commands(); batch.label = label.empty() ? "batch_" + std::to_string(next_batch_id_) : label; batch.priority = priority; return submit(std::move(batch)); }` | recorder: command_recorder&, label: const std::string& = "", priority: int priority = 0) override { command_batch batch; batch.commands = recorder.extract_commands(); batch.label = label.empty() ? "batch_" + std::to_string(next_batch_id_) : label; batch. = priority; return submit(std::move(batch) | `bool` | 便捷方法：提交录制器中的命令为一批次 |
| `batch.commands = recorder.extract_commands()` | 无 | `batch.commands = recorder.` | 便捷方法：提交录制器中的命令为一批次 |
| `return submit(std::move(batch))` | std::move(batch): std::move(batch) | `return` | 便捷方法：提交录制器中的命令为一批次 |
| `std::optional<command_batch> try_dequeue() override { std::lock_guard lock(mutex_); if (pending_batches_.empty()) { return std::nullopt; } command_batch batch = std::move(pending_batches_.front()); pending_batches_.pop_front(); total_executed_++; return batch; }` | batch: ) override { std::lock_guard lock(mutex_); if (pending_batches_.empty()) { return std::nullopt; } command_batch = std::move(pending_batches_.front()); pending_batches_.pop_front( | `std::optional<command_batch>` | 尝试获取下一个待执行的批次（非阻塞） |
| `command_batch batch = std::move(pending_batches_.front())` | pending_batches_.front(): pending_batches_.front() | `command_batch batch =` | 尝试获取下一个待执行的批次（非阻塞） |
| `pending_batches_.pop_front()` | 无 | `pending_batches_.` | 尝试获取下一个待执行的批次（非阻塞） |
| `std::optional<command_batch> wait_dequeue(std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) override { std::unique_lock lock(mutex_); if (!cv_.wait_for(lock, timeout, [this] { return !pending_batches_.empty(); })) { return std::nullopt; } command_batch batch = std::move(pending_batches_.front()); pending_batches_.pop_front(); total_executed_++; return batch; }` | batch: std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) override { std::unique_lock lock(mutex_); if (!cv_.wait_for(lock, timeout, [this] { return !pending_batches_.empty(); })) { return std::nullopt; } command_batch = std::move(pending_batches_.front()); pending_batches_.pop_front( | `std::optional<command_batch>` | 阻塞等待并获取下一个待执行的批次 |
| `return !pending_batches_.empty()` | 无 | `return !pending_batches_.` | 阻塞等待并获取下一个待执行的批次 |
| `void clear() override { std::lock_guard lock(mutex_); pending_batches_.clear(); }` | ) override { std::lock_guard lock(mutex_); pending_batches_.clear(: ) override { std::lock_guard lock(mutex_); pending_batches_.clear( | `void` | 清空队列中所有待处理的批次 |
| `pending_batches_.clear()` | 无 | `pending_batches_.` | 清空队列中所有待处理的批次 |
| `size_t get_pending_count() const override { std::lock_guard lock(mutex_); return pending_batches_.size(); }` | ) const override { std::lock_guard lock(mutex_); return pending_batches_.size(: ) const override { std::lock_guard lock(mutex_); return pending_batches_.size( | `size_t` | 获取待处理批次数 |
| `return pending_batches_.size()` | 无 | `return pending_batches_.` | 获取待处理批次数 |
| `queue_statistics get_statistics() const override { std::lock_guard lock(mutex_); return { pending_batches_.size(), total_submitted_.load(), total_executed_.load(), next_batch_id_ }; }` | ) const override { std::lock_guard lock(mutex_); return { pending_batches_.size(), total_submitted_.load(), total_executed_.load(: ) const override { std::lock_guard lock(mutex_); return { pending_batches_.size(), total_submitted_.load(), total_executed_.load( | `queue_statistics` | 获取队列统计信息（线程安全） |
| `void wait_all() override { while (true) { { std::lock_guard lock(mutex_); if (pending_batches_.empty()) break; } std::this_thread::sleep_for(std::chrono::milliseconds(1)); } }` | ) override { while (true) { { std::lock_guard lock(mutex_); if (pending_batches_.empty()) break; } std::this_thread::sleep_for(std::chrono::milliseconds(1): ) override { while (true) { { std::lock_guard lock(mutex_); if (pending_batches_.empty()) break; } std::this_thread::sleep_for(std::chrono::milliseconds(1) | `void` | 等待所有已提交的批次执行完毕 |
| `std::this_thread::sleep_for(std::chrono::milliseconds(1))` | std::chrono::milliseconds(1): std::chrono::milliseconds(1) | `构造` | 等待所有已提交的批次执行完毕 |
| `private: static bool batch_before(const command_batch& a, const command_batch& b) { if (a.priority != b.priority) return a.priority < b.priority; return a.batch_id < b.batch_id; }` | a: const command_batch&, const command_batch& b) { if (a.priority !: const command_batch& b) { if (a.priority ! = b.priority | `private: static bool` | 批次全序比较（V4，替代旧 batch_priority_compare + priority_queue） |
| `void insert_batch_locked(command_batch&& batch) { auto pos = pending_batches_.begin(); while (pos != pending_batches_.end() && batch_before(*pos, batch)) { ++pos; } pending_batches_.insert(pos, std::move(batch)); }` | command_batch&& batch) { auto pos = pending_batches_.begin(); while (pos !: command_batch&& batch) { auto pos = pending_batches_.begin(); while (pos ! = pending_batches_.end() && batch_before(*pos, batch)) { ++pos; } pending_batches_.insert(pos, std::move(batch): std::move(batch) | `void` | 批次全序比较（V4，替代旧 batch_priority_compare + priority_queue） |
| `auto pos = pending_batches_.begin()` | 无 | `auto pos = pending_batches_.` | 批次全序比较（V4，替代旧 batch_priority_compare + priority_queue） |
| `pending_batches_.insert(pos, std::move(batch))` | pos: pos, std::move(batch): std::move(batch) | `pending_batches_.` | 批次全序比较（V4，替代旧 batch_priority_compare + priority_queue） |

### `command_queue`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit command_queue(std::unique_ptr<submitter> sub) : submitter_(std::move(sub))` | std::unique_ptr<submitter> sub) : submitter_(std::move(sub): std::unique_ptr<submitter> sub) : submitter_(std::move(sub) | `构造` | 默认构造：路由到软实现 gl_submitter（CPU 优先级队列） |
| `std::optional<command_batch> try_dequeue()` | 无 | `std::optional<command_batch>` | 尝试获取下一个待执行的批次（非阻塞） |
| `void clear()` | 无 | `void` | 清空队列中所有待处理的批次 |
| `queue_statistics get_statistics() const` | 无 | `queue_statistics` | 获取队列统计信息（线程安全） |
| `void set_batch_submit_callback(std::function<void()> cb)` | cb: std::function<void()> | `void` | 注册"批次已提交"回调（Task 10 缓冲池联动） |
| `public: command_queue(size_t max_pending = 64) : submitter_(std::make_unique<gl_submitter>(max_pending)) {}` | max_pending: size_t = 64) : submitter_(std::make_unique<gl_submitter>(max_pending) | `public:` | 默认构造：路由到软实现 gl_submitter（CPU 优先级队列） |
| `command_queue(command_queue&&) = default` | command_queue&&: command_queue&& | `构造` | 显式构造：注入后端 submitter（如 dx12_submitter 三队列封装） |
| `submitter* get_submitter() const { return submitter_.get(); }` | ) const { return submitter_.get(: ) const { return submitter_.get( | `submitter*` | 显式构造：注入后端 submitter（如 dx12_submitter 三队列封装） |
| `return submitter_.get()` | 无 | `return submitter_.` | 显式构造：注入后端 submitter（如 dx12_submitter 三队列封装） |
| `bool submit(command_batch batch) { if (!submitter_) { print(MES::_err, "<RHI_CommandQueue> 无有效 submitter，提交被丢弃: " + batch.label); return false; } return submitter_->submit(std::move(batch)); }` | _err: command_batch batch) { if (!submitter_) { print(MES::, "<RHI_CommandQueue> 无有效 submitter，提交被丢弃: " + batch.label); return false; } return submitter_->submit(std::move(batch): "<RHI_CommandQueue> 无有效 submitter，提交被丢弃: " + batch.label); return false; } return submitter_->submit(std::move(batch) | `bool` | 提交命令批次（线程安全） |
| `print(MES::_err, "<RHI_CommandQueue> 无有效 submitter，提交被丢弃: " + batch.label)` | _err: MES::, label: "<RHI_CommandQueue> 无有效 submitter，提交被丢弃: " + batch. | `构造` | 提交命令批次（线程安全） |
| `return submitter_->submit(std::move(batch))` | std::move(batch): std::move(batch) | `return submitter_->` | 提交命令批次（线程安全） |
| `bool submit_recorder(command_recorder& recorder, const std::string& label = "", int priority = 0) { if (!submitter_) return false; return submitter_->submit_recorder(recorder, label, priority); }` | recorder: command_recorder&, label: const std::string& = "", priority: int = 0) { if (!submitter_) return false; return submitter_->submit_recorder(recorder, label, priority | `bool` | 便捷方法：提交录制器中的命令为一批次 |
| `return submitter_->submit_recorder(recorder, label, priority)` | recorder: recorder, label: label, priority: priority | `return submitter_->` | 便捷方法：提交录制器中的命令为一批次 |
| `std::optional<command_batch> try_dequeue() { if (!submitter_) return std::nullopt; return submitter_->try_dequeue(); }` | ) { if (!submitter_) return std::nullopt; return submitter_->try_dequeue(: ) { if (!submitter_) return std::nullopt; return submitter_->try_dequeue( | `std::optional<command_batch>` | 尝试获取下一个待执行的批次（非阻塞） |
| `std::optional<command_batch> wait_dequeue(std::chrono::milliseconds timeout = std::chrono::milliseconds(100)) { if (!submitter_) return std::nullopt; return submitter_->wait_dequeue(timeout); }` | timeout: std::chrono::milliseconds = std::chrono::milliseconds(100)) { if (!submitter_) return std::nullopt; return submitter_->wait_dequeue(timeout | `std::optional<command_batch>` | 阻塞等待并获取下一个待执行的批次 |
| `return submitter_->wait_dequeue(timeout)` | timeout: timeout | `return submitter_->` | 阻塞等待并获取下一个待执行的批次 |
| `void clear() { if (submitter_) submitter_->clear(); }` | ) { if (submitter_) submitter_->clear(: ) { if (submitter_) submitter_->clear( | `void` | 清空队列中所有待处理的批次 |
| `if (submitter_) submitter_->clear()` | submitter_) submitter_->clear(: submitter_) submitter_->clear( | `构造` | 清空队列中所有待处理的批次 |
| `size_t get_pending_count() const { if (!submitter_) return 0; return submitter_->get_pending_count(); }` | ) const { if (!submitter_) return 0; return submitter_->get_pending_count(: ) const { if (!submitter_) return 0; return submitter_->get_pending_count( | `size_t` | 获取待处理批次数 |
| `return submitter_->get_pending_count()` | 无 | `return submitter_->` | 获取待处理批次数 |
| `queue_statistics get_statistics() const { if (!submitter_) return {}; return submitter_->get_statistics(); }` | ) const { if (!submitter_) return {}; return submitter_->get_statistics(: ) const { if (!submitter_) return {}; return submitter_->get_statistics( | `queue_statistics` | 获取队列统计信息（线程安全） |
| `void wait_all() { if (submitter_) submitter_->wait_all(); }` | ) { if (submitter_) submitter_->wait_all(: ) { if (submitter_) submitter_->wait_all( | `void` | 等待所有已提交的批次执行完毕 |
| `if (submitter_) submitter_->wait_all()` | submitter_) submitter_->wait_all(: submitter_) submitter_->wait_all( | `构造` | 等待所有已提交的批次执行完毕 |
| `void set_batch_submit_callback(std::function<void()> cb) { if (submitter_) submitter_->set_batch_submit_callback(std::move(cb)); }` | std::function<void()> cb) { if (submitter_) submitter_->set_batch_submit_callback(std::move(cb): std::function<void()> cb) { if (submitter_) submitter_->set_batch_submit_callback(std::move(cb) | `void` | 注册"批次已提交"回调（Task 10 缓冲池联动） |
| `if (submitter_) submitter_->set_batch_submit_callback(std::move(cb))` | submitter_) submitter_->set_batch_submit_callback(std::move(cb): submitter_) submitter_->set_batch_submit_callback(std::move(cb) | `构造` | 注册"批次已提交"回调（Task 10 缓冲池联动） |

### `command_executor`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void set_command_buffer(command_buffer* cmd_buffer)` | cmd_buffer: command_buffer* | `void` | 设置目标命令缓冲区 |
| `bool execute_batch(const command_batch& batch) { if (!cmd_buffer_) { print(MES::_err, "<CommandExecutor> 命令缓冲区未设置"); return false; } try { cmd_buffer_->begin(); for (const auto& cmd : batch.commands) { execute_command(cmd); } cmd_buffer_->end(); return true; } catch (const std::exception& e) { print(MES::_err, "<CommandExecutor> 执行批次失败: " + std::string(e.what()) + " (批次: " + batch.label + ")"); return false; }` | _err: const command_batch& batch) { if (!cmd_buffer_) { print(MES::, "<CommandExecutor> 命令缓冲区未设置"); return false; } try { cmd_buffer_->begin(); for (const auto& cmd : batch.commands) { execute_command(cmd); } cmd_buffer_->end(); return true; } catch (const std::exception& e) { print(MES::_err, "<CommandExecutor> 执行批次失败: " + std::string(e.what()) + " (批次: " + batch.label + ")": "<CommandExecutor> 命令缓冲区未设置"); return false; } try { cmd_buffer_->begin(); for (const auto& cmd : batch.commands) { execute_command(cmd); } cmd_buffer_->end(); return true; } catch (const std::exception& e) { print(MES::_err, "<CommandExecutor> 执行批次失败: " + std::string(e.what()) + " (批次: " + batch.label + ")" | `bool` | 执行单个命令批次 |
| `} size_t execute_pending(command_queue& queue)` | queue: command_queue& | `} size_t` | 非阻塞执行所有待处理批次 |
| `bool execute_one(command_queue& queue, std::chrono::milliseconds timeout = std::chrono::milliseconds(500))` | queue: command_queue&, timeout: std::chrono::milliseconds = std::chrono::milliseconds(500) | `bool` | 阻塞等待并执行一个批次 |
| `case command_type::resource_barrier: cmd_buffer_->resource_barrier(); break; case command_type::custom: if (cmd.custom_executor) { cmd.custom_executor()` | ); break; case command_type::custom: if (cmd.custom_executor) { cmd.custom_executor(: ); break; case command_type::custom: if (cmd.custom_executor) { cmd.custom_executor( | `case command_type::resource_barrier: cmd_buffer_->` | 执行单条已录制的命令 |
| `} break; default: #ifndef NDEBUG print(MES::_war, "<CommandExecutor> 未知命令类型: " + cmd.name); #else print(MES::_war, "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type))); #endif break; } } command_buffer* cmd_buffer_ = nullptr;` | _war: MES::, _war: "<CommandExecutor> 未知命令类型: " + cmd.name); #else print(MES::, "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type)): "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type)) | `} break; default: #ifndef NDEBUG` | 执行单个命令批次 |
| `public: command_executor() = default` | 无 | `public:` | 未提供说明 |
| `print(MES::_err, "<CommandExecutor> 命令缓冲区未设置")` | _err: MES::, "<CommandExecutor> 命令缓冲区未设置": "<CommandExecutor> 命令缓冲区未设置" | `构造` | 执行单个命令批次 |
| `cmd_buffer_->begin()` | 无 | `cmd_buffer_->` | 执行单个命令批次 |
| `execute_command(cmd)` | cmd: cmd | `构造` | 执行单个命令批次 |
| `cmd_buffer_->end()` | 无 | `cmd_buffer_->` | 执行单个命令批次 |
| `print(MES::_err, "<CommandExecutor> 执行批次失败: " + std::string(e.what()) + " (批次: " + batch.label + ")")` | _err: MES::, "<CommandExecutor> 执行批次失败: " + std::string(e.what()) + " (批次: " + batch.label + ")": "<CommandExecutor> 执行批次失败: " + std::string(e.what()) + " (批次: " + batch.label + ")" | `构造` | 执行单个命令批次 |
| `size_t execute_pending(command_queue& queue) { size_t executed = 0; while (auto batch = queue.try_dequeue()) { if (execute_batch(*batch)) { executed++; } } return executed; }` | batch: command_queue& queue) { size_t executed = 0; while (auto = queue.try_dequeue()) { if (execute_batch(*batch) | `size_t` | 非阻塞执行所有待处理批次 |
| `bool execute_one(command_queue& queue, std::chrono::milliseconds timeout = std::chrono::milliseconds(500)) { auto batch = queue.wait_dequeue(timeout); if (!batch) return false; return execute_batch(*batch); }` | queue: command_queue&, batch: std::chrono::milliseconds timeout = std::chrono::milliseconds(500)) { auto = queue.wait_dequeue(timeout); if (!batch) return false; return execute_batch(*batch | `bool` | 阻塞等待并执行一个批次 |
| `auto batch = queue.wait_dequeue(timeout)` | timeout: timeout | `auto batch = queue.` | 阻塞等待并执行一个批次 |
| `return execute_batch(*batch)` | batch: * | `return` | 阻塞等待并执行一个批次 |
| `bool execute_recorder(command_recorder& recorder) { command_batch batch; batch.commands = recorder.extract_commands(); batch.label = "direct_execute"; return execute_batch(batch); }` | label: command_recorder& recorder) { command_batch batch; batch.commands = recorder.extract_commands(); batch. = "direct_execute"; return execute_batch(batch | `bool` | 直接执行录制器中的命令（不经过队列） |
| `batch.commands = recorder.extract_commands()` | 无 | `batch.commands = recorder.` | 直接执行录制器中的命令（不经过队列） |
| `return execute_batch(batch)` | batch: batch | `return` | 直接执行录制器中的命令（不经过队列） |
| `private: void execute_command(const recorded_command& cmd) { switch (cmd.type) { case command_type::draw: cmd_buffer_->draw(cmd.vertex_count, cmd.instance_count); break; case command_type::draw_indexed: cmd_buffer_->draw_indexed(cmd.index_count, cmd.instance_count); break; case command_type::dispatch: cmd_buffer_->dispatch(cmd.group_x, cmd.group_y, cmd.group_z); break; case command_type::resource_barrier: cmd_buffer_->resource_barrier(); break; case command_type::custom: if (cmd.custom_executor) { cmd.custom_executor(); } break; default: #ifndef NDEBUG print(MES::_war, "<CommandExecutor> 未知命令类型: " + cmd.name); #else print(MES::_war, "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type))); #endif break; } }` | const recorded_command& cmd) { switch (cmd.type) { case command_type::draw: cmd_buffer_->draw(cmd.vertex_count, cmd.instance_count); break; case command_type::draw_indexed: cmd_buffer_->draw_indexed(cmd.index_count, cmd.instance_count); break; case command_type::dispatch: cmd_buffer_->dispatch(cmd.group_x, cmd.group_y, cmd.group_z); break; case command_type::resource_barrier: cmd_buffer_->resource_barrier(); break; case command_type::custom: if (cmd.custom_executor) { cmd.custom_executor(); } break; default: #ifndef NDEBUG print(MES::_war, "<CommandExecutor> 未知命令类型: " + cmd.name); #else print(MES::_war, "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type)): const recorded_command& cmd) { switch (cmd.type) { case command_type::draw: cmd_buffer_->draw(cmd.vertex_count, cmd.instance_count); break; case command_type::draw_indexed: cmd_buffer_->draw_indexed(cmd.index_count, cmd.instance_count); break; case command_type::dispatch: cmd_buffer_->dispatch(cmd.group_x, cmd.group_y, cmd.group_z); break; case command_type::resource_barrier: cmd_buffer_->resource_barrier(); break; case command_type::custom: if (cmd.custom_executor) { cmd.custom_executor(); } break; default: #ifndef NDEBUG print(MES::_war, "<CommandExecutor> 未知命令类型: " + cmd.name); #else print(MES::_war, "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type)) | `private: void` | 执行单条已录制的命令 |
| `case command_type::draw: cmd_buffer_->draw(cmd.vertex_count, cmd.instance_count)` | vertex_count: cmd., instance_count: cmd. | `case command_type::draw: cmd_buffer_->` | 执行单条已录制的命令 |
| `case command_type::draw_indexed: cmd_buffer_->draw_indexed(cmd.index_count, cmd.instance_count)` | index_count: cmd., instance_count: cmd. | `case command_type::draw_indexed: cmd_buffer_->` | 执行单条已录制的命令 |
| `case command_type::dispatch: cmd_buffer_->dispatch(cmd.group_x, cmd.group_y, cmd.group_z)` | group_x: cmd., group_y: cmd., group_z: cmd. | `case command_type::dispatch: cmd_buffer_->` | 执行单条已录制的命令 |
| `case command_type::resource_barrier: cmd_buffer_->resource_barrier()` | 无 | `case command_type::resource_barrier: cmd_buffer_->` | 执行单条已录制的命令 |
| `cmd.custom_executor()` | 无 | `cmd.` | 执行单条已录制的命令 |
| `default: #ifndef NDEBUG print(MES::_war, "<CommandExecutor> 未知命令类型: " + cmd.name)` | _war: MES::, name: "<CommandExecutor> 未知命令类型: " + cmd. | `default: #ifndef NDEBUG` | 执行单条已录制的命令 |
| `#else print(MES::_war, "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type)))` | _war: MES::, "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type)): "<CommandExecutor> 未知命令类型: " + std::to_string(static_cast<int>(cmd.type)) | `#else` | 执行单条已录制的命令 |

### `threaded_renderer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `command_recorder& begin_frame_work()` | 无 | `command_recorder&` | 在工作线程中开始录制帧命令 |
| `bool execute_one(std::chrono::milliseconds timeout = std::chrono::milliseconds(10))` | timeout: std::chrono::milliseconds = std::chrono::milliseconds(10) | `bool` | 主线程：阻塞等待并执行一个批次 |
| `command_queue& get_queue()` | 无 | `command_queue&` | 获取关联的命令队列引用 |
| `public: threaded_renderer(command_queue& queue, command_executor& executor) : queue_(&queue), executor_(&executor) {}` | queue: command_queue&, executor: command_executor& executor) : queue_(&queue), executor_(& | `public:` | 未提供说明 |
| `command_recorder& begin_frame_work() { work_recorder_.begin(); return work_recorder_; }` | ) { work_recorder_.begin(: ) { work_recorder_.begin( | `command_recorder&` | 在工作线程中开始录制帧命令 |
| `work_recorder_.begin()` | 无 | `work_recorder_.` | 在工作线程中开始录制帧命令 |
| `void submit_work(const std::string& label = "", int priority = 0) { work_recorder_.end(); queue_->submit_recorder(work_recorder_, label, priority); }` | label: const std::string& = "", priority: int = 0) { work_recorder_.end(); queue_->submit_recorder(work_recorder_, label, priority | `void` | 提交工作线程录制的命令到主队列 |
| `work_recorder_.end()` | 无 | `work_recorder_.` | 提交工作线程录制的命令到主队列 |
| `queue_->submit_recorder(work_recorder_, label, priority)` | work_recorder_: work_recorder_, label: label, priority: priority | `queue_->` | 提交工作线程录制的命令到主队列 |
| `size_t execute_all() { return executor_->execute_pending(*queue_); }` | queue_: ) { return executor_->execute_pending(* | `size_t` | 主线程：执行队列中的所有待处理命令 |
| `return executor_->execute_pending(*queue_)` | queue_: * | `return executor_->` | 主线程：执行队列中的所有待处理命令 |
| `return executor_->execute_one(*queue_, timeout)` | queue_: *, timeout: timeout | `return executor_->` | 主线程：阻塞等待并执行一个批次 |
| `command_recorder& get_work_recorder() { return work_recorder_; }` | 无 | `command_recorder&` | 获取工作线程使用的 recorder 引用 |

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

## 7. T5 增补（2026-11-06）：DX12 并发提交支持

> 方案 §6 T5（R10/R11）落点；实现见 `include/rhi/directx12/dx12_command.h` /
> `dx12_context.h` / `dx12_staging_buffer.h` 与 `include/rhi/context.h`。

### 7.1 fence CPU 等待：按线程私有事件（B-3 单等待契约解除）

- **旧行为**：`wait_for_queue` 与 `wait_for_direct_fence_value` 共用 `m_fence_*_event`，
  契约为「同一时刻至多一次 DIRECT fence CPU 等待」——V2 多帧并发提交与按帧等待顶撞。
- **T5 行为**：每次 CPU wait 使用**调用线程私有**的手动复位事件
  （`rhi::directx12::current_fence_wait_event()` 内 `static thread_local thread_fence_wait_event`，
  每线程独享一份；线程退出时 thread_local 对象析构 → RAII `CloseHandle`，从不等待的线程不创建句柄）。
  `ResetEvent` / `SetEventOnCompletion` / `WaitForSingleObject` 全部落在同一私有句柄上；
  fence 侧 `SetEventOnCompletion` 本就支持多事件、`m_fence_value` 单调 ⇒ **多值在飞 +
  多线程按帧等待互不干扰**。`m_fence_*_event` 成员保留创建但不再参与等待。
  **修复轮 P1 说明**：初版实现漏写 `thread_local`（函数内 `static` 裸对象），所谓「线程私有」
  实为**进程级共享单事件**——多线程在同一 DIRECT 队列 fence 上 ResetEvent /
  SetEventOnCompletion / WaitForSingleObject 打同一句柄，会互相**提前唤醒**（等大值的线程
  被小值完成唤醒）或**漏信号**等到超时，B-3 单等待契约并未真正解除；已改为
  `static thread_local`（`dx12_context.h:117-124`），并在 `test_v2_dx12_parallel` 连续 3 轮
  直跑 + deferred 回归复验。
- **不变面（C1）**：7 类既有等待调用方（V1 逐算子 `submit_and_wait`、测试
  `wait_deferred`、`execute_and_wait`/`wait_all`、三段传输 `wait_for_gpu`、
  dx12_resources/context 自身各点）语义、次数与超时全部不变；观测计数
  （`fence_wait_count()/fence_wait_us()`，`types.h`）口径不变。
- 锁序：`frame_slot::m → compute_shader_dispatcher::cache_mutex_`（单向）；
  本池/本事件无跨锁嵌套。

### 7.2 dx12_command_pool / dx12_buffer_pool：并发锁

- `dx12_command_pool::m_allocator_mutex`：allocator 取用/归还/预分配/诊断读全程持锁
  （多帧并发 `create_command_buffer` = V2 每帧独立 recorder 的直接前提）。
- `dx12_buffer_pool::m_pool_mutex`：`acquire`/归还（gpu_tensor 删除器 `retire_raw`）/
  `retire_until`/`stats_summary`/`emergency_evict_bucket` 公共入口持锁；OOM 救援在
  `acquire` 已持锁时走 `emergency_evict_bucket_locked` 内部变体（禁止重入）。
  **实证**：无锁时 3 帧并发 V2 压测出现 `0xC0000374` 堆损坏；加锁后
  `test_v2_dx12_parallel` T2 连续多轮通过、退出干净。

### 7.3 帧数可配（原硬编码 2）

- `dx12_context::m_frame_count` 由 `static const UINT = 2` 改为成员（默认 2 = 旧行为），
  经 `rhi::context::set_frame_count(n)`（DX12 覆盖，交换链已创建时拒绝并告警）/
  `frame_count()` 读取；`compute_context::request_frame_count(n)` 为 AI 侧入口，
  V2 在 `build_dag`/`set_device(RHI)` 时传 `max_concurrent_frames`（**≥ max_inflight**）。
- 其它后端继承基类默认（返回 false/0）⇒ 行为零变化。

### 7.4 D3D12 调试层探测口径（R10/R11，硬要求）

- **探测方式**（`dx12_context.h`：`probe_dx12_debug_layer()`）：
  ① `D3D12GetDebugInterface` 取 `ID3D12Debug` / `ID3D12Debug1`（接口可查询性）；
  ② 设备 `QueryInterface(ID3D12InfoQueue)`——调试层对该设备生效的实证，
  由 `dx12_context` 建设备时写入进程级 `dx12_debug_device_state()`。
  结论三态：`ON（带调试层，2–3 倍开销，测量无效）` / `OFF` /
  `未知（按 OFF 口径记录）`（接口可查但进程内未建 DX12 设备）。
- **打印落点**：DX12 初始化日志 `<DX12_Context> D3D12 调试层: …`（ON 时附
  「测量无效」警告）；基准 `[BENCH-ENV] … debug_layer="…"` 与逐臂
  `[BENCH-ARM-STATE] arm=V1|V2 debug_layer="…"`；计时轮另打逐臂**设备自证**行
  `[BENCH-ARM-STATE] arm=V1|V2 device="RHI|CPU"`（`engine->device()` 实值——
  `--device rhi` 接线成功 ⇒ `RHI`、缺省 ⇒ `CPU`；实测与请求设备不一致 ⇒
  「测量无效（设备未接线）」跳过判定，不产出结论）。
- **判定口径（R10/R11）**：调试层按 dispatch 计 2–3 倍开销 ⇒ **ON 时 2.5×/单帧
  断言不作为结论**：标注「测量无效（带调试层）」并跳过，**两臂数字同时作废**
  （不是只作废 V2），关层重采 V1 基线再判；两臂必须同进程同状态、逐臂打印并断言
  一致；状态不一致同样不判。**阈值本身（tp_ratio≥2.5、lat_ok≤1.0）不改**——状态门
  只决定「判不判」。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


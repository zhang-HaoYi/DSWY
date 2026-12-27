# compute_shader

> 模块文件：`include/rhi/compute_shader.h`（声明） / 无独立 `.cpp`
> 职责：定义 compute_dispatch_dims、compute_shader_config、compute_result、deferred_submit_result、compute_shader_dispatcher 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/compute_shader.h` 的职责是：定义 compute_dispatch_dims、compute_shader_config、compute_result、deferred_submit_result、compute_shader_dispatcher 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `compute_dispatch_dims` | 计算着色器调度维度 | 具体后端或调用方按接口使用 |
| `compute_shader_config` | 计算着色器配置 | 具体后端或调用方按接口使用 |
| `compute_result` | 计算着色器执行结果 | 具体后端或调用方按接口使用 |
| `deferred_submit_result` | 无 GPU 工作（未开批/空批）时为 k_deferred_completed_token（wait = 无事可等，成功） | 具体后端或调用方按接口使用 |
| `compute_shader_dispatcher` | 使用现有的 device/command_pool/command_buffer 基础设施 | 具体后端或调用方按接口使用 |
| `shader_cache_entry` | 着色器缓存条目 | 具体后端或调用方按接口使用 |

设计要点：

- `compute_dispatch_dims`：计算着色器调度维度
- `compute_shader_config`：计算着色器配置
- `compute_result`：计算着色器执行结果
- `deferred_submit_result`：无 GPU 工作（未开批/空批）时为 k_deferred_completed_token（wait = 无事可等，成功）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/compute_shader.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `device.h` | 由源码声明引入 |
| `#include` | `resources.h` | 由源码声明引入 |
| `#include` | `descriptor_set.h` | 由源码声明引入 |
| `#include` | `command_queue.h` | 由源码声明引入 |
| `#include` | `fp16_env.h` | 由源码声明引入 |
| `#include` | `../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `cstdlib` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |
| `#include` | `glm/glm.hpp` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `unordered_set` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `dswy_rhi` 决定。

## 3. 类型定义

### `struct compute_dispatch_dims`

计算着色器调度维度

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `group_count_x` | `uint32_t` | `1` | 未提供说明 |
| `group_count_y` | `uint32_t` | `1` | 未提供说明 |
| `group_count_z` | `uint32_t` | `1` | 未提供说明 |

### `struct compute_shader_config`

计算着色器配置

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `shader_source` | `std::string` | `见定义` | 着色器源代码 |
| `entry_point` | `std::string` | `"main"` | 入口点 |
| `local_size_x` | `uint32_t` | `256` | 本地工作组大小X |
| `local_size_y` | `uint32_t` | `1` | 本地工作组大小Y |
| `local_size_z` | `uint32_t` | `1` | 本地工作组大小Z |
| `name` | `std::string` | `见定义` | 可选的着色器名称 |
| `push_constants` | `std::vector<uint32_t>` | `见定义` | 推送常量（根常量，替代cbuffer） |

### `struct compute_result`

计算着色器执行结果

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `success` | `bool` | `false` | 未提供说明 |
| `error_message` | `std::string` | `见定义` | 未提供说明 |
| `elapsed_us` | `uint64_t` | `0` | 执行耗时（微秒） |

### `struct deferred_submit_result`

无 GPU 工作（未开批/空批）时为 k_deferred_completed_token（wait = 无事可等，成功）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `result` | `compute_result` | `见定义` | 未提供说明 |
| `token` | `uint64_t` | `k_deferred_completed_token` | 未提供说明 |

### `class compute_shader_dispatcher`

使用现有的 device/command_pool/command_buffer 基础设施

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `true` | `return` | `见定义` | 未提供说明 |

### `struct shader_cache_entry`

着色器缓存条目

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `shader` | `std::shared_ptr<shader>` | `见定义` | 未提供说明 |
| `layout` | `std::unique_ptr<pipeline_layout>` | `见定义` | 未提供说明 |
| `pipeline` | `std::unique_ptr<compute_pipeline>` | `见定义` | 未提供说明 |
| `is_valid` | `bool` | `false` | 未提供说明 |

### `class descriptor_set_layout_impl`

将 unique_ptr 转换为 shared_ptr 的辅助函数

无公开字段。

### `struct descriptor_write_key`

强制全部指纹恒同 + DSWY_RHI_DESC_CACHE_NO_BUCKET_COMPARE=1 跳过二次比对可复现错命中

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `binding` | `uint32_t` | `0` | 未提供说明 |
| `type` | `descriptor_type` | `descriptor_type::storage_buffer` | 未提供说明 |
| `array_element` | `uint32_t` | `0` | 未提供说明 |
| `raw` | `bool` | `false` | 未提供说明 |
| `resource` | `uintptr_t` | `0` | 指纹字段：资源对象地址 |
| `discriminant` | `uintptr_t` | `0` | 完整键字段（不入指纹）：buffer→字节数 / texture→原生句柄 |

### `struct descriptor_cache_key`

完整键字段（不入指纹）：buffer→字节数 / texture→原生句柄

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `shader_id` | `std::string` | `见定义` | shader 缓存键（name 或源码头） |
| `bindings` | `std::vector<descriptor_binding>` | `见定义` | 布局绑定快照（按 binding 序） |
| `writes` | `std::vector<descriptor_write_key>` | `见定义` | 资源写入快照（按 binding 全序） |
| `pool_generation` | `uint64_t` | `0` | 池纪元快照（P1-1）：插入时池纪元，查找期不一致即 miss |

### `struct descriptor_set_cache_entry`

池纪元快照（P1-1）：插入时池纪元，查找期不一致即 miss

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `key` | `descriptor_cache_key` | `见定义` | 完整键快照（插入时一次，V5 桶内二次比对） |
| `layout` | `std::shared_ptr<descriptor_set_layout>` | `见定义` | 布局对象需与 set 同生命周期（DX12 依赖布局计数） |
| `set` | `std::shared_ptr<descriptor_set>` | `见定义` | 布局对象需与 set 同生命周期（DX12 依赖布局计数） |

### `struct batch_dispatch_entry`

后续命令零快照拷贝（shared_ptr 句柄按条引用同一批上下文保活）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `pipeline` | `compute_pipeline*` | `nullptr` | 管线裸指针（shader_cache_ 持活至调度器销毁） |
| `layout` | `pipeline_layout*` | `nullptr` | 布局裸指针（同上） |
| `set` | `std::shared_ptr<descriptor_set>` | `见定义` | 描述符集保活（批尾执行时绑定） |
| `pc` | `std::vector<uint32_t>` | `见定义` | push constant 快照 |
| `dims` | `compute_dispatch_dims` | `见定义` | 调度维度快照 |
| `barrier_buffers` | `std::vector<buffer*>` | `见定义` | 已去重的屏障目标（录制序去重，T1 同思路） |
| `barrier_owners` | `std::vector<std::shared_ptr<buffer>>` | `见定义` | 生命周期保活至本批执行完 |
| `narrow` | `bool` | `true` | 屏障缩窄开关快照（回退语义不变） |

### `struct batch_dispatch_context`

屏障缩窄开关快照（回退语义不变）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `entries` | `std::vector<batch_dispatch_entry>` | `见定义` | 每批（每录制段）一次分配 |

### `struct particle`

粒子系统更新计算着色器模板

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `position` | `vec3` | `见定义` | 未提供说明 |
| `velocity` | `vec3` | `见定义` | 未提供说明 |
| `lifetime` | `float` | `见定义` | 未提供说明 |
| `age` | `float` | `见定义` | 未提供说明 |

## 4. API 参考

### `compute_dispatch_dims`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static compute_dispatch_dims from_global(uint32_t global_x, uint32_t local_size_x, uint32_t global_y = 1, uint32_t local_size_y = 1, uint32_t global_z = 1, uint32_t local_size_z = 1)` | global_x: uint32_t, local_size_x: uint32_t, global_y: uint32_t = 1, local_size_y: uint32_t = 1, global_z: uint32_t = 1, local_size_z: uint32_t = 1 | `compute_dispatch_dims` | 未提供说明 |
| `uint32_t total_groups() const` | 无 | `uint32_t` | 未提供说明 |
| `static compute_dispatch_dims from_global(uint32_t global_x, uint32_t local_size_x, uint32_t global_y = 1, uint32_t local_size_y = 1, uint32_t global_z = 1, uint32_t local_size_z = 1) { compute_dispatch_dims dims; dims.group_count_x = (global_x + local_size_x - 1) / local_size_x; dims.group_count_y = (global_y + local_size_y - 1) / local_size_y; dims.group_count_z = (global_z + local_size_z - 1) / local_size_z; return dims; }` | global_x: uint32_t, local_size_x: uint32_t, global_y: uint32_t = 1, local_size_y: uint32_t = 1, global_z: uint32_t = 1, group_count_z: uint32_t local_size_z = 1) { compute_dispatch_dims dims; dims.group_count_x = (global_x + local_size_x - 1) / local_size_x; dims.group_count_y = (global_y + local_size_y - 1) / local_size_y; dims. = (global_z + local_size_z - 1 | `compute_dispatch_dims` | 未提供说明 |

### `compute_result`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool is_valid() const` | 无 | `bool` | 未提供说明 |

### `compute_shader_dispatcher`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~compute_shader_dispatcher()` | 无 | `析构` | 析构路径调用 shutdown(false)：不取本线程 TLS 绑定表（MSVC 退出期 thread_local 已先析构），跨线程 registry 清除照做（compute_shader.h:112-117） |
| `bool initialize(std::shared_ptr<device> dev) { if (!dev) { print(MES::_err, "<ComputeDispatcher> 设备为空"); return false; } device_ = dev; command_pool_ = device_->create_command_pool(); if (!command_pool_) { print(MES::_err, "<ComputeDispatcher> 创建命令池失败"); return false; } descriptor_pool_create_info pool_info; pool_info.max_sets = 16; pool_info.pool_sizes = { {descriptor_type::uniform_buffer, 16}, {descriptor_type::storage_buffer, 16}, {descriptor_type::combined_image_sampler, 16}, {descriptor_type::storage_image, 16} }; descriptor_pool_ = device_->create_descriptor_pool(pool_info)` | _err: std::shared_ptr<device> dev) { if (!dev) { print(MES::, descriptor_pool_: "<ComputeDispatcher> 设备为空"); return false; } device_ = dev; command_pool_ = device_->create_command_pool(); if (!command_pool_) { print(MES::_err, "<ComputeDispatcher> 创建命令池失败"); return false; } descriptor_pool_create_info pool_info; pool_info.max_sets = 16; pool_info.pool_sizes = { {descriptor_type::uniform_buffer, 16}, {descriptor_type::storage_buffer, 16}, {descriptor_type::combined_image_sampler, 16}, {descriptor_type::storage_image, 16} }; = device_->create_descriptor_pool(pool_info | `bool` | 初始化调度器 |
| `if (!descriptor_pool_)` | descriptor_pool_: ! | `构造` | 未提供说明 |
| `initialized_ = true; return true; } void shutdown(bool clear_local_tls = true)` | 无 | `initialized_ = true; return true; } void` | 未提供说明 |
| `bool is_initialized() const` | 无 | `bool` | 是否已初始化 |
| `} bool is_batching() const { return batch_active_` | 无 | `} bool` | 是否处于批次录制模式（读回类操作须先强制批次边界同步） |
| `} void flush_batch_if_active() { if (!batch_active_) return` | batch_active_: ) { if (! | `} void` | 批内临时同步：提交并执行已录制命令（批尾一次同步），随后继续录制 用于批内 CPU 读回需求（download_tensor/update_tensor 等）：读回前必须 保证此前录制的 GPU 计算已执行完毕，否则读回数据为过期值 |
| `end_batch_submit_internal(true)` | true: true | `构造` | 未提供说明 |
| `} compute_result end_batch_submit() { return end_batch_submit_internal(false)` | false: ) { return end_batch_submit_internal( | `} compute_result` | 提交批次并统一等待（批尾一次同步 + 缓冲池退役） 批内算子间依赖由 uav_barrier 解决，无 CPU 介入 |
| `} deferred_submit_result end_batch_submit_deferred() { deferred_submit_result out` | 无 | `} deferred_submit_result` | wait_deferred(token)：阻塞至该提交完成，随后执行被推迟的批尾退役账本 |
| `out.result = end_batch_submit_internal(false, &out.token)` | false: false, token: &out. | `out.result =` | 未提供说明 |
| `if (!out.result.success)` | success: !out.result. | `构造` | 未提供说明 |
| `return out; } compute_result wait_deferred(uint64_t token)` | token: uint64_t | `return out; } compute_result` | 阻塞等待延迟提交（token 见 end_batch_submit_deferred 契约） |
| `bool is_deferred_pending() const` | 无 | `bool` | 是否存在未等待的延迟提交（begin_batch 会被拒绝 |
| `print(MES::_log, "<ComputeDispatcher> 着色器缓存命中: " + cache_key)` | _log: MES::, cache_key: "<ComputeDispatcher> 着色器缓存命中: " + | `构造` | 未提供说明 |
| `} shader_config_ = config; push_constant_data_ = config.push_constants; shader_cache_key_.assign(cache_key); print(MES::_log, "<ComputeDispatcher> 编译计算着色器: " + cache_key); rhi::shader_name_hint_guard _name_hint(config.name); auto shader_unique = device_->create_shader(config.shader_source, config.entry_point); if (!shader_unique)` | _log: cache_key); print(MES::, shader_unique: "<ComputeDispatcher> 编译计算着色器: " + cache_key); rhi::shader_name_hint_guard _name_hint(config.name); auto = device_->create_shader(config.shader_source, config.entry_point); if (!shader_unique | `} shader_config_ = config; push_constant_data_ = config.push_constants; shader_cache_key_.` | 未提供说明 |
| `public: compute_shader_dispatcher() = default` | 无 | `public:` | 未提供说明 |
| `print(MES::_err, "<ComputeDispatcher> 设备为空")` | _err: MES::, "<ComputeDispatcher> 设备为空": "<ComputeDispatcher> 设备为空" | `构造` | 未提供说明 |
| `command_pool_ = device_->create_command_pool()` | 无 | `command_pool_ = device_->` | 未提供说明 |
| `print(MES::_err, "<ComputeDispatcher> 创建命令池失败")` | _err: MES::, "<ComputeDispatcher> 创建命令池失败": "<ComputeDispatcher> 创建命令池失败" | `构造` | 未提供说明 |
| `descriptor_pool_ = device_->create_descriptor_pool(pool_info)` | pool_info: pool_info | `descriptor_pool_ = device_->` | 未提供说明 |
| `print(MES::_war, "<ComputeDispatcher> 创建描述符池失败，资源绑定功能受限")` | _war: MES::, "<ComputeDispatcher> 创建描述符池失败，资源绑定功能受限": "<ComputeDispatcher> 创建描述符池失败，资源绑定功能受限" | `构造` | 未提供说明 |
| `void shutdown(bool clear_local_tls = true) { if (deferred_pending_) { wait_deferred_internal(deferred_token_); } deferred_pending_ = false; deferred_token_ = k_deferred_invalid_token; deferred_cmd_buffer_.reset(); shader_cache_.clear(); descriptor_set_cache_.clear(); descriptor_set_.reset(); descriptor_pool_.reset(); pipeline_.reset(); layout_.reset(); command_pool_.reset(); batch_active_ = false; batch_recorder_.reset(); batch_cmd_buffer_.reset(); batch_ctx_.reset(); dirty_buffers_.clear(); on_pool_advance_ = nullptr; on_pool_retire_all_ = nullptr; on_pool_retire_batch_ = nullptr; on_pool_generation_ = nullptr; device_.reset(); initialized_ = false; }` | on_pool_generation_: ) { if (deferred_pending_) { wait_deferred_internal(deferred_token_); } deferred_pending_ = false; deferred_token_ = k_deferred_invalid_token; deferred_cmd_buffer_.reset(); shader_cache_.clear(); descriptor_set_cache_.clear(); descriptor_set_.reset(); descriptor_pool_.reset(); pipeline_.reset(); layout_.reset(); command_pool_.reset(); batch_active_ = false; batch_recorder_.reset(); batch_cmd_buffer_.reset(); batch_ctx_.reset(); dirty_buffers_.clear(); on_pool_advance_ = nullptr; on_pool_retire_all_ = nullptr; on_pool_retire_batch_ = nullptr; = nullptr; device_.reset( | `void` | 关闭；崩溃修复轮签名加 `clear_local_tls`（缺省 true=显式运行期语义，析构路径传 false、不取本线程 TLS，口径见 §7.1）；本行主体为 T5 多槽前的生成器旧稿（单槽成员名已失效），现行实现以头文件 `shutdown()`（compute_shader.h:167-217）为准 |
| `wait_deferred_internal(deferred_token_)` | deferred_token_: deferred_token_ | `构造` | 析构兜底：延迟提交未 wait 即析构 —— 先等 GPU 完成再释放资源 （否则 DX12 命令分配器/缓冲在 GPU 仍引用时销毁 |
| `deferred_cmd_buffer_.reset()` | 无 | `deferred_cmd_buffer_.` | 未提供说明 |
| `shader_cache_.clear()` | 无 | `shader_cache_.` | 未提供说明 |
| `void begin_batch() { if (deferred_pending_) { print(MES::_err, "<ComputeDispatcher> 存在未等待的延迟提交，请先调用 wait_deferred，begin_batch 拒绝"); return; } if (batch_active_) { print(MES::_war, "<ComputeDispatcher> 已在批次录制中，begin_batch 忽略"); return; } if (!command_pool_) { print(MES::_err, "<ComputeDispatcher> 命令池未就绪，无法开始批次录制"); return; } batch_active_ = true; dirty_buffers_.clear(); batch_ctx_.reset(); batch_recorder_.begin(); batch_cmd_buffer_ = command_pool_->create_command_buffer(); if (batch_cmd_buffer_) { batch_cmd_buffer_->begin(); } print(MES::_log, "<ComputeDispatcher> 开始批次录制"); }` | _err: ) { if (deferred_pending_) { print(MES::, _war: "<ComputeDispatcher> 存在未等待的延迟提交，请先调用 wait_deferred，begin_batch 拒绝"); return; } if (batch_active_) { print(MES::, _err: "<ComputeDispatcher> 已在批次录制中，begin_batch 忽略"); return; } if (!command_pool_) { print(MES::, batch_cmd_buffer_: "<ComputeDispatcher> 命令池未就绪，无法开始批次录制"); return; } batch_active_ = true; dirty_buffers_.clear(); batch_ctx_.reset(); batch_recorder_.begin(); = command_pool_->create_command_buffer(); if (batch_cmd_buffer_) { batch_cmd_buffer_->begin(); } print(MES::_log, "<ComputeDispatcher> 开始批次录制" | `void` | 进入批次录制模式（创建 command_recorder |
| `print(MES::_err, "<ComputeDispatcher> 存在未等待的延迟提交，请先调用 wait_deferred，begin_batch 拒绝")` | _err: MES::, "<ComputeDispatcher> 存在未等待的延迟提交，请先调用 wait_deferred，begin_batch 拒绝": "<ComputeDispatcher> 存在未等待的延迟提交，请先调用 wait_deferred，begin_batch 拒绝" | `构造` | T2-A 安全规则：延迟提交未 wait 前禁止开新批——待等项持有上一批的 命令缓冲（DX12 分配器保活）与批尾退役/描述符缓存决策，新批录制会把 两批的批尾账本拆到两个 wait 上（跨批流水语义留给 T13 专项分析后再放宽） |
| `print(MES::_war, "<ComputeDispatcher> 已在批次录制中，begin_batch 忽略")` | _war: MES::, "<ComputeDispatcher> 已在批次录制中，begin_batch 忽略": "<ComputeDispatcher> 已在批次录制中，begin_batch 忽略" | `构造` | 未提供说明 |
| `print(MES::_err, "<ComputeDispatcher> 命令池未就绪，无法开始批次录制")` | _err: MES::, "<ComputeDispatcher> 命令池未就绪，无法开始批次录制": "<ComputeDispatcher> 命令池未就绪，无法开始批次录制" | `构造` | 未提供说明 |
| `batch_recorder_.begin()` | 无 | `batch_recorder_.` | 未提供说明 |
| `batch_cmd_buffer_ = command_pool_->create_command_buffer()` | 无 | `batch_cmd_buffer_ = command_pool_->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> 开始批次录制")` | _log: MES::, "<ComputeDispatcher> 开始批次录制": "<ComputeDispatcher> 开始批次录制" | `构造` | 未提供说明 |
| `void flush_batch_if_active() { if (!batch_active_) return; end_batch_submit_internal(true); }` | true: ) { if (!batch_active_) return; end_batch_submit_internal( | `void` | 批内临时同步：提交并执行已录制命令（批尾一次同步），随后继续录制 用于批内 CPU 读回需求（download_tensor/update_tensor 等）：读回前必须 保证此前录制的 GPU 计算已执行完毕，否则读回数据为过期值 |
| `return end_batch_submit_internal(false)` | false: false | `return` | 未提供说明 |
| `deferred_submit_result end_batch_submit_deferred() { deferred_submit_result out; out.result = end_batch_submit_internal(false, &out.token); if (!out.result.success) { if (deferred_pending_) wait_deferred_internal(out.token); out.token = k_deferred_invalid_token; } return out; }` | result: ) { deferred_submit_result out; out. = end_batch_submit_internal(false, token: &out.token); if (!out.result.success) { if (deferred_pending_) wait_deferred_internal(out. | `deferred_submit_result` | wait_deferred(token)：阻塞至该提交完成，随后执行被推迟的批尾退役账本 |
| `if (deferred_pending_) wait_deferred_internal(out.token)` | token: deferred_pending_) wait_deferred_internal(out. | `构造` | 失败路径：不给调用方留下句柄契约（结果已失败 ⇒ 无须 wait） |
| `compute_result wait_deferred(uint64_t token) { compute_result result; if (token == k_deferred_invalid_token) { result.error_message = "wait_deferred: 无效 token（0）——提交失败或未调用 end_batch_submit_deferred"; print(MES::_err, "<ComputeDispatcher> {}", result.error_message); return result; } if (!deferred_pending_) { if (token == k_deferred_completed_token) { result.success = true; return result; } result.error_message = "wait_deferred: token 未注册或已被消费（一次性句柄）"; print(MES::_err, "<ComputeDispatcher> {}", result.error_message); return result; } if (token != deferred_token_) { result.error_message = "wait_deferred: token 与当前待等项不匹配（过期或伪造句柄）"; print(MES::_err, "<ComputeDispatcher> {}", result.error_message); return result; } result.success = wait_deferred_internal(token); if (!result.success) { result.error_message = "wait_deferred: 等待 GPU 完成失败"; } return result; }` | error_message: uint64_t token) { compute_result result; if (token == k_deferred_invalid_token) { result. = "wait_deferred: 无效 token（0）——提交失败或未调用 end_batch_submit_deferred"; print(MES::_err, "<ComputeDispatcher> {}": "<ComputeDispatcher> {}", error_message: result.error_message); return result; } if (!deferred_pending_) { if (token == k_deferred_completed_token) { result.success = true; return result; } result. = "wait_deferred: token 未注册或已被消费（一次性句柄）"; print(MES::_err, "<ComputeDispatcher> {}": "<ComputeDispatcher> {}", error_message: result.error_message); return result; } if (token != deferred_token_) { result. = "wait_deferred: token 与当前待等项不匹配（过期或伪造句柄）"; print(MES::_err, "<ComputeDispatcher> {}": "<ComputeDispatcher> {}", success: result.error_message); return result; } result. = wait_deferred_internal(token); if (!result.success | `compute_result` | 阻塞等待延迟提交（token 见 end_batch_submit_deferred 契约） |
| `print(MES::_err, "<ComputeDispatcher> {}", result.error_message)` | _err: MES::, "<ComputeDispatcher> {}": "<ComputeDispatcher> {}", error_message: result. | `构造` | 未提供说明 |
| `result.success = wait_deferred_internal(token)` | token: token | `result.success =` | 未提供说明 |
| `uint64_t deferred_token() const { return deferred_pending_ ? deferred_token_ : k_deferred_completed_token; }` | 无 | `uint64_t` | 当前待等句柄（无待等项返回 k_deferred_completed_token） |
| `void set_pool_linkage(std::function<void()> advance, std::function<void()> retire_all, std::function<size_t()> retire_batch, std::function<uint64_t()> generation_query = {}) { on_pool_advance_ = std::move(advance); on_pool_retire_all_ = std::move(retire_all); on_pool_retire_batch_ = std::move(retire_batch); on_pool_generation_ = std::move(generation_query); batch_queue_.set_batch_submit_callback(on_pool_advance_); }` | advance: std::function<void()>, retire_all: std::function<void()>, retire_batch: std::function<size_t()>, on_pool_generation_: std::function<uint64_t()> generation_query = {}) { on_pool_advance_ = std::move(advance); on_pool_retire_all_ = std::move(retire_all); on_pool_retire_batch_ = std::move(retire_batch); = std::move(generation_query); batch_queue_.set_batch_submit_callback(on_pool_advance_ | `void` | retire_all : 单算子同步后退役全部（当前序号全量确认） retire_batch: 批尾同步后退役本批（序号-1 及以前） |
| `on_pool_advance_ = std::move(advance)` | advance: advance | `on_pool_advance_ =` | 未提供说明 |
| `on_pool_retire_all_ = std::move(retire_all)` | retire_all: retire_all | `on_pool_retire_all_ =` | 未提供说明 |
| `on_pool_retire_batch_ = std::move(retire_batch)` | retire_batch: retire_batch | `on_pool_retire_batch_ =` | 未提供说明 |
| `on_pool_generation_ = std::move(generation_query)` | generation_query: generation_query | `on_pool_generation_ =` | 未提供说明 |
| `batch_queue_.set_batch_submit_callback(on_pool_advance_)` | on_pool_advance_: on_pool_advance_ | `batch_queue_.` | 每批提交推进提交序号（command_queue → buffer_pool 联动） |
| `bool set_shader(const compute_shader_config& config) { if (!device_) { print(MES::_err, "<ComputeDispatcher> 设备未初始化"); return false; } char src_head[32]; const size_t head_len = config.shader_source.size() < 32 ? config.shader_source.size() : 32; std::memcpy(src_head, config.shader_source.data(), head_len); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] set_shader entry: name='{}', src_first32='{}'", config.name.empty() ? "(unnamed)" : config.name, std::string(src_head, head_len)); } std::string cache_key = config.name.empty() ? std::string(src_head, head_len) : config.name; auto it = shader_cache_.find(cache_key); if (it != shader_cache_.end() && it->second.is_valid) { shader_config_.entry_point = config.entry_point; shader_config_.local_size_x = config.local_size_x; shader_config_.local_size_y = config.local_size_y; shader_config_.local_size_z = config.local_size_z; shader_config_.name = config.name; shader_config_.push_constants = config.push_constants; push_constant_data_ = config.push_constants; shader_cache_key_.assign(cache_key); shader_ = it->second.shader; layout_ptr_ = it->second.layout.get(); pipeline_ptr_ = it->second.pipeline.get(); print(MES::_log, "<ComputeDispatcher> 着色器缓存命中: " + cache_key); return true; } shader_config_ = config; push_constant_data_ = config.push_constants; shader_cache_key_.assign(cache_key); print(MES::_log, "<ComputeDispatcher> 编译计算着色器: " + cache_key); rhi::shader_name_hint_guard _name_hint(config.name); auto shader_unique = device_->create_shader(config.shader_source, config.entry_point); if (!shader_unique) { print(MES::_err, "<ComputeDispatcher> 创建计算着色器失败"); return false; } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] create_shader OK, ptr={}", reinterpret_cast<uintptr_t>(shader_unique.get())); } shader_ = unique_to_shared(std::move(shader_unique)); layout_ = device_->create_pipeline_layout(); if (!layout_) { print(MES::_err, "<ComputeDispatcher> 创建管线布局失败"); return false; } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] create_pipeline_layout OK, ptr={}", reinterpret_cast<uintptr_t>(layout_.get())); } pipeline_ = device_->create_compute_pipeline(shader_.get(), layout_.get()); if (!pipeline_) { print(MES::_err, "<ComputeDispatcher> 创建计算管线失败"); return false; } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] create_compute_pipeline OK, ptr={}", reinterpret_cast<uintptr_t>(pipeline_.get())); } shader_cache_entry entry; entry.shader = shader_; entry.layout = std::move(layout_); entry.pipeline = std::move(pipeline_); entry.is_valid = true; shader_cache_[cache_key] = std::move(entry); layout_ptr_ = shader_cache_[cache_key].layout.get(); pipeline_ptr_ = shader_cache_[cache_key].pipeline.get(); return true; }` | _err: const compute_shader_config& config) { if (!device_) { print(MES::, pipeline_ptr_: "<ComputeDispatcher> 设备未初始化"); return false; } char src_head[32]; const size_t head_len = config.shader_source.size() < 32 ? config.shader_source.size() : 32; std::memcpy(src_head, config.shader_source.data(), head_len); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] set_shader entry: name='{}', src_first32='{}'", config.name.empty() ? "(unnamed)" : config.name, std::string(src_head, head_len)); } std::string cache_key = config.name.empty() ? std::string(src_head, head_len) : config.name; auto it = shader_cache_.find(cache_key); if (it != shader_cache_.end() && it->second.is_valid) { shader_config_.entry_point = config.entry_point; shader_config_.local_size_x = config.local_size_x; shader_config_.local_size_y = config.local_size_y; shader_config_.local_size_z = config.local_size_z; shader_config_.name = config.name; shader_config_.push_constants = config.push_constants; push_constant_data_ = config.push_constants; shader_cache_key_.assign(cache_key); shader_ = it->second.shader; layout_ptr_ = it->second.layout.get(); pipeline_ptr_ = it->second.pipeline.get(); print(MES::_log, "<ComputeDispatcher> 着色器缓存命中: " + cache_key); return true; } shader_config_ = config; push_constant_data_ = config.push_constants; shader_cache_key_.assign(cache_key); print(MES::_log, "<ComputeDispatcher> 编译计算着色器: " + cache_key); rhi::shader_name_hint_guard _name_hint(config.name); auto shader_unique = device_->create_shader(config.shader_source, config.entry_point); if (!shader_unique) { print(MES::_err, "<ComputeDispatcher> 创建计算着色器失败"); return false; } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] create_shader OK, ptr={}", reinterpret_cast<uintptr_t>(shader_unique.get())); } shader_ = unique_to_shared(std::move(shader_unique)); layout_ = device_->create_pipeline_layout(); if (!layout_) { print(MES::_err, "<ComputeDispatcher> 创建管线布局失败"); return false; } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] create_pipeline_layout OK, ptr={}", reinterpret_cast<uintptr_t>(layout_.get())); } pipeline_ = device_->create_compute_pipeline(shader_.get(), layout_.get()); if (!pipeline_) { print(MES::_err, "<ComputeDispatcher> 创建计算管线失败"); return false; } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] create_compute_pipeline OK, ptr={}", reinterpret_cast<uintptr_t>(pipeline_.get())); } shader_cache_entry entry; entry.shader = shader_; entry.layout = std::move(layout_); entry.pipeline = std::move(pipeline_); entry.is_valid = true; shader_cache_[cache_key] = std::move(entry); layout_ptr_ = shader_cache_[cache_key].layout.get(); = shader_cache_[cache_key].pipeline.get( | `bool` | 设置计算着色器源码 |
| `print(MES::_err, "<ComputeDispatcher> 设备未初始化")` | _err: MES::, "<ComputeDispatcher> 设备未初始化": "<ComputeDispatcher> 设备未初始化" | `构造` | 未提供说明 |
| `std::memcpy(src_head, config.shader_source.data(), head_len)` | src_head: src_head, config.shader_source.data(): config.shader_source.data(), head_len: head_len | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] set_shader entry: name='{}', src_first32='{}'", config.name.empty() ? "(unnamed)" : config.name, std::string(src_head, head_len))` | _log: MES::, name: "<ComputeDispatcher> [DIAG] set_shader entry: = '{}', src_first32: src_first32 = '{}'", name: config.name.empty() ? "(unnamed)" : config., std::string(src_head, head_len): std::string(src_head, head_len) | `构造` | 未提供说明 |
| `auto it = shader_cache_.find(cache_key)` | cache_key: cache_key | `auto it = shader_cache_.` | 未提供说明 |
| `shader_cache_key_.assign(cache_key)` | cache_key: cache_key | `shader_cache_key_.` | 未提供说明 |
| `layout_ptr_ = it->second.layout.get()` | 无 | `layout_ptr_ = it->second.layout.` | 临时借用指针用于后续操作 |
| `print(MES::_log, "<ComputeDispatcher> 编译计算着色器: " + cache_key)` | _log: MES::, cache_key: "<ComputeDispatcher> 编译计算着色器: " + | `构造` | 未提供说明 |
| `rhi::shader_name_hint_guard _name_hint(config.name)` | name: config. | `rhi::shader_name_hint_guard` | 创建着色器（unique_ptr -> shared_ptr） 【P6-B R1】name 经 thread_local 提示传给后端（create_shader 公有虚接口 不含 name）：dx12_shader 据 `_fp16_native` 标记选 DXC 分支 |
| `auto shader_unique = device_->create_shader(config.shader_source, config.entry_point)` | shader_source: config., entry_point: config. | `auto shader_unique = device_->` | 未提供说明 |
| `print(MES::_err, "<ComputeDispatcher> 创建计算着色器失败")` | _err: MES::, "<ComputeDispatcher> 创建计算着色器失败": "<ComputeDispatcher> 创建计算着色器失败" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] create_shader OK, ptr={}", reinterpret_cast<uintptr_t>(shader_unique.get()))` | _log: MES::, OK: "<ComputeDispatcher> [DIAG] create_shader, ptr: ptr = {}", reinterpret_cast<uintptr_t>(shader_unique.get()): reinterpret_cast<uintptr_t>(shader_unique.get()) | `构造` | 未提供说明 |
| `shader_ = unique_to_shared(std::move(shader_unique))` | std::move(shader_unique): std::move(shader_unique) | `shader_ =` | 未提供说明 |
| `layout_ = device_->create_pipeline_layout()` | 无 | `layout_ = device_->` | 创建管线布局 |
| `print(MES::_err, "<ComputeDispatcher> 创建管线布局失败")` | _err: MES::, "<ComputeDispatcher> 创建管线布局失败": "<ComputeDispatcher> 创建管线布局失败" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] create_pipeline_layout OK, ptr={}", reinterpret_cast<uintptr_t>(layout_.get()))` | _log: MES::, OK: "<ComputeDispatcher> [DIAG] create_pipeline_layout, ptr: ptr = {}", reinterpret_cast<uintptr_t>(layout_.get()): reinterpret_cast<uintptr_t>(layout_.get()) | `构造` | 未提供说明 |
| `pipeline_ = device_->create_compute_pipeline(shader_.get(), layout_.get())` | shader_.get(): shader_.get(), layout_.get(): layout_.get() | `pipeline_ = device_->` | 创建计算管线 |
| `print(MES::_err, "<ComputeDispatcher> 创建计算管线失败")` | _err: MES::, "<ComputeDispatcher> 创建计算管线失败": "<ComputeDispatcher> 创建计算管线失败" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] create_compute_pipeline OK, ptr={}", reinterpret_cast<uintptr_t>(pipeline_.get()))` | _log: MES::, OK: "<ComputeDispatcher> [DIAG] create_compute_pipeline, ptr: ptr = {}", reinterpret_cast<uintptr_t>(pipeline_.get()): reinterpret_cast<uintptr_t>(pipeline_.get()) | `构造` | 未提供说明 |
| `entry.layout = std::move(layout_)` | layout_: layout_ | `entry.layout =` | 未提供说明 |
| `entry.pipeline = std::move(pipeline_)` | pipeline_: pipeline_ | `entry.pipeline =` | 未提供说明 |
| `shader_cache_[cache_key] = std::move(entry)` | entry: entry | `shader_cache_[cache_key] =` | 未提供说明 |
| `bool set_shader_source(const std::string& source, const std::string& entry_point = "main") { compute_shader_config config; config.shader_source = source; config.entry_point = entry_point; return set_shader(config); }` | source: const std::string&, entry_point: const std::string& entry_point = "main") { compute_shader_config config; config.shader_source = source; config. = entry_point; return set_shader(config | `bool` | 设置计算着色器源码（便捷版本 - 字符串） |
| `return set_shader(config)` | config: config | `return` | 未提供说明 |
| `void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) { if (layout_) { layout_->bind_descriptor_set(set, set_index); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> 绑定描述符集: index=" + std::to_string(set_index)); } } }` | set: descriptor_set*, index: uint32_t set_index = 0) { if (layout_) { layout_->bind_descriptor_set(set, set_index); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> 绑定描述符集: = " + std::to_string(set_index) | `void` | 绑定描述符集 |
| `layout_->bind_descriptor_set(set, set_index)` | set: set, set_index: set_index | `layout_->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> 绑定描述符集: index=" + std::to_string(set_index))` | _log: MES::, index: "<ComputeDispatcher> 绑定描述符集: = " + std::to_string(set_index) | `构造` | 未提供说明 |
| `bool create_and_bind_descriptor_set(const std::vector<descriptor_binding>& bindings) { if (!descriptor_pool_) { print(MES::_err, "<ComputeDispatcher> 描述符池未就绪"); return false; } current_bindings_ = bindings; pending_writes_.clear(); bound_storage_buffers_.clear(); bound_storage_buffer_owners_.clear(); descriptor_set_pending_ = true; return true; }` | _err: const std::vector<descriptor_binding>& bindings) { if (!descriptor_pool_) { print(MES::, current_bindings_: "<ComputeDispatcher> 描述符池未就绪"); return false; } = bindings; pending_writes_.clear(); bound_storage_buffers_.clear(); bound_storage_buffer_owners_.clear( | `bool` | 创建并绑定描述符集 【Task 9 优化】延迟分配：此处仅记录布局绑定，实际 set 的分配与逐 buffer write 延迟到 dispatch 前的 ensure_descriptor_set() 执行——此时才能得知完整的资源指纹， 相同 (shader 名 + 资源集合) 组合复用缓存 set，跳过逐 buffer write |
| `print(MES::_err, "<ComputeDispatcher> 描述符池未就绪")` | _err: MES::, "<ComputeDispatcher> 描述符池未就绪": "<ComputeDispatcher> 描述符池未就绪" | `构造` | 未提供说明 |
| `void bind_buffer(uint32_t binding, std::unique_ptr<buffer>* buffer, descriptor_type type = descriptor_type::storage_buffer, bool raw = false) { if (!descriptor_set_pending_) { print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区"); return; } descriptor_write write; write.type = type; write.binding = binding; write.array_element = 0; write.resource = buffer; write.raw = raw; pending_writes_.push_back(write); if (type == descriptor_type::storage_buffer && buffer && *buffer) { bound_storage_buffers_.push_back(buffer->get()); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> 绑定缓冲区: binding=" + std::to_string(binding)); } }` | binding: uint32_t, buffer: std::unique_ptr<buffer>*, type: descriptor_type = descriptor_type::storage_buffer, raw: bool = false) { if (!descriptor_set_pending_) { print(MES::_war, binding: "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区"); return; } descriptor_write write; write.type = type; write.binding = binding; write.array_element = 0; write.resource = buffer; write.raw = raw; pending_writes_.push_back(write); if (type == descriptor_type::storage_buffer && buffer && *buffer) { bound_storage_buffers_.push_back(buffer->get()); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> 绑定缓冲区: = " + std::to_string(binding) | `void` | 绑定缓冲区到指定绑定点（unique_ptr 版本，独占所有权） raw=true：DX12 建 raw UAV（RWByteAddressBuffer 字节寻址） |
| `print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区")` | _war: MES::, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区": "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区" | `构造` | 未提供说明 |
| `pending_writes_.push_back(write)` | write: write | `pending_writes_.` | 未提供说明 |
| `bound_storage_buffers_.push_back(buffer->get())` | buffer->get(): buffer->get() | `bound_storage_buffers_.` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> 绑定缓冲区: binding=" + std::to_string(binding))` | _log: MES::, binding: "<ComputeDispatcher> 绑定缓冲区: = " + std::to_string(binding) | `构造` | 未提供说明 |
| `void bind_buffer(uint32_t binding, std::shared_ptr<buffer>* buffer, descriptor_type type = descriptor_type::storage_buffer, bool raw = false) { if (!descriptor_set_pending_) { print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区"); return; } descriptor_write write; write.type = type; write.binding = binding; write.array_element = 0; write.resource = buffer; write.raw = raw; pending_writes_.push_back(write); if (type == descriptor_type::storage_buffer && buffer && *buffer) { bound_storage_buffers_.push_back(buffer->get()); bound_storage_buffer_owners_.push_back(*buffer); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> 绑定缓冲区(shared): binding=" + std::to_string(binding)); } }` | binding: uint32_t, buffer: std::shared_ptr<buffer>*, type: descriptor_type = descriptor_type::storage_buffer, raw: bool = false) { if (!descriptor_set_pending_) { print(MES::_war, binding: "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定缓冲区"); return; } descriptor_write write; write.type = type; write.binding = binding; write.array_element = 0; write.resource = buffer; write.raw = raw; pending_writes_.push_back(write); if (type == descriptor_type::storage_buffer && buffer && *buffer) { bound_storage_buffers_.push_back(buffer->get()); bound_storage_buffer_owners_.push_back(*buffer); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> 绑定缓冲区(shared): = " + std::to_string(binding) | `void` | 绑定缓冲区到指定绑定点（shared_ptr 版本，共享所有权） 用于 forward/backward 共用 GPU buffer 的场景，避免 CPU↔GPU 双重传输 raw=true：DX12 建 raw UAV（RWByteAddressBuffer 字节寻址） |
| `bound_storage_buffer_owners_.push_back(*buffer)` | buffer: * | `bound_storage_buffer_owners_.` | 保活 shared 绑定：批处理延迟执行时该缓冲对象可能已被调用方释放 |
| `print(MES::_log, "<ComputeDispatcher> 绑定缓冲区(shared): binding=" + std::to_string(binding))` | _log: MES::, binding: "<ComputeDispatcher> 绑定缓冲区(shared): = " + std::to_string(binding) | `构造` | 未提供说明 |
| `void bind_texture(uint32_t binding, std::unique_ptr<texture>* texture, std::unique_ptr<sampler>* sampler = nullptr, descriptor_type type = descriptor_type::combined_image_sampler) { if (!descriptor_set_pending_) { print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定纹理"); return; } descriptor_write write; write.type = type; write.binding = binding; write.array_element = 0; write.resource = texture; pending_writes_.push_back(write); if (sampler && type == descriptor_type::combined_image_sampler) { descriptor_write sampler_write; sampler_write.type = descriptor_type::combined_image_sampler; sampler_write.binding = binding; sampler_write.array_element = 0; sampler_write.resource = sampler; pending_writes_.push_back(sampler_write); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> 绑定纹理: binding=" + std::to_string(binding)); } }` | binding: uint32_t, texture: std::unique_ptr<texture>*, sampler: std::unique_ptr<sampler>* = nullptr, type: descriptor_type = descriptor_type::combined_image_sampler) { if (!descriptor_set_pending_) { print(MES::_war, resource: "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定纹理"); return; } descriptor_write write; write.type = type; write.binding = binding; write.array_element = 0; write.resource = texture; pending_writes_.push_back(write); if (sampler && type == descriptor_type::combined_image_sampler) { descriptor_write sampler_write; sampler_write.type = descriptor_type::combined_image_sampler; sampler_write.binding = binding; sampler_write.array_element = 0; sampler_write. = sampler; pending_writes_.push_back(sampler_write); } if (enable_debug_log) { print(MES::_log, binding: "<ComputeDispatcher> 绑定纹理: = " + std::to_string(binding) | `void` | 绑定纹理到指定绑定点 |
| `print(MES::_war, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定纹理")` | _war: MES::, "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定纹理": "<ComputeDispatcher> 未调用 create_and_bind_descriptor_set，无法绑定纹理" | `构造` | 未提供说明 |
| `pending_writes_.push_back(sampler_write)` | sampler_write: sampler_write | `pending_writes_.` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> 绑定纹理: binding=" + std::to_string(binding))` | _log: MES::, binding: "<ComputeDispatcher> 绑定纹理: = " + std::to_string(binding) | `构造` | 未提供说明 |
| `void bind_storage_image(uint32_t binding, std::unique_ptr<texture>* texture) { bind_texture(binding, texture, nullptr, descriptor_type::storage_image); }` | binding: uint32_t, binding: std::unique_ptr<texture>* texture) { bind_texture(, texture: texture, nullptr: nullptr, storage_image: descriptor_type:: | `void` | 绑定存储图像 |
| `bind_texture(binding, texture, nullptr, descriptor_type::storage_image)` | binding: binding, texture: texture, nullptr: nullptr, storage_image: descriptor_type:: | `构造` | 未提供说明 |
| `descriptor_set* get_descriptor_set() const { return descriptor_set_.get(); }` | ) const { return descriptor_set_.get(: ) const { return descriptor_set_.get( | `descriptor_set*` | 获取当前描述符集 |
| `void set_uniform_int(const std::string& name, int value) { uniform_ints_[name] = value; }` | name: const std::string&, value: int | `void` | 设置 uniform 整数（用于 push constant 或直接设置到着色器） |
| `void set_uniform_float(const std::string& name, float value) { uniform_floats_[name] = value; }` | name: const std::string&, value: float | `void` | 设置 uniform 浮点数 |
| `void set_push_constants(const std::vector<uint32_t>& data) { push_constant_data_ = data; }` | data: const std::vector<uint32_t>& | `void` | 设置 push constants（直接设置数据） |
| `compute_result dispatch(const compute_dispatch_dims& dims) { if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] entering dispatch: groups=({},{},{})", dims.group_count_x, dims.group_count_y, dims.group_count_z); } compute_result result; compute_pipeline* pipeline_to_use = pipeline_ptr_ ? pipeline_ptr_ : pipeline_.get(); pipeline_layout* layout_to_use = layout_ptr_ ? layout_ptr_ : layout_.get(); if (!initialized_ \|\| !pipeline_to_use) { result.error_message = "调度器未就绪"; return result; } ensure_descriptor_set(); if (!descriptor_set_) { result.error_message = "描述符集未就绪"; return result; } if (enable_debug_log && !push_constant_data_.empty()) { std::string pc_vals; for (size_t i = 0; i < push_constant_data_.size(); ++i) { if (i > 0) pc_vals += ","; pc_vals += std::to_string(push_constant_data_[i]); } print(MES::_log, "<ComputeDispatcher> [" + shader_config_.name + "] 推常量数=" + std::to_string(push_constant_data_.size()) + " 值=[" + pc_vals + "]" + " 本地组=(" + std::to_string(shader_config_.local_size_x) + "," + std::to_string(shader_config_.local_size_y) + "," + std::to_string(shader_config_.local_size_z) + ")" + " 调度组=(" + std::to_string(dims.group_count_x) + "," + std::to_string(dims.group_count_y) + "," + std::to_string(dims.group_count_z) + ")"); } try { if (batch_active_) { record_batch_dispatch(pipeline_to_use, layout_to_use, dims); result.success = true; return result; } auto cmd_buffer = command_pool_->create_command_buffer(); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] create_command_buffer OK, ptr={}", reinterpret_cast<uintptr_t>(cmd_buffer.get())); } if (!cmd_buffer) { result.error_message = "创建命令缓冲区失败"; return result; } cmd_buffer->begin(); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] cmd_buffer->begin() OK"); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 开始记录命令"); print(MES::_log, "<ComputeDispatcher> [DEBUG] pipeline_to_use=" + std::to_string(reinterpret_cast<uintptr_t>(pipeline_to_use))); print(MES::_log, "<ComputeDispatcher> [DEBUG] layout_to_use=" + std::to_string(reinterpret_cast<uintptr_t>(layout_to_use))); print(MES::_log, "<ComputeDispatcher> [DEBUG] descriptor_set_=" + std::to_string(reinterpret_cast<uintptr_t>(descriptor_set_.get()))); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_pipeline"); } cmd_buffer->bind_compute_pipeline(pipeline_to_use, layout_to_use); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] bind_compute_pipeline OK"); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_descriptor_set"); } cmd_buffer->bind_compute_descriptor_set(descriptor_set_.get(), 0); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] bind_compute_descriptor_set OK"); } if (!push_constant_data_.empty()) { if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 set_compute_root_constants, 索引=1, 数量=" + std::to_string(push_constant_data_.size())); } cmd_buffer->set_compute_root_constants( 1, static_cast<uint32_t>(push_constant_data_.size()), push_constant_data_.data()); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] set_compute_root_constants OK"); } } else if (enable_debug_log) { print(MES::_war, "<ComputeDispatcher> [DEBUG] push_constant_data_ 为空!"); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 dispatch, 组数=(" + std::to_string(dims.group_count_x) + "," + std::to_string(dims.group_count_y) + "," + std::to_string(dims.group_count_z) + ")"); } cmd_buffer->dispatch(dims.group_count_x, dims.group_count_y, dims.group_count_z); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] dispatch OK, groups=({},{},{})", dims.group_count_x, dims.group_count_y, dims.group_count_z); } for (auto* buf : bound_storage_buffers_) { if (buf) { cmd_buffer->uav_barrier(*buf); } } cmd_buffer->end(); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] cmd_buffer->end() OK"); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] calling submit_and_wait..."); } bool submitted_ok = false; { fence_wait_kind_guard fg(fence_wait_kind::batch_tail); submitted_ok = cmd_buffer->submit_and_wait(); } result.success = submitted_ok; if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] submit_and_wait returned: {}", result.success ? "true" : "false"); } if (!result.success) { result.error_message = "GPU提交并等待失败"; } else { std::string backend_error = cmd_buffer->take_last_error(); if (!backend_error.empty()) { result.success = false; result.error_message = backend_error; print(MES::_err, "<ComputeDispatcher> " + result.error_message); } else { if (on_pool_advance_) on_pool_advance_(); if (on_pool_retire_all_) on_pool_retire_all_(); } } descriptor_set_cache_.clear(); } catch (const std::exception& e) { result.error_message = std::string("调度异常: ") + e.what(); print(MES::_err, "<ComputeDispatcher> " + result.error_message); } return result; }` | _log: const compute_dispatch_dims& dims) { if (enable_debug_log) { print(MES::, groups: "<ComputeDispatcher> [DIAG] entering dispatch: = ({},{},{})", group_count_x: dims., group_count_y: dims., dims.group_count_z); } compute_result result; compute_pipeline* pipeline_to_use = pipeline_ptr_ ? pipeline_ptr_ : pipeline_.get(); pipeline_layout* layout_to_use = layout_ptr_ ? layout_ptr_ : layout_.get(); if (!initialized_ \|\| !pipeline_to_use) { result.error_message = "调度器未就绪"; return result; } ensure_descriptor_set(); if (!descriptor_set_) { result.error_message = "描述符集未就绪"; return result; } if (enable_debug_log && !push_constant_data_.empty()) { std::string pc_vals; for (size_t i = 0; i < push_constant_data_.size(); ++i) { if (i > 0) pc_vals += ","; pc_vals +: dims.group_count_z); } compute_result result; compute_pipeline* pipeline_to_use = pipeline_ptr_ ? pipeline_ptr_ : pipeline_.get(); pipeline_layout* layout_to_use = layout_ptr_ ? layout_ptr_ : layout_.get(); if (!initialized_ \|\| !pipeline_to_use) { result.error_message = "调度器未就绪"; return result; } ensure_descriptor_set(); if (!descriptor_set_) { result.error_message = "描述符集未就绪"; return result; } if (enable_debug_log && !push_constant_data_.empty()) { std::string pc_vals; for (size_t i = 0; i < push_constant_data_.size(); ++i) { if (i > 0) pc_vals += ","; pc_vals + = std::to_string(push_constant_data_[i]); } print(MES::_log, "<ComputeDispatcher> [" + shader_config_.name + "] 推常量数=" + std::to_string(push_constant_data_.size()) + " 值=[" + pc_vals + "]" + " 本地组=(" + std::to_string(shader_config_.local_size_x) + "," + std::to_string(shader_config_.local_size_y) + "," + std::to_string(shader_config_.local_size_z) + ")" + " 调度组: "<ComputeDispatcher> [" + shader_config_.name + "] 推常量数=" + std::to_string(push_constant_data_.size()) + " 值=[" + pc_vals + "]" + " 本地组=(" + std::to_string(shader_config_.local_size_x) + "," + std::to_string(shader_config_.local_size_y) + "," + std::to_string(shader_config_.local_size_z) + ")" + " 调度组 = (" + std::to_string(dims.group_count_x) + "," + std::to_string(dims.group_count_y) + "," + std::to_string(dims.group_count_z) + ")"); } try { if (batch_active_) { record_batch_dispatch(pipeline_to_use, layout_to_use: layout_to_use, error_message: dims); result.success = true; return result; } auto cmd_buffer = command_pool_->create_command_buffer(); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] create_command_buffer OK, ptr={}", reinterpret_cast<uintptr_t>(cmd_buffer.get())); } if (!cmd_buffer) { result.error_message = "创建命令缓冲区失败"; return result; } cmd_buffer->begin(); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] cmd_buffer->begin() OK"); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 开始记录命令"); print(MES::_log, "<ComputeDispatcher> [DEBUG] pipeline_to_use=" + std::to_string(reinterpret_cast<uintptr_t>(pipeline_to_use))); print(MES::_log, "<ComputeDispatcher> [DEBUG] layout_to_use=" + std::to_string(reinterpret_cast<uintptr_t>(layout_to_use))); print(MES::_log, "<ComputeDispatcher> [DEBUG] descriptor_set_=" + std::to_string(reinterpret_cast<uintptr_t>(descriptor_set_.get()))); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_pipeline"); } cmd_buffer->bind_compute_pipeline(pipeline_to_use, layout_to_use); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] bind_compute_pipeline OK"); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_descriptor_set"); } cmd_buffer->bind_compute_descriptor_set(descriptor_set_.get(), 0); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] bind_compute_descriptor_set OK"); } if (!push_constant_data_.empty()) { if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 set_compute_root_constants, 索引=1, 数量=" + std::to_string(push_constant_data_.size())); } cmd_buffer->set_compute_root_constants( 1, static_cast<uint32_t>(push_constant_data_.size()), push_constant_data_.data()); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] set_compute_root_constants OK"); } } else if (enable_debug_log) { print(MES::_war, "<ComputeDispatcher> [DEBUG] push_constant_data_ 为空!"); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 dispatch, 组数=(" + std::to_string(dims.group_count_x) + "," + std::to_string(dims.group_count_y) + "," + std::to_string(dims.group_count_z) + ")"); } cmd_buffer->dispatch(dims.group_count_x, dims.group_count_y, dims.group_count_z); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] dispatch OK, groups=({},{},{})", dims.group_count_x, dims.group_count_y, dims.group_count_z); } for (auto* buf : bound_storage_buffers_) { if (buf) { cmd_buffer->uav_barrier(*buf); } } cmd_buffer->end(); if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] cmd_buffer->end() OK"); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] calling submit_and_wait..."); } bool submitted_ok = false; { fence_wait_kind_guard fg(fence_wait_kind::batch_tail); submitted_ok = cmd_buffer->submit_and_wait(); } result.success = submitted_ok; if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] submit_and_wait returned: {}", result.success ? "true" : "false"); } if (!result.success) { result.error_message = "GPU提交并等待失败"; } else { std::string backend_error = cmd_buffer->take_last_error(); if (!backend_error.empty()) { result.success = false; result.error_message = backend_error; print(MES::_err, "<ComputeDispatcher> " + result.error_message); } else { if (on_pool_advance_) on_pool_advance_(); if (on_pool_retire_all_) on_pool_retire_all_(); } } descriptor_set_cache_.clear(); } catch (const std::exception& e) { result. = std::string("调度异常: ") + e.what(); print(MES::_err, "<ComputeDispatcher> " + result.error_message | `compute_result` | 调度计算着色器 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] entering dispatch: groups=({},{},{})", dims.group_count_x, dims.group_count_y, dims.group_count_z)` | _log: MES::, groups: "<ComputeDispatcher> [DIAG] entering dispatch: = ({},{},{})", group_count_x: dims., group_count_y: dims., group_count_z: dims. | `构造` | 未提供说明 |
| `ensure_descriptor_set()` | 无 | `构造` | 延迟刷新描述符集：按 (shader 名 + 资源指纹) 查缓存，命中复用 set，未命中新建 |
| `i < push_constant_data_.size()` | 无 | `i < push_constant_data_.` | 未提供说明 |
| `pc_vals += std::to_string(push_constant_data_[i])` | push_constant_data_: push_constant_data_[i] | `pc_vals +=` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [" + shader_config_.name + "] 推常量数=" + std::to_string(push_constant_data_.size()) + " 值=[" + pc_vals + "]" + " 本地组=(" + std::to_string(shader_config_.local_size_x) + "," + std::to_string(shader_config_.local_size_y) + "," + std::to_string(shader_config_.local_size_z) + ")" + " 调度组=(" + std::to_string(dims.group_count_x) + "," + std::to_string(dims.group_count_y) + "," + std::to_string(dims.group_count_z) + ")")` | _log: MES::, "<ComputeDispatcher> [" + shader_config_.name + "] 推常量数=" + std::to_string(push_constant_data_.size()) + " 值=[" + pc_vals + "]" + " 本地组=(" + std::to_string(shader_config_.local_size_x) + "," + std::to_string(shader_config_.local_size_y) + "," + std::to_string(shader_config_.local_size_z) + ")" + " 调度组: "<ComputeDispatcher> [" + shader_config_.name + "] 推常量数=" + std::to_string(push_constant_data_.size()) + " 值=[" + pc_vals + "]" + " 本地组=(" + std::to_string(shader_config_.local_size_x) + "," + std::to_string(shader_config_.local_size_y) + "," + std::to_string(shader_config_.local_size_z) + ")" + " 调度组 = (" + std::to_string(dims.group_count_x) + "," + std::to_string(dims.group_count_y) + "," + std::to_string(dims.group_count_z) + ")" | `构造` | 未提供说明 |
| `record_batch_dispatch(pipeline_to_use, layout_to_use, dims)` | pipeline_to_use: pipeline_to_use, layout_to_use: layout_to_use, dims: dims | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] create_command_buffer OK, ptr={}", reinterpret_cast<uintptr_t>(cmd_buffer.get()))` | _log: MES::, OK: "<ComputeDispatcher> [DIAG] create_command_buffer, ptr: ptr = {}", reinterpret_cast<uintptr_t>(cmd_buffer.get()): reinterpret_cast<uintptr_t>(cmd_buffer.get()) | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] cmd_buffer->begin() OK")` | _log: MES::, "<ComputeDispatcher> [DIAG] cmd_buffer->begin() OK": "<ComputeDispatcher> [DIAG] cmd_buffer->begin() OK" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DEBUG] 开始记录命令")` | _log: MES::, "<ComputeDispatcher> [DEBUG] 开始记录命令": "<ComputeDispatcher> [DEBUG] 开始记录命令" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DEBUG] pipeline_to_use=" + std::to_string(reinterpret_cast<uintptr_t>(pipeline_to_use)))` | _log: MES::, pipeline_to_use: "<ComputeDispatcher> [DEBUG] = " + std::to_string(reinterpret_cast<uintptr_t>(pipeline_to_use)) | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_pipeline")` | _log: MES::, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_pipeline": "<ComputeDispatcher> [DEBUG] 调用 bind_compute_pipeline" | `构造` | 未提供说明 |
| `cmd_buffer->bind_compute_pipeline(pipeline_to_use, layout_to_use)` | pipeline_to_use: pipeline_to_use, layout_to_use: layout_to_use | `cmd_buffer->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] bind_compute_pipeline OK")` | _log: MES::, "<ComputeDispatcher> [DIAG] bind_compute_pipeline OK": "<ComputeDispatcher> [DIAG] bind_compute_pipeline OK" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_descriptor_set")` | _log: MES::, "<ComputeDispatcher> [DEBUG] 调用 bind_compute_descriptor_set": "<ComputeDispatcher> [DEBUG] 调用 bind_compute_descriptor_set" | `构造` | 未提供说明 |
| `cmd_buffer->bind_compute_descriptor_set(descriptor_set_.get(), 0)` | descriptor_set_.get(): descriptor_set_.get(), 0: 0 | `cmd_buffer->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] bind_compute_descriptor_set OK")` | _log: MES::, "<ComputeDispatcher> [DIAG] bind_compute_descriptor_set OK": "<ComputeDispatcher> [DIAG] bind_compute_descriptor_set OK" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 set_compute_root_constants, 索引=1, 数量=" + std::to_string(push_constant_data_.size()))` | _log: MES::, set_compute_root_constants: "<ComputeDispatcher> [DEBUG] 调用, 索引: 索引 = 1, 数量: 数量 = " + std::to_string(push_constant_data_.size()) | `构造` | 未提供说明 |
| `cmd_buffer->set_compute_root_constants( 1, static_cast<uint32_t>(push_constant_data_.size()), push_constant_data_.data())` | 1: 1, static_cast<uint32_t>(push_constant_data_.size()): static_cast<uint32_t>(push_constant_data_.size()), push_constant_data_.data(): push_constant_data_.data() | `cmd_buffer->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] set_compute_root_constants OK")` | _log: MES::, "<ComputeDispatcher> [DIAG] set_compute_root_constants OK": "<ComputeDispatcher> [DIAG] set_compute_root_constants OK" | `构造` | 未提供说明 |
| `print(MES::_war, "<ComputeDispatcher> [DEBUG] push_constant_data_ 为空!")` | _war: MES::, "<ComputeDispatcher> [DEBUG] push_constant_data_ 为空!": "<ComputeDispatcher> [DEBUG] push_constant_data_ 为空!" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DEBUG] 调用 dispatch, 组数=(" + std::to_string(dims.group_count_x) + "," + std::to_string(dims.group_count_y) + "," + std::to_string(dims.group_count_z) + ")")` | _log: MES::, dispatch: "<ComputeDispatcher> [DEBUG] 调用, 组数: 组数 = (" + std::to_string(dims.group_count_x) + "," + std::to_string(dims.group_count_y) + "," + std::to_string(dims.group_count_z) + ")" | `构造` | 未提供说明 |
| `cmd_buffer->dispatch(dims.group_count_x, dims.group_count_y, dims.group_count_z)` | group_count_x: dims., group_count_y: dims., group_count_z: dims. | `cmd_buffer->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] dispatch OK, groups=({},{},{})", dims.group_count_x, dims.group_count_y, dims.group_count_z)` | _log: MES::, OK: "<ComputeDispatcher> [DIAG] dispatch, groups: groups = ({},{},{})", group_count_x: dims., group_count_y: dims., group_count_z: dims. | `构造` | 未提供说明 |
| `cmd_buffer->uav_barrier(*buf)` | buf: * | `cmd_buffer->` | 未提供说明 |
| `cmd_buffer->end()` | 无 | `cmd_buffer->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] cmd_buffer->end() OK")` | _log: MES::, "<ComputeDispatcher> [DIAG] cmd_buffer->end() OK": "<ComputeDispatcher> [DIAG] cmd_buffer->end() OK" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] calling submit_and_wait...")` | _log: MES::, "<ComputeDispatcher> [DIAG] calling submit_and_wait...": "<ComputeDispatcher> [DIAG] calling submit_and_wait..." | `构造` | 未提供说明 |
| `fence_wait_kind_guard fg(fence_wait_kind::batch_tail)` | batch_tail: fence_wait_kind:: | `fence_wait_kind_guard` | 未提供说明 |
| `submitted_ok = cmd_buffer->submit_and_wait()` | 无 | `submitted_ok = cmd_buffer->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] submit_and_wait returned: {}", result.success ? "true" : "false")` | _log: MES::, "<ComputeDispatcher> [DIAG] submit_and_wait returned: {}": "<ComputeDispatcher> [DIAG] submit_and_wait returned: {}", result.success ? "true" : "false": result.success ? "true" : "false" | `构造` | 未提供说明 |
| `std::string backend_error = cmd_buffer->take_last_error()` | 无 | `std::string backend_error = cmd_buffer->` | 取走后端（GL）记录的错误细节：dispatch 组数越界 / 描述符绑定失败等 在此回填到 result.error_message（后端无记录时保持原成功语义不变） |
| `print(MES::_err, "<ComputeDispatcher> " + result.error_message)` | _err: MES::, error_message: "<ComputeDispatcher> " + result. | `构造` | 未提供说明 |
| `if (on_pool_advance_) on_pool_advance_()` | on_pool_advance_) on_pool_advance_(: on_pool_advance_) on_pool_advance_( | `构造` | 单算子同步后：推进提交序号并全量退役（非批处理路径保持池复用） |
| `if (on_pool_retire_all_) on_pool_retire_all_()` | on_pool_retire_all_) on_pool_retire_all_(: on_pool_retire_all_) on_pool_retire_all_( | `构造` | 未提供说明 |
| `result.error_message = std::string("调度异常: ") + e.what()` | "调度异常: ") + e.what(: "调度异常: ") + e.what( | `result.error_message =` | 未提供说明 |
| `compute_result dispatch_global(uint32_t global_x, uint32_t global_y = 1, uint32_t global_z = 1) { dispatch_count_.fetch_add(1); auto dims = compute_dispatch_dims::from_global( global_x, shader_config_.local_size_x, global_y, shader_config_.local_size_y, global_z, shader_config_.local_size_z ); auto res = dispatch(dims); if (res.success) dispatch_success_.fetch_add(1); return res; }` | global_x: uint32_t, global_y: uint32_t = 1, dims: uint32_t global_z = 1) { dispatch_count_.fetch_add(1); auto = compute_dispatch_dims::from_global( global_x, local_size_x: shader_config_., global_y: global_y, local_size_y: shader_config_., global_z: global_z, res: shader_config_.local_size_z ); auto = dispatch(dims); if (res.success) dispatch_success_.fetch_add(1 | `compute_result` | 便捷调度（指定全局尺寸和本地工作组大小） |
| `dispatch_count_.fetch_add(1)` | 1: 1 | `dispatch_count_.` | 观测：累计 dispatch 调用次数（含失败，用于诊断 GPU 是否真实分发） |
| `auto dims = compute_dispatch_dims::from_global( global_x, shader_config_.local_size_x, global_y, shader_config_.local_size_y, global_z, shader_config_.local_size_z )` | global_x: global_x, local_size_x: shader_config_., global_y: global_y, local_size_y: shader_config_., global_z: global_z, local_size_z: shader_config_. | `auto dims =` | 未提供说明 |
| `auto res = dispatch(dims)` | dims: dims | `auto res =` | 未提供说明 |
| `if (res.success) dispatch_success_.fetch_add(1)` | res.success) dispatch_success_.fetch_add(1: res.success) dispatch_success_.fetch_add(1 | `构造` | 未提供说明 |
| `std::unique_ptr<buffer> create_buffer(size_t size, buffer_type type, buffer_usage usage, memory_property props) { if (!device_) return nullptr; return device_->create_buffer(size, type, usage, props); }` | size: size_t, type: buffer_type, usage: buffer_usage, props: memory_property props) { if (!device_) return nullptr; return device_->create_buffer(size, type, usage, | `std::unique_ptr<buffer>` | 创建缓冲区（辅助方法） |
| `return device_->create_buffer(size, type, usage, props)` | size: size, type: type, usage: usage, props: props | `return device_->` | 未提供说明 |
| `std::unique_ptr<texture> create_texture(texture_type type, texture_format format, extents3d extents, uint32_t mips = 1, uint32_t layers = 1, texture_usage usage = texture_usage::storage) { if (!device_) return nullptr; return device_->create_texture(type, format, extents, mips, layers, usage); }` | type: texture_type, format: texture_format, extents: extents3d, mips: uint32_t = 1, layers: uint32_t = 1, usage: texture_usage = texture_usage::storage) { if (!device_) return nullptr; return device_->create_texture(type, format, extents, mips, layers, usage | `std::unique_ptr<texture>` | 创建纹理（辅助方法） |
| `return device_->create_texture(type, format, extents, mips, layers, usage)` | type: type, format: format, extents: extents, mips: mips, layers: layers, usage: usage | `return device_->` | 未提供说明 |
| `std::shared_ptr<device> get_device() const { return device_; }` | 无 | `std::shared_ptr<device>` | 获取设备 |
| `std::unique_ptr<compute_pipeline>& get_pipeline() { return pipeline_; }` | 无 | `std::unique_ptr<compute_pipeline>&` | 获取计算管线 |
| `std::unique_ptr<pipeline_layout>& get_layout() { return layout_; }` | 无 | `std::unique_ptr<pipeline_layout>&` | 获取管线布局 |
| `void clear_shader_cache() { shader_cache_.clear(); descriptor_set_cache_.clear(); descriptor_set_.reset(); }` | ) { shader_cache_.clear(); descriptor_set_cache_.clear(); descriptor_set_.reset(: ) { shader_cache_.clear(); descriptor_set_cache_.clear(); descriptor_set_.reset( | `void` | 清理着色器缓存 |
| `size_t get_shader_cache_size() const { return shader_cache_.size(); }` | ) const { return shader_cache_.size(: ) const { return shader_cache_.size( | `size_t` | 获取缓存大小 |
| `template<typename T> std::shared_ptr<T> unique_to_shared(std::unique_ptr<T>&& ptr) { return std::shared_ptr<T>(ptr.release()); }` | std::unique_ptr<T>&& ptr) { return std::shared_ptr<T>(ptr.release(): std::unique_ptr<T>&& ptr) { return std::shared_ptr<T>(ptr.release() | `template<typename T> std::shared_ptr<T>` | 未提供说明 |
| `public: descriptor_set_layout_impl(const descriptor_set_layout_create_info& info) : m_info(info) {}` | info: const descriptor_set_layout_create_info& info) : m_info( | `public:` | 未提供说明 |
| `const descriptor_set_layout_create_info& get_create_info() const override { return m_info; }` | 无 | `const descriptor_set_layout_create_info&` | 未提供说明 |
| `void record_batch_dispatch(compute_pipeline* pipeline_to_use, pipeline_layout* layout_to_use, const compute_dispatch_dims& dims) { std::shared_ptr<descriptor_set> set_snapshot = descriptor_set_; const bool narrow = enable_batch_uav_barrier_narrowing; std::vector<buffer*> barrier_buffers_snapshot; { std::unordered_set<buffer*> seen; barrier_buffers_snapshot.reserve(bound_storage_buffers_.size()); for (auto* buf : bound_storage_buffers_) { if (!buf \|\| !seen.insert(buf).second) continue; if (!narrow \|\| dirty_buffers_.count(buf) > 0) { barrier_buffers_snapshot.push_back(buf); } } } for (auto* buf : bound_storage_buffers_) { if (buf) dirty_buffers_.insert(buf); } if (!batch_ctx_) { batch_ctx_ = std::make_shared<batch_dispatch_context>(); } batch_dispatch_entry entry; entry.pipeline = pipeline_to_use; entry.layout = layout_to_use; entry.set = std::move(set_snapshot); entry.pc = push_constant_data_; entry.dims = dims; entry.barrier_buffers = std::move(barrier_buffers_snapshot); entry.barrier_owners = bound_storage_buffer_owners_; entry.narrow = narrow; batch_ctx_->entries.push_back(std::move(entry)); const uint32_t entry_index = static_cast<uint32_t>(batch_ctx_->entries.size() - 1); auto ctx = batch_ctx_; auto exec = [this, ctx, entry_index]() { if (!batch_cmd_buffer_) return; auto* cb = batch_cmd_buffer_.get(); const auto& e = ctx->entries[entry_index]; auto emit_barriers = [&]() { for (auto* buf : e.barrier_buffers) { if (buf) { cb->uav_barrier(*buf); uav_barrier_count_.fetch_add(1, std::memory_order_relaxed); } } }; if (e.narrow) emit_barriers(); cb->bind_compute_pipeline(e.pipeline, e.layout); cb->bind_compute_descriptor_set(e.set.get(), 0); if (!e.pc.empty()) { cb->set_compute_root_constants(1, static_cast<uint32_t>(e.pc.size()), e.pc.data()); } cb->dispatch(e.dims.group_count_x, e.dims.group_count_y, e.dims.group_count_z); if (!e.narrow) emit_barriers(); }; #ifndef NDEBUG batch_recorder_.record_custom( shader_config_.name.empty() ? "compute_dispatch" : shader_config_.name, std::move(exec)); #else batch_recorder_.record_custom("", std::move(exec)); #endif }` | pipeline_to_use: compute_pipeline*, layout_to_use: pipeline_layout*, emit_barriers: const compute_dispatch_dims& dims) { std::shared_ptr<descriptor_set> set_snapshot = descriptor_set_; const bool narrow = enable_batch_uav_barrier_narrowing; std::vector<buffer*> barrier_buffers_snapshot; { std::unordered_set<buffer*> seen; barrier_buffers_snapshot.reserve(bound_storage_buffers_.size()); for (auto* buf : bound_storage_buffers_) { if (!buf \|\| !seen.insert(buf).second) continue; if (!narrow \|\| dirty_buffers_.count(buf) > 0) { barrier_buffers_snapshot.push_back(buf); } } } for (auto* buf : bound_storage_buffers_) { if (buf) dirty_buffers_.insert(buf); } if (!batch_ctx_) { batch_ctx_ = std::make_shared<batch_dispatch_context>(); } batch_dispatch_entry entry; entry.pipeline = pipeline_to_use; entry.layout = layout_to_use; entry.set = std::move(set_snapshot); entry.pc = push_constant_data_; entry.dims = dims; entry.barrier_buffers = std::move(barrier_buffers_snapshot); entry.barrier_owners = bound_storage_buffer_owners_; entry.narrow = narrow; batch_ctx_->entries.push_back(std::move(entry)); const uint32_t entry_index = static_cast<uint32_t>(batch_ctx_->entries.size() - 1); auto ctx = batch_ctx_; auto exec = [this, ctx, entry_index]() { if (!batch_cmd_buffer_) return; auto* cb = batch_cmd_buffer_.get(); const auto& e = ctx->entries[entry_index]; auto = [&]() { for (auto* buf : e.barrier_buffers) { if (buf) { cb->uav_barrier(*buf); uav_barrier_count_.fetch_add(1, std::memory_order_relaxed); } } }; if (e.narrow) emit_barriers(); cb->bind_compute_pipeline(e.pipeline, e.layout); cb->bind_compute_descriptor_set(e.set.get(), 0); if (!e.pc.empty()) { cb->set_compute_root_constants(1, static_cast<uint32_t>(e.pc.size()), e.pc.data()); } cb->dispatch(e.dims.group_count_x, e.dims.group_count_y, e.dims.group_count_z); if (!e.narrow) emit_barriers(); }; #ifndef NDEBUG batch_recorder_.record_custom( shader_config_.name.empty() ? "compute_dispatch" : shader_config_.name, std::move(exec)); #else batch_recorder_.record_custom("", std::move(exec) | `void` | · 保守近似「凡 bound storage 皆可能写」⇒ 录制时维护 dirty_buffers_ |
| `barrier_buffers_snapshot.reserve(bound_storage_buffers_.size())` | bound_storage_buffers_.size(): bound_storage_buffers_.size() | `barrier_buffers_snapshot.` | 未提供说明 |
| `barrier_buffers_snapshot.push_back(buf)` | buf: buf | `barrier_buffers_snapshot.` | 未提供说明 |
| `if (buf) dirty_buffers_.insert(buf)` | buf: buf) dirty_buffers_.insert( | `构造` | 未提供说明 |
| `entry.set = std::move(set_snapshot)` | set_snapshot: set_snapshot | `entry.set =` | 未提供说明 |
| `entry.barrier_buffers = std::move(barrier_buffers_snapshot)` | barrier_buffers_snapshot: barrier_buffers_snapshot | `entry.barrier_buffers =` | 未提供说明 |
| `batch_ctx_->entries.push_back(std::move(entry))` | std::move(entry): std::move(entry) | `batch_ctx_->entries.` | 未提供说明 |
| `uav_barrier_count_.fetch_add(1, std::memory_order_relaxed)` | 1: 1, memory_order_relaxed: std:: | `uav_barrier_count_.` | 未提供说明 |
| `if (e.narrow) emit_barriers()` | e.narrow) emit_barriers(: e.narrow) emit_barriers( | `构造` | 缩窄：barrier 在本 dispatch 前（同步「批内先前写者 → 本读者」） |
| `cb->bind_compute_pipeline(e.pipeline, e.layout)` | pipeline: e., layout: e. | `cb->` | 未提供说明 |
| `cb->bind_compute_descriptor_set(e.set.get(), 0)` | e.set.get(): e.set.get(), 0: 0 | `cb->` | 未提供说明 |
| `cb->set_compute_root_constants(1, static_cast<uint32_t>(e.pc.size()), e.pc.data())` | 1: 1, static_cast<uint32_t>(e.pc.size()): static_cast<uint32_t>(e.pc.size()), e.pc.data(): e.pc.data() | `cb->` | 未提供说明 |
| `cb->dispatch(e.dims.group_count_x, e.dims.group_count_y, e.dims.group_count_z)` | group_count_x: e.dims., group_count_y: e.dims., group_count_z: e.dims. | `cb->` | 未提供说明 |
| `if (!e.narrow) emit_barriers()` | !e.narrow) emit_barriers(: !e.narrow) emit_barriers( | `构造` | 未提供说明 |
| `#ifndef NDEBUG batch_recorder_.record_custom( shader_config_.name.empty() ? "compute_dispatch" : shader_config_.name, std::move(exec))` | name: shader_config_.name.empty() ? "compute_dispatch" : shader_config_., std::move(exec): std::move(exec) | `#ifndef NDEBUG batch_recorder_.` | 未提供说明 |
| `#else batch_recorder_.record_custom("", std::move(exec))` | "": "", std::move(exec): std::move(exec) | `#else batch_recorder_.` | 未提供说明 |
| `compute_result end_batch_submit_internal(bool keep_recording, uint64_t* deferred_token = nullptr) { compute_result result; const bool deferred_mode = deferred_token != nullptr; if (deferred_mode) *deferred_token = k_deferred_completed_token; if (!batch_active_) return result; batch_recorder_.end(); if (batch_recorder_.get_command_count() == 0) { dirty_buffers_.clear(); if (!keep_recording) { batch_active_ = false; } else { batch_recorder_.begin(); } result.success = true; return result; } command_batch batch; batch.commands = batch_recorder_.extract_commands(); batch.label = "compute_batch"; const size_t batch_command_count = batch.get_command_count(); if (!batch_queue_.submit(std::move(batch))) { result.error_message = "批次提交失败"; dirty_buffers_.clear(); if (!keep_recording) batch_active_ = false; return result; } bool executed = true; std::string batch_error; while (auto b = batch_queue_.try_dequeue()) { std::string error_detail; if (!consume_batch(*b, &error_detail, deferred_mode ? deferred_token : nullptr)) { executed = false; if (batch_error.empty()) batch_error = error_detail; } } if (!executed) { result.error_message = batch_error.empty() ? "批次执行失败" : batch_error; } if (deferred_mode && !keep_recording && *deferred_token != k_deferred_invalid_token && *deferred_token != k_deferred_completed_token) { deferred_pending_ = true; deferred_token_ = *deferred_token; deferred_cmd_buffer_ = std::move(batch_cmd_buffer_); } else { size_t retired_this_batch = 0; if (on_pool_retire_batch_) retired_this_batch = on_pool_retire_batch_(); if (!on_pool_retire_batch_ \|\| retired_this_batch > 0) { descriptor_set_cache_.clear(); ++desc_cache_clear_count_; } else { ++desc_cache_keep_count_; } } result.success = executed; dirty_buffers_.clear(); batch_ctx_.reset(); if (!keep_recording) { batch_active_ = false; batch_recorder_.reset(); } else { batch_recorder_.begin(); batch_cmd_buffer_ = command_pool_->create_command_buffer(); if (batch_cmd_buffer_) { batch_cmd_buffer_->begin(); } } if (deferred_mode && deferred_pending_) { print(MES::_log, "<ComputeDispatcher> 批次延迟提交完成(未等待), 命令数={}, token={}", batch_command_count, deferred_token_); } else { print(MES::_log, "<ComputeDispatcher> 批次提交完成, 命令数={}, keep={}", batch_command_count, keep_recording); } return result; }` | keep_recording: bool, keep: uint64_t* deferred_token = nullptr) { compute_result result; const bool deferred_mode = deferred_token != nullptr; if (deferred_mode) *deferred_token = k_deferred_completed_token; if (!batch_active_) return result; batch_recorder_.end(); if (batch_recorder_.get_command_count() == 0) { dirty_buffers_.clear(); if (!keep_recording) { batch_active_ = false; } else { batch_recorder_.begin(); } result.success = true; return result; } command_batch batch; batch.commands = batch_recorder_.extract_commands(); batch.label = "compute_batch"; const size_t batch_command_count = batch.get_command_count(); if (!batch_queue_.submit(std::move(batch))) { result.error_message = "批次提交失败"; dirty_buffers_.clear(); if (!keep_recording) batch_active_ = false; return result; } bool executed = true; std::string batch_error; while (auto b = batch_queue_.try_dequeue()) { std::string error_detail; if (!consume_batch(*b, &error_detail, deferred_mode ? deferred_token : nullptr)) { executed = false; if (batch_error.empty()) batch_error = error_detail; } } if (!executed) { result.error_message = batch_error.empty() ? "批次执行失败" : batch_error; } if (deferred_mode && !keep_recording && *deferred_token != k_deferred_invalid_token && *deferred_token != k_deferred_completed_token) { deferred_pending_ = true; deferred_token_ = *deferred_token; deferred_cmd_buffer_ = std::move(batch_cmd_buffer_); } else { size_t retired_this_batch = 0; if (on_pool_retire_batch_) retired_this_batch = on_pool_retire_batch_(); if (!on_pool_retire_batch_ \|\| retired_this_batch > 0) { descriptor_set_cache_.clear(); ++desc_cache_clear_count_; } else { ++desc_cache_keep_count_; } } result.success = executed; dirty_buffers_.clear(); batch_ctx_.reset(); if (!keep_recording) { batch_active_ = false; batch_recorder_.reset(); } else { batch_recorder_.begin(); batch_cmd_buffer_ = command_pool_->create_command_buffer(); if (batch_cmd_buffer_) { batch_cmd_buffer_->begin(); } } if (deferred_mode && deferred_pending_) { print(MES::_log, "<ComputeDispatcher> 批次延迟提交完成(未等待), 命令数={}, token={}", batch_command_count, deferred_token_); } else { print(MES::_log, "<ComputeDispatcher> 批次提交完成, 命令数={}, = {}", batch_command_count, keep_recording | `compute_result` | 批尾统一提交：空批次直接结束（免费） |
| `batch.commands = batch_recorder_.extract_commands()` | 无 | `batch.commands = batch_recorder_.` | 未提供说明 |
| `const size_t batch_command_count = batch.get_command_count()` | 无 | `const size_t batch_command_count = batch.` | 未提供说明 |
| `deferred_cmd_buffer_ = std::move(batch_cmd_buffer_)` | batch_cmd_buffer_: batch_cmd_buffer_ | `deferred_cmd_buffer_ =` | 未提供说明 |
| `if (on_pool_retire_batch_) retired_this_batch = on_pool_retire_batch_()` | retired_this_batch: on_pool_retire_batch_) = on_pool_retire_batch_( | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> 批次延迟提交完成(未等待), 命令数={}, token={}", batch_command_count, deferred_token_)` | _log: MES::, "<ComputeDispatcher> 批次延迟提交完成(未等待): "<ComputeDispatcher> 批次延迟提交完成(未等待), 命令数: 命令数 = {}, token: token = {}", batch_command_count: batch_command_count, deferred_token_: deferred_token_ | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> 批次提交完成, 命令数={}, keep={}", batch_command_count, keep_recording)` | _log: MES::, "<ComputeDispatcher> 批次提交完成: "<ComputeDispatcher> 批次提交完成, 命令数: 命令数 = {}, keep: keep = {}", batch_command_count: batch_command_count, keep_recording: keep_recording | `构造` | 未提供说明 |
| `bool wait_deferred_internal(uint64_t token) { bool ok = true; if (deferred_cmd_buffer_) { fence_wait_kind_guard fg(fence_wait_kind::batch_tail); ok = deferred_cmd_buffer_->wait_deferred(token); } if (!ok) { print(MES::_err, "<ComputeDispatcher> 延迟提交等待失败, 待等项保留可重试, token={}", token); return false; } deferred_cmd_buffer_.reset(); deferred_pending_ = false; deferred_token_ = k_deferred_invalid_token; size_t retired_this_batch = 0; if (on_pool_retire_batch_) retired_this_batch = on_pool_retire_batch_(); if (!on_pool_retire_batch_ \|\| retired_this_batch > 0) { descriptor_set_cache_.clear(); ++desc_cache_clear_count_; } else { ++desc_cache_keep_count_; } print(MES::_log, "<ComputeDispatcher> 延迟提交等待完成, token={}", token); return true; }` | token: uint64_t token) { bool ok = true; if (deferred_cmd_buffer_) { fence_wait_kind_guard fg(fence_wait_kind::batch_tail); ok = deferred_cmd_buffer_->wait_deferred(token); } if (!ok) { print(MES::_err, "<ComputeDispatcher> 延迟提交等待失败, 待等项保留可重试, token={}", token); return false; } deferred_cmd_buffer_.reset(); deferred_pending_ = false; deferred_token_ = k_deferred_invalid_token; size_t retired_this_batch = 0; if (on_pool_retire_batch_) retired_this_batch = on_pool_retire_batch_(); if (!on_pool_retire_batch_ \|\| retired_this_batch > 0) { descriptor_set_cache_.clear(); ++desc_cache_clear_count_; } else { ++desc_cache_keep_count_; } print(MES::_log, "<ComputeDispatcher> 延迟提交等待完成, = {}", token | `bool` | T2-A：延迟等待的公共收口（public wait_deferred / 提交失败兜底 / shutdown 兜底三处共用） |
| `ok = deferred_cmd_buffer_->wait_deferred(token)` | token: token | `ok = deferred_cmd_buffer_->` | 未提供说明 |
| `print(MES::_err, "<ComputeDispatcher> 延迟提交等待失败, 待等项保留可重试, token={}", token)` | _err: MES::, "<ComputeDispatcher> 延迟提交等待失败: "<ComputeDispatcher> 延迟提交等待失败, 待等项保留可重试: 待等项保留可重试, token: token = {}", token: token | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> 延迟提交等待完成, token={}", token)` | _log: MES::, "<ComputeDispatcher> 延迟提交等待完成: "<ComputeDispatcher> 延迟提交等待完成, token: token = {}", token: token | `构造` | 未提供说明 |
| `bool consume_batch(const command_batch& batch, std::string* error_out = nullptr, uint64_t* defer_token = nullptr) { if (!batch_cmd_buffer_) return false; for (const auto& cmd : batch.commands) { if (cmd.type == command_type::custom && cmd.custom_executor) { cmd.custom_executor(); } } batch_cmd_buffer_->end(); bool ok = false; if (defer_token) { ok = batch_cmd_buffer_->submit_deferred(*defer_token); } else { fence_wait_kind_guard fg(fence_wait_kind::batch_tail); ok = batch_cmd_buffer_->submit_and_wait(); } if (error_out) { *error_out = batch_cmd_buffer_->take_last_error(); } return ok && (!error_out \|\| error_out->empty()); }` | batch: const command_batch&, error_out: std::string* = nullptr, error_out: uint64_t* defer_token = nullptr) { if (!batch_cmd_buffer_) return false; for (const auto& cmd : batch.commands) { if (cmd.type == command_type::custom && cmd.custom_executor) { cmd.custom_executor(); } } batch_cmd_buffer_->end(); bool ok = false; if (defer_token) { ok = batch_cmd_buffer_->submit_deferred(*defer_token); } else { fence_wait_kind_guard fg(fence_wait_kind::batch_tail); ok = batch_cmd_buffer_->submit_and_wait(); } if (error_out) { * = batch_cmd_buffer_->take_last_error(); } return ok && (!error_out \|\| error_out->empty() | `bool` | 队列消费线程执行批次：逐条执行 custom 命令（GL 立即模式，实际调用即执行）， 批尾调用 submit_and_wait 统一同步（GL 后端 = 一次 glFinish） error_out 非空时取走后端（GL）记录的错误细节（多个 dispatch 的记录分号拼接累积） T2-A：defer_token 非空 = 批尾改走 submit_deferred（提交不等待，句柄回填 defer_token） |
| `cmd.custom_executor()` | 无 | `cmd.` | 未提供说明 |
| `ok = batch_cmd_buffer_->submit_deferred(*defer_token)` | defer_token: * | `ok = batch_cmd_buffer_->` | T2-A 延迟提交：不在此阻塞（DX12=Execute+Signal 登记值 / GL=glFenceSync）， 实际等待移至 wait_deferred_internal（届时套 batch_tail 观测 guard） |
| `uint64_t pool_generation_now() const { return on_pool_generation_ ? on_pool_generation_() : 0ull; }` | ) const { return on_pool_generation_ ? on_pool_generation_(: ) const { return on_pool_generation_ ? on_pool_generation_( | `uint64_t` | 当前池纪元（P1-1）：generation 回调未接线视作恒 0（旧行为，无按纪元失效） |
| `void ensure_descriptor_set() { if (!descriptor_set_pending_) return; if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] entering ensure_descriptor_set"); } descriptor_set_pending_ = false; if (!descriptor_pool_) { print(MES::_err, "<ComputeDispatcher> 描述符池未就绪，无法创建描述符集"); return; } const size_t nb = current_bindings_.size(); const size_t nw = pending_writes_.size(); uint32_t stack_bi[k_key_stack_items]; uint32_t stack_wi[k_key_stack_items]; std::unique_ptr<uint32_t[]> heap_bi, heap_wi; if (nb > k_key_stack_items) heap_bi.reset(new uint32_t[nb]); if (nw > k_key_stack_items) heap_wi.reset(new uint32_t[nw]); uint32_t* bi = heap_bi ? heap_bi.get() : stack_bi; uint32_t* wi = heap_wi ? heap_wi.get() : stack_wi; sort_binding_indices(current_bindings_, bi, nb); sort_write_indices(pending_writes_, wi, nw); const uint64_t pool_gen = pool_generation_now(); uint64_t fp = compute_fingerprint(shader_cache_key_, current_bindings_, bi, nb, pending_writes_, wi, nw); fp = fnv1a_mix(fp, pool_gen); if (desc_cache_force_hash_collision) fp = k_forced_fingerprint; descriptor_set_cache_entry* hit = nullptr; auto bucket_it = descriptor_set_cache_.find(fp); if (bucket_it != descriptor_set_cache_.end()) { for (auto& cand : bucket_it->second) { if (!cand.set) continue; if (desc_cache_skip_bucket_compare) { hit = &cand; break; } if (key_matches(cand.key, shader_cache_key_, current_bindings_, bi, nb, pending_writes_, wi, nw, pool_gen)) { hit = &cand; break; } print(MES::_log, "<ComputeDispatcher> 描述符指纹碰撞：桶内完整键不匹配，拒绝复用 set"); } } if (hit) { descriptor_set_ = hit->set; return; } if (descriptor_cache_entry_count() >= k_descriptor_cache_max) { descriptor_set_cache_.clear(); } descriptor_set_layout_create_info layout_info; layout_info.set_index = 0; layout_info.bindings = current_bindings_; auto layout = std::make_shared<descriptor_set_layout_impl>(layout_info); auto set = descriptor_pool_->allocate(layout.get()); if (!set) { print(MES::_err, "<ComputeDispatcher> 分配描述符集失败"); return; } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] descriptor_pool::allocate OK"); } if (!pending_writes_.empty()) { set->write(pending_writes_); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] descriptor set written"); } descriptor_set_cache_entry entry; entry.key.shader_id = shader_cache_key_; entry.key.pool_generation = pool_gen; entry.key.bindings.reserve(nb); for (size_t i = 0; i < nb; ++i) { entry.key.bindings.push_back(current_bindings_[bi[i]]); } entry.key.writes.reserve(nw); for (size_t i = 0; i < nw; ++i) { entry.key.writes.push_back(make_write_key(pending_writes_[wi[i]])); } entry.layout = layout; entry.set = std::shared_ptr<descriptor_set>(set.release()); auto& bucket = descriptor_set_cache_[fp]; bucket.push_back(std::move(entry)); descriptor_set_ = bucket.back().set; bind_descriptor_set(descriptor_set_.get(), 0); }` | _log: ) { if (!descriptor_set_pending_) return; if (enable_debug_log) { print(MES::, descriptor_set_pending_: "<ComputeDispatcher> [DIAG] entering ensure_descriptor_set"); } = false; if (!descriptor_pool_) { print(MES::_err, descriptor_set_: "<ComputeDispatcher> 描述符池未就绪，无法创建描述符集"); return; } const size_t nb = current_bindings_.size(); const size_t nw = pending_writes_.size(); uint32_t stack_bi[k_key_stack_items]; uint32_t stack_wi[k_key_stack_items]; std::unique_ptr<uint32_t[]> heap_bi, heap_wi; if (nb > k_key_stack_items) heap_bi.reset(new uint32_t[nb]); if (nw > k_key_stack_items) heap_wi.reset(new uint32_t[nw]); uint32_t* bi = heap_bi ? heap_bi.get() : stack_bi; uint32_t* wi = heap_wi ? heap_wi.get() : stack_wi; sort_binding_indices(current_bindings_, bi, nb); sort_write_indices(pending_writes_, wi, nw); const uint64_t pool_gen = pool_generation_now(); uint64_t fp = compute_fingerprint(shader_cache_key_, current_bindings_, bi, nb, pending_writes_, wi, nw); fp = fnv1a_mix(fp, pool_gen); if (desc_cache_force_hash_collision) fp = k_forced_fingerprint; descriptor_set_cache_entry* hit = nullptr; auto bucket_it = descriptor_set_cache_.find(fp); if (bucket_it != descriptor_set_cache_.end()) { for (auto& cand : bucket_it->second) { if (!cand.set) continue; if (desc_cache_skip_bucket_compare) { hit = &cand; break; } if (key_matches(cand.key, shader_cache_key_, current_bindings_, bi, nb, pending_writes_, wi, nw, pool_gen)) { hit = &cand; break; } print(MES::_log, "<ComputeDispatcher> 描述符指纹碰撞：桶内完整键不匹配，拒绝复用 set"); } } if (hit) { descriptor_set_ = hit->set; return; } if (descriptor_cache_entry_count() >= k_descriptor_cache_max) { descriptor_set_cache_.clear(); } descriptor_set_layout_create_info layout_info; layout_info.set_index = 0; layout_info.bindings = current_bindings_; auto layout = std::make_shared<descriptor_set_layout_impl>(layout_info); auto set = descriptor_pool_->allocate(layout.get()); if (!set) { print(MES::_err, "<ComputeDispatcher> 分配描述符集失败"); return; } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] descriptor_pool::allocate OK"); } if (!pending_writes_.empty()) { set->write(pending_writes_); } if (enable_debug_log) { print(MES::_log, "<ComputeDispatcher> [DIAG] descriptor set written"); } descriptor_set_cache_entry entry; entry.key.shader_id = shader_cache_key_; entry.key.pool_generation = pool_gen; entry.key.bindings.reserve(nb); for (size_t i = 0; i < nb; ++i) { entry.key.bindings.push_back(current_bindings_[bi[i]]); } entry.key.writes.reserve(nw); for (size_t i = 0; i < nw; ++i) { entry.key.writes.push_back(make_write_key(pending_writes_[wi[i]])); } entry.layout = layout; entry.set = std::shared_ptr<descriptor_set>(set.release()); auto& bucket = descriptor_set_cache_[fp]; bucket.push_back(std::move(entry)); = bucket.back().set; bind_descriptor_set(descriptor_set_.get(), 0 | `void` | dispatch 前确保描述符集就绪：缓存命中复用，未命中分配 + 写入全部 pending 绑定 【V5】查找零 string 构造：小 N 索引插入排序（栈上）→ 64 位 FNV-1a 指纹 → 桶内完整键二次比对（跳过 vector 全拷贝与十余次 to_string 拼接） |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] entering ensure_descriptor_set")` | _log: MES::, "<ComputeDispatcher> [DIAG] entering ensure_descriptor_set": "<ComputeDispatcher> [DIAG] entering ensure_descriptor_set" | `构造` | 未提供说明 |
| `print(MES::_err, "<ComputeDispatcher> 描述符池未就绪，无法创建描述符集")` | _err: MES::, "<ComputeDispatcher> 描述符池未就绪，无法创建描述符集": "<ComputeDispatcher> 描述符池未就绪，无法创建描述符集" | `构造` | 未提供说明 |
| `if (nb > k_key_stack_items) heap_bi.reset(new uint32_t[nb])` | uint32_t: nb > k_key_stack_items) heap_bi.reset(new uint32_t[nb] | `构造` | 未提供说明 |
| `if (nw > k_key_stack_items) heap_wi.reset(new uint32_t[nw])` | uint32_t: nw > k_key_stack_items) heap_wi.reset(new uint32_t[nw] | `构造` | 未提供说明 |
| `sort_binding_indices(current_bindings_, bi, nb)` | current_bindings_: current_bindings_, bi: bi, nb: nb | `构造` | 未提供说明 |
| `sort_write_indices(pending_writes_, wi, nw)` | pending_writes_: pending_writes_, wi: wi, nw: nw | `构造` | 未提供说明 |
| `const uint64_t pool_gen = pool_generation_now()` | 无 | `const uint64_t pool_gen =` | ---- 池纪元（P1-1）：本 dispatch 时刻的池纪元，入指纹与完整键 ---- |
| `uint64_t fp = compute_fingerprint(shader_cache_key_, current_bindings_, bi, nb, pending_writes_, wi, nw)` | shader_cache_key_: shader_cache_key_, current_bindings_: current_bindings_, bi: bi, nb: nb, pending_writes_: pending_writes_, wi: wi, nw: nw | `uint64_t fp =` | ---- 1) 64 位指纹定位桶（FORCE 注入时全部收敛同桶，模拟地址复用恒同指纹） ---- |
| `fp = fnv1a_mix(fp, pool_gen)` | fp: fp, pool_gen: pool_gen | `fp =` | 未提供说明 |
| `auto bucket_it = descriptor_set_cache_.find(fp)` | fp: fp | `auto bucket_it = descriptor_set_cache_.` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> 描述符指纹碰撞：桶内完整键不匹配，拒绝复用 set")` | _log: MES::, "<ComputeDispatcher> 描述符指纹碰撞：桶内完整键不匹配，拒绝复用 set": "<ComputeDispatcher> 描述符指纹碰撞：桶内完整键不匹配，拒绝复用 set" | `构造` | 指纹相同但完整键不同（真碰撞 / 地址复用 / 池纪元漂移）——拒绝复用，重建 |
| `auto set = descriptor_pool_->allocate(layout.get())` | layout.get(): layout.get() | `auto set = descriptor_pool_->` | 未提供说明 |
| `print(MES::_err, "<ComputeDispatcher> 分配描述符集失败")` | _err: MES::, "<ComputeDispatcher> 分配描述符集失败": "<ComputeDispatcher> 分配描述符集失败" | `构造` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] descriptor_pool::allocate OK")` | _log: MES::, "<ComputeDispatcher> [DIAG] descriptor_pool::allocate OK": "<ComputeDispatcher> [DIAG] descriptor_pool::allocate OK" | `构造` | 未提供说明 |
| `set->write(pending_writes_)` | pending_writes_: pending_writes_ | `set->` | 未提供说明 |
| `print(MES::_log, "<ComputeDispatcher> [DIAG] descriptor set written")` | _log: MES::, "<ComputeDispatcher> [DIAG] descriptor set written": "<ComputeDispatcher> [DIAG] descriptor set written" | `构造` | 未提供说明 |
| `entry.key.bindings.reserve(nb)` | nb: nb | `entry.key.bindings.` | 未提供说明 |
| `entry.key.bindings.push_back(current_bindings_[bi[i]])` | current_bindings_[bi[i]]: current_bindings_[bi[i]] | `entry.key.bindings.` | 未提供说明 |
| `entry.key.writes.reserve(nw)` | nw: nw | `entry.key.writes.` | 未提供说明 |
| `entry.key.writes.push_back(make_write_key(pending_writes_[wi[i]]))` | make_write_key(pending_writes_[wi[i]]): make_write_key(pending_writes_[wi[i]]) | `entry.key.writes.` | 未提供说明 |
| `bind_descriptor_set(descriptor_set_.get(), 0)` | descriptor_set_.get(): descriptor_set_.get(), 0: 0 | `构造` | 登记到管线布局（与原 create_and_bind 行为一致，保持布局注册表同步） |
| `static uint64_t fnv1a_mix(uint64_t h, uint64_t v) { for (int i = 0; i < 8; ++i) { h ^= (v >> (i * 8)) & 0xFFull; h *= 1099511628211ull; } return h; }` | h: uint64_t, uint64_t v) { for (int i = 0; i < 8; ++i) { h ^: uint64_t v) { for (int i = 0; i < 8; ++i) { h ^ = (v >> (i * 8) | `uint64_t` | FNV-1a 64 位逐字节混合 |
| `static void sort_binding_indices(const std::vector<descriptor_binding>& v, uint32_t* idx, size_t n) { for (size_t i = 0; i < n; ++i) idx[i] = static_cast<uint32_t>(i); for (size_t i = 1; i < n; ++i) { const uint32_t key = idx[i]; size_t j = i; while (j > 0) { const descriptor_binding& a = v[idx[j - 1]]; const descriptor_binding& b = v[key]; const bool after = (a.binding > b.binding) \|\| (a.binding == b.binding && a.type > b.type); if (!after) break; idx[j] = idx[j - 1]; --j; } idx[j] = key; } }` | v: const std::vector<descriptor_binding>&, idx: uint32_t*, size_t n) { for (size_t i = 0; i < n; ++i) idx[i] = static_cast<uint32_t>(i); for (size_t i = 1; i < n; ++i) { const uint32_t key = idx[i]; size_t j = i; while (j > 0) { const descriptor_binding& a = v[idx[j - 1]]; const descriptor_binding& b = v[key]; const bool after = (a.binding > b.binding) \|\| (a.binding =: size_t n) { for (size_t i = 0; i < n; ++i) idx[i] = static_cast<uint32_t>(i); for (size_t i = 1; i < n; ++i) { const uint32_t key = idx[i]; size_t j = i; while (j > 0) { const descriptor_binding& a = v[idx[j - 1]]; const descriptor_binding& b = v[key]; const bool after = (a.binding > b.binding) \|\| (a.binding = = b.binding && a.type > b.type); if (!after | `void` | 布局绑定按 binding 升序（同 binding 按 type）的插入排序索引——小 N 栈上， 替代旧 current_bindings_ 全拷贝 + std::sort |
| `static bool write_key_less(const descriptor_write& a, const descriptor_write& b) { if (a.binding != b.binding) return a.binding < b.binding; if (a.type != b.type) return a.type < b.type; if (a.array_element != b.array_element) return a.array_element < b.array_element; if (a.raw != b.raw) return a.raw < b.raw; return write_resource_ptr(a) < write_resource_ptr(b); }` | a: const descriptor_write&, const descriptor_write& b) { if (a.binding != b.binding) return a.binding < b.binding; if (a.type != b.type) return a.type < b.type; if (a.array_element != b.array_element) return a.array_element < b.array_element; if (a.raw !: const descriptor_write& b) { if (a.binding != b.binding) return a.binding < b.binding; if (a.type != b.type) return a.type < b.type; if (a.array_element != b.array_element) return a.array_element < b.array_element; if (a.raw ! = b.raw) return a.raw < b.raw; return write_resource_ptr(a) < write_resource_ptr(b | `bool` | 资源写入全序比较：(binding, type, array_element, raw, 资源地址) |
| `return write_resource_ptr(a) < write_resource_ptr(b)` | b: a) < write_resource_ptr( | `return` | 未提供说明 |
| `static void sort_write_indices(const std::vector<descriptor_write>& v, uint32_t* idx, size_t n) { for (size_t i = 0; i < n; ++i) idx[i] = static_cast<uint32_t>(i); for (size_t i = 1; i < n; ++i) { const uint32_t key = idx[i]; size_t j = i; while (j > 0 && write_key_less(v[idx[j - 1]], v[key])) { idx[j] = idx[j - 1]; --j; } idx[j] = key; } }` | v: const std::vector<descriptor_write>&, idx: uint32_t*, j: size_t n) { for (size_t i = 0; i < n; ++i) idx[i] = static_cast<uint32_t>(i); for (size_t i = 1; i < n; ++i) { const uint32_t key = idx[i]; size_t = i; while (j > 0 && write_key_less(v[idx[j - 1]], v[key]) | `void` | pending_writes_ 按全序的插入排序索引（同上，无 vector 全拷贝） |
| `static descriptor_write_key make_write_key(const descriptor_write& w) { descriptor_write_key k; k.binding = w.binding; k.type = w.type; k.array_element = w.array_element; k.raw = w.raw; k.resource = write_resource_ptr(w); k.discriminant = write_resource_discriminant(w); return k; }` | discriminant: const descriptor_write& w) { descriptor_write_key k; k.binding = w.binding; k.type = w.type; k.array_element = w.array_element; k.raw = w.raw; k.resource = write_resource_ptr(w); k. = write_resource_discriminant(w | `descriptor_write_key` | 单条写入的键材料：指纹字段（地址）+ 完整键字段（身份增强 discriminant） |
| `k.resource = write_resource_ptr(w)` | w: w | `k.resource =` | 未提供说明 |
| `k.discriminant = write_resource_discriminant(w)` | w: w | `k.discriminant =` | 未提供说明 |
| `static uintptr_t write_resource_discriminant(const descriptor_write& w) { if (std::holds_alternative<std::unique_ptr<buffer>*>(w.resource)) { auto* p = std::get<std::unique_ptr<buffer>*>(w.resource); return (p && *p) ? static_cast<uintptr_t>((*p)->get_size()) : 0; } if (std::holds_alternative<std::shared_ptr<buffer>*>(w.resource)) { auto* p = std::get<std::shared_ptr<buffer>*>(w.resource); return (p && *p) ? static_cast<uintptr_t>((*p)->get_size()) : 0; } if (std::holds_alternative<std::unique_ptr<texture>*>(w.resource)) { auto* p = std::get<std::unique_ptr<texture>*>(w.resource); return (p && *p) ? reinterpret_cast<uintptr_t>((*p)->get_native_handle()) : 0; } return 0; }` | p: const descriptor_write& w) { if (std::holds_alternative<std::unique_ptr<buffer>*>(w.resource)) { auto* p = std::get<std::unique_ptr<buffer>*>(w.resource); return (p && *p) ? static_cast<uintptr_t>((*p)->get_size()) : 0; } if (std::holds_alternative<std::shared_ptr<buffer>*>(w.resource)) { auto* p = std::get<std::shared_ptr<buffer>*>(w.resource); return (p && *p) ? static_cast<uintptr_t>((*p)->get_size()) : 0; } if (std::holds_alternative<std::unique_ptr<texture>*>(w.resource)) { auto* = std::get<std::unique_ptr<texture>*>(w.resource); return (p && *p) ? reinterpret_cast<uintptr_t>((*p)->get_native_handle() | `uintptr_t` | 身份增强（仅入完整键，不入指纹）：同地址新对象 ⇒ 字节数 / 原生句柄不同， 这是「地址复用错命中」在本层可鉴别到的最强信号（buffer 基类无原生句柄接口） |
| `static uint64_t compute_fingerprint(const std::string& shader_id, const std::vector<descriptor_binding>& bindings, const uint32_t* bi, size_t nb, const std::vector<descriptor_write>& writes, const uint32_t* wi, size_t nw) { uint64_t h = 14695981039346656037ull; for (unsigned char c : shader_id) { h ^= c; h *= 1099511628211ull; } for (size_t i = 0; i < nb; ++i) { const descriptor_binding& b = bindings[bi[i]]; h = fnv1a_mix(h, b.binding); h = fnv1a_mix(h, static_cast<uint64_t>(b.type)); h = fnv1a_mix(h, b.count); } for (size_t i = 0; i < nw; ++i) { const descriptor_write_key k = make_write_key(writes[wi[i]]); h = fnv1a_mix(h, k.binding); h = fnv1a_mix(h, static_cast<uint64_t>(k.type)); h = fnv1a_mix(h, k.array_element); h = fnv1a_mix(h, k.raw ? 1u : 0u); h = fnv1a_mix(h, k.resource); } return h; }` | shader_id: const std::string&, bindings: const std::vector<descriptor_binding>&, bi: const uint32_t*, nb: size_t, writes: const std::vector<descriptor_write>&, wi: const uint32_t*, h: size_t nw) { uint64_t h = 14695981039346656037ull; for (unsigned char c : shader_id) { h ^= c; h *= 1099511628211ull; } for (size_t i = 0; i < nb; ++i) { const descriptor_binding& b = bindings[bi[i]]; h = fnv1a_mix(h, b.binding); h = fnv1a_mix(h, static_cast<uint64_t>(b.type)); h = fnv1a_mix(h, b.count); } for (size_t i = 0; i < nw; ++i) { const descriptor_write_key k = make_write_key(writes[wi[i]]); h = fnv1a_mix(h, k.binding); h = fnv1a_mix(h, static_cast<uint64_t>(k.type)); h = fnv1a_mix(h, k.array_element); h = fnv1a_mix(h, k.raw ? 1u : 0u); = fnv1a_mix(h, k.resource | `uint64_t` | 64 位 FNV-1a 指纹：shader 键 + 布局绑定 + 资源写入的地址级字段，按 binding 序 |
| `h = fnv1a_mix(h, b.binding)` | h: h, binding: b. | `h =` | 未提供说明 |
| `h = fnv1a_mix(h, static_cast<uint64_t>(b.type))` | h: h, static_cast<uint64_t>(b.type): static_cast<uint64_t>(b.type) | `h =` | 未提供说明 |
| `const descriptor_write_key k = make_write_key(writes[wi[i]])` | writes[wi[i]]: writes[wi[i]] | `const descriptor_write_key k =` | 未提供说明 |
| `h = fnv1a_mix(h, k.binding)` | h: h, binding: k. | `h =` | 未提供说明 |
| `h = fnv1a_mix(h, static_cast<uint64_t>(k.type))` | h: h, static_cast<uint64_t>(k.type): static_cast<uint64_t>(k.type) | `h =` | 未提供说明 |
| `h = fnv1a_mix(h, k.raw ? 1u : 0u)` | h: h, u: k.raw ? 1u : 0 | `h =` | 未提供说明 |
| `static bool key_matches(const descriptor_cache_key& key, const std::string& shader_id, const std::vector<descriptor_binding>& bindings, const uint32_t* bi, size_t nb, const std::vector<descriptor_write>& writes, const uint32_t* wi, size_t nw, uint64_t pool_gen) { if (key.shader_id != shader_id \|\| key.pool_generation != pool_gen \|\| key.bindings.size() != nb \|\| key.writes.size() != nw) { return false; } for (size_t i = 0; i < nb; ++i) { const descriptor_binding& a = key.bindings[i]; const descriptor_binding& b = bindings[bi[i]]; if (a.binding != b.binding \|\| a.type != b.type \|\| a.count != b.count) { return false; } } for (size_t i = 0; i < nw; ++i) { const descriptor_write_key& a = key.writes[i]; const descriptor_write_key b = make_write_key(writes[wi[i]]); if (a.binding != b.binding \|\| a.type != b.type \|\| a.array_element != b.array_element \|\| a.raw != b.raw \|\| a.resource != b.resource \|\| a.discriminant != b.discriminant) { return false; } } return true; }` | key: const descriptor_cache_key&, shader_id: const std::string&, bindings: const std::vector<descriptor_binding>&, bi: const uint32_t*, nb: size_t, writes: const std::vector<descriptor_write>&, wi: const uint32_t*, nw: size_t, uint64_t pool_gen) { if (key.shader_id != shader_id \|\| key.pool_generation != pool_gen \|\| key.bindings.size() != nb \|\| key.writes.size() != nw) { return false; } for (size_t i = 0; i < nb; ++i) { const descriptor_binding& a = key.bindings[i]; const descriptor_binding& b = bindings[bi[i]]; if (a.binding != b.binding \|\| a.type != b.type \|\| a.count != b.count) { return false; } } for (size_t i = 0; i < nw; ++i) { const descriptor_write_key& a = key.writes[i]; const descriptor_write_key b = make_write_key(writes[wi[i]]); if (a.binding != b.binding \|\| a.type != b.type \|\| a.array_element != b.array_element \|\| a.raw != b.raw \|\| a.resource != b.resource \|\| a.discriminant !: uint64_t pool_gen) { if (key.shader_id != shader_id \|\| key.pool_generation != pool_gen \|\| key.bindings.size() != nb \|\| key.writes.size() != nw) { return false; } for (size_t i = 0; i < nb; ++i) { const descriptor_binding& a = key.bindings[i]; const descriptor_binding& b = bindings[bi[i]]; if (a.binding != b.binding \|\| a.type != b.type \|\| a.count != b.count) { return false; } } for (size_t i = 0; i < nw; ++i) { const descriptor_write_key& a = key.writes[i]; const descriptor_write_key b = make_write_key(writes[wi[i]]); if (a.binding != b.binding \|\| a.type != b.type \|\| a.array_element != b.array_element \|\| a.raw != b.raw \|\| a.resource != b.resource \|\| a.discriminant ! = b.discriminant | `bool` | 桶内完整键二次比对：shader 键 + 布局绑定 + 写入（含 discriminant）+ 池纪元 逐字段全等（池纪元：物理驱逐后不一致即拒——P1-1 跨调度器悬垂防线， FORCE 收敛同桶时该比对是唯一正确性兜底） |
| `size_t descriptor_cache_entry_count() const { size_t n = 0; for (const auto& kv : descriptor_set_cache_) n += kv.second.size(); return n; }` | ) const { size_t n = 0; for (const auto& kv : descriptor_set_cache_) n +: ) const { size_t n = 0; for (const auto& kv : descriptor_set_cache_) n + = kv.second.size( | `size_t` | 缓存总条目数（桶求和 |
| `for (const auto& kv : descriptor_set_cache_) n += kv.second.size()` | const auto& kv : descriptor_set_cache_) n +: const auto& kv : descriptor_set_cache_) n + = kv.second.size( | `构造` | 未提供说明 |
| `static uintptr_t write_resource_ptr(const descriptor_write& w) { if (std::holds_alternative<std::unique_ptr<buffer>*>(w.resource)) { auto* p = std::get<std::unique_ptr<buffer>*>(w.resource); return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0; } if (std::holds_alternative<std::shared_ptr<buffer>*>(w.resource)) { auto* p = std::get<std::shared_ptr<buffer>*>(w.resource); return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0; } if (std::holds_alternative<std::unique_ptr<texture>*>(w.resource)) { auto* p = std::get<std::unique_ptr<texture>*>(w.resource); return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0; } if (std::holds_alternative<std::unique_ptr<sampler>*>(w.resource)) { auto* p = std::get<std::unique_ptr<sampler>*>(w.resource); return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0; } return 0; }` | p: const descriptor_write& w) { if (std::holds_alternative<std::unique_ptr<buffer>*>(w.resource)) { auto* p = std::get<std::unique_ptr<buffer>*>(w.resource); return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0; } if (std::holds_alternative<std::shared_ptr<buffer>*>(w.resource)) { auto* p = std::get<std::shared_ptr<buffer>*>(w.resource); return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0; } if (std::holds_alternative<std::unique_ptr<texture>*>(w.resource)) { auto* p = std::get<std::unique_ptr<texture>*>(w.resource); return p && *p ? reinterpret_cast<uintptr_t>(p->get()) : 0; } if (std::holds_alternative<std::unique_ptr<sampler>*>(w.resource)) { auto* = std::get<std::unique_ptr<sampler>*>(w.resource); return p && *p ? reinterpret_cast<uintptr_t>(p->get() | `uintptr_t` | 提取 descriptor_write 中资源的实际对象指针（用于指纹 |
| `public: unsigned long long dispatch_count() const { return dispatch_count_.load(); }` | ) const { return dispatch_count_.load(: ) const { return dispatch_count_.load( | `public: unsigned long long` | 累计的真实 GPU dispatch 次数（并发安全） |
| `return dispatch_count_.load()` | 无 | `return dispatch_count_.` | 累计的真实 GPU dispatch 次数（并发安全） |
| `unsigned long long dispatch_success() const { return dispatch_success_.load(); }` | ) const { return dispatch_success_.load(: ) const { return dispatch_success_.load( | `unsigned long long` | 未提供说明 |
| `void reset_dispatch_count() { dispatch_count_.store(0); dispatch_success_.store(0); }` | ) { dispatch_count_.store(0); dispatch_success_.store(0: ) { dispatch_count_.store(0); dispatch_success_.store(0 | `void` | 未提供说明 |
| `dispatch_count_.store(0)` | 0: 0 | `dispatch_count_.` | 未提供说明 |
| `size_t descriptor_cache_clear_count() const { return desc_cache_clear_count_; }` | 无 | `size_t` | 【T-P2/P2-1 观测】批尾描述符缓存 clear / keep 次数 |
| `size_t descriptor_cache_keep_count() const { return desc_cache_keep_count_; }` | 无 | `size_t` | 未提供说明 |
| `unsigned long long uav_barrier_count() const { return uav_barrier_count_.load(std::memory_order_relaxed); }` | memory_order_relaxed: ) const { return uav_barrier_count_.load(std:: | `unsigned long long` | 【DX3 观测】批内累计发射的 uav_barrier 次数（与 enable_batch_uav_barrier_narrowing 开/关 A/B 对照 |
| `return uav_barrier_count_.load(std::memory_order_relaxed)` | memory_order_relaxed: std:: | `return uav_barrier_count_.` | 未提供说明 |
| `void reset_uav_barrier_count() { uav_barrier_count_.store(0, std::memory_order_relaxed); }` | ) { uav_barrier_count_.store(0: ) { uav_barrier_count_.store(0, memory_order_relaxed: std:: | `void` | 未提供说明 |
| `uav_barrier_count_.store(0, std::memory_order_relaxed)` | 0: 0, memory_order_relaxed: std:: | `uav_barrier_count_.` | 未提供说明 |

### `descriptor_set_layout_impl`

继承关系：`public descriptor_set_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `const descriptor_set_layout_create_info& get_create_info() const override` | 无 | `const descriptor_set_layout_create_info&` | 未提供说明 |
| `public: descriptor_set_layout_impl(const descriptor_set_layout_create_info& info) : m_info(info) {}` | info: const descriptor_set_layout_create_info& info) : m_info( | `public:` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `mylib::debug::env_on(name)` | name: const char* | `bool` | 统一 env 解析（旧 rhi_env_on 已收敛，见 debug/env.md） |
| `void main()` | 无 | `void` | 计算着色器调度器及模板代码 |
| `void main()` | 无 | `void` | 计算着色器调度器及模板代码 |
| `void main()` | 无 | `void` | 计算着色器调度器及模板代码 |
| `void main()` | 无 | `void` | 计算着色器调度器及模板代码 |
| `void main()` | 无 | `void` | 计算着色器调度器及模板代码 |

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

## 7. T5 增补（2026-11-06）：按帧多槽与并发批提交

> 方案 §6 T5；实现全部在 `include/rhi/compute_shader.h`（头内联）。
> AI 侧接入：`include/AI/neural_network/inference/parallel_inference_engine.cpp`
> （V2 帧作用域）与 `include/AI/neural_network/compute/compute_context.h`。

### 7.1 架构：frame_slot（每帧一槽）+ binding_state（每线程一份）

| 层 | 载体 | 保护 | 说明 |
|---|---|---|---|
| 批状态（recorder / 批队列 / 命令缓冲 / dirty / **延迟待等项**） | `frame_slot` × `k_frame_slots=8`（惰性 `ensure_slots`，0 号 = V1/训练旧单槽语义） | `frame_slot::m` | 槽下标 = 线程局部 `current_slot()`（默认 0）；V2 帧入口 `acquire_frame_slot()`，出口 `release_frame_slot()` |
| 绑定态（shader/config/push constants/描述符 set 与 pending 写入/bound 列表与 owners/借用指针） | `binding_state`（`bs()`，按 (线程, 调度器) 分份的 thread_local 表） | 由「set_shader→create_and_bind→bind_*→dispatch 恒在同一调用栈」保证隔离 | 共享缓存（shader_cache_/descriptor_set_cache_/描述符池分配/布局登记）由 `cache_mutex_` 串行 |
| 共享缓存 / 池联动 | `shader_cache_`、`descriptor_set_cache_`、`on_pool_*` | `cache_mutex_` | 锁序（全局唯一）：`frame_slot::m → cache_mutex_`，不得反向 |

- **执行闭包按帧绑定**：批命令 lambda 捕获 `frame_slot*`，执行时读 `s->cmd_buffer`
  （不再读 this 单槽）；录制在 `s.m` 内、消费（execute→submit→wait）也在 `s.m` 内 ⇒
  槽内 cmd_buffer 稳定，帧间互不干扰。
- **两套批尾账本按帧隔离**：同步路径账本（`retire_batch` + 描述符缓存 clear/keep）与
  延迟路径账本（`wait_deferred_locked`）各自在所属槽内执行；`desc_cache_*_count_`
  改原子。`begin_batch` 的 T2-A 安全规则（存在未 wait 的延迟提交则拒绝）**按槽**判定。
- **录制间隙跨线程结束批**：`record_batch_dispatch` 复核 `s.batch_active`，返回 false
  时调用方回落**非批路径**（多一次 submit，安全优先）。
- **退出安全（进程级 registry）**：所有线程的绑定态表登记进 `tls_registry()`；
  `shutdown()` 时**跨线程清除**本实例条目——否则池 worker 的 thread_local 绑定态会活到
  线程退出期，在描述符池/设备已销毁后释放 descriptor_set/shader ⇒ UB（实测：DX12 +
  runtime 线程池同进程时**退出挂起**；GL/无池对照均正常；修复后
  `test_v2_dx12_parallel` 3/3 通过且 `EXIT=0`）。绑定态的缓冲强引用（bound owners）
  在「已提交+已等待」后立即清空，不再把缓冲/池生存期拖到 thread_local 析构点。
  崩溃修复轮（2026-11-07）细分 `shutdown(clear_local_tls)`：析构路径
  `~compute_shader_dispatcher → shutdown(false)` **完全不取本线程 TLS 绑定表**
  （MSVC 退出期主线程 `thread_local` 析构早于静态析构，取表即 0xC0000005），跨线程
  registry 清除两路径都照做；显式运行期 `shutdown(true)`（缺省参数）与原语义逐字
  等价——仓内无显式调用点，实际全走析构路径（compute_shader.h:112-117、:153-167）。

### 7.2 V2 每帧一次批提交（AI 侧接线）

- 帧入口（`run_frame_` 的 `frame_gpu_scope`，RAII）：`acquire_frame_slot` → TLS 绑定 →
  `buffer_pool::epoch_begin()` → `begin_batch()`；析构逆序：`end_batch_submit`（早退兜底）
  → `epoch_end` → `release_frame_slot` → 还原 TLS。
- 帧内 inter-op 池任务经 `dispatcher_slot_scope` 继承本帧槽；`DetectHead` 多输入在
  **录制→end 批→再读回**的顺序下走 `get_as_cpu_multi` 合并下载（一次三段 fence）。
- **帧数可配**：`build_dag`/`set_device(RHI)` 调 `compute_context::request_frame_count(max_concurrent_frames)`（≥ max_inflight）。
- **GL 后端保留帧级串行**（线程亲和、并发正确性未验，T6 挂起）；DX12 解除，
  `serial_frames` 仅 GL 累计。

### 7.3 缓冲池在途帧 epoch（`rhi/buffer_pool.h`，叠加用户 atomic 底子）

- `epoch_begin()/epoch_end(token)` 登记/撤销活动帧的 `start_seq`；退役水位
  `retire_watermark() = min(current_submit_seq, min(活动帧 start_seq))`——
  放行条件 `stamp < 水位`：活动帧可能仍持有句柄的缓冲不放行（无 use-after-recycle），
  且能推进到该水位意味着所有 `start ≤ stamp` 的帧已结束（帧出口有
  submit_and_wait/wait 全量同步 ⇒ GPU 完成）。**无活动帧（V1/训练）时水位 = 当前序号，
  与旧口径逐字一致（C1）**。`compute_context_vram` 三个退役入口（retire_all /
  retire_batch / acquire 前退役）统一经水位封顶。
- 与 `generation()`（物理驱逐纪元、描述符缓存防线）互不替代。

### 7.4 质量门取证（2026-11-06 实测，test_v2_dx12_parallel）

- **提交次数 ≈ 帧数**：3 线程 × 8 帧并发 batch_tail=24（≤ 2×帧数=48；逐算子口径
  ≥ 240），total_fence_waits=72，`serial_frames=0`、`peak_frames=3`、`peak_nodes≥8`、
  inter-op 任务 >100；V1 对照单帧 batch_tail=18（逐算子语义保持）。
- **数值**：V2 vs V1、V2 vs CPU 基准 = 0（≤1e-5）；并发后复测 = 0。
- **epoch**：活动期 acquire 不复用刚释放地址；`epoch_end` 后同址复用放行。
- V1/训练锚点不动：`inference_engine.cpp:373/:387-392/:552/:600` 零改动；
  `test_parallel_inference` 9/9、`test_rhi_deferred_submit_{gl,dx12}` 全绿。

## 8. T2 增补（2026-12-19）：描述符缓存跨批保留（仅 DX12）

- 旧口径：批尾只要 `retired_this_batch > 0` 就整体清空 `descriptor_set_cache_`（无池联动的单算子路径也清）。
- 新口径（DX12，池联动时）：批尾退役不再清空缓存；仅当无池联动时清。安全依据：缓存完整键与指纹都混入池纪元 `pool_generation`；只有池发生物理驱逐（delete 资源）才推进纪元，届时旧键自然 miss，pending→free 的复用不改变资源地址。
- GL 保持旧口径：`gl_descriptor_set` 以 `captured_buffer` 持有 buffer 的 shared_ptr（批内重放保活），跨批保留缓存会延长缓冲寿命、使池不能在批尾按预期退役复用（`test_gl_command_batch::batch_release_reacquire` 钉住该语义）。因此保留条件限定 `device_->get_backend_type() == backend_type::directx12`。
- 缓存条目上限 `k_descriptor_cache_max` 从 32 提到 256（DX12 节点内同批不同绑定的多 set 组合更易命中；超限仍整体清空，有界）。
- 训练会话另见 `v3/train.md §13.20`（DX12 缓冲池每桶驻留预算提高后，缓存跨批保留的收益才稳定显现）。

## 9. T15 增补（2026-12-23）：描述符缓存容量、旧纪元清理与 O(1) 计数

- **缓存容量**：`descriptor_cache_capacity()` 取代常量 `k_descriptor_cache_max=256`。DX12 缺省 4096，GL 恒 256（GL 描述符集持有 buffer 的 shared_ptr，扩大会延长 GL 缓冲寿命）。开关 `DSWY_RHI_DESC_CACHE_LARGE`：缺省开；精确 "0" 回退 256（每次容量检查读 env），仅 DX12 生效。
- **O(1) 条目计数**：新增 `descriptor_cache_entries_`（插入 +1、清空归零），替换旧 `descriptor_cache_entry_count()` 的每次 miss 遍历全表求和；大容量下后者每 epoch 约 900 miss × 数千条（打点实测约 18 ms/epoch，计入 ensure_ns 未计入分项）。
- **旧纪元条目清理**：`ensure_descriptor_set` 发现 `pool_generation` 与上次清理时的纪元不同（`last_purged_generation_`）时，移除所有 `key.pool_generation != pool_gen` 的条目并同步计数/打点。依据：完整键比对要求纪元相等，旧纪元条目不可能再命中；不清会累积到容量上限后一次性清空（实测一次约 53 ms 尖峰）。GL 池纪元恒 0，初值 0，不触发清理。
- **打点**：`DSWY_RHI_T15_PROF=1`（精确 "1"）时 `ensure_descriptor_set` 分项计时（probe_ns 排序/指纹/查桶、miss 的 alloc/write/insert）、`record_batch_dispatch` 计时（rec_ns）、dispatch 计数；每批尾 `end_batch_submit_internal` 向 stderr 输出 `[t15-prof][cs_batch]`（增量）；进程退出输出 `[t15-prof][cs_total]`（**累计总量**，由首次 `enabled()` 经 `std::atexit` 登记，计数/打印互斥对象堆分配不析构，不依赖静态析构次序）；关闭态仅一次 static bool 判断。
- **deferred 在途安全（T18 修复）**：`end_batch_submit_deferred` 成功后 pending 期间不再重置 `s.ctx`，其 entries 的 `entry.set` shared_ptr 钉住批内描述符集及共享 slab 槽位；描述符缓存按旧纪元清理/容量清空只丢缓存引用，不释放或复用在途 set 的槽位。`wait_deferred_locked` 在 GPU 确认完成后才释放 `s.ctx`（槽位随之可回收）；等待失败保留待等项与 ctx 以便重试，析构/关停兜底仍先等 GPU。非批单算子 dispatch 在 pending 期间仍允许（其 submit_and_wait 为全队列同步，P2-3）。测试：`test_rhi_dx12` 的 `deferred_batch_descriptor_sets_pinned_until_wait`（旧纪元清理 + 新 set 分配，pending 不复用、wait 后回收）与 `deferred_batch_survives_capacity_clear`（256 容量清空，pending 不复用、wait 后回收、GPU 输出校验）。
- **实测（zhizhiworkroom batch8 5 epoch）**：hits 248 / misses 4612；池纪元 gen 每 epoch 值 +2（5 epoch 观测 2/4/6/8/10；每 epoch 一次旧纪元清理事件），因此跨代命中极少，miss 主要来自旧键纪元失效；清理后 cache_cur 自 1 增至峰值 925、末值 348；ensure 合计从 1919.7 ms 降到 67.6 ms（5 epoch，约 13.5 ms/epoch、1.7 ms/图），cmd 录制合计 15.9 ms（约 0.4 ms/图），ensure+cmd 约 2.1 ms/图。同窗配对 A/B 与回归见 `rhi/directx12/dx12_descriptor_set.md` §7 与 `ai/neural_network/v3/train.md` §13.25。
- **遗留**：池纪元每 epoch 2 次推进使缓存无法跨 epoch 命中；精确到资源实例的 liveness 键需要在 rhi::buffer 暴露实例身份（超出 T15 范围，登记为后续方向）。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


# compute_context

> 模块文件：声明 `include/AI/neural_network/compute/compute_context.h`（单例与大部分接口内联）＋ 实现 `src/AI/neural_network/compute/compute_context_vram.cpp`（显存监控、缓冲池、`create_gpu_buffer`）
> 职责：GPU 计算上下文单例。选择并初始化 RHI 后端，持有设备与着色器调度器，封装缓冲分配、上传/读回、显存预算与 CPU/GPU 对拍开关。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[compute_device.md](./compute_device.md)、[gpu_path_telemetry.md](./gpu_path_telemetry.md)、[../gpu/gpu_tensor.md](../gpu/gpu_tensor.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

GPU 算子不直接碰 RHI 细节，全部经本单例分发。初始化失败或后端不可用时 `available()` 为假，算子自动走 CPU，符合“静默回退”策略；回退事件由 [gpu_path_telemetry.md](./gpu_path_telemetry.md) 记录。

| 与相邻模块的关系 | 说明 |
|---|---|
| [compute_device.md](./compute_device.md) | `RHI` 设备对应本上下文 |
| [../gpu/gpu_tensor.md](../gpu/gpu_tensor.md) | 分配/上传/读回的操作对象 |
| [../gpu/gpu_operator.md](../gpu/gpu_operator.md) | 经 `dispatcher()` 分发计算着色器 |
| [gpu_path_telemetry.md](./gpu_path_telemetry.md) | 传输字节、批内 IO、Prologue 上传的计数来源 |
| [../core/fp16.md](../core/fp16.md) | fp16 存储的打包/解包单源 |

设计要点：

1. 后端选择：Windows 优先 DX12 → OpenGL，其他平台 OpenGL，兜底取第一个已注册后端。
2. fp16/fp32 混合精度以 `gt.dtype()` 为转换判定的唯一权威，host 侧永远是 fp32。
3. 批内下载前强制 `flush_batch_if_active()`，杜绝批内读回陈旧数据；上传不需 flush。
4. 缓冲分配优先走后端缓冲池，池 acquire 失败回退直接创建一次。
5. T10 起提供直写下载 `download_from_gpu_into`（GPU 结果直接进调用方缓冲，不经 `host_data_` 中间镜像）；语义与 `download_from_gpu` 对齐，直写不填充主机镜像。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/compute/compute_context.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `rhi/compute_shader.h` `rhi/context.h` `rhi/backend_registry.h` | 库内 RHI | 设备、调度器、后端注册表 |
| [../gpu/gpu_tensor.md](../gpu/gpu_tensor.md) | 本分支模块 | 显存张量载体 |
| [../core/fp16.md](../core/fp16.md) | 本分支模块 | `pack_half2x16` / `unpack_half2x16` |
| [gpu_path_telemetry.md](./gpu_path_telemetry.md) | 本分支模块 | 遥测计数 |
| `rhi/buffer_pool.h`、`rhi/opengl/gl_buffer_pool.h`、DX12 池 | 库内 RHI（仅 `compute_context_vram.cpp`） | 缓冲池与显存监控 |

实现文件只在该 TU 引入重量级 RHI 头，其余翻译单元只看到前向声明 `rhi::buffer_pool`。

## 3. 类型定义

### 3.1 `struct compute_context::vram_info`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `total_bytes` | `size_t` | `0` | 显存总量 |
| `used_bytes` | `size_t` | `0` | 已用显存 |
| `usage_pct` | `int` | `-1` | 0 到 100；不可用时 -1 |

### 3.2 `class precision_scope`

RAII 精度作用域，构造时可置位单例 `fp16_storage_`，析构复位 `false`。拷贝构造与拷贝赋值已删除。

### 3.3 `class compute_context::upload_batch_scope`

RAII 批量上传窗口。外层已开窗时内层为 no-op（嵌套安全），`active()` 报告本层是否真正开窗。拷贝已删除。

## 4. API 参考

命名空间 `AI::neural_network::compute`。

### 4.1 生命周期与状态

```cpp
static compute_context& instance();
bool initialize(rhi::backend_type preferred = rhi::backend_type::none);
void shutdown();
bool available() const;
rhi::backend_type backend() const;
std::shared_ptr<rhi::device> device() const;
rhi::compute_shader_dispatcher* dispatcher() const;
const std::string& last_error() const;
```

`initialize` 处理流程（与实现一致）：

1. 已初始化直接返回 `true`。
2. 走 `rhi::context_factory::select_with_report(preferred, excluded)` 统一选择，`excluded = { rhi::backend_type::vulkan }`（vk 有 9 处 `not_implemented`，只保留图形能力；GL 记「能力不足、暂不接」）。指定后端失败由 RHI 自动回退，`preferred == none` 时按平台优先级；**没有**本地 `select_best_backend()`（已删除，见 `compute_context.h:604` 注释），也**没有** `context_factory::create(bt)` / `context_->initialize()` 这两步。
3. 选择期异常在本边界捕获降级、不穿出：`std::exception` 记 `"设备选择异常: <what>"`，其它记 `"设备选择异常: 未知异常"`，返回 `false`。`selection.ctx` 为空（全部候选失败）时：`preferred != none` 记 `"指定后端不可用（含回退）"`，否则记 `"自动后端均不可用（含回退）"`，并**逐候选追加 reason**（`; <name>=<reason>`，空 reason 记 `ok`）后按 `backend=none vk=placeholder(excluded) gl=deferred(capability)` 打警告日志，返回 `false`。
4. 取设备失败记 `"创建设备失败"`；调度器 `initialize` 失败记 `"计算着色器调度器初始化失败"`。
5. `setup_buffer_pool()` 建缓冲池并接 `dispatcher_->set_pool_linkage`（源码内 `#if 1` 反例开关可停用池联动）。
6. 尽力 `device_->get_device_info()` 填 `limits_`，异常忽略。
7. `initialized_ = true`。
8. `++generation_`：只有设备真正可用才推进（放最后，初始化失败路径不虚增世代），随后返回 `true`。

`shutdown` 顺序：`dispatcher_.reset()`（断池联动回调）→ `release_buffer_pool()`（缓冲在 GL/DX 上下文销毁前回收）→ `device_.reset()` → `release_vram_monitor()` → `context_->shutdown()` → `context_.reset()` → `initialized_ = false` → **`++generation_`**（关闭边界同样推一次，旧世代缓存键不再可能命中）。

| 状态查询 | 语义 |
|---|---|
| `available()` | `initialized_ && device_ && dispatcher_` |
| `backend()` | 当前后端类型 |
| `last_error()` | 最近一次错误文本 |
| `generation()` | 上下文世代，`uint64` 单调计数（见下） |

**上下文世代 `generation()`**：`std::uint64_t` 单调计数，初始 0。`shutdown()` 末尾与**成功**的 `initialize()` 出口各 +1 ⇒ **一次完整 `shutdown`→`initialize` 跨两个世代（增量 = 2）**；初始化失败路径不推进（失败路径的缓存无设备驻留可言）。用途：算子级跨世代 GPU 驻留缓存以它入键或据此失效，杜绝「同后端 `shutdown`→`initialize` 后命中上一世代已销毁设备的驻留 buffer」。当前唯一消费方 = `ConvBnSiLUOperator` 的 `fold_cache_`（见 [../operators/conv_bn_silu_operator.md](../operators/conv_bn_silu_operator.md)）。纯追加字段：不改任何既有成员语义与调用点，未 `shutdown` 未重建 = 第 0 世代，与改前逐位一致。依据：`include/AI/neural_network/compute/compute_context.h:149-154`、`:158-169`、`:216-223`。

### 4.2 精度状态

```cpp
bool fp16_storage() const;
gpu::GpuDType active_dtype() const;
```

| API | 语义 |
|---|---|
| `fp16_storage()` | fp16 存储激活标志，缺省 `false` |
| `active_dtype()` | OFF 恒 `fp32`；ON 返回 `fp16`。只用于链路入口分配，算子内部中间缓冲随输入 dtype |

`precision_scope(bool activate)`：`activate=false` 不改状态；析构一律复位 `false`。`DAGTrainer::run` 用它包裹训练期；推理不构造 scope，恒 fp32。

### 4.3 设备限制与显存预算

```cpp
const rhi::device_info& device_limits() const;
size_t max_tile_elements() const;
void set_memory_limit(size_t bytes);
size_t memory_limit() const;
bool exceeds_budget(size_t estimated_bytes) const;
```

| API | 语义 |
|---|---|
| `max_tile_elements()` | 单缓冲上限换算 float 元素数；后端未上报或过小用 16M 兜底，取 `min(16M, max_storage_buffer_size/4)` |
| `set_memory_limit(bytes)` | `<=0` 表示不限制，初值 0 |
| `exceeds_budget` | `memory_limit_ == 0` 恒 `false`，否则 `estimated_bytes > memory_limit_` |

### 4.4 显存监控

```cpp
bool query_vram(vram_info& out);
```

| 后端 | 实现 |
|---|---|
| OpenGL | `gl_vram_monitor`（NVX 扩展，失败返回 false） |
| DX12（仅 Windows） | `dx12_vram_monitor`（DXGI 1.4 `QueryVideoMemoryInfo`） |
| 其他/未初始化 | 返回 `false` |

监控器惰性创建，`shutdown` 前由 `release_vram_monitor` 释放。`usage_pct` 在 `total_bytes > 0` 时算出，否则 -1。

### 4.5 缓冲与张量分配

```cpp
std::shared_ptr<rhi::buffer> create_gpu_buffer(size_t size_bytes);
bool allocate_gpu_tensor(gpu::GpuTensor& gt, size_t element_count,
                         LayoutKind layout = LayoutKind::image,
                         gpu::GpuDType dtype = gpu::GpuDType::fp32);
```

#### `create_gpu_buffer`（`compute_context_vram.cpp`）

1. `device_` 为空返回空指针。
2. 有缓冲池：先 `retire_until(current_submit_seq() - 1)` 放行旧批次，再 `acquire`；成功返回池缓冲（shared_ptr 删除器归还池）。
3. 池 acquire 失败：打 `_war` 告警后直接 `device_->create_staging_buffer(size_bytes, storage, bidirectional)` 尝试一次。

#### `allocate_gpu_tensor`

1. `!available()` 或 `element_count == 0` 返回 `false`。
2. 字节随 dtype：fp32 为 `element_count*4`；fp16 为 `((element_count+1)/2)*4`（按 word 取整，奇数长度末字半空仍占整字）。
3. 超预算返回 `false`；`create_gpu_buffer` 失败记 `last_error_ = "GPU 缓冲分配失败（显存不足）"`，能查到显存时打 `_war` 水位日志。
4. 成功：`gt.set_buffer(...)`。分配 ≥64MB 时打 `_log` 大缓冲记录。

### 4.6 上传

```cpp
bool upload_to_gpu(gpu::GpuTensor& gt, gpu::GpuDType dtype = gpu::GpuDType::fp32);
```

处理流程（与实现一致）：

1. 无设备、无缓冲或无 host 镜像返回 `false`。
2. `gt.dtype() == fp16` 时用 `core::pack_half2x16` 打包进局部 `packed_fp16` 临时缓冲（上传函数返回前已完成 memcpy，局部缓冲安全）。`dtype` 形参保留兼容但不参与运算。
3. 处于批录制（`is_batching`）时记 `note_batch_io("upload", gt.size_bytes())`。
4. `upload_buffer_to_gpu` 失败记 `last_error_ = "上传数据到 GPU 失败"`。
5. 成功记 `note_bytes_up`；处于 Prologue 窗口再记 `note_prologue_upload`。

### 4.7 批量上传窗口（DX1）

```cpp
bool begin_upload_batch();
bool end_upload_batch();
bool is_upload_batch_active() const;
class upload_batch_scope;
```

DX12 上窗口内 `upload_to_gpu` 只入队，`end_upload_batch` 一次三段提交（各阶段一次 fence wait），返回后上传对后续计算可见；GL 等后端为 no-op。`upload_batch_scope` 保证 begin/end 配对，嵌套时内层 no-op。

### 4.8 下载

```cpp
bool download_from_gpu(gpu::GpuTensor& gt, gpu::GpuDType dtype = gpu::GpuDType::fp32);
bool download_from_gpu_into(gpu::GpuTensor& gt, float* dst, size_t dst_elements);
bool download_from_gpu_multi(std::vector<gpu::GpuTensor>& gts);
bool download_from_gpu_multi_ptrs(const std::vector<gpu::GpuTensor*>& gts);
```

本节全部下载能力都只做通用编排（dtype 判定、fp16 打包/解包、容量校验、批内门禁、字节记账、错误处理），底层经 `rhi::device` 抽象接口（`include/rhi/device.h`）：单条下载（`download_from_gpu`、`download_from_gpu_into`）走 `download_buffer_from_gpu`，批量接口（`download_from_gpu_multi`、`download_from_gpu_multi_ptrs`）多于一张时走 `download_buffers_from_gpu`（该接口基类默认实现逐条回落到 `download_buffer_from_gpu`，单张时直接走单条接口）。下载路径/本节新 API 内不出现任何后端专用类型或分支：OpenGL（map/memcpy/unmap）、DX12（READBACK 暂存 + 三段提交）、Vulkan（`vk_device.h` 实现，按 word 读回；AI compute 的候选链在 `initialize` 中显式排除 vulkan，故经 compute_context 不会选中）与 debug 包装层（`debug_device.h` 透传）都经同一组 `rhi::device` 虚接口。

#### `download_from_gpu`

1. 无设备或无缓冲返回 `false`。
2. 批录制中先 `flush_batch_if_active()`，并记 `note_batch_flush` 与 `note_batch_io("download", ...)`。
3. 无 host 镜像时先 `host_data().resize(n, 0.0f)`。
4. fp16：下载 packed 到局部缓冲后 `unpack_half2x16` 展开成 fp32 进 host；fp32 直接下载。失败记 `last_error_ = "从 GPU 下载数据失败"`。
5. 成功记 `note_bytes_down(gt.size_bytes())`。

#### `download_from_gpu_into`（T10 直写下载）

```cpp
bool download_from_gpu_into(gpu::GpuTensor& gt, float* dst, size_t dst_elements);
```

通用读回入口：把 GPU 结果直接写进调用方缓冲，跳过 `GpuTensor::host_data_` 中间镜像，供需要把结果装进 `Tensor` 等自有容器的调用方消除二次拷贝。语义与 `download_from_gpu` 逐条对齐：

1. `!device_ || !gt.buffer_ptr()` 返回 `false`。
2. 容量校验先于批门禁：`dst == nullptr || dst_elements < gt.element_count()` 返回 `false`，只设 `last_error_ = "目标缓冲为空或容量不足（需 N 个 float）"`，不 flush、不记账。
3. 批录制中先 `flush_batch_if_active()`，并记 `note_batch_flush` 与 `note_batch_io("download", gt.size_bytes())`（与 `download_from_gpu` 同门禁）。
4. 转换判定以 `gt.dtype()` 为唯一权威：fp32 直接 `download_buffer_from_gpu` 写 `dst`；fp16 先读 packed 到局部缓冲再 `unpack_half2x16` 展开成 fp32 写 `dst`。失败记 `last_error_ = "从 GPU 下载数据失败"`。
5. 成功记 `note_bytes_down(gt.size_bytes())`（fp16 自动减半）。
6. 不读写 `gt.host_data_`：直写后主机镜像**不会**自动填充（保持原有内容或为空），需要镜像的调用方仍走 `download_from_gpu`。

调用方典型用法（先按 shape 构造 `Tensor`，再直写其 `data()`）：

```cpp
Tensor t(shape);
if (!ctx.download_from_gpu_into(g, t.data(), t.size())) { /* 用 ctx.last_error() 报错 */ }
```

| 后端 | 经 `rhi::device::download_buffer_from_gpu` 的直写路径 | 证据 |
|---|---|---|
| OpenGL | 支持（`gl_device.h` map/memcpy/unmap） | `test_v3_train_batch` 的 `t10_materialize.direct_download_gl`（fp32/fp16 逐位一致、字节与批门禁） |
| DX12 | 支持（`dx12_device.h` 三段提交） | `test_v3_train_batch` 的 `t10_materialize.direct_download_dx12`；`test_v3_train_gpu` 的 `t10_materialize_direct_parity`（训练 materialize 直写/旧路径逐位一致） |
| Vulkan | 实现存在（`vk_device.h`），但 `compute_context::initialize` 候选链排除 vk，AI compute 不选中 | 代码审计，无运行时用例 |
| debug 包装层 | 支持（`debug_device.h` 透传 `download_buffer_from_gpu`） | 代码审计，无独立用例 |

#### `download_from_gpu_multi`（引用版）

语义等于逐张 `download_from_gpu`（host 分配与字节记账齐全），底层一次 `download_buffers_from_gpu` 三段提交（DX12 fence 3N→3）。单张时退化为单张下载。任一张失败返回 `false`，已成功的保持已下载状态。成功后记 `note_multi_download(total_bytes)`。fp16 用 `packed_store` 先 `reserve` 防指针失效，成功后统一展开。

#### `download_from_gpu_multi_ptrs`（指针版）

与引用版同语义，供 Epilogue 收集全网 pending 参数梯度一次读回。差异：不计 `note_multi_download`（该计数保留给 Detect 等业务路径，门禁要求保持 0）。

### 4.9 对拍开关

```cpp
bool& cpu_gpu_debug();
bool cpu_gpu_debug() const;
```

可写引用 + 常量查询，供算子数值验证使用。

### 4.10 世代推进钩子

```cpp
std::uint64_t advance_generation_for_test();
```

手动推进一次（等价「一次上下文生命周期边界穿越」），返回推进后的世代号。仅供测试设施在无法物理重建设备时模拟世代失效。**注意**：`tests/ai/neural_network/test_gpu_dx12_cbs_silu.cpp:388-404` 的世代失效用例**并不调用**本钩子，它走真实 `ctx.shutdown()` → `ctx.initialize(preferred)` 路径，断言 `gen2 == gen0 + 2`；本钩子目前**无现成用例**（全仓仅定义处一处、调用者 0）。**生产代码零调用**——世代推进只由 `shutdown()` / 成功的 `initialize()` 承担。消费方指针：`ConvBnSiLUOperator::fold_cache_` 的键，以及 `invalidate_fold_cache()` 的注释同记（见 [../operators/conv_bn_silu_operator.md](../operators/conv_bn_silu_operator.md)）。依据：`include/AI/neural_network/compute/compute_context.h:225-231`。

## 5. 行为详解

### 5.1 错误消息对照

| 失败点 | `last_error_` |
|---|---|
| 选择期异常 | `设备选择异常: <what>` / `设备选择异常: 未知异常` |
| 全部候选失败（指定后端） | `指定后端不可用（含回退）` + 逐候选 `; <name>=<reason>`（空 reason 记 `ok`） |
| 全部候选失败（自动选择） | `自动后端均不可用（含回退）` + 逐候选 `; <name>=<reason>`（空 reason 记 `ok`） |
| 设备创建失败 | `创建设备失败` |
| 调度器初始化失败 | `计算着色器调度器初始化失败` |
| 缓冲分配失败 | `GPU 缓冲分配失败（显存不足）` |
| 上传失败 | `上传数据到 GPU 失败` |
| 单张/批量下载失败 | `从 GPU 下载数据失败` / `从 GPU 批量下载数据失败` |
| 直写下载容量校验失败 | `目标缓冲为空或容量不足（需 N 个 float）` |

### 5.2 fp16 边界语义

| 环节 | 行为 |
|---|---|
| 分配 | fp16 按 `(n+1)/2` 个 word 计字节 |
| 上传 | host 恒 fp32，经 [../core/fp16.md](../core/fp16.md) 打包后上传 |
| 下载 | packed 读回后解包成 fp32，loss 与 CPU 下游永远拿 fp32；直写接口同样展开后写调用方 dst |
| 记账 | 字节口径 `gt.size_bytes()`，fp16 自动减半 |
| 判定权威 | `gt.dtype()`，函数的 `dtype` 形参不参与运算 |

### 5.3 批内 IO 口径

| 事件 | Prologue 批外 | Compute 段（is_batching） |
|---|---|---|
| 上传 | 只记 `bytes_up`（+ Prologue 计数） | 记 `batch_io("upload")` |
| 权重上传 | 同上 | 记 `batch_io("weight_upload")`（由权重路径调用） |
| 下载 | 记 `bytes_down` | 先 flush，再记 `batch_io("download")` |

> ⚠️ 批内下载会强制 flush 整个录制批，代价不小。终端读应在 `end_batch_submit` 之后进行，否则 [gpu_path_telemetry.md](./gpu_path_telemetry.md) 的 `terminal_dl_mid_batch` 会记违规。

## 6. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/compute/compute_context.h"

int main() {
    using namespace AI::neural_network;

    // ① 初始化（自动选后端：Win 优先 DX12）
    auto& ctx = compute::compute_context::instance();
    if (!ctx.initialize()) {
        std::cout << ctx.last_error() << "\n";   // GPU 不可用时算子走 CPU
        return 0;
    }

    // ② 分配 GPU 张量并上传
    gpu::GpuTensor gt;
    if (ctx.allocate_gpu_tensor(gt, 1024)) {
        gt.host_data().assign(1024, 1.5f);
        ctx.upload_to_gpu(gt);
    }

    // ③ 显存水位与预算
    compute::compute_context::vram_info vi;
    if (ctx.query_vram(vi)) {
        std::cout << vi.usage_pct << "%\n";
    }
    ctx.set_memory_limit(512ull * 1024 * 1024);
    std::cout << ctx.exceeds_budget(64ull * 1024 * 1024) << "\n";   // 0

    // ④ 读回并关闭
    ctx.download_from_gpu(gt);
    ctx.shutdown();
    return 0;
}
```

预期输出形态（显存查询成功时）：

```text
37
0
```

> 示例未在本环境编译，属源码推导；GPU 不可用机器上示例只打印 `last_error()`。

## 7. 常见问题

**`initialize` 失败后能重试吗？**
失败不置 `initialized_`，可以再次调用。成功后重复调用直接返回 `true`，不换后端。

**`dtype` 形参是不是没用了？**
对。转换判定以 `gt.dtype()` 为唯一权威，形参保留是为了兼容旧调用点，传错也不会改变行为。

**缓冲池和直接创建的区别？**
池 acquire 复用退役缓冲，shared_ptr 删除器归还池；池 acquire 失败时回退 `create_staging_buffer` 直接创建一次并告警。池未接入时全部直接创建，行为与旧版一致。

**为什么下载比上传多一步 flush？**
上传走暂存缓冲直接写盘，立即可见。下载要读的是 GPU 命令的产物，批内命令尚未提交时读到的是陈旧数据，所以先 flush 再读。

# pooling_operator

> 模块文件：include/AI/neural_network/operators/pooling_operator.h（声明）+ src/AI/neural_network/operators/pooling_operator.cpp（实现）
> 职责：池化算子对，MaxPoolOperator 按窗口取最大值并记录 argmax 索引供反向回传，AvgPoolOperator 按窗口有效元素取平均并在反向均匀分回梯度，两者均无训练参数并带 GPU 前向与反向核。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../gpu/gpu_operator.md](../gpu/gpu_operator.md)、[../gpu/shaders/pooling_shader.md](../gpu/shaders/pooling_shader.md)、[sppf_operator.md](./sppf_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

本模块提供 `max_pool2d` 与 `avg_pool2d` 两个池化算子，覆盖网络里的下采样与 SPPF 内部的固定配置池化。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 窗口池化与梯度回传 | 本模块 | CPU 前向/反向全实现 |
| GPU 池化核调度 | 本模块 | 2x2 快路径 + 通用 (k,s,p) 核，见 [../gpu/shaders/pooling_shader.md](../gpu/shaders/pooling_shader.md) |
| 算子基类契约 | [../core/operator.md](../core/operator.md) | OperatorBase 接口 |
| GPU 驻留缓存与回退 | [../gpu/gpu_operator.md](../gpu/gpu_operator.md) | GpuOperator 的 `gpu_input_cache_` / `gpu_output_cache_` 机制 |
| SPPF 内部使用 | [sppf_operator.md](./sppf_operator.md) | 以 `(kernel_size, stride=1, padding=kernel_size/2)` 构造池化 |

设计要点：

1. 两类池化都没有训练参数：`parameters()` 返回空列表，`init_params` 直接成功。
2. 输入输出布局为 NCHW，`[C,H,W]` 与 `[N,C,H,W]` 都接受；3D 输入输出同为 3D，内部统一升到 4D 计算。
3. 输出几何公式为 `H_out = (H + 2*padding - kernel_size) / stride + 1`，宽同理；窗口只统计落在图像内的有效元素，padding 区不参与。
4. MaxPool 前向记录每个输出位置的 argmax 扁平索引，反向按索引把梯度加回对应输入位置；AvgPool 反向把梯度除以窗口有效元素个数后均匀加回。
5. 全程 `mylib::result`，不抛异常；GPU 前向失败自动回退 CPU，GPU 反向失败由调用方（训练器）回退 CPU 反向。

> ⚠️ MaxPool 与 AvgPool 在「GPU 前向后回退 CPU 反向」这条链上的行为有意不对称：AvgPool 可行且结果正确，MaxPool 响亮失败（`not_initialized`）。依据见 [5. 行为详解](#5-行为详解)。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/pooling_operator.h"
```

头文件内部引入树：

```text
pooling_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / ComputeInput / ComputeOutput
└── #include <vector> <random>
```

实现文件追加引入：

```text
pooling_operator.cpp
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"     → GPU 上下文单例
├── #include "AI/neural_network/gpu/shaders/pooling_shader.h"  → 池化核源码
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"    → pick_shader 选核
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include <algorithm> <limits> <sstream>
└── #include <nlohmann/json.hpp>                              → 序列化
```

链接目标：静态库 `mylib_ai_neural_network`。算子注册见 [../registry/operator_registry.md](../registry/operator_registry.md)。

## 3. 类型定义

本模块不定义新类型，公开的两个类都继承 `OperatorBase` 与 `gpu::GpuOperator`。`type()` 返回值：

| 类 | type() | 说明 |
|---|---|---|
| MaxPoolOperator | `max_pool2d` | 最大池化 |
| AvgPoolOperator | `avg_pool2d` | 平均池化 |

结构参数（两类相同）：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| kernel_size | size_t | 2 | 正方形池化核边长 k×k |
| stride | size_t | 2 | 池化步长；构造参数传 0 表示取 `kernel_size` |
| padding | size_t | 0 | 单边零填充 |

序列化格式（两类相同，JSON）：

| 键 | 类型 | 说明 |
|---|---|---|
| kernel_size | size_t | 池化核边长 |
| stride | size_t | 步长 |
| padding | size_t | 单边填充 |

## 4. API 参考

两类的公开签名完全对称，下面按功能合并说明，行为差异单独标注。

### 4.1 构造与结构参数

```cpp
MaxPoolOperator();                                          // AvgPoolOperator 同形
MaxPoolOperator(size_t kernel_size, size_t stride = 0, size_t padding = 0);
```

| 参数 | 说明 |
|---|---|
| kernel_size | 池化核边长 |
| stride | 步长；传 0 时取 `kernel_size`（即默认不重叠池化） |
| padding | 单边零填充 |

处理流程（与实现一致）：

1. 默认构造取 `kernel_size=2, stride=2, padding=0`。
2. 带参构造保存 `kernel_size` 与 `padding`；`stride == 0` 时把 `stride_` 置为 `kernel_size`。
3. `kernel_size() const` / `stride() const` / `padding() const` 直接返回三个成员，无失败分支。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

| 参数 | 说明 |
|---|---|
| input | `[C,H,W]` 或 `[N,C,H,W]` 的 NCHW 张量 |

成功值：与输入同 rank 的输出张量，空间尺寸为 `out_h = (H + 2p - k)/s + 1`、`out_w = (W + 2p - k)/s + 1`。

失败值：

| 失败点 | 返回 | 说明 |
|---|---|---|
| `ndim` 不是 3 也不是 4 | `invalid_argument` | 消息注明输入维度必须为 3 或 4 |
| 计算出的 `out_h <= 0` 或 `out_w <= 0` | `invalid_argument` | 输入太小或参数不匹配 |

处理流程（与实现一致）：

1. 校验维度，3D 输入经 `unsqueeze(0)` 升为 4D，缓存原始维度的 `cached_input_`，并记录 `out_h_` / `out_w_`。
2. 逐输出位置扫描窗口内落在图像里的元素（padding 区跳过）。MaxPool 取最大值并记录其扁平索引到 `cached_max_indices_`（长度 `N*C*out_h*out_w`）；AvgPool 求和除以有效元素数。
3. MaxPool 窗口内无任何有效元素时输出 0.0f，索引保持 `SIZE_MAX`。AvgPool 有效元素数为 0 时输出 0.0f。
4. 3D 输入的输出 `squeeze(0)` 后返回。

> ⚠️ 最大值并列时取扫描顺序里第一个遇到的位置（严格 `>` 比较）。反向只把梯度回传到这一个位置，其余并列位置不分摊。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

| 参数 | 说明 |
|---|---|
| grad_output | 与上次 `forward` 输出同形状的上游梯度 |

成功值：与前向输入同形状的梯度张量（3D 输入对应 3D 输出）。

失败值：

| 失败点 | 返回 | 适用 |
|---|---|---|
| `cached_input_` 为空或 `cached_max_indices_` 为空或输出几何缺失 | `not_initialized` | MaxPool（消息注明 GPU 前向不产出 argmax 索引） |
| 索引表长度与 `N*C*out_h*out_w` 不一致 | `not_initialized` | MaxPool（纯守卫，正常前向不会触发） |
| `cached_input_` 为空 | `not_initialized` | AvgPool |
| `out_h_ <= 0` 或 `out_w_ <= 0` | `not_initialized` | AvgPool（输出几何缺失） |

处理流程（与实现一致）：

1. MaxPool 检查 `cached_input_`、`cached_max_indices_` 与输出几何三者齐全，再校验索引表长度与本次梯度几何一致。
2. MaxPool 按 `cached_max_indices_[out_idx]` 把每个输出梯度累加到对应输入位置；索引为 `SIZE_MAX` 的输出（前向的全 padding 窗口）跳过，梯度丢弃。
3. AvgPool 重算每个窗口的有效元素数 `count`，把 `grad / count` 加回窗口内每个有效位置；`count == 0` 的窗口跳过，梯度丢弃。
4. 3D 前向的梯度 `squeeze(0)` 后返回。

> ⚠️ 梯度形状没有独立校验，`N`、`C` 直接取自 `grad_output`。传入与前向输出几何不一致的梯度，MaxPool 会因索引表长度守卫报 `not_initialized`，AvgPool 可能越界读缓存形状，调用方必须保证前后向调用配对。

### 4.4 init_params 与 parameters

```cpp
mylib::result<void> init_params(std::mt19937& /*rng*/) override;   // 头文件内联
const std::vector<Parameter*>& parameters() override;
```

池化无训练参数。`init_params` 恒返回成功，`parameters()` 恒返回空列表，无失败分支。

### 4.5 serialize / deserialize

```cpp
mylib::result<std::string> serialize() const override;
mylib::result<void> deserialize(const std::string& data) override;
```

| 操作 | 成功值 | 失败值 |
|---|---|---|
| serialize | JSON 字符串 `{"kernel_size":..,"stride":..,"padding":..}` | 无 |
| deserialize | 成功 | `parse_error`（JSON 解析或字段类型转换抛异常） |

处理流程（与实现一致）：

1. serialize 用 `nlohmann::json` 写出三个结构参数并 `dump()`。
2. deserialize 解析 JSON，三个键都是可选的：缺失的键保留当前值，出现的键覆盖。
3. 解析异常或字段类型不符时捕获 `nlohmann::json::exception`，返回 `parse_error`。

> ⚠️ deserialize 不校验取值范围。把 `kernel_size` 或 `stride` 解析为 0 会被接受，后续 `forward` 会因输出尺寸无效报 `invalid_argument`（CPU 路径）或在 GPU 路径被 `derive_out_hw` 拒绝。

### 4.6 GPU 接口

```cpp
bool supports_gpu() const override { return true; }
bool gpu_kernel_supported() const override;                       // 两类均恒 true
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
bool sync_cpu_backward_cache_from_gpu() override;
```

protected 核接口（由 `GpuOperator::run_gpu_forward` / `run_gpu_backward` 分派）：

```cpp
mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;
```

GPU 前向分流（与实现一致）：

| 配置 | 路径 | 约束 |
|---|---|---|
| `kernel_size==2 && stride==2 && padding==0` | 2x2 快路径核 | 输入单图 H/W 必须为偶数且非 0，否则该核报 `internal_error` 交由调用方回退 |
| 其余任意 (k,s,p) | 通用池化核 | 几何非法（`out_h_`/`out_w_` 非正）时显式拒绝并回退 |

`forward_device` 处理流程（与实现一致）：

1. 记录输入单图 H/W：本轮 CPU 输入优先，GPU-only 链从 `gpu_input_cache_` 的 shape 恢复。
2. 调 `derive_out_hw` 用带符号中间量推导 `out_h_`/`out_w_`（公式与 CPU `forward` 相同），位置在 `run_gpu_forward` 之前，保证通用核与反向核拿到正确几何。
3. GPU 核成功：MaxPool 清空 `cached_input_` 与 `cached_max_indices_`，AvgPool 清空 `cached_input_`，返回 GPU 结果。
4. GPU 核失败且没有 CPU 输入：返回 `internal_error`（消息注明 GPU 回退缺少 CPU 输入）。MaxPool 额外清空 `gpu_output_cache_`，避免留下上一轮的陈旧前向输出。
5. GPU 核失败且有 CPU 输入：走 CPU `forward`，成功后返回 CPU 结果（MaxPool 的 CPU 分支同样清空 `gpu_output_cache_`）。

`backward_gpu_tensor` 守卫（与实现一致）：

| 失败点 | 返回 | 适用 |
|---|---|---|
| GPU 上下文不可用 | `unavailable` | 两类 |
| 后端门禁关闭 | `unavailable` | 两类（当前门禁恒真，字符串保留待用） |
| `grad_output` 无 GPU 缓冲或元素数为 0 | `invalid_argument` | 两类 |
| 前向 GPU 输入缓存或（MaxPool 专用）输出缓存缺失、几何非法、尺寸不自洽 | `unavailable` / `invalid_argument` | 见 `check_maxpool_backward_residency` / `check_avgpool_backward_residency` |

`sync_cpu_backward_cache_from_gpu()`（两类同码）：GPU 不可用或无 GPU 输入缓存时直接返回 true；已有 CPU 缓存时直接返回 true；否则把 `gpu_input_cache_` 下载并按其 shape 重建 `cached_input_`。返回值恒为 true，失败不报错。

## 5. 行为详解

### 5.1 边界行为

| 场景 | MaxPool | AvgPool |
|---|---|---|
| 窗口完全落在 padding 区 | 输出 0.0f，反向丢弃该梯度 | 输出 0.0f，反向丢弃该梯度 |
| 最大值并列 | 取首个扫描到的位置独占梯度 | 不适用 |
| 3D 输入 | 输出 3D，内部 4D 计算 | 同左 |
| stride 传 0 | 取 `kernel_size` | 同左 |
| 全 padding 窗口反向 | `SIZE_MAX` 索引跳过 | `count==0` 跳过 |

### 5.2 CPU 与 GPU 路径的几何推导差异

CPU `forward` 用 size_t 计算 `H + 2p - k`，输入过小时发生无符号回绕，再由 `out_h <= 0` 检查兜底（依赖实现定义的截断行为）。GPU 路径的 `derive_out_hw` 用带符号中间量，`H + 2p - k < 0` 时显式写 0 并拒绝。两条路径对合法输入给出相同结果，对非法输入的中间值不保证一致，最终都被拦为失败。

### 5.3 GPU 前向与 CPU 反向的组合矩阵

| 链路 | MaxPool | AvgPool |
|---|---|---|
| CPU 前向 → CPU 反向 | 可用 | 可用 |
| GPU 前向 → GPU 反向（backward_gpu_tensor） | 可用，dX 不出 GPU | 可用，dX 不出 GPU |
| GPU 前向 → sync → CPU 反向 | `not_initialized`（argmax 索引无法从 GPU 缓冲反推） | 可用且结果正确（只依赖输入形状与输出几何） |
| GPU 前向失败 → CPU 回退 | 需 `in.has_cpu()`，否则 `internal_error` | 同左 |

> ⚠️ MaxPool 的 GPU 前向成功会清空 `cached_max_indices_`，之后直接调 CPU `backward` 必然报 `not_initialized`。训练链路上要么走 `backward_gpu_tensor`，要么保证前向也走 CPU。

### 5.4 GPU 反向的历史门禁

`pooling_gpu_backward_trusted_on_active_backend()` 当前恒返回 true（gather 化反向核去原子后 DX12 数值已与 CPU 对拍通过），四个 GPU 反向入口的后端门禁都不再拦截。门禁失败的统一消息字符串保留在源码里，将来若重新关闭门禁会原样返回 `unavailable`。

### 5.5 错误码对照

| 错误码 | 触发点 |
|---|---|
| invalid_argument | forward 输入维度非法；forward 输出尺寸非正；backward_gpu_tensor 的 grad_output 无 GPU 缓冲；GPU 反向驻留守卫尺寸不自洽 |
| not_initialized | MaxPool backward 缺前向缓存或索引表长度不符；AvgPool backward 缺输入缓存或输出几何 |
| parse_error | deserialize 的 JSON 解析或字段转换失败 |
| unavailable | GPU 上下文不可用；GPU 反向门禁关闭；GPU 反向前向驻留缓存缺失 |
| internal_error | GPU 核形状/元素数不匹配；shader 设置、描述符创建、调度失败；GPU 回退缺少 CPU 输入；2x2 核拒绝奇数尺寸 |

### 5.6 并发与缓存

实例内的 `cached_input_`、`cached_max_indices_`、`out_h_`/`out_w_`、`gpu_in_h_`/`gpu_in_w_` 都是普通成员，没有锁。同一算子实例不能并发跑前向或反向；不同实例之间互不影响。

### 5.7 T4b/T4c：算子内多线程内核（按输出行切分）+ 宽度决策器

> 方案 §6 T4b / T4c；公共块执行器 [../core/intraop_parallel.md](../core/intraop_parallel.md)；
> 宽度决策器 [../core/intraop_scheduler.md](../core/intraop_scheduler.md)（T4c 取代静态阈值）。

**触发条件**：`core::intraop_subtasks() > 1`（V2 帧执行器按 `DAGNode::num_subtasks` 用
`core::intraop_subtask_scope` 包住节点 forward；V1/训练链缺省 0 ⇒ 本段整段不进，C1 零变化）。

**切分方式**（`src/AI/neural_network/operators/pooling_operator.cpp:626-741` 论证 + 内核）：
把输出按「行」展开——一行 =
`(n, c, oh)` 定下来后的 `out_w` 个输出元素，行数 `rows = N*C*out_h`；块 = 一段连续行。
块内逐行调用**与单线程完全相同的那段循环**（同 `kh/kw` 顺序、同 `val > max_val` 取
first-max、同 `sum/count` 累加）。

**切几块 / 要不要并行（T4c：静态阈值已删除）**：

| 步骤 | 位置 | 含义 |
|---|---|---|
| `decide_intraop(wd)` | `:829`（Max）/ `:1466`（Avg） | `work_units = 输出元素数 × k·k`、`total_units = rows = N·C·out_h`、`hint`；hint <= 1 时**不询问决策器**（C1 零开销面） |
| `sched.blocks >= 2` ⇒ 并行 | `:850` / `:1487` | `run_intraop_decided(sched, block_hint=0, …)`：按行切块 + 计时 + 学习加速比 |
| 否则 ⇒ 单线程 | `:852-854` / `:1489-1491` | `note_intraop_decision` 记账 → `intraop_serial_timer` 采真实单线程成本 → 原单线程循环 |
| 旧静态阈值 | **已删除** | `kPoolMinElemsPerBlock = 2048` 元素（原 `:650`）与 `choose_intraop_blocks` 调用一并移除 |

**累加顺序**：`MaxPool` 每个输出元素按 `(kh,kw)` 字典序扫描、严格 `>` 取 first-max ⇒ 输出与
`cached_max_indices_`（argmax 扁平索引）都与单线程**逐位相同**，反向因此同样逐位一致；
`AvgPool` 每个元素按同序累加 `sum`、`count` 后 `sum/count` ⇒ 逐位一致。块只决定「哪些行在
哪个线程算」。

**池任务上下文退化（死锁防护）**：块执行器在 `runtime::in_pool_task()` 内**退化为单线程内联
执行**并计 `intraop_op_stats.fallback_in_pool`，绝不「提交 + 同步等待」
（`src/AI/neural_network/core/intraop_parallel.cpp:116-127`）。数值不变。
> T4d 修复轮（2026-11-05）：池内 hint>1 的**生产调用**已在决策器 `decide_intraop` ②a 判
> `blocks=1` ⇒ 走算子原单线程路径，不再进执行器；本防线保留给直接调用方（见
> `../core/intraop_scheduler.md` §6.5）。

**线程局部提示**：池化自身不调 gemm，但块体仍以 `block_hint = 0` 显式置位（与 conv2d 同口径），
保证「块内不再派生并行」这条不变量在三类算子上一致。

**实测**：算子内并行的净收益在高压力档才显形（同一 CPU 上官方直出 yolov8n、V2 引擎、在途 1、
同进程逐轮交替测 intraop=1 vs N；**采样日期 2026-11-02、机器负载约 8~11%**）：

> 口径（R12）：性能读数须带采样日期与机器负载；禁止跨窗口比较。

| 输入 | intraop 宽 | p50 base→wide | ratio | 采样日期 + 时刻 |
|---|---|---|---|---|
| 160 | 16 | 139.95 → 146.09 ms | 1.044（退步） | 2026-11-02 22:49:50 |
| 320 | 8 | 541.15 → 534.96 ms | 0.989（省 1.1%） | 2026-11-02 22:53:12 |
| 640 | 8 | 2216.79 → 2105.13 ms | 0.950（省 5.0%，6 帧验证档） | 2026-11-02 23:08:50 |

完整表格与判读见 [conv2d_operator.md](conv2d_operator.md) §5.7（该档测的是整帧，三类算子
共同受益，无法在整帧口径下拆开归因）。

> 上表为 **T4b 静态阈值时代**（2026-11-02 窗口）的历史读数，@160 的退步已由 T4c 修复；
> **T4c 后的成对读数（2026-11-03 窗口）见 conv2d §5.7**，两组数字分属不同窗口，按 R12
> 禁止直接相减比较。

**T4c 验证结论**：@160 这类小块不再并行（pooling 的 `serial` 只有几十 µs，被判 `grain`
拒绝），@160 整帧由 T4b 的 1.059/1.027/1.044（退步）变为 **0.996/0.995/0.994**（不退步），
@320/@640/合成档的收益保留在同一量级。整帧口径的完整表与采样日期/机器负载见
[conv2d_operator.md](conv2d_operator.md) §5.7（三类算子共同贡献，整帧口径无法拆开归因）。
**已知限制（如实登记）**：决策器靠「单线程探针 + 实测加速比」学习，学习发生在预热帧内；
若把 `MYLIB_INTRAOP_TUNE` 的 `minspeedup` 调到 1.3 以上，@640 的既有收益会被一并关掉
（实测 0.950 → 0.995），调参口径见 [../core/intraop_scheduler.md](../core/intraop_scheduler.md) §5.7。

**观测面**：`core::get_intraop_op_stats(core::intraop_op_kind::pooling)`。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 典型用法：MaxPool 2x2 下采样

```cpp
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/core/tensor.h"

using AI::neural_network::Tensor;
using AI::neural_network::operators::MaxPoolOperator;

int main() {
    Tensor x({1, 1, 4, 4});            // [N,C,H,W]，数据略
    MaxPoolOperator pool(2, 2, 0);     // k=2, s=2, p=0

    auto y = pool.forward(x);          // y 形状 [1,1,2,2]
    if (!y.ok()) return 1;

    Tensor dy({1, 1, 2, 2});           // 上游梯度
    auto dx = pool.backward(dy);       // dx 形状 [1,1,4,4]
    return dx.ok() ? 0 : 1;
}
```

预期：`forward` 成功后输出空间尺寸为 2×2，`backward` 返回 4×4 梯度，每个输出梯度落在对应窗口的最大值位置。

### 6.2 AvgPool 的 stride=0 简写

```cpp
#include "AI/neural_network/operators/pooling_operator.h"

using AI::neural_network::Tensor;
using AI::neural_network::operators::AvgPoolOperator;

AvgPoolOperator pool(3);   // 等价于 k=3, s=3, p=0
Tensor x({8, 16, 16});    // [C,H,W]
auto y = pool.forward(x); // y 形状 [8, 6, 6]
```

### 6.3 错误处理范式

```cpp
#include "AI/neural_network/operators/pooling_operator.h"
#include "mylib/result.hpp"

using AI::neural_network::Tensor;
using AI::neural_network::operators::MaxPoolOperator;

bool run(MaxPoolOperator& pool, const Tensor& x, const Tensor& dy, Tensor& dx_out) {
    auto y = pool.forward(x);
    if (!y.ok()) {
        switch (y.error()) {
            case mylib::error_code::invalid_argument:
                // 输入维度或输出尺寸不合法，修正输入与结构参数
                return false;
            default:
                return false;
        }
    }
    auto dx = pool.backward(dy);
    if (!dx.ok()) {
        switch (dx.error()) {
            case mylib::error_code::not_initialized:
                // GPU 前向后走 CPU 反向（MaxPool）或从未前向，改走 backward_gpu_tensor 或重跑前向
                return false;
            default:
                return false;
        }
    }
    dx_out = dx.value();
    return true;
}
```

## 7. 常见问题

**Q：GPU 前向之后调 CPU `backward` 报 `not_initialized`，是 bug 吗？**

MaxPool 下这是设计行为。CPU 反向需要 argmax 索引，GPU 缓冲反推不出索引，实现选择响亮失败而不是返回全零梯度。GPU 前向后请走 `backward_gpu_tensor`。AvgPool 不存在该限制，先调 `sync_cpu_backward_cache_from_gpu()` 再走 CPU `backward` 即可。

**Q：`stride` 传 0 会不会除零？**

不会。构造函数把 `stride == 0` 解释为取 `kernel_size`，成员 `stride_` 不会为 0。直接 deserialize 写入 `"stride": 0` 则不被拦截，forward 时因输出尺寸无效报 `invalid_argument`。

**Q：padding 很大时窗口全落在图像外，输出是什么？**

MaxPool 与 AvgPool 都输出 0.0f，反向对这个输出位置丢弃梯度。GPU 通用核用 `found` 标志与 CPU 对齐这一行为。

**Q：为什么 GPU 前向要先把 `out_h_`/`out_w_` 算好再调核？**

通用池化核直接消费这两个值，反向核也用它们换算 dispatch 组数。若只在 GPU 成功分支里赋值，fresh 实例上通用核拿到的几何恒为 0，会静默回退 CPU，反向组数为 0 时还会产出全零梯度。`forward_device` 因此把 `derive_out_hw` 放在 `run_gpu_forward` 之前。

**Q：序列化能恢复训练状态吗？**

不能。序列化只含三个结构参数，前向缓存与 argmax 索引不落盘。反序列化后必须重新前向才能反向。

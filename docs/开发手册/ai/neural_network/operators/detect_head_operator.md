# detect_head_operator

> 模块文件：include/AI/neural_network/operators/detect_head_operator.h（声明）+ src/AI/neural_network/operators/detect_head_operator.cpp（实现）
> 职责：YOLOv8 检测头复合算子，管理各尺度的分类头与回归头，训练态输出原始 logits 的 1D 拼接，另提供 DFL 解码与 NMS 静态推理辅助。
> 交叉链接：[../README.md](../README.md)、[composite_operator.md](composite_operator.md)、[conv2d_operator.md](conv2d_operator.md)、[conv_bn_silu_operator.md](conv_bn_silu_operator.md)、[../gpu/shaders/detect_assemble_shader.md](../gpu/shaders/detect_assemble_shader.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [5.5 反向 GPU 多输出通道](#55-反向-gpu-多输出通道)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

DetectHeadOperator 继承 `CompositeOperator` 与 `gpu::GpuOperator`，是多输入多输出算子，尺度数由 `in_channels_list` 决定（YOLOv8 为 3）。每个尺度一对头：cls 头输出 `num_classes` 通道，reg 头输出 `reg_max*4` 通道。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 分支结构与子算子链 | 本模块 | depth=1 单层 1x1 或 depth=3 三层分支 |
| logits 组装与拆分 | 本模块 | 样本外层 + 尺度内层 + 块序 |
| GPU 组装核 | [../gpu/shaders/detect_assemble_shader.md](../gpu/shaders/detect_assemble_shader.md) | `k_detect_assemble_*` |
| 损失解析 | [../loss/yolov8_loss.md](../loss/yolov8_loss.md) | 与 forward_multi 同读 strides / block_order |

设计要点：

1. 训练模式 `forward_multi` 返回所有尺度的 cls/reg 原始 logits，按“样本外层 + 尺度内层 + [reg|cls] 块序”拼成 1D。
2. 分类头末层注入 `bias_init ≈ -4.595`（`-log((1-0.01)/0.01)`），回归头不注入。
3. `forward(const Tensor&)` 恒失败，多尺度输入必须走 `forward_multi`。
4. `backward` 兼容接口只返回全零梯度，真实梯度走 `backward_multi`。
5. DFL 解码与 NMS 是静态推理辅助，不在训练前向路径中调用。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/detect_head_operator.h"
```

头文件内部引入树：

```text
detect_head_operator.h
├── #include "AI/neural_network/operators/composite_operator.h"  → CompositeOperator
├── #include "AI/neural_network/operators/conv2d_operator.h"     → Conv2dOperator
├── #include "AI/neural_network/core/tensor.h"                   → Tensor
├── #include "AI/neural_network/basic/parameter.h"               → Parameter
├── #include "AI/neural_network/gpu/gpu_operator.h"              → gpu::GpuOperator / GpuTensor
├── #include "AI/neural_network/gpu/compute_io.h"                → 调度配置类型
└── #include <vector> <memory> <string> <random>
```

实现文件追加引入：

```text
detect_head_operator.cpp
├── #include "AI/neural_network/operators/detect_head_operator.h"
├── #include "AI/neural_network/operators/conv_bn_silu_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/detect_assemble_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
└── #include <algorithm> <cmath> <cstring> <any> <sstream>
```

链接目标为静态库 `mylib_ai_neural_network`。

## 3. 类型定义

### 3.1 配置键

| 键 | 期望类型 | 缺省 | 说明 |
|---|---|---|---|
| `in_channels_list` | `std::vector<int>` | 空 | 各尺度输入通道，空列表报错，元素 0 报错 |
| `num_classes` | `int` | 0 | 类别数，≤0 报错 |
| `reg_max` | `int` | 16 | DFL 分布格数，≤0 报错 |
| `strides` | `std::vector<int>` | {8,16,32} | 各尺度步长，与损失解析同读 |
| `block_order` | `std::string` | `"cls_first"` | `"reg_first"` 或 `"cls_first"`，其他值静默回退 cls_first |
| `branch_depth` | `int` | 1 | 1 或 3，其他值静默回退 1 |
| `reg_branch_channels` | `std::vector<int>` | 空 | depth=3 回归分支中间通道，缺省公式逐尺度计算 |
| `cls_branch_channels` | `std::vector<int>` | 空 | depth=3 分类分支中间通道，缺省公式逐尺度计算 |

depth=3 缺省公式（见头文件设计说明）：`reg = max(16, in_ch/4, reg_max)`，`cls = max(in_ch, min(num_classes, 100))`。

### 3.2 Detection 结构

`static std::vector<Detection> nms(...)` 使用的结果结构：

| 字段 | 类型 | 说明 |
|---|---|---|
| `l, t, r, b` | `float` | bbox 左/上/右/下，统一 ltrb 绝对坐标 |
| `class_id` | `int` | 类别 ID |
| `score` | `float` | 置信度分数 |

## 4. API 参考

### 4.1 setup

```cpp
mylib::result<void> setup(const OperatorConfig& config);
```

失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| in_channels_list 为空 | `invalid_argument` | DetectHeadOperator::setup: in_channels_list 为空 |
| num_classes ≤ 0 | `invalid_argument` | DetectHeadOperator::setup: num_classes 必须 > 0 |
| reg_max ≤ 0 | `invalid_argument` | DetectHeadOperator::setup: reg_max 必须 > 0 |
| 某尺度通道为 0 | `invalid_argument` | DetectHeadOperator::setup: in_channels_list[i] 为 0 |
| 子算子创建/构造失败 | 透传 | cls_head[i] / reg_head[i] 创建失败 |

分支结构：

| branch_depth | cls 头 | reg 头 |
|---|---|---|
| 1 | 单层 1x1 Conv2d(in→num_classes)，bias_init ≈ -4.595 | 单层 1x1 Conv2d(in→reg_max*4)，直接构造无 bias_init |
| 3 | Conv3x3-BN-SiLU → Conv3x3-BN-SiLU → Conv1x1（末层 bias_init ≈ -4.595） | 同结构，末层 Conv1x1 无 bias_init |

全部子算子 `add_sub_operator` 挂链，参数由基类递归收集。

### 4.2 forward / forward_multi

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;
```

`forward` 恒失败：`unsupported`，消息 "DetectHeadOperator::forward: 请使用 forward_multi 处理多尺度输入"。

`forward_multi` 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | DetectHeadOperator::forward_multi: 算子未 setup |
| 输入数量与尺度数不符 | `invalid_argument` | DetectHeadOperator::forward_multi: 输入数量(N)与尺度数量(M)不匹配 |
| 某输入非 4D | `invalid_argument` | DetectHeadOperator::forward_multi: 输入须为 4D [N,C,H,W]，i 维度数为 … |
| 某输入通道数不符 | `invalid_argument` | DetectHeadOperator::forward_multi: inputs[i] 通道数(…)与期望(…)不匹配 |
| cls/reg 子头失败 | 透传 | DetectHeadOperator::forward_multi: cls_heads[i] / reg_heads[i] forward 失败: … |

处理流程（与实现一致）：

1. 入口清 `gpu_forward_valid_`，缓存各尺度输入形状 `cached_input_shapes_`。
2. 逐尺度整 batch 调 cls 头与 reg 头 forward，得 `[N, num_classes, H, W]` 与 `[N, reg_max*4, H, W]`。
3. 按“样本外层 n + 尺度内层 i + 块序（reg_first 时 reg 块在前）”拷贝进 1D 输出缓冲，长度 `N * Σ (cls_out + reg_out) * H_i * W_i`。
4. 返回 1D Tensor（shape `{size}`）。

### 4.3 backward / backward_multi

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;
```

`backward` 是兼容接口，返回同形状全零梯度，不回传真实梯度。`backward_multi` 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | DetectHeadOperator::backward_multi: 算子未 setup |
| 未 forward_multi | `invalid_argument` | DetectHeadOperator::backward_multi: 需先调用 forward_multi（未缓存输入形状） |
| 梯度总长不足 | `invalid_argument` | DetectHeadOperator::backward_multi: 梯度规模不一致（… < …） |
| 子头反向失败 | 透传 | DetectHeadOperator::backward_multi: cls_heads[s] / reg_heads[s] backward 失败: … |

拆分按前向同一布局逆向提取各尺度 cls/reg 梯度段，重组成 4D 后送各自子头 backward，得到各尺度输入侧 4D 梯度并返回。梯度规模只做“不足报错”，超长部分忽略。

### 4.4 dfl_decode

```cpp
static core::aligned_vector<float> dfl_decode(
    const core::aligned_vector<float>& distribution, int reg_max);
```

| 参数 | 说明 |
|---|---|
| `distribution` | 4*reg_max 个 logits，按 (cx,cy,w,h) 四段分布 |
| `reg_max` | 分布格数 |

返回 4 个 float (cx, cy, w, h)。每段做数值稳定 softmax 后加权求和 `Σ j * prob[j]`，单位是“格数”，未除 `(reg_max-1)`。入参不足或 `reg_max <= 0` 时返回全零 4 元素，不算失败。

> ⚠️ 官方 DFL 权重是 `arange(reg_max)/(reg_max-1)`，输出为归一化坐标。本实现为格数单位，库内下游（loss、post_processor）按格数乘 stride 自洽。是否与官方逐位对齐属待研判事项，见 .cpp 内该函数前的注释块。

### 4.5 nms

```cpp
static std::vector<Detection> nms(
    const std::vector<Detection>& detections, float iou_threshold);
```

| 参数 | 说明 |
|---|---|
| `detections` | 候选框列表，ltrb 绝对坐标 |
| `iou_threshold` | IoU 抑制阈值 |

按分数降序贪心抑制：保留当前框后，同 `class_id` 且 IoU 大于阈值的后续框标记抑制。IoU 分母 ≤ 1e-7 时记 0。返回保留列表，顺序为分数降序。空输入返回空列表。

### 4.6 GPU 路径与其他接口

```cpp
bool supports_gpu() const override;   // gpu_enabled_for_test_ 静态开关，反例实验用
static void set_gpu_enabled_for_test(bool on);
mylib::result<gpu::ComputeOutput> forward_multi_device(
    const std::vector<gpu::ComputeInput>& inputs) override;
void warm_prologue_params(LayoutKind layout) override;
void flush_param_grads_to_parameters() override;
void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
void finish_pending_param_grads(bool ok) override;
void clear_pending_param_grads() override;
bool sync_cpu_backward_cache_from_gpu() override;
mylib::result<std::vector<gpu::GpuTensor>>
backward_gpu_multi_tensor(const gpu::GpuTensor& grad_output) override;
```

`forward_multi_device` 全 GPU 输入时 6 个（或 depth=3 的分支链）头经 `forward_device` 驻留前向，再用 [../gpu/shaders/detect_assemble_shader.md](../gpu/shaders/detect_assemble_shader.md) 的组装核拼成与 CPU 同布局的 1D logits，不下载。非全 GPU 或任一环节失败走唯一出口回退纯 CPU `forward_multi`。反向可走 GPU 常驻多输出通道（`backward_gpu_multi_tensor`，见 §5.5）；失败由 dag_trainer `clear_pending` 后回退 CPU `backward_multi`，`sync_cpu_backward_cache_from_gpu` 负责回退前补各头 CPU 反向缓存。

GPU 路径典型错误：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 分支容器 GPU 路径未构建 | `unavailable` | DetectBranch GPU 路径不可用或未构建 |
| 分支层链为空 | `internal_error` | DetectBranch GPU: 空层链 |
| 头前向失败或降级 | 透传 / `invalid_argument` | DetectHead GPU: cls_heads[i] / reg_heads[i] 前向失败或降级: … |
| 组装输出分配失败 | `internal_error` | `ctx.last_error()` |
| 无 dispatcher | `unavailable` | DetectHead GPU: 无 dispatcher |
| 组装调度失败 | `internal_error` | 消息含调度器错误 |

`type()` 返回 `"detect_head"`。`serialize` / `deserialize` 恒 `unsupported`（消息 "DetectHeadOperator::serialize: 复合算子不支持直接序列化" 等），继承复合算子策略。访问器：`num_scales()`、`num_classes()`、`reg_max()`、`in_channels_list()`。

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| setup / forward_multi / backward_multi 校验 | `invalid_argument` |
| `forward(const Tensor&)` | `unsupported` |
| serialize / deserialize | `unsupported` |
| GPU 分支未构建、无 dispatcher | `unavailable` |
| GPU 分配、组装调度失败 | `internal_error` |
| 子头前反向失败 | 透传子算子错误码 |

### 5.2 logits 布局

单样本布局（`block_order` 决定块序）：

```text
scale0: [reg 或 cls 块][另一块] * H0*W0
scale1: [reg 或 cls 块][另一块] * H1*W1
scale2: [reg 或 cls 块][另一块] * H2*W2
```

样本外层循环在最外，GPU 组装核的 push 常量按同一映射实现（`reg_first` 标志、各尺度 sp），CPU 与 GPU 逐元素同构。损失侧按同一布局解析，见 [../loss/yolov8_loss.md](../loss/yolov8_loss.md)。

### 5.3 配置静默回退

| 配置 | 非法值行为 |
|---|---|
| `block_order` | 回退 `"cls_first"`，不报错 |
| `branch_depth` | 回退 1，不报错 |

> ⚠️ 这两处是静默降级，配置写错不会报错，只会按旧布局/旧结构跑。加载配置后用 `num_scales()`、`in_channels_list()` 等访问器核对。

### 5.4 backward 兼容接口语义

`backward(const Tensor&)` 返回全零梯度占位，不报错也不回传。DAG 训练链调 `backward_multi`。误用兼容接口不会崩，但上游拿不到梯度。

### 5.5 反向 GPU 多输出通道

`backward_gpu_multi_tensor(const gpu::GpuTensor& grad_output)` 覆写 `GpuOperator` 虚接口，承接 dag_trainer R4 的 `bwd_gpu_multi` 块：flat 梯度在 GPU 上拆回各头 → 6 链 GPU 反向 → 逐尺度求和，全程不出 GPU。失败返回 `failure`，trainer `clear_pending_param_grads` 下沉清理已写 pending 后回退 CPU `backward_multi`。

能力边界：尺度数 **1..4 已支持**（disassemble 绑定面 8 头槽，与 assemble 前向 ns<=4 对称）；`n_inputs == 0` 或 `> 4` 才拒绝并回退 CPU。

#### 三阶段流程

| 阶段 | 内容 | 关键点 |
|---|---|---|
| A 拆分 | 分配 `ns` 对头梯度 GPU 张量（`N*co*sp` / `N*ro*sp`），`k_detect_disassemble_*` 单次 dispatch | 与 assemble 同 11 槽 push_constants；绑定 u0=flat、u1..u8=八头（cls0,reg0,...,cls3,reg3，4 尺度）、ns<4 未用槽绑 flat |
| B 链反向 | 逐尺度 `cls_heads_[s]` / `reg_heads_[s]` 的 `backward_gpu_tensor`（串行提交） | depth=1 为 Conv2d；depth=3 为 BranchComposite 逆序子链委托；任一失败整体失败 |
| C 求和 | `ElementwiseAddOperator::add_gpu(dx_cls, dx_reg)` → `result[s]`；`MYLIB_DH_BWD_ADD_FUSED=1` 时（缺省关）改走 `k_detect_bwd_add_fused_hlsl` 一次 dispatch 覆盖 ns 尺度并就地写回 cls 头 dx（见下） | 输出 `set_shape(cached_input_shapes_[s])`，与 CPU result 同形 |

#### 守卫（前缀 `"DetectHead backward"`）

| 失败点 | 错误码 | 消息要点 |
|---|---|---|
| GPU 上下文不可用 | `unavailable` | GPU 上下文不可用 |
| grad 无 GPU 缓冲 / 元素数 0 | `invalid_argument` | grad_output 未持 GPU 缓冲或元素数为 0 |
| `cached_input_shapes_` 空 | `invalid_argument` | 未找到前向缓存，请先调用 forward_multi |
| heads 空 | `invalid_argument` | 算子未 setup |
| 尺度数 0 或 >4 | `invalid_argument` | GPU 多输出反向支持尺度数 1..4（disassemble 绑定 8 头槽，与 assemble ns<=4 对称） |
| `grad_size < total` | `invalid_argument` | 梯度规模不一致（与 CPU :640-645 同构） |
| 头梯度分配 / set_shader / 描述符 / dispatch 失败 | `internal_error` / `unavailable` | 对应阶段消息 |
| 子头 `backward_gpu_tensor` 失败或降级 | 透传 / `invalid_argument` | cls_heads[s] / reg_heads[s] 失败 |
| `add_gpu` 失败 | 透传 | 第 s 尺度 dx 累加失败 |

dtype 不单独拒绝：fp16 走 assemble 同款 `pick_shader` 变体轴（路线 A packed half + 原子半字 pack）。

#### 拆分双射论证

assemble 前向：每输出元素 `y[gid]` 恰读一个头元素 `head[scale,is_reg][n*(ch*sps)+head_local]`。  
disassemble 逆向：同一 `gid→(n,scale,is_reg,head_local)` 映射，改为 `head_buf[dst] = flat[gid]`。  
尺寸守恒：`Σ_{s<ns} N*(co+ro)*sp[s] == total_out`（与 `total` 同式）⇒ 每 flat 元素恰写一个头槽位、每个已用头缓冲元素恰被写一次，**双射全量覆盖**，分配后无需预清零。`ns<4` 时未用头槽由宿主绑 flat，且映射循环内 `scale` 恒 `< ns`，`store_head` 的 `scale==3` 分支不可达，shader 不写未用槽——`ns<=3` 调用路径行为与 6 头槽时代零变化。

#### 与 CPU 等价性

拆分布局与 CPU `backward_multi` 阶段 1 完全同构（样本外层 + 尺度内层 + `[reg|cls]` 块序）；阶段 B 每头输入梯度与 CPU 子头 `backward` 语义对应（GPU 常驻实现）；阶段 C 求和与 CPU `add` 同形。子头参数梯度经 GPU pending → 既有 `flush_param_grads_to_parameters` 钩子批尾读回，与 trainer Epilogue 接线一致。

#### 钩子下沉与 BranchComposite

`BranchCompositeOperator`（cpp 匿名 ns，depth=3 分支容器）补 `backward_gpu_tensor`：逆序子链委托（末层 Conv1x1 → CBS → CBS），照 `ConvBnSiLUOperator::backward_gpu_tensor` 模式；不需自身 `gpu_input_cache_`（子链各自持有前向缓存）。GPU 钩子（prologue/flush/collect/finish/clear/sync）已递归下沉各带参层，DetectHead 侧钩子继续逐 sub 转发。

#### T9 阶段 C 融合加（`MYLIB_DH_BWD_ADD_FUSED`，2026-12-20）

- 开关：每调用读 `getenv("MYLIB_DH_BWD_ADD_FUSED")`；**缺省关、仅精确 `"1"` 开**（T9 实现轮 batch8 同窗 A/B：off 124.304 / on 124.471 ms/图，+0.13% 噪声；另一噪声窗 off 205.364 / on 204.161，−0.6%——两窗方向不一致、未能证明缺省开不劣，按 T8 `MYLIB_V3_C2F_BWD_SANITIZE` 先例缺省关）。仅当 `ctx.backend()==directx12`、`dt==fp32` 或（T14 起）`dt==fp16`、`n_inputs` 在 1..4、各尺度 cls/reg 两路 dx 均持 GPU 缓冲且元素数相等时才融合；否则回退既有逐尺度 `add_gpu(cls, reg)` 新分配路径（GL、异常形状走回退）。T14 的 fp16 变体 `k_detect_bwd_add_fused_fp16_hlsl` 与 fp32 版同映射，cls += reg 的 half 结果与路线 A 逐位一致；缺省仍为 **0**（T14 不改 T9 极性）。**T14 修复轮口径核对**：该 fp16 变体是 fp16 存储 + fp32 加法（float 求和后 `f32tof16` 写回），不是 native half 计算；name 不含 `_fp16_native`、文档未称其为 native half，命名与实现一致。
- 语义：一次 `k_detect_bwd_add_fused_hlsl` dispatch 覆盖虚拟拼接的 `Σ N*in_ch[s]*H*W` 元素，每个元素就地执行 `cls_dx[i] = cls_dx[i] + reg_dx[i]`，`result[s]` 复用 cls 头 dx 缓冲并 `set_shape(cached_input_shapes_[s])`。单次 fp32 加法与 `add_gpu` 逐位等价，只省 `ns` 次分配与 `ns-1` 次 dispatch（yolov8n ns=3 时省 2 次 dispatch/反向）。
- 绑定：u0..u7 = cls0,reg0,...,cls3,reg3（未用尺度槽绑 cls0，shader 按 cnt 判断不触碰）；push_constants 10 槽：`total, ns, off0..off3, cnt0..cnt3`。`off/cnt` 超 32 位或总长非法时回退。
- 归因：`MYLIB_DH_PROFILE=1` 新增一行 `[dh-prof] bwd_gpu disasm=<ms> branch=<ms> sum=<ms> fused_add=<0|1> disp=<A>/<B>/<C>`（阶段 A/B/C 的 CPU 录制墙钟与 dispatch 增量；缺省不读时钟/不打印）。
- T9 阶段 C 的 `add` 融合不是「8 头梯度缓冲复用」；后者（阶段 A 的 ns 对头梯度缓冲跨调用驻留）未实施：T8 归因已证 `allocate_gpu_tensor` 段约 0.001–0.002 ms/次且走 buffer_pool，收益上限低于一次 dispatch，且需要新增算子成员状态（超出本轮 T9 文件范围）。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 训练态多尺度前反向

```cpp
#include "AI/neural_network/operators/detect_head_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    AI::neural_network::operators::DetectHeadOperator head;

    // ① 3 尺度输入通道 [64,128,256]，80 类，reg_max=16
    AI::neural_network::core::OperatorConfig cfg;
    cfg.params["in_channels_list"] = std::vector<int>{64, 128, 256};
    cfg.params["num_classes"] = 80;
    cfg.params["reg_max"] = 16;
    if (!head.setup(cfg).success) return 1;

    // ② 三个尺度特征图，统一 batch=1
    std::vector<Tensor> feats = {
        Tensor({1, 64, 20, 20}),
        Tensor({1, 128, 10, 10}),
        Tensor({1, 256, 5, 5})
    };
    for (auto& f : feats)
        std::fill(f.values().begin(), f.values().end(), 0.1f);

    auto fr = head.forward_multi(feats);
    // fr.value 为 1D，长度 = Σ (80 + 64) * H * W

    // ③ 1D 梯度按同一布局回传
    if (fr.success) {
        Tensor g(fr.value().shape());
        std::fill(g.values().begin(), g.values().end(), 1.0f);
        auto br = head.backward_multi(g);
        return br.success ? 0 : 1;
    }
    return 1;
}
```

### 6.2 DFL 解码与 NMS

```cpp
core::aligned_vector<float> dist(4 * 16, 0.0f);
auto box = AI::neural_network::operators::DetectHeadOperator::dfl_decode(dist, 16);
// box 大小 4，单位是格数

std::vector<AI::neural_network::operators::DetectHeadOperator::Detection> dets = {
    {10, 10, 50, 50, 0, 0.9f},
    {12, 12, 52, 52, 0, 0.8f},
    {100, 100, 140, 140, 1, 0.7f}
};
auto kept = AI::neural_network::operators::DetectHeadOperator::nms(dets, 0.5f);
// kept 保留 2 个：类别 0 的高分框与类别 1 的框
```

### 6.3 错误处理范式

```cpp
auto fr = head.forward_multi(feats);
if (!fr.success) {
    switch (fr.error) {
        case mylib::error_code::invalid_argument:
            // 尺度数量、rank 或通道数问题
            break;
        case mylib::error_code::unsupported:
            // 误用了单输入 forward
            break;
        default:
            break;
    }
}
```

## 7. 常见问题

**forward 单输入为什么报 `unsupported`？**

检测头是多尺度算子，必须用 `forward_multi` 传入与 `in_channels_list` 等量的特征图。单输入接口只为满足基类签名。

**block_order 写错了会报错吗？**

不会。非法值静默回退 `"cls_first"`，与 [../loss/yolov8_loss.md](../loss/yolov8_loss.md) 的解析约定错位时损失会读错块。配置后核对访问器或对拍输出。

**branch_depth 能设 2 吗？**

不能。只有 1 与 3，其他值静默回退 1（单层 1x1）。

**为什么只有分类头有 bias_init？**

分类头末层注入 `-log((1-0.01)/0.01) ≈ -4.595`（prior=0.01），回归头直接构造无 bias_init。这是源码现状，见 .cpp setup 中两个分支的构造差异。

**dfl_decode 的输出和官方 YOLOv8 一致吗？**

差一个 `reg_max-1` 常数因子。官方输出归一化坐标，本实现输出格数单位，库内下游乘 stride 自洽。逐位对齐官方属待研判事项。

**backward 能用单输入接口吗？**

不能。`backward` 只返回全零占位。真实梯度走 `backward_multi`，它按前向布局拆分并委托各子头 backward。

## 8. T8-4 内部构成探针 `[dh-prof]`（2026-12-16）

**门控**：环境变量 `MYLIB_DH_PROFILE=1`，进程内首次调用时读取一次并缓存（`dh_prof_enabled()`
的静态局部变量）；未设该变量时不读时钟、不打印、零行为影响。**纯只读计时**，不改变
`forward_multi` / `backward_multi` 的数值、顺序、缓存或错误路径。

**输出**（stderr）：

- 前向：`[dh-prof] fwd cls=<ms> reg=<ms> pack=<ms> n=<尺度数>`——各尺度 cls 子头链整链前向
  合计、reg 子头链整链前向合计、最终按样本/尺度/块顺序打包 1D 输出的拷贝耗时；
- 反向：`[dh-prof] bwd split=<ms> branch=<ms> sum=<ms>`——梯度拆分（零填充分配 + 1D→各尺度
  cls/reg 提取拷贝）合计、6 条分支链逆序反向合计、逐尺度汇合（dx 求和 + 结果装配）合计。
- T9 新增（仅 GPU 常驻多输出反向路径）：`[dh-prof] bwd_gpu disasm=<ms> branch=<ms> sum=<ms> fused_add=<0|1> disp=<A>/<B>/<C>`——阶段 A/B/C 的 CPU 录制墙钟与 dispatch 数增量，`fused_add` 标明阶段 C 是否走融合加。

**构成读数**（数据集 123 单图 CPU、`MYLIB_V3_TRAIN_BATCH=0`、nc=1、3 次，日志
build/t8_4/logs/dhprof_1..3.log）：

| 运行 | fwd cls | fwd reg | fwd pack | bwd split | bwd branch | bwd sum | epoch_s |
|---|---:|---:|---:|---:|---:|---:|---:|
| 1 | 51.42 | 54.03 | 0.14 | 0.65 | 316.70 | 1.00 | 1.35132 |
| 2 | 70.23 | 84.35 | 0.21 | 0.73 | 294.08 | 1.45 | 1.30590 |
| 3 | 45.99 | 48.12 | 0.14 | 0.68 | 294.07 | 1.67 | 1.28881 |

结论：detect_head 前向由 3 尺度 cls/reg 1x1 卷积子头主导（pack 可忽略），反向由分支链
（conv2d + BN + SiLU 的链体反向）主导（split/sum 可忽略）。T8-4 没有对 detect_head 本体
继续做优化，证据表明进一步收益在子头卷积/BN/SiLU 的反向内核，属后续任务范围。

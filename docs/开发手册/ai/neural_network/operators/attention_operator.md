# attention_operator

> 模块文件：include/AI/neural_network/operators/attention_operator.h（声明）+ src/AI/neural_network/operators/attention_operator.cpp（实现）
> 职责：多头自注意力算子，完成 QKV 投影、缩放点积注意力、输出投影的前向与反向，带 4 个可训练参数和 dropout；支持 GPU 常驻前向/反向（fp32 + fp16 packed 路线 A；训练态 dropout 走 CPU 生成掩码 + GPU mask 乘）。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../basic/parameter.md](../basic/parameter.md)、[../core/gemm.md](../core/gemm.md)、[../registry/operator_registry.md](../registry/operator_registry.md)、[../gpu/gpu_operator.md](../gpu/gpu_operator.md)、[../gpu/shaders/](../gpu/shaders/)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)
- [8. GPU 前向/反向通道](#8-gpu-前向反向通道)

## 1. 模块定位

AttentionOperator 是有状态可训练算子，按 sequence 布局处理 `[B, T, C]` 输入，输出同形状 `[B, T, C]`，其中 `C == embed_dim`。反向完整回填 4 个参数梯度并返回输入侧梯度。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 注意力前反向数学 | 本模块 | QKV 投影、多头 reshape、softmax 注意力、输出投影 |
| 参数容器与梯度累积 | [../basic/parameter.md](../basic/parameter.md) | `Parameter::add_grad_inplace` 纯累积 |
| 矩阵乘 | [../core/gemm.md](../core/gemm.md) | 全部投影与注意力矩阵乘走 `core::gemm` |
| 算子注册与构造 | [../registry/operator_registry.md](../registry/operator_registry.md) | 类型串 `"attention"` |

设计要点：

1. 可训练参数 4 个：`qkv_weight_` 形状 `[3E, E]`、`qkv_bias_` 形状 `[3E]`、`out_weight_` 形状 `[E, E]`、`out_bias_` 形状 `[E]`，其中 `E = embed_dim`。
2. 前向缓存输入、q/k/v 头视图、softmax 输出 A、合并头上下文与 dropout 掩码，反向直接消费这些缓存。
3. dropout 施加在 softmax 输出上，训练态且 `dropout > 0` 时启用，掩码为固定种子生成，数值可复现。
4. 多继承 `OperatorBase + gpu::GpuOperator`：`supports_gpu()==true`，提供 `forward_device` / `backward_gpu_tensor` 全链 GPU 驻留（fp32 + fp16 packed；详见 §8）。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/attention_operator.h"
```

头文件内部引入树：

```text
attention_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase / OperatorConfig / LayoutKind
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/basic/parameter.h"    → Parameter
├── #include "AI/neural_network/gpu/gpu_operator.h"   → GpuOperator / GpuTensor / ComputeInput/Output
├── #include <vector>
└── #include <random>
```

实现文件追加引入：

```text
attention_operator.cpp
├── #include "AI/neural_network/operators/attention_operator.h"
├── #include "AI/neural_network/core/gemm.h"          → core::gemm
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/attention_shader.h"
├── #include "AI/neural_network/gpu/shaders/dense_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
├── #include <algorithm> <any> <cmath> <limits> <random>
```

链接目标为静态库 `mylib_ai_neural_network`。GPU 路径依赖 RHI 上下文与 attention/dense 着色器头（header-only）。

## 3. 类型定义

本模块不定义独立类型，公开类型只有 `AttentionOperator` 类。构造参数经 `OperatorConfig::params` 传入，键值如下：

| 键 | 期望类型 | 缺省 | 说明 |
|---|---|---|---|
| `embed_dim` | `size_t` / `double` / `float` | 0 | 嵌入维度 E，0 视为无效 |
| `num_heads` | `size_t` / `double` / `float` | 0 | 注意力头数 H，0 视为无效 |
| `dropout` | `float` / `double` / `int` | 0.0 | dropout 概率，负值截断为 0 |

解析规则：`embed_dim` 与 `num_heads` 由 `get_uint_param` 读取，`dropout` 由 `get_float_param` 读取。两者都对 `std::any` 做类型尝试，类型不匹配或键缺失时返回缺省值，不报错。

`head_dim_` 不是配置项，取值 `embed_dim / num_heads`，整除关系由 `setup` 校验。

## 4. API 参考

### 4.1 构造与 setup

```cpp
AttentionOperator();
mylib::result<void> setup(const OperatorConfig& config);
```

`setup` 参数即 §3 的配置键。处理流程：

1. 读取 `embed_dim` 与 `num_heads`，任一为 0 返回 `invalid_argument`（"AttentionOperator::setup: 缺少有效的 embed_dim/num_heads"）。
2. `embed_dim % num_heads != 0` 返回 `invalid_argument`（"AttentionOperator::setup: embed_dim 必须能被 num_heads 整除"）。
3. 读取 `dropout`，负值截断为 0。
4. `allocate_params` 分配 4 个参数张量并重建 `parameters_` 列表，返回成功。

> ⚠️ `setup` 可重复调用。每次调用都会重新分配参数张量并清空参数指针列表，先前训练的权重随之丢失。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `input` | `const Tensor&` | 形状 `[B, T, E]`，布局 sequence |

成功返回形状 `[B, T, E]`、布局 sequence 的输出张量。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | AttentionOperator::forward: 算子未配置 embed_dim/num_heads |
| 输入非 3 维或末维不等于 E | `invalid_argument` | AttentionOperator::forward: 输入须为 [B,T,C] 且 C==embed_dim |
| T 为 0 | `invalid_argument` | AttentionOperator::forward: T 必须为正 |
| qkv / scores / context / 输出投影 gemm 失败 | `invalid_argument` | 对应 "… gemm 失败: " + gemm 错误消息 |

处理流程（与实现一致）：

1. 缓存输入 `cached_x_`，把 `W_qkv` 与 `W_out` 转置成 gemm 需要的 `[E, 3E]`、`[E, E]` 布局。
2. 分配 q/k/v 头视图缓存（`[B, H, T, hd]`）、注意力缓存 `cached_attn_`（`[B, H, T, T]`）与合并头缓存 `cached_merged_`（`[B, T, E]`）。
3. `dropout_ > 0` 且 `training_` 为真时生成掩码。掩码元素取 `1/(1-dropout)` 或 0，随机源为 `std::mt19937 rng(0)` 固定种子。
4. 逐样本做 QKV 投影 `x @ W_qkv^T + b_qkv`，按通道 `e` 拆到头 `h = e / hd`、头内维度 `d = e % hd`。
5. 逐样本逐头计算 `scores = q @ k^T`，乘 `scale = 1/sqrt(hd)` 后做行 softmax 得 A，A 存入 `cached_attn_`。
6. 训练 dropout 时把 `A * mask` 写进临时缓冲参与 context 计算，`cached_attn_` 保留未加掩码的 A，反向再乘掩码。
7. `context = A_drop @ v`，合并各头写入 `cached_merged_`。
8. 输出投影 `merged @ W_out^T + b_out`，输出张量置 sequence 布局后返回。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `grad_output` | `const Tensor&` | 形状须与前向输出 `[B, T, E]` 完全一致 |

成功返回输入侧梯度 `[B, T, E]`，布局 sequence。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 无前向缓存（未 forward 就 backward） | `unavailable` | AttentionOperator::backward: 缺少前向缓存 |
| 梯度形状不匹配 | `invalid_argument` | AttentionOperator::backward: 梯度形状须为 [B,T,C] |
| 任一步 gemm 失败 | `invalid_argument` | dW_out / dMerged / dAttn / dV / dQ / dK / dW_qkv / dx gemm 失败: + gemm 错误消息 |

处理流程（与实现一致）：

1. 校验缓存存在与 `grad_output` 形状。
2. 逐样本累加 `dW_out = merged^T @ dOut`、`db_out = sum(dOut)`。
3. 回传 `dMerged = dOut @ W_out`，拆头得 `dCtx`。
4. 逐头计算 `dAttn = dCtx @ v^T`、`dV = A^T @ dCtx`。dropout 存在时 `dAttn` 逐元素乘缓存掩码。
5. softmax 反传 `dS = A ⊙ (dAttn - rowsum(dAttn ⊙ A))`，乘 scale 后回传 `dQ = dS @ k`、`dK = dS^T @ q`。
6. 拼回 dQKV 通道，累加 `dW_qkv`、`db_qkv`，最后 `dx = dQKV @ W_qkv`。
7. 用 `Parameter::add_grad_inplace` 累积 4 个参数梯度，返回 `dx`。

> ⚠️ 参数梯度是纯累积，不除 batch。跨 batch 训练时每个 batch 调一次 `backward` 会把梯度加在一起，除以 batch 或梯度清零属于训练器职责，见 [../basic/parameter.md](../basic/parameter.md)。

### 4.4 parameters / type / layout

```cpp
const std::vector<Parameter*>& parameters() override;
std::string type() const override;
LayoutKind layout() const override { return LayoutKind::sequence; }
std::vector<LayoutKind> accepted_input_layouts() const override { return { LayoutKind::sequence }; }
```

`parameters()` 返回顺序固定：`qkv_weight_`、`qkv_bias_`、`out_weight_`、`out_bias_`。`type()` 返回 `"attention"`。`layout()` 声明 sequence，`accepted_input_layouts()` 只接受 sequence，框架可在上游插入 image→seq 适配器。

### 4.5 init_params

```cpp
mylib::result<void> init_params(std::mt19937& rng) override;
```

未 setup（`embed_dim_ == 0`）返回 `invalid_argument`（"AttentionOperator::init_params: 算子未配置"）。成功时对权重做 Xavier 初始化，`std = sqrt(2/(fan_in+fan_out))`，偏置清零。`qkv_weight_` 的 fan_in/fan_out 为 `E` 与 `3E`，`out_weight_` 两侧均为 `E`。随机源取自入参 `rng`。

### 4.6 序列化

```cpp
mylib::result<std::string> serialize() const override;
mylib::result<void> deserialize(const std::string& data) override;
```

`serialize` 恒返回 `"{}"`，`deserialize` 恒返回成功且不解析入参。结构超参与权重都不走这两个接口：结构只在 `setup` 时生效，权重走参数接口。

### 4.7 set_training 与访问器

```cpp
void set_training(bool training) override { training_ = training; }
size_t embed_dim() const;
size_t num_heads() const;
size_t head_dim() const;
```

`set_training` 只控制 dropout 是否生效。三个访问器返回 `setup` 后的结构参数，未 setup 时均为 0，供测试读取。

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 | 说明 |
|---|---|---|
| setup 缺参数或不整除 | `invalid_argument` | 结构校验 |
| forward 未配置 / 形状错 / T=0 | `invalid_argument` | 输入校验 |
| forward / backward 各 gemm 失败 | `invalid_argument` | 透传 gemm 错误消息文本 |
| backward 无前向缓存 | `unavailable` | 含 forward 未调用与缓存为空两种情况 |
| backward 梯度形状错 | `invalid_argument` | 逐维比对 B/T/E |
| init_params 未配置 | `invalid_argument` | `embed_dim_ == 0` |
| serialize / deserialize | 无失败路径 | 恒成功 |

### 5.2 布局与形状

| 项 | 约定 |
|---|---|
| 输入输出布局 | `LayoutKind::sequence` |
| 张量形状 | `[B, T, E]`，rank-3 强校验 |
| 头视图缓存 | `[B, H, T, hd]`，`hd = E / H` |
| 注意力缓存 | `[B, H, T, T]` |

forward 输出与 backward 返回的 `dx` 都显式 `set_layout(LayoutKind::sequence)`。

### 5.3 dropout 行为

| 条件 | 行为 |
|---|---|
| `dropout_ == 0` | 不生成掩码，context 直接用 softmax 输出 |
| `dropout_ > 0` 且 `training_ == true` | 掩码取 `1/(1-dropout)` 或 0，作用于 softmax 输出 |
| `dropout_ > 0` 且 `training_ == false` | 跳过掩码，等价 dropout=0 |

掩码随机源固定为种子 0，同一形状两次前向的掩码序列一致。掩码按 `[B*H*T*T]` 平铺缓存，反向按同一偏移取用。

### 5.4 梯度与内存

反向使用一批栈上 `core::aligned_vector<float>` 临时缓冲，不持有跨调用的持久梯度张量，参数梯度经 `add_grad_inplace` 进入 `Parameter`。`cached_mask_` 是 `std::vector<float>`，dropout 关闭时为空向量。

### 5.5 平台与并发

模块支持 GPU 常驻前向/反向（fp32 + fp16 packed 路线 A；训练态 dropout 为 CPU 生成掩码 + GPU mask 乘，详见 §8）。`training_`、`dropout_` 与各缓存都是实例成员，单实例不支持并发 forward/backward 交错调用。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 典型前向与反向

```cpp
#include "AI/neural_network/operators/attention_operator.h"

using AI::neural_network::core::Tensor;
using AI::neural_network::core::LayoutKind;

int main() {
    AI::neural_network::operators::AttentionOperator attn;

    // ① 配置结构：E=4，2 个头，无 dropout
    AI::neural_network::core::OperatorConfig cfg;
    cfg.params["embed_dim"] = static_cast<size_t>(4);
    cfg.params["num_heads"] = static_cast<size_t>(2);
    auto sr = attn.setup(cfg);
    if (!sr.success) return 1;

    // ② 初始化权重
    std::mt19937 rng(42);
    auto ir = attn.init_params(rng);
    if (!ir.success) return 1;

    // ③ 前向 [B=1,T=3,C=4]，反向回传全 1 梯度
    Tensor x({1, 3, 4});
    x.set_layout(LayoutKind::sequence);
    std::fill(x.values().begin(), x.values().end(), 0.1f);

    auto fr = attn.forward(x);
    // fr.success == true，fr.value 形状 [1,3,4]
    return fr.success ? 0 : 1;
}
```

### 6.2 错误处理范式

```cpp
auto fr = attn.forward(bad_input);
if (!fr.success) {
    switch (fr.error) {
        case mylib::error_code::invalid_argument:
            // 形状或配置问题，检查 [B,T,C] 与 embed_dim
            break;
        default:
            break;
    }
}
```

### 6.3 未 forward 先 backward

```cpp
AI::neural_network::operators::AttentionOperator attn;
Tensor g({1, 3, 4});
auto br = attn.backward(g);
// br.success == false
// br.error == mylib::error_code::unavailable
// br.error_msg == "AttentionOperator::backward: 缺少前向缓存"
```

## 7. 常见问题

**为什么 setup 报“缺少有效的 embed_dim/num_heads”？**

配置键写错或传入 0。`embed_dim` 与 `num_heads` 都必须为正整数，且 `embed_dim` 能被 `num_heads` 整除。

**backward 报 `unavailable` 是什么情况？**

`backward` 依赖 forward 留下的缓存，必须先成功调用一次 `forward`。错误消息固定为 "AttentionOperator::backward: 缺少前向缓存"。

**dropout 的数值能通过 random_device 控制吗？**

不能。掩码随机源固定为 `std::mt19937 rng(0)`，与外部 RNG 无关，同一形状下掩码可复现，测试按 `dropout=0` 对拍数值。

**serialize 能保存权重吗？**

不能。`serialize` 恒返回 `"{}"`，权重只存在于 `Parameter`，结构超参只在 `setup` 生效，持久化走 checkpoint 路径，见 [../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)。

**参数梯度会自动清零吗？**

不会。`add_grad_inplace` 纯累积，每个 batch 的梯度加到上一次之上。清零用 `Parameter::zero_grad`，注意其语义细节见 [../basic/parameter.md](../basic/parameter.md)。

## 8. GPU 前向/反向通道

### 8.1 入口与继承

`AttentionOperator` 多继承 `OperatorBase + gpu::GpuOperator`：

| 钩子 | 行为 |
|---|---|
| `supports_gpu()` | 恒 `true`（核可用性由 `gpu_kernel_supported()` 按结构参数判断） |
| `forward_device(in)` | `run_gpu_forward` → 成功返回 GPU 结果；失败 `note_gpu_fallback` + CPU `forward` |
| `forward_gpu_impl` | 全链 GPU 前向（QKV/输出投影 dense GEMM + scores/softmax/context 专属 kernel） |
| `backward_gpu_tensor` | 全链 GPU 反向（dX 不出 GPU；4 参数梯度写 pending） |
| `warm_prologue_params` | 批前 `ensure_params_on_gpu`（version 未变零字节） |
| `flush_param_grads_to_parameters` | 批尾下载 4 个 pending 并 `add_grad_inplace` |
| `collect/finish_pending_param_grads` | N3 全网 multi 下载协作 |
| `clear_pending_param_grads` | 失败回退前丢弃 pending（防双重累加） |
| `sync_cpu_backward_cache_from_gpu` | CPU 回退时下载 GPU 中间量重建 `cached_x_/q_/k_/v_/attn_/merged_` |

### 8.2 守卫清单（失败 → `forward_device` 回退 CPU / `backward_gpu_tensor` 交调用方回退）

**前向 `forward_gpu_impl`**：

1. GPU 上下文可用
2. 输入带 3D shape `[B,T,C]`，`C==embed_dim`，`element_count==B*T*C`
3. 存储精度 ∈ {fp32, fp16}（fp16 走 packed 路线 A 变体；中间缓存 dtype 单轴=输入）
4. `ensure_params_on_gpu` 成功
5. 训练态 dropout：CPU 生成掩码（`mt19937(0)`）→ 分配/上传 `gpu_mask_cache_`（恒 fp32 plain）失败则回退

**反向 `backward_gpu_tensor`**：

1. GPU 上下文可用
2. `grad_output` 持有效 GPU 缓冲且非空
3. `gpu_input_cache_` + `gpu_qkv_cache_` + `gpu_attn_cache_` + `gpu_merged_cache_` 齐全
4. 梯度元素数与 embed_dim / 前向缓存一致；`B*T` 可从输入 shape 恢复
5. dtype 单轴：`grad_output` 与前向输入/中间缓存同轴（fp32 或 fp16）
6. 训练态 dropout 需 `gpu_mask_cache_` 有缓冲（正常由前向建立，缺失防御回退）

### 8.3 Kernel 列表与映射

着色器头：`include/AI/neural_network/gpu/shaders/attention_shader.h`（GLSL + HLSL；每 kernel 另有 `_fp16_*` packed 路线 A 变体）。

| Kernel | 阶段 | 绑定 | 语义 |
|---|---|---|---|
| `k_dense_forward_*`（复用 dense） | 前向 | X/W/b/Y | QKV 投影与输出投影：`Y = X@W^T+b`，batch=`B*T`；fp16 走 dense 已有 packed/native 变体 |
| `k_attn_scores_*` | 前向 | qkv, scores | `S[b,h,t,t']=scale·Σ_d Q·K`，scale=`1/sqrt(hd)` |
| `k_attn_softmax_*` | 前向 | scores, attn | 行 softmax，**减 max 数值稳定**（与 CPU 对齐） |
| `k_attn_mask_mul_*`（dropout） | 前向 | A, mask, A_drop | `A_drop = A ⊙ m`；mask 恒 fp32 plain，act 随 dtype；A_drop 写 scores 槽，attn 缓存保留纯 A |
| `k_attn_context_*` | 前向 | attn/A_drop, qkv, merged | `M[b,t,h·hd+d]=Σ A·V`，直接写合并头布局 |
| `k_dense_backward_input_*`（复用） | 反向 | dY, W → dX | `dMerged=dOut@W_out`；`dX=dQKV@W_qkv` |
| `k_attn_bwd_dctx_scatter_*` | 反向 | dMerged, dCtx | 通道布局 → 多头视图 |
| `k_attn_bwd_dattn_*` | 反向 | dCtx, qkv, dAttn | `dA=dCtx@V^T` |
| `k_attn_mask_mul_*`（dropout） | 反向 | dA, mask, dA | 原地 `dA ⊙ m` 后进 dsoftmax |
| `k_attn_bwd_dv_*` | 反向 | attn, dCtx, dV | `dV=A^T@dCtx`（读纯 A） |
| `k_attn_bwd_dsoftmax_*` | 反向 | attn, dAttn(·m), dScores | `dS=scale·A⊙(dA−Σ(A⊙dA))` |
| `k_attn_bwd_dq_*` | 反向 | dScores, qkv, dQ | `dQ=dS@K` |
| `k_attn_bwd_dk_*` | 反向 | dScores, qkv, dK | `dK=dS^T@Q` |
| `k_attn_bwd_scatter_dqkv_*` | 反向 | dQ/dK/dV, dQKV | 多头 → 通道段拼接 |
| `k_dense_backward_weight_*`（复用） | 反向 | dY, X → dW | `dW_qkv=dQKV^T@X`；`dW_out=Merged^T@dOut`；dW 恒 fp32 plain |
| `k_dense_backward_bias_*`（复用） | 反向 | dY → db | `db_qkv=sum dQKV`；`db_out=sum dOut`；db 恒 fp32 plain |

多头 reshape 在 scores/context/scatter kernel 内按 `feat=h·hd+d` 隐式完成，无独立 permute kernel。

### 8.4 权重驻留与 pending 生命周期

**`ensure_params_on_gpu(layout, dtype)`**：四参数（qkv_w/qkv_b/out_w/out_b）版本联合键；version/尺寸/dtype 未变则零重传。`warm_prologue_params` 在批前调用。

**pending（T-P1B）**：

```
backward_gpu_tensor 成功末尾：
  gpu_pending_dwqkv_ / dbqkv_ / dwo_ / dbo_ ← move；has_pending_ = true
  （批内禁止 download）

批尾 Epilogue：
  flush_param_grads_to_parameters() → 逐个 download → finish(true)
  collect_pending → 4 指针 → 全网 multi download → finish(ok)

失败回退：
  clear_pending_param_grads() 在 GPU 失败、调用方回退 CPU 之前调用
  （防「GPU 已 pending + CPU 再 add_grad」双重累加）
```

### 8.5 `sync_cpu_backward_cache_from_gpu`

GPU 前向不填 `cached_q_/k_/v_/attn_/merged_`（仅 `cached_x_` 在 from_cpu 时免费拷贝）。CPU 回退时：

1. 下载 `gpu_input_cache_` / `gpu_qkv_cache_` / `gpu_attn_cache_` / `gpu_merged_cache_`
2. 由 QKV 按 `feat=h·hd+d` 重建多头 q/k/v
3. 原样拷贝 attn / merged / x；`cached_mask_` 优先保留前向已生成的掩码，必要时从 `gpu_mask_cache_` 下载一次，无 GPU 掩码则清空

### 8.6 数学等价性（与 CPU 对齐）

| 步骤 | CPU | GPU | 等价性 |
|---|---|---|---|
| QKV/输出投影 | `core::gemm` + 转置 | dense `Y=X@W^T+b` | 同一公式；W 行主序 `[out,in]` 与 dense 约定一致 |
| scores | gemm 后乘 scale | kernel 内 `scale·Σ Q·K` | 乘法结合律；`scale=1/sqrt(hd)` 同源 |
| softmax | 减 max → exp → 归一 | 同结构（k_attn_softmax） | 逐 token 对齐；GPU 用 `inversesqrt` |
| context | `A@v` 后 scatter | kernel 直写 `merged[t,h·hd+d]` | 同一索引公式 |
| dS | `A⊙(dA−dot)·scale` | `k_attn_bwd_dsoftmax` | 同式；训练 dropout 时 dA 先原地乘 mask（与 CPU 同 RNG 掩码） |
| dQ/dK/dV | gemm + 转置 | 四个 attention kernel | 矩阵乘定义一致 |
| 参数梯度 | 累积批 | dense bwd_weight/bias（batch=`B*T`） | sum_batch 口径一致；dW/db 恒 fp32 |

浮点求和顺序可能造成 ULP 级差异。fp16 存储为路线 A（读写 packed half、累加 float）；dropout 掩码与 CPU 共用 `std::mt19937 rng(0)` 同一生成序列，mask 元素位级一致。

### 8.7 已知边界与残余回退点

- `sync` 重建 CPU 头视图为 O(B·T·E) 下载+拷贝，仅在真正 CPU 回退时发生一次。
- **无**因 fp16 / 训练态 dropout 的强制回退。GPU 路径覆盖：fp32、fp16 packed、训练态 dropout（CPU 生成掩码 + GPU 乘）。
- 仍可能触发的通用回退：GPU 上下文不可用、形状/dtype 单轴不一致、缓冲分配/上传失败、dropout 前向未建立掩码缓存时的反向防御。

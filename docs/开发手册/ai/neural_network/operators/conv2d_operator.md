# conv2d_operator

> 模块文件：include/AI/neural_network/operators/conv2d_operator.h（声明）+ src/AI/neural_network/operators/conv2d_operator.cpp（实现）
> 职责：正方形卷积核的 2D 卷积算子，CPU 走 im2col + core::gemm，GPU 走 conv2d shader 或 im2col+GEMM shader 快路径，带 weight/bias 两个可训练参数。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../basic/parameter.md](../basic/parameter.md)、[../core/gemm.md](../core/gemm.md)、[../gpu/shaders/conv2d_shader.md](../gpu/shaders/conv2d_shader.md)、[../gpu/shaders/conv2d_gemm_shader.md](../gpu/shaders/conv2d_gemm_shader.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

Conv2dOperator 是带权算子，权重 `[out_channels, in_channels*k*k]`、偏置 `[out_channels]`，卷积只支持正方形核。输入输出接受 4D `[N,C,H,W]`，3D `[C,H,W]` 视作 N=1 并在输出 squeeze 回 3D。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| im2col / col2im 与卷积数学 | 本模块 | 静态辅助函数 + core::gemm |
| 权重容器与梯度累积 | [../basic/parameter.md](../basic/parameter.md) | `add_grad_inplace` 纯累积 |
| GPU 卷积核 | [../gpu/shaders/conv2d_shader.md](../gpu/shaders/conv2d_shader.md) | `k_conv2d_forward/backward_*` |
| GPU im2col+GEMM 核 | [../gpu/shaders/conv2d_gemm_shader.md](../gpu/shaders/conv2d_gemm_shader.md) | 大输入时的 GEMM 前向路径 |

设计要点：

1. 卷积实现为 im2col + `core::gemm`，反向算 dw/dx 后 col2im 还原 dx。
2. 权重 GPU 驻留按 `Parameter::version` 判脏，optimizer step 后重传一次，未变时零传输。
3. 参数梯度纯累积，不除 batch。
4. 可选 `bias_init`（如 YOLOv8 分类头 -4.595），由 `OperatorConfig::has_bias_init` 驱动。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/conv2d_operator.h"
```

头文件内部引入树：

```text
conv2d_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase / OperatorConfig
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/basic/parameter.h"    → Parameter
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / GpuTensor / ComputeInput / ComputeOutput
└── #include <vector> <random>
```

实现文件追加引入：

```text
conv2d_operator.cpp
├── #include "AI/neural_network/operators/conv2d_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/core/gemm.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/gpu/shaders/conv2d_shader.h"
├── #include "AI/neural_network/gpu/shaders/conv2d_gemm_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
└── #include <cmath> <any> <random> <cstring> <string>
```

链接目标为静态库 `mylib_ai_neural_network`，GEMM 依赖见 [../core/gemm.md](../core/gemm.md)。

## 3. 类型定义

本模块不定义独立类型。`setup` 配置键：

| 键 | 期望类型 | 缺省 | 说明 |
|---|---|---|---|
| `in_channels` | `size_t` / `double` / `float` | 0 | 输入通道数，0 报错 |
| `out_channels` | 同上 | 0 | 输出通道数，0 报错 |
| `kernel_size` | 同上 | 0 | 正方形核边长，0 报错 |
| `stride` | 同上 | 1 | 步长，0 报错 |
| `padding` | 同上 | 0 | 单边零填充 |

`OperatorConfig::has_bias_init` 为真时记录 `bias_init_value`，供 `init_params` 填偏置；JSON 配置层没有该字段映射，见 [../config/config_parser.md](../config/config_parser.md)。

结构访问器：`get_in_channels()` / `get_out_channels()` / `get_kernel_size()` / `get_stride()` / `get_padding()`，供融合算子读取卷积结构。

## 4. API 参考

### 4.1 构造与 setup

```cpp
Conv2dOperator();
Conv2dOperator(size_t in_channels, size_t out_channels,
               size_t kernel_size, size_t stride, size_t padding);
mylib::result<void> setup(const OperatorConfig& config);
```

`setup` 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| in/out/kernel 任一为 0 | `invalid_argument` | Conv2dOperator::setup: 缺少有效的 in_channels/out_channels/kernel_size |
| stride 为 0 | `invalid_argument` | Conv2dOperator::setup: stride 不能为 0 |

成功时 `allocate_params` 分配权重与偏置并重建 `parameters_`。

> ⚠️ `setup` 与带参构造都重新分配参数张量，重复调用丢弃已训练权重。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

| 参数 | 说明 |
|---|---|
| `input` | 4D `[N,C,H,W]` 或 3D `[C,H,W]`（视作 N=1） |

输出形状 `[N, out, Hout, Wout]`，`Hout = (H + 2p - k) / s + 1`，3D 输入输出 squeeze 回 3D。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 未 setup | `invalid_argument` | Conv2dOperator::forward: 算子未配置结构参数 |
| 布局断言失败 | 透传 `check_layout` 错误 | 消息来自 `check_layout` |
| rank 非 3/4 | `invalid_argument` | Conv2dOperator::forward: 输入须为 4D [N,C,H,W] 或 3D [C,H,W] |
| 通道数不匹配 | `invalid_argument` | Conv2dOperator::forward: 输入通道数不匹配 |
| Hout/Wout ≤ 0 | `invalid_argument` | Conv2dOperator::forward: 输出尺寸非法 |
| gemm 失败 | `invalid_argument` | Conv2dOperator::forward: gemm 失败: + gemm 错误消息 |

处理流程（与实现一致）：

1. 校验结构、布局与形状，算输出空间尺寸。
2. 缓存 `cached_input_`、`cached_batch_n_`、`out_h_` / `out_w_`，分配 `cached_col_`（`N * C*k*k * Hout*Wout`）。
3. 逐样本 im2col 展开列矩阵，`memcpy` 进 `cached_col_` 对应段。
4. `core::gemm(M=out, K=C*k*k, N=Hout*Wout)` 得 `out = W * col`，加偏置。
5. 拼出 `[N, out, Hout, Wout]` 输出，3D 输入则 squeeze。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

梯度接受 4D `[N, out, Hout, Wout]` 或 3D `[out, Hout, Wout]`（向后兼容）。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 缺前向缓存 | `unavailable` | Conv2dOperator::backward: 缺少前向缓存（cached_input_/cached_col_），无法反向 |
| 3D 梯度形状不匹配 | `invalid_argument` | Conv2dOperator::backward: 3D 梯度形状不匹配 |
| 4D 梯度形状不匹配 | `invalid_argument` | Conv2dOperator::backward: 4D 梯度形状不匹配 |
| dw gemm 失败 | `invalid_argument` | Conv2dOperator::backward: gemm(dw) 失败: + gemm 错误消息 |
| dx gemm 失败 | `invalid_argument` | Conv2dOperator::backward: gemm(dx) 失败: + gemm 错误消息 |

处理流程（与实现一致）：

1. 校验 `cached_input_` 与 `cached_col_` 存在，校验梯度形状与 `out_h_` / `out_w_`。
2. 逐样本累加 `db = Σ grad`，`dw = grad * col^T`，`dx_col = W^T * grad`。
3. col2im 把 `dx_col` 还原成输入形状梯度。
4. `add_grad_inplace` 累积 `total_dw` / `total_db` 到参数，返回 dx。

> ⚠️ 参数梯度纯累积，不除 batch。多次 backward 之间若不 `zero_grad`，梯度会叠在一起。

### 4.4 parameters / init_params / 序列化

```cpp
const std::vector<Parameter*>& parameters() override;   // weight、bias
std::string type() const override;                       // "conv2d"
mylib::result<void> init_params(std::mt19937& rng) override;
mylib::result<std::string> serialize() const override;   // 恒 "{}"
mylib::result<void> deserialize(const std::string&) override; // 恒成功
```

`init_params` 未配置返回 `invalid_argument`（"Conv2dOperator::init_params: 算子未配置"）。权重用 He 初始化 `std = sqrt(2 / (in*k*k))`，随机源取入参 rng；偏置填 `bias_init_value_`（`has_bias_init_` 为真）否则填 0。

### 4.5 GPU 快路径

```cpp
bool supports_gpu() const override { return true; }
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
void warm_prologue_params(LayoutKind layout) override;
void flush_param_grads_to_parameters() override;
void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
void finish_pending_param_grads(bool ok) override;
void clear_pending_param_grads() override;
bool sync_cpu_backward_cache_from_gpu() override;
void invalidate_gpu_param_cache();
```

`forward_device` 先走 `gpu::GpuOperator::run_gpu_forward`，成功返回 GPU 结果；失败且 `in.has_cpu()` 时经 `diagnostics::note_gpu_fallback` 记账（消息含目标设备与 GPU 失败原因）后调 CPU `forward`；无 CPU 输入返回 `internal_error`（"Conv2d GPU 回退缺少 CPU 输入"）。

GPU 前向两个实现：`forward_gpu_impl` 走 [../gpu/shaders/conv2d_shader.md](../gpu/shaders/conv2d_shader.md) 的直接卷积核，`forward_gpu_gemm_impl` 走 [../gpu/shaders/conv2d_gemm_shader.md](../gpu/shaders/conv2d_gemm_shader.md) 的 im2col+tiled GEMM（大输入）。典型失败点：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 上下文不可用 | `unavailable` | GPU 上下文不可用 |
| 无法推算输入空间尺寸 | `invalid_argument` | Conv2d GPU: 无法推算输入空间尺寸 |
| 输出尺寸非法 | `invalid_argument` | Conv2d GPU: 输出尺寸非法 |
| 权重驻留分配/上传失败 | `internal_error` | `ctx.last_error()` |
| 着色器设置 / 描述符集 / 调度失败 | `internal_error` | 设置 Conv2d 着色器失败 / 创建 Conv2d 描述符集失败 / Conv2d GPU 调度失败: … |
| im2col / GEMM 阶段失败 | `internal_error` | im2col 着色器设置失败 / im2col 调度失败 / GEMM 着色器设置失败 / GEMM 调度失败 |
| backward 各阶段失败 | `internal_error` | backward grad_input / grad_weights / grad_bias 的分配、着色器、调度失败 |

`backward_gpu_tensor` 是 3 步 dispatch：`k_conv2d_backward_input` → `k_conv2d_backward_weight` → `k_conv2d_backward_bias`，dX 全程不出 GPU。参数梯度写 `gpu_pending_dw_` / `gpu_pending_db_` scratch，批尾由 `flush_param_grads_to_parameters` 或 `collect_pending_param_grads` + `finish_pending_param_grads` 读回累加，失败或回退前 `clear_pending_param_grads` 丢弃防双重累加。

`ensure_params_on_gpu(layout, dtype)` 按 `gamma` 式版本判脏：版本、尺寸、布局、存储精度都未变时零重传；optimizer step 触发 `Parameter::version` 递增后下一前向重传一次。dtype 跟链路精度（fp16 轨缓存 packed half，主权重仍 fp32）。权重被绕过 `Parameter::dec_inplace` 直接改写后必须调 `invalidate_gpu_param_cache()`。

`sync_cpu_backward_cache_from_gpu` 从 GPU 输入缓存下载并 `build_cached_col_` 重建 im2col 列缓存，供回退 CPU backward 使用。

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| setup / forward / backward 形状与结构校验 | `invalid_argument` |
| backward 缺前向缓存 | `unavailable` |
| GPU 上下文不可用 | `unavailable` |
| GPU 分配、上传、着色器、描述符、调度失败 | `internal_error` |
| GPU 回退缺 CPU 输入 | `internal_error` |
| serialize / deserialize | 无失败路径 |

### 5.2 形状约定

| 项 | 约定 |
|---|---|
| 权重 | `[out_channels, in_channels*k*k]` |
| 偏置 | `[out_channels]` |
| 输出空间 | `Hout = (H + 2p - k) / s + 1`，`Wout` 同式 |
| 3D 输入 | 视作 N=1，输出 squeeze 回 3D |
| 反向缓存 | `cached_input_` + `cached_col_`（`N * C*k*k * Hout*Wout`） |

### 5.3 GPU 权重驻留

| 事件 | 行为 |
|---|---|
| 首次前向 / 缓存失效 | 分配并上传一次，计 `note_weight_reupload` |
| optimizer step | `version++`，下一前向重传 |
| 多步无更新 | 零重传复用 |
| 外部直接改权重 | 必须 `invalidate_gpu_param_cache()` |

batching 期间的上传字节计入 `diagnostics::note_batch_io("weight_upload", …)`。

### 5.4 并发与内存

结构参数与缓存都是实例成员，单实例不支持并发 forward/backward 交错。`cached_col_` 是最大的 CPU 侧内存占用，量级 `N * C*k*k * Hout*Wout` 个 float。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 典型前反向

```cpp
#include "AI/neural_network/operators/conv2d_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    // ① 3 进 8 出，3x3 核，stride 1，padding 1
    AI::neural_network::operators::Conv2dOperator conv(3, 8, 3, 1, 1);
    std::mt19937 rng(0);
    if (!conv.init_params(rng).success) return 1;

    // ② 前向：[1,3,16,16] → [1,8,16,16]
    Tensor x({1, 3, 16, 16});
    std::fill(x.values().begin(), x.values().end(), 0.1f);
    auto fr = conv.forward(x);
    if (!fr.success) return 1;

    // ③ 反向：梯度同输出形状
    Tensor g(fr.value().shape());
    std::fill(g.values().begin(), g.values().end(), 1.0f);
    auto br = conv.backward(g);
    return br.success ? 0 : 1;
}
```

### 6.2 bias_init 用法

```cpp
AI::neural_network::core::OperatorConfig cfg;
cfg.params["in_channels"]  = static_cast<size_t>(64);
cfg.params["out_channels"] = static_cast<size_t>(80);
cfg.params["kernel_size"]  = 1;
cfg.params["stride"]       = 1;
cfg.params["padding"]      = 0;
cfg.has_bias_init = true;      // YOLOv8 分类头
cfg.bias_init_value = -4.595f;
conv.setup(cfg);
conv.init_params(rng);         // 偏置全填 -4.595
```

### 6.3 错误处理范式

```cpp
auto br = conv.backward(g);
if (!br.success) {
    switch (br.error) {
        case mylib::error_code::unavailable:
            // 没有 forward 缓存，先 forward
            break;
        case mylib::error_code::invalid_argument:
            // 梯度形状与 out_h_/out_w_ 不匹配
            break;
        default:
            break;
    }
}
```

## 7. 常见问题

**backward 报 `unavailable`？**

CPU 反向依赖 `cached_input_` 与 `cached_col_`，必须先成功 forward。GPU 前向后回退 CPU 反向前，`sync_cpu_backward_cache_from_gpu` 会重建这两个缓存。

**权重改了 GPU 上还是旧值？**

GPU 权重驻留按 `Parameter::version` 判脏。绕过 `Parameter::dec_inplace` 直接改权重数据后要调 `invalidate_gpu_param_cache()`，否则下一前向复用旧驻留。

**偏置默认是 0 吗？**

是。只有 `OperatorConfig::has_bias_init` 为真时 `init_params` 才填 `bias_init_value`，如 YOLOv8 分类头的 -4.595。

**3D 输入输出是什么形状？**

3D `[C,H,W]` 视作 N=1，输出 squeeze 回 `[Cout,Hout,Wout]`。backward 同样接受 3D 梯度。

**参数梯度会除以 batch 吗？**

不会。dw/db 是纯累积，batch 归一化由训练器处理。

**GPU 前向失败会丢结果吗？**

不会。`forward_device` 在 GPU 失败后只要 `in` 携带 CPU 数据就回退 CPU forward，并记 `diagnostics::note_gpu_fallback`。无 CPU 输入时才报 `internal_error`。

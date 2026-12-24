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

T2（2026-12-19）：fp32 + DX12 的反向 dX/dW 走新的分块 GEMM 内核（环境变量 `MYLIB_V3_CONV_BWD_GEMM`，缺省开；`0` 回退旧逐元素/组归约内核）。dX 为 `col_dy` 构造 + 32x32 分块 GEMM（权重按原生 `[OC][IC][K][K]` 转置读取），仅 `IC >= 32` 时启用；dW 为 32x32 分块 GEMM + 空间 split-K（partial 缓冲 + reduce 按 split 升序求和），仅 `OC*IC*K*K >= 1024` 时启用；不满足门槛的组合与 fp16/GL 保持旧内核。db 仍走既有并行内核（`MYLIB_V3_CONV_BWD_PARALLEL`）。新内核 K 方向累加序与旧内核一致，但分方向不同：dX 沿 `oc->ky->kx` 升序（`col_dy` 行序 OC*K*K，GEMM 沿 K 维）；dW 沿 `b->oh->ow` 升序（空间 split 后由 reduce 按 split 升序合并）；跨 split 合并会带来既有容差内差异。
T9（2026-12-20）：1x1 卷积反向新增直达路径与 dW/db 融合（见 §5.8）。dX 对 `k=1,S=1,P=0` 直接读 dy 做 32x32 分块 GEMM，免 col 物化；dW 对 `k=1` 绕过 `OC*IC*K*K>=1024` 规模门槛走 GEMM（非 1x1 仍守门槛）；dW GEMM 链顺带产出 db，省去独立 db dispatch。三开关缺省开、`0` 回退，详见 §5.8 开关表。
GPU forward（direct 与 GEMM 两路）不再预填 CPU 反向缓存（`cached_input_`/`cached_col_`）：旧实现会在入口卷积上传后立即做一次 CPU im2col（640 图实测约 85 ms/epoch），而 GPU backward 成功时不消费该缓存。改为一律清空，只有真正回退 CPU backward 时才由 `sync_cpu_backward_cache_from_gpu` 下载重建。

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

结构参数与缓存都是实例成员，单实例不支持并发 forward/backward 交错。`cached_col_` 是最大的 CPU 侧内存占用，量级 `N * C*k*k * Hout*Wout` 个 float；P2-D ON 轨该缓存改存 packed half 字并真释放 fp32 数据，**收益窗口 =「前向完成 → backward 开始」的驻留期**（col 4E_col→2E_col，省一半）；backward 期间（P2-E 之前的口径）会 unpack 出瞬态 fp32 col 缓冲（4E_col）——P2-E f16_route 生效时该瞬态消失（§5.6，换成 half 域 colT 缓冲 2E_col），回退/OFF 轨仍为 4E_col。

### 5.5 P2-D：CPU 反向缓存 half 存储

> 方案：`docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` §5.4 P2-D。
> 门控：`compute::compute_context::instance().fp16_storage()`（`TrainConfig::autocast` 经 `precision_scope` 置位，C1b 零新增配置键）；成员标记 `cache_half_` 在**每个填充点**（CPU forward、两处 GPU forward 填充、`sync_cpu_backward_cache_from_gpu`）重置，backward 读取点按标记走（scope 可能已析构）。转换单源见 [../core/fp16.md](../core/fp16.md) §3.7/§3.8/§8。

**约定（存储 half、计算 fp32——路线 A 同构 C4）**：ON 轨只 half 化 `cached_col_`（im2col 列缓存，CPU backward 唯一数据源、最大缓冲）——`p2d_pack`（= `pack_half2x16_fast`，F16C 可用走 F16C）打包为 packed half 字后**真释放** fp32 数据（置空赋值归还容量；`clear()` 只置 size=0 不还容量，不释放——修复轮 F-1 修正）；backward 入口 `p2d_unpack` 到 fp32 临时缓冲后 GEMM/colT/db 全 fp32 计算。

**收益边界（如实，修复轮 F-1 更正；P2-E §5.6 增补）**：收益窗口 =「前向完成 → backward 开始」的驻留期——`cached_col_` 从 4·E_col 降到 2·E_col（省一半，E_col = N·C·k²·Hout·Wout）；`cached_input_` 仍占 4·E_in（不 half 化）。**回退/OFF 轨的 backward 窗口内仍有瞬态 `col_fp32` unpack 缓冲（4·E_col），backward 期间峰值可能仍高于 OFF 轨**——P2-D 的收益是驻留窗口期的带宽/容量节省；backward 峰值削减由 §5.6 的 P2-E f16_route 兑现（仅 native 档位）。

**范围裁决（如实）**：

| 缓存 | 是否 half 化 | 原因 |
|---|---|---|
| `cached_col_` | ✅ 是 | CPU backward 唯一数据源、最大缓冲；pack 后**真释放** fp32（置空赋值归还容量）⇒ 驻留期 4E_col→2E_col 省一半（窗口=前向完成到 backward 开始；backward 内仍有瞬态 unpack fp32 缓冲，见上「收益边界」） |
| `cached_input_` | ❌ 否 | fp32 数据是 im2col 重建源（`build_cached_col_`）与 GPU 重传源（backward GPU `upload`），Tensor 无「保形状释数据」机制 ⇒ 保留 fp32、不存 words（words 会是纯开销） |
| `dy`（`grad_output`） | ❌ 否 | backward 瞬态入参、非算子自有缓存，无持久缓冲可 half 化；round-trip 仿真不省内存且仅注入舍入误差 ⇒ 恒 fp32 参与 |

**OFF 轨（`fp16_storage=false` 缺省）**：`cache_half_` 恒 false，half 字恒空，pack/unpack 整段不进，backward 直取 fp32 `cached_col_`，与改前逐位一致（C1）。backward 越界守卫放宽为「`cached_input_` 非空 且（`cached_col_` 非空 或 `cached_col_words_` 非空）」——ON 轨 `cached_col_` fp32 已释放，判据认 half 字；OFF 轨 half 字恒空，判据等价改前。

**门控落点（全部受 `cache_half_` 护住）**：CPU forward 填充点、两处 GPU forward 填充点（`forward_gpu_impl` / `forward_gpu_gemm_impl` 的 `build_cached_col_` 前）、`build_cached_col_`（pack+释放）、`sync_cpu_backward_cache_from_gpu`、backward unpack 入口。GPU 无 host 镜像分支同时清 `cached_col_words_` 并置 `cache_half_=false` 防陈旧。

**验证**：`tests/ai/neural_network/test_conv2d_half_cache.cpp`（登记于 `tests/ai/neural_network/CMakeLists.txt` 尾部）——ON 轨前向/dX/dB 与 fp32 逐位相同（dX/dB 不触 col）、仅 dW 受 col half-ulp 包络；OFF 轨与朴素 fp32 参考紧容差一致 + 确定性。GPU 生产链路（sync 下载 / GPU 填充点）本机无显示环境无法单测，见检查点登记。

### 5.6 P2-E：dW 的 half 操作数 GEMM 路线（f16_route）

> 方案：`docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` §5.5 P2-E；GEMM 侧入口/分派/回退契约见 [../core/gemm.md](../core/gemm.md) §4.7/§5.6。

ON 轨（`cache_half_`）且 `core::gemm_f16_native_available()`（AVX-512 档位，env `MYLIB_GEMM_F16` 故障回退）时，backward dW 改走 `core::gemm_mt_f16`：colT 在 **half 域转置**（packed 字按元素索引读，样本基址 `n*col_size` 可奇；写入 `colT_words` [col_spatial, K]），GEMM B 侧直接消费 half 字（内核流式转换 + fp32 FMA），**不再 unpack `col_fp32`**——backward 窗口瞬态由 4·E_col（col_fp32）+ 4·E_col（fp32 colT）降为 2·E_col（half colT）。

- **dY 边界不变（裁决③ / C2）**：`gemm_f16` 的 A 侧恒 fp32——dY 不做任何 half 转换（连瞬态寄存器转换也没有），P2-D「dy 不进 half」裁决与 loss fp32 面（C2）零触碰。
- **dW 位级不变**：f16_route 与 P2-D unpack+fp32 路径位级一致（gemm.md §5.6 构造性论证 + test_gemm_f16 对拍），P2-D dW half-ulp 包络零风险（回归 4/4 绿）。
- **回退与 OFF 轨**：无 AVX-512 / env 关断 / `autocast=0` 时 `f16_route` 恒 false，走 P2-D unpack+fp32 / 原 fp32 路径（C1）。
- **dX 不接**：`grad_col = Wᵀ·dy` 的操作数是权重与 dY（均无 half 存储），half 路线无收益且引入权重/dY 量化，保持 fp32 `gemm_mt` 不动。

### 5.7 T4b/T4c：算子内多线程内核（按输出空间列切分）+ 宽度决策器

> 方案：`docs/compose/plans/2026-11-01-infer-v1v2-parallel-and-onnx-protocol.md` §6 T4b / T4c。
> 公共块执行器：[../core/intraop_parallel.md](../core/intraop_parallel.md)（`core::run_intraop_blocks`）。
> 宽度决策器（T4c 取代静态阈值）：[../core/intraop_scheduler.md](../core/intraop_scheduler.md)。

**触发条件**：`core::intraop_subtasks() > 1`。该值是**线程局部**提示，由 V2 帧执行器按
`DAGNode::num_subtasks` 用 `core::intraop_subtask_scope` 包住节点 forward（`src/AI/neural_network/inference/parallel_inference_engine.cpp:383`）；
V1 推理链与训练链缺省 0 ⇒ 本段整段不进，**零开销、零行为变化**（C1）。

**切分方式**（`src/AI/neural_network/operators/conv2d_operator.cpp:85-290` 论证 + 内核）：

**T4 起：切「列单元」，不再切「行单元」。** 每个样本的 `out_spatial = Hout·Wout` 个输出
空间列按「16 列 tile + 尾部单列」展开成 `units_per_sample = ntiles + tail` 个**列单元**：

```cpp
tail   = out_spatial % 16;          // 尾部单列数（每列 1 个单元）
nvec   = out_spatial - tail;        // 16 的整数倍前缀
ntiles = nvec / 16;                 // 16 列 tile 数（每 tile 1 个单元）
units  = N * (ntiles + tail);       // 全局单元数（N 个样本各一份）

// 样本内单元号 u → 起始列（u == units_per_sample 是合法右端点 ⇒ out_spatial）
j0(u) = (u < ntiles) ? u * 16 : nvec + (u - ntiles);
```

块 = 一段连续单元；块内按「样本内单元区间 `[us0, us1)` ⇒ 列区间
`[j0(us0), j0(us1))`」在多样本间逐段展开（`conv_col_block` 的 `n = u / ups`、
`us = u % ups`；N == 1 时退化为单样本同口径）。每个块在自己的列区间内完成
im2col → GEMM → +bias 三段（`conv_col_slice(c, n, j0, ncols)`），块间列区间互不重叠
⇒ 无共享写、无归约、无汇总步骤。

**为什么必须按 16 列 tile 切（T4 病根 + 修法）**：`gemm` 的列（N 维）路径分两类 ——
整 16 列走 AVX 微核 FMA 链、尾部 < 16 列走标量余数。T4b 的旧切法是「行单元」（每单元
= 一整行 `Wout` 列），块首列 `j0 = oh0·Wout`；而 `Wout = 40 / 20 / 10 / 5`（640/320/160
各 stage）**永远不是 16 的倍数** ⇒ 同一列在算子内并行与整段 gemm 里落到**不同微核
路径** ⇒ 1~3 ULP 差异 ⇒ `memcmp` 位级门过不去。这正是 **2026-11-15 关闭
`inline_intraop`（V3 内联算子内并行）的原因**。按 tile 切后：

| 块的列区间形态 | 块内列分类 | 与整段 gemm |
|---|---|---|
| 全在 tile 区（`[16a, 16b)`） | 整段向量微核 | 逐列同路径 |
| 跨 tile 区与尾部（长度 `16k + r`） | 前 `16k` 列向量 + 末 `r` 列标量 | 同上（尾部本来就是标量） |
| 全在尾部（长度 < 16） | 全标量 | 与整段 gemm 的尾列逐列同序 |

⇒ 每列的「向量/标量」归属与整段 gemm 完全一致，逐位相等（`memcmp == 0`），
**不是** ≤1e-5 之类容差。此口径与 v3 块内核（`src/AI/neural_network/v3/run/executor.cpp`
的 `tail/ntiles/units` + `conv_col_chunk`，早已实测 `memcmp = 0`）同源同式。

位级门 = `test_intra_op_parallel` 在 `inline_intraop` 开/关两态 **`memcmp==0`**（不是
「误差在容差内」），并附连跑三次归一化输出 SHA256 相同。依据：
[../v3/parity.md](../v3/parity.md):149。

> 为什么能重新打开 `inline_intraop`：`inline_intraop` 关的是「V3 单帧内联路径下仍允许
> 算子内并行」。它当初被关是因为上述非确定性（同一输入两次跑出 1~3 ULP 的差异，跨臂
> 对拍会偶发失败），而不是性能问题。T4 把块界钉到 16 列口径后，非确定性根因消失
> （`test_intra_op_parallel` 连跑 3 次、6 个 hint 档 × 6 个形状全部 `max_abs=0`），
> ⇒ 位级障碍已移除（**但「可以恢复」≠「已恢复」**：`SessionOptions::inline_intraop`
> 缺省仍为 `false`，用户 2026-11-22 已裁定**不翻缺省**，demo 的 CPU 臂显式开；翻缺省
> 须另立裁定 + 全量回归）。依据：[../v3/parity.md](../v3/parity.md):242、:249、:324、
> [../v3/executor.md](../v3/executor.md):97。

**im2col 改列区间后的运算顺序**：`conv_col_slice` 的 im2col 改为按「行段」遍历列区间
（段 = 同一 `oh` 内一段连续 `ow`，除法只在段边界发生），写入的值与整段 im2col 逐元素
相同（同一 `im_h/im_w` 判据、同一 zero-fill 语义），只是跳过区间外的列 ⇒ 纯拷贝/置零，
**不引入任何浮点运算**；GEMM 与 +bias 的浮点运算与顺序由与单线程**同一份**
`gemm_with_impl` 内核决定 ⇒ 位级一致。

**切几块 / 要不要并行（T4c：静态阈值已删除）**：由决策器给出，接线在 `forward()` 的
`intraop_hint > 1` 段：

| 步骤 | 位置 | 含义 |
|---|---|---|
| `conv_col_layout` | `forward()` / `begin_forward_async()` 决策前 | 算出 `tail / nvec / ntiles / units_per_sample`，供决策器算 `total_units`；**块体不重算决策口径**：`conv_col_block` 只按 ctx 已有的 `out_spatial` 调一次 `conv_col_layout` 得到列映射，ctx 里不再透传那 3 个字段 |
| `decide_intraop(wd)` | 同段 | `work_units = N·M·Hout·Wout·K`（MAC 数，口径不变）、`total_units = N·(ntiles+tail)`（**T4 新口径**，见 [../core/intraop_scheduler.md](../core/intraop_scheduler.md) §5.1）、`hint = intraop_subtasks()`；hint <= 1 时**不询问决策器**（零开销面，C1） |
| `sched.blocks >= 2` ⇒ 并行 | `sched.blocks >= 2` 分支 | `run_intraop_decided(sched, block_hint=0, …)`：按列单元切块 + 逐块计时 + 学习实测加速比 |
| 否则 ⇒ 单线程 | 同分支的 `else` | `note_intraop_decision` 记账 → `intraop_serial_timer` 采**真实单线程成本** → `intraop_subtask_scope(0)` 清零提示 → 原单线程路径 |
| 旧静态阈值 | **已删除** | `kConvColMinColsPerBlock = 256` 列与 `choose_intraop_blocks` 调用一并移除 |

> `work_units` 的 MAC 口径**不随单元切法改变**：决策器的 `unit_cost_ns` 是「每单位
> 工作量的实测耗时」，口径一改，历史滑窗样本立刻失真。故 T4 只改 `total_units`。
>
> **方向性提醒**：单元数由行单元改列单元后**并非单向放松**——144 组合中 83 组更松 /
> 49 组更紧（宽图尾列少 ⇒ 单元变多；窄高图 ⇒ 单元变少）⇒ 不得把该改动当作「并行度
> 只增不减」的收益来源；`blocks = min(grain_blocks, width_budget, hint, total_units)`
> 的封顶可能双向变化。依据：[../v3/parity.md](../v3/parity.md):155、
> `src/AI/neural_network/operators/conv2d_operator.cpp:421-438`。

**为什么按空间列（GEMM 的 N 维）切**：推理卷积的 `M = out_channels` 常常只有 16~64，
M 维切分块数被 M 卡死（`gemm_mt` 的行块还受微核 M=8 对齐下限约束）；而空间维动辄上万列。

**累加顺序**：每个输出元素 `(co, j) = Σ_k W[co][k]·col[k][j]`，再 `+ bias[co]`；`k` 的累加
顺序由与单线程**同一份** `gemm_with_impl` 内核决定，块只改「哪些 `j` 在哪个线程算」。
⇒ 与单线程路径**逐位一致**（`test_intra_op_parallel` 用 `memcmp` 钉死，非「误差在容差内」）。

**与 `gemm_mt` 的双重并行（二选一，绝不叠加）**：

- 块数 >= 2：块体以 `block_hint = 0` 运行 ⇒ 块内 `core::gemm()` 走单线程内核，不再二次切 M（`:385`）；
- 块数 == 1（T4c：决策判「不值得并行」）：整段走原单线程路径，拒绝分支用
  `intraop_subtask_scope(0)` **把提示一并清零** ⇒ `gemm_mt` 也不开。
  依据是实测：@160 上「全拒绝但保留 `gemm_mt`」为 **1.070**（M 行块在小图上净亏 7%），
  清零后回到 ≈1.000。V1 / 训练链（hint <= 1）本就走该路径且提示恒 0，行为与 T4b 之前
  逐字相同（C1）。

**池任务上下文退化（死锁防护）**：块执行器检测到 `runtime::in_pool_task()`（V2 帧内
inter-op 把节点投进池里跑）时**退化为单线程内联执行**并计 `intraop_op_stats.fallback_in_pool`，
**绝不「提交 + 同步等待」**（worker 占线等自己派发的任务 ⇒ 死锁）。数值不变。
落点：`src/AI/neural_network/core/intraop_parallel.cpp:116-126`。
> T4d 修复轮（2026-11-05）：池内 hint>1 的**生产调用**已在决策器 `decide_intraop` ②a 判
> `blocks=1` ⇒ 走上面 blocks==1 的原单线程路径，不再进执行器（池内名义宽度曾绕过价值
> 闸门，@160 V1 臂 −25.8% 吞吐）；本条防线保留给直接调用方与执行器直调用例，
> 机制见 `../core/intraop_scheduler.md` §6.5。

**线程局部提示在子线程重新置位**：池 worker 看不到调用线程的提示，故块体入口一律
`intraop_subtask_scope(block_hint)`（`src/AI/neural_network/core/intraop_parallel.cpp` 派发段），
否则会出现「并行度静默丢失」或「块内再并行」两种错误。

**实测**（CPU = AMD Ryzen 9 9955HX 16C/32T、AVX-512、池 32 线程；官方直出 yolov8n
（T3 识别，R8 主档），V2 引擎、在途 1、逐轮交替测两档；`bench_inference_v1v2 --tiers intraop`；
**采样日期 2026-11-02、机器负载约 8~11%**）：

> 口径（R12）：性能读数须带采样日期与机器负载；禁止跨窗口比较。

| 输入 | intraop 宽 | 帧数×轮 | p50 base→wide | ratio（<1 = 净收益） | 采样日期 + 时刻 |
|---|---|---|---|---|---|
| 160 | 4 | 60×3 | 139.52 → 147.72 ms | 1.059（**退步 5.9%**） | 2026-11-02 22:51:20 |
| 160 | 8 | 60×2 | 143.56 → 147.44 ms | 1.027（退步 2.7%） | 2026-11-02 22:52:23 |
| 160 | 16 | 60×3 | 139.95 → 146.09 ms | 1.044（退步 4.4%） | 2026-11-02 22:49:50 |
| 320 | 8 | 20×2 | 541.15 → 534.96 ms | 0.989（**省 1.1%**） | 2026-11-02 22:53:12 |
| 320 | 16 | 20×2 | 540.10 → 534.88 ms | 0.990（省 1.0%） | 2026-11-02 22:54:19 |
| 640 | 8 | 6×1（验证档） | 2216.79 → 2105.13 ms | 0.950（**省 5.0%**） | 2026-11-02 23:08:50 |
| 合成小图（对照档） | 4 | 4×1 | 11.14 → 6.29 ms | **0.565（省 43.5%）** | 2026-11-02 23:10:45 |

**判读（如实）**：净收益随「每算子工作量 / 每帧节点数」单调改善 —— @160 每节点仅 ~3.8 ms、
每块仅 1600 列 × `M≤128`，块投池+收割的**临界路径开销**（每块约 10~27 µs × 块数）盖过计算节省
⇒ 小图上退步 3~6%；@320 转正（≈1%）；@640（原生分辨率、高压力档）净省 5.0%；
合成对照图（节点少、每算子工作量大）净省 **43.5%**（1.77×）。
**结论：CPU 后端下 intraop 宽度应与输入尺寸/每算子工作量匹配，@160 不建议开启**；
DX12 主战场的判定留 T5。

**T4c 成对实测（本轮验收，官方直出 yolov8n / R8 主档，V2 引擎、在途 1、同进程逐轮交替）**：
**采样日期 2026-11-03 22:23–22:29、机器负载 6.8~8.3%**、CPU = AMD Ryzen 9 9955HX 16C/32T、
AVX-512、池 32 线程；命令 `bench_inference_v1v2 --graphs official --tiers intraop
--input-hw <H> --latency-frames <F> --rounds <R> --intraop <N>`。

> 口径（R12）：性能读数须带采样日期与机器负载；禁止跨窗口比较——下表与上面 T4b 表
> 分属 2026-11-03 与 2026-11-02 两个窗口，只各自与自己窗口内的 1.0 比，不相减。

| 输入 | intraop 宽 | 帧数×轮 | p50 base→wide | ratio（<1 = 净收益） | 采样日期 + 时刻 |
|---|---|---|---|---|---|
| 160 | 4 | 60×3 | 141.13 → 140.57 ms | **0.996**（T4b 对照 1.059） | 2026-11-03 22:23:29 |
| 160 | 8 | 60×3 | 140.37 → 139.67 ms | **0.995**（对照 1.027） | 2026-11-03 22:24:30 |
| 160 | 16 | 60×3 | 140.82 → 139.97 ms | **0.994**（对照 1.044） | 2026-11-03 22:25:29 |
| 320 | 8 | 20×2 | 544.33 → 544.33 ms | **1.000**（对照 0.989） | 2026-11-03 22:26:37 |
| 320 | 16 | 20×2 | 544.73 → 543.80 ms | **0.998**（对照 0.990） | 2026-11-03 22:27:45 |
| 640 | 8 | 6×1（验证档） | 2267.12 → 2237.9 ms | **0.987**（对照 0.950） | 2026-11-03 22:29:20 |
| 合成小图（对照档） | 4 | 4×1 | 11.22 → 4.44 ms | **0.396（省 60.4%）**（对照 0.565） | 2026-11-03 22:29:22 |

**判读（如实）**：

- **@160 头号验收达成**：三档 0.996 / 0.995 / 0.994 全部 ≤ 1.0（T4b 是 1.059 / 1.027 / 1.044
  的净退步）。@160 的决策分布：`decisions=13926`、`parallel_calls=182/326/127`、
  `rej_grain≈9800`、`rej_not_worth≈3900` —— 小块被判 `grain`、加速比不够的被判
  `not_worthwhile`，正是「不该并行时别并行」。
- **@640 仍是净省**（0.987，T4b 0.950）：`parallel_calls=550/1650`，大层的实测加速比过门槛
  被保留；比 T4b 少赚约 1.7pp，是 `kMinSpeedup=1.25` 门槛的取舍（取 1.3 会掉到 0.995）。
- **@320 与 1.0 打平**（1.000 / 0.998，T4b 0.989 / 0.990）：该档加速比正好落在门槛附近，
  部分调用被关；净效应是「不赚不亏」，无退步。
- **合成档反而更好**（0.396，T4b 0.565）：小图的实测加速比 3~8×，闸门不干预，
  且拒绝分支不再空跑 `gemm_mt`。
- **观测依据**：每档末尾的 `[BENCH-INTRAOP-SCHED]` 行给出决策数/并行数/拒绝原因分布/
  三个滑窗均值（见 [../core/intraop_scheduler.md](../core/intraop_scheduler.md) §6）。
- **过程留档**：决策器第一版（单位成本取自并行路径）@160 是 1.145；加「单线程探针 +
  实测加速比闸门」后才达标，标定组与前后数字见 intraop_scheduler.md §6.4。

**T4c 后的边界（如实登记）**：@320 的 0.989→1.000 与 @640 的 0.950→0.987 属于门槛取舍下的
收益让渡（两档都仍 ≤1.0 或净省）；若要两头都要，需要按档位/形状分层的门槛（非目标，留待后续）。
DX12 主战场的判定仍留 T5。

**观测面**：`core::get_intraop_op_stats(core::intraop_op_kind::conv2d)`
→ `parallel_calls / fallback_calls / fallback_in_pool / peak_blocks`。

### 5.8 T9：1x1 反向直达 GEMM 与 dW-db 融合（2026-12-20）

**开关表**（每调用读 `getenv`，同进程可切；缺省开、仅精确 `"0"` 关）：

| 开关 | 缺省 | 语义 | 回退面 |
|---|---|---|---|
| `MYLIB_V3_CONV_BWD_1X1_DX` | 1（开） | `k=1,S=1,P=0` 且 `IC>=32` 的 dX 走 `k_conv2d_backward_input_gemm_1x1_hlsl`：直接以 dy 为右矩阵，免 `col_dy` 物化（省一次 col dispatch 与 `OC*B*H*W` 缓冲）；单 dispatch 覆盖全部 N。N 维工作组分块超设备 `max_compute_work_group_count[1]` 时自动回退 col+GEMM | `=0` 回退既有 `col_dy` + `k_conv2d_backward_input_gemm_hlsl`；`IC<32`、非 1x1（`k!=1` 或 `S!=1` 或 `P!=0`）仍走原路径 |
| `MYLIB_V3_CONV_BWD_1X1_DW` | 1（开） | `k=1` 的 dW 绕过 `OC*IC*K*K>=1024` 规模门槛，走 T2 的 32x32 分块 GEMM + 空间 split-K + reduce（即 `dW=dy^T·x` 直达乘，无单独 im2col 缓冲，GEMM 核内联读取 dy/x）。非 1x1 卷积继续守原 `OC*IC*K*K>=1024` 门槛（保留 T2 的负结果保护） | `=0` 回退既有 `WN=OC*KK<=1024` 走 256 线程组归约、否则逐元素核；注意 `use_dw_gemm` 决定后续 db 融合是否可用 |
| `MYLIB_V3_CONV_BWD_DWDB_FUSE` | 1（开） | dW GEMM 链顺带产出 db：GEMM 核在 A 块（dy）载入时按 split 累加行和，splits==1 直写 db；splits>1 写 db partial 后由 reduce 核同一次 dispatch 收口 dW 与 db。省去 Step 3 独立 db dispatch | `=0` 回退既有 fp32 256 线程组归约 db 核（`MYLIB_V3_CONV_BWD_PARALLEL` 路径）；仅 `use_dw_gemm` 路径参与融合 |

**门槛条件与 1x1 现状（源码级）**：
- dX 门槛：`use_gemm_bwd && IC>=32`，`use_gemm_bwd = fp32 && DX12 && MYLIB_V3_CONV_BWD_GEMM`。T9 增加 `k==1 && S==1 && P==0 && conv_bwd_1x1_dx_enabled()` 与工作组分块上限检查；不满足即走既有 `col_dy + GEMM` 或旧逐元素核。
- dW 门槛：`use_dw_gemm = use_gemm_bwd && (OC*KK >= 1024 || (k==1 && conv_bwd_1x1_dw_enabled()))`。`OC*KK` 即 `OC*IC*K*K`。yolov8n/nc=1 的 cls 尾卷积为 `64->1, k=1`（`OC*IC*K*K=64<1024`，方案原文示例 160 同样 `<1024`），故此前走 `WN<=1024` 组归约核；reg 尾为 `64->64, k=1`（4096>=1024）已走 GEMM。开启后 cls 尾进入 GEMM+reduce；与 `DWDB_FUSE=1` 组合时 db 一并收口，dispatch 数与原「组归约 dW + 独立 db」持平（均为 2 次），但 GPU 计算/访存改走分块 GEMM。
- 1x1 dX 的 K 维是 `oc`，累加序（`kk` 步长 8、块内 k 升序）与 col+GEMM 完全相同，且 col 对 1x1 只是按 `(oc,b,hw)` 重排 dy，因此数值逐位等价（只改访存来源）。T9 阶段 C 融合加同理逐位等价。

**归因读数（T9 实现轮，2026-12-20）**：
- 同进程 batch8 `--epochs 3`（最终默认构型 = 前三个 conv 开关开、检测头阶段 C 开关关）dispatch_total=2916/3 轮=972/epoch；四开关全 `0` 为 3165/3=1055/epoch（与 T8 基线一致）⇒ **默认构型 −83 dispatch/epoch**（dX 直达 −24、dW-db 融合 −62，另有 DW/FUSE 交互 +3；ADD 开关若开再 −2）。单开关 dispatch 增量实测（其余开）：`1X1_DX=0` +24、`1X1_DW=0` 0、`DWDB_FUSE=0` +62、`DH_BWD_ADD_FUSED=0` +2（均为每 epoch）。
- batch8 同窗 epoch 配对 A/B（`--arms batch --epochs 13 --ab-env NAME`，epoch0 丢弃，n_each=6；Turbo，无并行构建）：
  - 最终构建（检测头 ADD 缺省 0）三开关组（DX,DW,FUSE）：off 116.938 / on 114.419 ms/图（−2.2%；窗口 CPU perf 152–164%）；
  - 四开关组（含 ADD=1）：off 122.861 / on 119.610 ms/图（−2.6%）；
  - `1X1_DX`：off 124.562 / on 123.325（−1.0%）；`1X1_DW`：off 125.007 / on 123.030（−1.6%）；`DWDB_FUSE`：off 125.843 / on 120.961（−3.9%）；`DH_BWD_ADD_FUSED`：off 124.304 / on 124.471（+0.13%，噪声）。
  - 另一窗：DX off 112.254 / on 112.347（+0.08%）、DW off 206.240 / on 203.120（−1.5%）、FUSE off 226.541 / on 217.286（−4.1%）、ADD off 205.364 / on 204.161（−0.6%，该窗受硬件 perf 回落影响，取同窗相对）。
- 干净默认 batch8（最终默认构型；Turbo；epoch0 丢弃后每进程 epoch1–4 中位）：有效主窗（CPU perf 162.1/164.6/165.1%）3 次 = 110.531 / 109.849 / 109.963 ms/图 → 中位 **109.963 ms/图**（≤115 D1、≤125 C1）。另两窗（perf 150–177%）中位 119.156、118.435；perf 80–101% 窗 239–263 ms/图判 INVALID。
- 数值对拍：`test_v3_train_gpu::t9_conv_bwd_env_parity`（同一 yolov8n 计划、权重、输入、dPred，四开关全开 vs 全关，192 个参数张量）max_abs≈1.9e-7、max_rel≈1.2e-6（既有 GPU 跨设备容差内）；`test_v3_batch_parity` 3/3、`test_gpu_conv2d` 4/4、`test_gpu_conv2d_gemm` 7/7、`test_gpu_parity_ops` ALL PASSED、`test_gpu_parity_fp16`/`fallback` ALL PASSED。dX 直达与阶段 C 融合加逐位等价；dW 1x1 与 db 融合改变浮点结合序（split 间与块内 lx 序），多 epoch loss 轨迹会与全关路径确定性偏移（属于 T2 已接受的同类口径）。

**风险与回退**：
- 新路径只在 `fp32 && DX12` 生效；fp16/GL 全部走既有内核，未引入新变体。
- dW GEMM 的 db 行和复用 `sA` 共享内存并在 K 循环后做组内树形合并；`db_mode=0` 时该段不执行，回退路径保持原 db 核。
- 4 个开关全部 `=0` 时 dispatch 计数与 T8 基线一致（1055/epoch），可整体或逐项回退。
- 1x1 dX 绑定 `W[OC][IC]` 原生布局，若未来权重布局改变需同步复核；当前由 `ensure_params_on_gpu` 固定为 image 布局 `[OC][IC][K][K]`。

### 5.9 T14：fp16 native half 快路（路线 B，2026-12-20）

**开关**（每调用读 `getenv`；只认精确 `"0"` 关，未设/其他 = 缺省开；缺省极性由同窗 A/B 证明）：

| 开关 | 缺省 | 语义 | 回退面 |
|---|---|---|---|
| `MYLIB_V3_FP16_CONV_GEMM32` | 1（开） | fp16 前向 GEMM 用 native half 32×32 寄存器分块（每线程 4×4 输出）；仅 `fp16 + DX12 + 路线 B + native 可用` 进入，并改 dispatch 为 `ceil(OC/32)/ceil(tile_count/32)` | `=0` 回退 T13 的 fp16 8×8（原生/路线 A 按 dtype 选择）；路线 A/GL 恒走 8×8 或 `_fp16` |
| `MYLIB_V3_FP16_CONV_BWD_GEMM` | 1（开） | fp16 反向走 GEMM 快路（T2/T9 的同一门槛与路径：col 打包 + dX 32×32、1×1 dX 直达、dW 32×32 split-K、db 融合），改用 native half 变体；仅 `fp16 + DX12 + 路线 B + native 可用` 进入；参数梯度 dW/db 仍 fp32；**dX / 1×1 dX / dW 三个 GEMM 的乘积是 half×half（half2 源码，DXC IR `fmul fast half`）+ fp32 累加**，K-tile 级溢出保护：载入 tile 后 wave 内求 `max|A|/max|B|`，`maxA*maxB ≤ 60000` 走 half2 快路、否则该 tile 整块回退 fp32 乘积（loss-scaled 梯度下不再产生 inf/NaN/丢步）；col 核是纯搬运（name `conv2d_backward_input_col_fp16`，不含 `_fp16_native`） | `=0` 或路线 A/LEGACY/native 不可用 ⇒ 回退 T13 旧逐元素/组归约 fp16 反向内核（行为同改前） |

**路线选择与回退**：`Trainer` 整 run 默认路线 B（`rhi::fp16_legacy_fp32=false`，让经审计的 `_fp16_native`
快路可达），析构恢复；回退 T13 路线 A（存储 fp16 + 计算 fp32）用进程 env
`RHI_FP16_LEGACY_FP32=1` 或 `MYLIB_V3_FP16_NATIVE=0`（Trainer init 读，钉 `legacy=true`）。
`conv2d_operator` 的新快路统一经 `gpu::shaders::fp16_native_route(true)`（非 LEGACY ∧ DXC native 可用）
门控；未通过审计/不可用时自动走回退内核，语义不变。

**与 fp32 快路的差异**：native half 变体的操作数为 packed half（读端 `f16tof32`），共享内存
`float16_t`，K 维累加器恒 float；前向 GEMM 沿用既有 native 8×8 的 half×half→widen→float 口径；
反向 dX/1×1 dX/dW GEMM 的乘积在 half 域（`half2` 源码 → DXC DXIL `fmul fast half` → `fpext float`），
每 K-tile 用 `WaveActiveMax` 求 `max|A|*max|B|` 做溢出界：≤60000 走 half2 快路，否则整 tile 回退
fp32 乘积（保证任意有限 half 输入不溢出、GradScaler S=65536 下 skipped=0/0 NaN；NaN/Inf 仍按原
语义传播）。主权重/优化器状态/BN 统计/loss 恒 fp32。新内核只在 `fp16 && DX12 && 路线 B` 生效，
fp32 路径零改动。**不使用** T2 已回滚的 fp32 64×64/64×32 分块或跨节点整段合批（D3）。
**T14 修复轮诊断（未改实现，登记后续）**：packed half 逐元素 32-bit 读 + 每 half 两次
`InterlockedAnd/Or` 写回是明确内存访问开销（forward/dX/dW 共用）；col 缓冲每调用重新分配（1×1 dX
已免 col）；每 K-tile 2 次 barrier（溢出保护复用第 1 次）；shared 1.0–2.1KB / 64 线程 / 16 fp32
累加器，shared 不限制占用率，驱动侧寄存器/占用率不可观测（无 SASS 工具）。

**对拍与读数**：`test_v3_train_gpu::t14_fp16_native_env_parity`（yolov8n、160×160、四臂：
fp32 / 路线B 新快路开 / 路线B 新快路关 / 路线A；比较全参数梯度与 det 前向）2026-12-22 修复轮
重建复跑 exit=0（6/6）：B 新快路 vs B 旧核 `max_abs=0.0104309`（ref_scale=0.92981、0 NaN）；
B vs fp32 `max_abs=0.0053086`；A vs fp32 `max_abs=0.0195916`；det 前向 B vs fp32
`max_abs=0.0011631`、A vs fp32 `0.00111929`；`bwd_gpu=37 failed=0`。
`test_v3_train_fp16` 4/4 exit=0（路线 B/A 对拍、CPU no-op、GradScaler 增/丢步）。
同窗 A/B 与 5-epoch 读数见 `docs/开发手册/ai/neural_network/v3/train.md` §13.24。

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

## 8. T8-4 单线程前向 im2col 直写列缓存（2026-12-16）

**改动**：单线程前向路径（`sched.blocks < 2`，含 `intraop_subtasks() <= 1` 的 V1 / 训练链 /
决策器判定不值得并行的全部调用）在 `forward` 内不再临时分配 `col_buf` 并逐样本
`memcpy` 到 `cached_col_`，而是把本样本槽位 `cached_col_.data() + n * col_size` 直接
传给 `im2col` 写入 (src/AI/neural_network/operators/conv2d_operator.cpp)。

**等价性依据**：

- `im2col`（同文件 `Conv2dOperator::im2col`）对 `[C*k*k, Hout*Wout]` 的每个元素都赋值：
  越界位置写 0、合法位置写 `data_im[...]`；循环覆盖全部 `channels * ksize_h * ksize_w *
  col_h * col_w` 个槽位，因此旧 `col_buf` 初值 0 依赖的「未写残留」不存在；
- `cached_col_` 在 forward 开头已 `resize(N * col_size)`，本样本槽位从 `n * col_size` 起
  到下一槽位前恰为 `col_size` 个元素，样本间不重叠；
- `cache_half_` ON 轨仍在本路径结束后统一 `p2d_pack(cached_col_, ...)` 并释放 fp32
  （行为不变）；OFF 轨保留 fp32 `cached_col_` 供 backward 直读，位级不变；
- 并行块内核路径（`sched.blocks >= 2`，`conv_col_block`）未改。

**验证**（`tests/ai/neural_network/test_conv2d_op.cpp`）：

- 目标 `test_conv2d_op` 的编译失败经核对属历史陈旧测试（源文件 2026-08-29 提交，早于
  `Tensor::values()` 改用 `aligned_vector` 的时间；`values() = std::vector<float>` 无法编译；
  另有 3 处调用 protected 的 `in_channels()/out_channels()/kernel_size()`，应走公共
  `get_in_channels()/get_out_channels()/get_kernel_size()`），与 T8-4 改动无关。最小修复：
  4 处赋值改为 `values().assign(v.begin(), v.end())`、3 处 accessor 改公共 getter（不放宽任何断言）。
- 新增用例 `cached_col_reused_slot_full_overwrite`（仅公共 API）：同一算子先 `forward(xa)`
  再 `forward(xb)`（同形状、不同输入），断言第二次前向输出与以 xb 计算的朴素卷积一致，
  再反向断言 dW/db/dX 全部与 xb 的朴素参照一致（`2e-4` 绝对容差）。若列缓存残留 xa 会被
  该对拍抓到；不需要访问 private 的 `cached_col_`/`im2col`。
- 原 `forward_correctness` / `backward_gradients` 等用例恢复可跑，见 §8 所在轮的检查点。
- 数据集 123 CPU 探针 old/new 6 对（build/t8_4/evidence2）：c2f 前向节点中位改善见
  [batch_norm_operator.md](batch_norm_operator.md) §9.4；1 epoch 总耗时差异在噪声内；
  128 协议与 v1 回归见 [v3/train.md](../v3/train.md) §13.15.12。

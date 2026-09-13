# C2f 复合算子 GPU 前向+反向 设计文档

- 日期：2026-09-13
- 分支：`AI/neural_network`（配置驱动神经网络分支；`include/AI/network/` 为已停止维护的旧分支，本设计不涉及）
- 状态：设计已评审通过，待转实施计划

---

## [S0] 背景

### 症状

RHI 后端可正常初始化（可见后端信息），但 RHI 加速下程序 GPU 占用几乎为 0，且速度与 CPU 出奇一致。

### 定位证据（2026-09-13 实测，DX12 / RTX 5060 Laptop）

- `test_gpu_cpu_benchmark_dx12`：dispatch **2250**（训练）/ **3450** / **4650**（推理），全部 `成功=` 同值；日志中 `forward_gpu_impl` 720 次、`backward_gpu_impl` 630 次，**零告警零错误**。
- 进程级 GPU 引擎利用率采样（`\GPU Engine(*)\Utilization Percentage`，按 PID 过滤）：**峰值 15.27%、均值约 7%**。
- 端到端耗时：CPU 14869 ms、DX12 27124 ms → **GPU 比 CPU 慢 1.82x**。

结论：GPU 后端与已有算子 GPU 核**确实在工作**，但覆盖的网络计算量太小，无法抵消传输/调度开销。

### 根因

按本项目自身的 YOLOv8n preset（`include/AI/neural_network/config/yolov8_presets.h`）逐算子核对：

`supports_gpu()==true` 的算子：`conv2d / batch_norm / silu / conv_bn_silu / sppf / concat / pooling / activation / dense / layout_adaptor`

**未 GPU 化（`supports_gpu` 默认 false → CPU-only）的恰是计算量大头：**

| 算子 | 文件 | 说明 |
|---|---|---|
| `c2f` | `operators/c2f_operator.h` | `c2f_operator.cpp` 中 `gpu`/`forward_device`/`compute_device` 出现 **0 次** |
| `detect_head` | `operators/detect_head_operator.h` | 最终输出层 |
| `upsample` | `operators/upsample_operator.h` | 无 `supports_gpu`、无 `forward_device` |

量化：preset 含 **7 个独立 conv2d** + **8 个 C2f（全部 n=2）**。C2f 结构为 `cv1(1 conv) + n×Bottleneck(各 2 conv) + cv2(1 conv)`，n=2 → 每块 6 个卷积，**共 48 个卷积**。总卷积约 55，GPU 覆盖 7 → **约 13%**；且被覆盖的多为低通道浅层，FLOPs 占比更低。

### 次要发现

- `GpuOperator::run_gpu_backward(const Tensor&) -> result<Tensor>` 为 **CPU 张量进出**，复合算子无法借其维持 GPU 驻留。
- `TensorRouter` 已支持 `store_compute`/`get_compute`/`get_as_cpu`（GPU 梯度路由基础设施已具备），但 `dag_trainer.cpp` 反向循环**只用 CPU 接口**（`store`/`get`/`Tensor::add`）。
- `compute_context::cpu_gpu_debug()` 为**死开关**（仅定义、全仓库无使用）。
- `conv2d_operator.cpp` 的 `forward_device` CPU 回退分支**不打印任何日志**，静默回退不可观测。
- 推理用「空白模型」（权重全零）对拍得 `max_diff = 0`，属退化场景，**无参考价值**。

---

## [S1] 目标与范围

把 `C2fOperator` 由 `CompositeOperator`（CPU-only）升级为 `CompositeOperator + gpu::GpuOperator`，实现 **GPU 驻留的前向与反向**，使 YOLOv8n 的 GPU 计算覆盖从约 **13% 提升到约 90%**（8 个 C2f 的 48 个卷积全部上 GPU）。

参照已落地的成功模板 `SPPFOperator`（`include/AI/neural_network/operators/sppf_operator.h`）——`CompositeOperator + GpuOperator` 多继承、`forward_device` 子链委托、分支缓冲 GPU 驻留、`sync_cpu_backward_cache_from_gpu` 惰性回填。**本设计在 SPPF 基础上再进一步：SPPF 只做 GPU 前向，本设计要带 GPU 反向。**

范围外：`detect_head` 与 `upsample` 的 GPU 化（本轮不做）；`include/AI/network/` 旧分支（不涉及）。

---

## [S2] 新增 GPU 原语（配置驱动）

新增两个 GPU 原语，均 **GLSL + HLSL 双份**实现（DX12 一律原生 HLSL，不依赖 GLSL→HLSL 翻译器），仿 `include/AI/neural_network/gpu/shaders/layout_adaptor_shader.h` 的写法（`local_size_x = 256`、`uniform int push_constant_1_N` 命名约束、HLSL 需 `register(b0)`/`register(uN)` 与 16 字节对齐 padding）。

### `_channel_slice`

带偏移的通道区间拷贝：

```
dst[b, do + c, h, w] = src[b, so + c, h, w]     c ∈ [0, count)
```

**一个原语覆盖 C2f 全部四类切片需求**：

| 用途 | so | do | count |
|---|---|---|---|
| 前向 chunk 前半 `f0` | 0 | 0 | h |
| 前向 chunk 后半 `f1` | h | 0 | h |
| 前向 cat（逐 flow 写入） | 0 | i·h | h |
| 反向 grad 拆分 / 回填 | 同上，源与目标互换 | | |

C2f 的切片均为**连续区间**（相邻通道），故本原语即足够，无需通用 gather。

### `_elementwise_add`

两输入逐元素相加 `out = a + b`。覆盖：

- bottleneck 的 `shortcut` 前向：`f_{i+2} = t + f_{i+1}`
- 反向累加：`grad_f[i+1] += g_res`、`+= g_out`

### 配置驱动合规

- 两个新类型在 `src/AI/neural_network/registry/builtin_registry.cpp` 中经 `OperatorRegistry::register_operator("<type>", factory)` 注册（与既有 `_layout_adaptor_image_to_seq` 等内部算子同一约定）。
- `C2fOperator::setup` 经 `create_sub("_channel_slice", cfg)` / `create_sub("_elementwise_add", cfg)` 构造子算子，**不硬编码、不 `new` 内联对象**。

---

## [S3] GpuOperator 接口扩展

在 `include/AI/neural_network/gpu/gpu_operator.h` 新增：

```cpp
// GPU 张量进出的反向；默认实现返回 failure（由调用方回退 CPU）
virtual mylib::result<GpuTensor> backward_gpu_tensor(const GpuTensor& grad_output);
```

与既有 `run_gpu_backward(const Tensor&) -> result<Tensor>` **并存**，职责分离：

- `backward_gpu_tensor`：梯度已在 GPU 上时使用，全程不出 GPU（本设计的 DAG 反向路径）。
- `run_gpu_backward`：梯度在 CPU 上时的既有通道，保留不动。

叶子算子（`conv2d` / `batch_norm` / `silu`）实现 `backward_gpu_tensor`，复用其已有 dispatch 逻辑但**去掉边界下载**；其中 conv2d 的反向需要 GPU 侧输入缓存（含 im2col col 缓冲）驻留。

---

## [S4] C2f GPU 前向编排

`C2fOperator::forward_device` 逐子算子委托，全程 `ComputeInput::from_gpu` 零传输共享。

对应 CPU 版 `forward`（`c2f_operator.cpp:322-402`）的 GPU 镜像：

```
cv1_conv → cv1_bn → cv1_silu           → cv1_out [N, 2h, H, W]          (GPU 驻留)
_channel_slice(cv1_out, so=0, do=0, h) → f0                              (GPU 驻留)
_channel_slice(cv1_out, so=h, do=0, h) → f1                              (GPU 驻留)
for i in 0..n-1:
    t = silu(bn(conv3x3(silu(bn(conv3x3(f_{i+1}))))))                    (GPU 驻留)
    f_{i+2} = shortcut ? _elementwise_add(t, f_{i+1}) : t                (GPU 驻留)
cat(f0..f_{n+1})  → [N, (n+2)h, H, W]                                    (concat GPU 路径)
cv2_conv → cv2_bn → cv2_silu           → out [N, out_channels, H, W]
```

- 分支缓冲 `f0..f_{n+1}` 与 `cv1_out` 均 GPU 驻留，供反向直接复用与 CPU 回退时重建。
- **任一环节失败 → 整体 `failure`**，由 DAG 回退到 CPU `forward`（沿用 SPPF 策略，见 `sppf_operator.cpp:346-415`）。

---

## [S5] C2f GPU 反向编排

`C2fOperator::backward_gpu_tensor` 全程 `GpuTensor` 不出 GPU，对应 CPU 版 `backward`（`c2f_operator.cpp:408-492`）的镜像：

```
grad_out [N, out, H, W]
cv2 逆序: silu_bwd → bn_bwd → conv_bwd          → grad_cat [N, (n+2)h, H, W]
_channel_slice 拆 (n+2) 份                       → grad_f[0..n+1]
for i = n-1 down to 0:
    g_res = bottleneck[i] 逆序 backward          (silu,bn,conv3x3,silu,bn,conv3x3)
    grad_f[i+1] = _elementwise_add(grad_f[i+1], g_res)
    if shortcut: grad_f[i+1] = _elementwise_add(grad_f[i+1], grad_f[i+2])
cat(grad_f[0], grad_f[1]) 回填 → grad_cv1 [N, 2h, H, W]
cv1 逆序: silu_bwd → bn_bwd → conv_bwd          → grad_input [N, C_in, H, W]
```

梯度 NaN/inf 防护：CPU 版 `sanitize_grad` 在末尾对 `grad_input` 统一置零。GPU 路径改为**把防护下沉到 `_elementwise_add` 原语**（写出前做 `isfinite` 检查，非有限值置 0）——C2f 反向的全部梯度累加点都经过它，而 chunk/cat 为纯拷贝不引入 NaN，故以零额外 kernel、零额外传输达成「阻断 NaN 传播」的功能等价。

---

## [S6] DAGTrainer 反向设备感知路径

`src/AI/neural_network/training/dag_trainer.cpp` 的反向循环（`backward_once`，约 486-574 行）增加与 `forward_once` 对称的 GPU 路径：

- 梯度路由改用 `grad_router.store_compute` / `get_compute`（`TensorRouter` 已支持，当前未用），GPU 梯度在 GPU 上累加。
- 算子反向优先调 `backward_gpu_tensor`；失败则回退既有 CPU 路径。
- **CPU 路径一行不改**，两者按 `use_gpu && supports_gpu()` 分流。

---

## [S7] 边界与回退

- **唯一必需 CPU 边界**：参数梯度。Optimizer 持 `Parameter*`（CPU），故 conv/bn 的权重/偏置梯度每层回传一次。这是契约决定的，不可省。
- **安全策略**（沿用现有约定）：
  - GPU 任一步 failure → 该算子整体回退 CPU 路径，前向/反向各自独立回退。
  - 回退 CPU backward 前，`sync_cpu_backward_cache_from_gpu` 负责把 GPU 驻留缓冲取回，重建 CPU 反向缓存（conv 重建 `cached_input_`/`cached_col_`，bn 重建 `xhat`/统计，silu 重建 sigmoid）。
- **静默回退可见化**（顺带修复，低风险）：为 `forward_device` 的 CPU 回退分支补一条可观测日志/计数，避免本次定位过程中「零告警但实际大量回退」的盲区重现。

---

## [S8] 验证

1. **单元对拍**：`C2f` GPU vs CPU 前向与反向，逐元素数值容差比对。
2. **端到端**：`test_gpu_cpu_benchmark_dx12`
   - dispatch 次数与 GPU 利用率应显著上升（利用率基准：当前峰值 15.27%、均值约 7%）；
   - 端到端耗时应从当前「GPU 慢 1.82x」转为优于 CPU。
3. **训练收敛**：loss 稳定下降（`loss 末轮 < 首轮`，有限值）。
4. **回归**：GL 侧同链路（共用 `include/rhi/compute_shader.h` 批处理路径）；`test_yolov8*` / `test_gpu_data_flow` 等既有 GPU 测试不得回归。
5. **配置驱动合规检查**：新算子经 registry 注册，可由 config 按类型引用。

---

## [S9] 风险与缓解

| 风险 | 缓解 |
|---|---|
| 改 `dag_trainer.cpp` 反向循环影响面大 | CPU 路径**一行不改**；GPU 路径完全挂在 `use_gpu && supports_gpu()` 之后；任一步失败整体回退 |
| DX12 HLSL 约束（cbuffer `register(b0)`、16 字节对齐、`push_constant_1_N` 命名）易踩坑 | 新 shader 严格仿 `layout_adaptor_shader.h` 既有双后端写法；DX12 一律原生 HLSL |
| GPU 反向浮点路径与 CPU 存在固有舍入差 | 单元对拍用相对容差而非位级相等；端到端以「收敛 + 加速」为验收，不要求与 CPU 位级一致 |
| 新增原语破坏配置驱动架构 | 经 `builtin_registry.cpp` 注册、`create_sub` 构造，与 `_layout_adaptor_*` 同一约定 |

## [S10] 非目标

- `detect_head` / `upsample` 的 GPU 化。
- `include/AI/network/` 旧分支的任何改动。
- 显存池（`dx12_buffer_pool`）在神经网络分支的引入（CONTEXT 记录的结构性不对称，另案）。

## [S11] 验收口径修订提示

CONTEXT.md 现记录 1.14.20 验证为「训练 CPU/DX12 loss 均 22.8506→14.2169」，此前被当作通过依据。**两端 loss 4 位小数完全相同，恰是 GPU 未有效参与的旁证**，不应再作为「GPU 链路正确」的证据；本轮完成后应以 S8 的口径重新记录。

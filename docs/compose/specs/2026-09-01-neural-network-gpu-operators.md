# 新分支 neural_network GPU 算子构建方案

> 日期：2026-09-01
> 模块：AI/neural_network（神经网络分支，配置驱动 + 整批 [B,C,H,W] 一次前向）
> 状态：**已实施 + 关键正确性修复（2026-09-01 代码审查后）**（首批 5 算子 forward + backward 落地、端到端 GPU 训练接入、命令批录优化、形状信息修复；审查后修复批内读回陈旧、Conv2d 反向 batch/IC、BN 反向 batch 统计与推理态、GPU→GPU 链形状传播、路由反解等端到端缺陷。真实 GPU batch>1/backward 数值对拍仍受沙箱限制，需非沙箱环境复测）
> 文档类型：spec（设计方案）

## 0. 背景与目标

神经网络分支目前为**纯 CPU** 实现（SIMD GEMM + 13 种算子 + DAG 训练器 + 推理引擎）。本方案为其引入 **GPU 算子**，基于项目成熟 RHI 抽象（`compute_shader_dispatcher` + `buffer_pool`），复用 RHI 的计算着色器能力（命令批录、描述符集缓存、UAV barrier、显存缓冲池、双后端），实现：

- **前向 + 反向** 的 GPU 加速（训练与推理一起覆盖）
- **设备一致性 + 最少传输**：整条算子链内 GPU 数据尽量驻留显存，跨设备边界才 upload/download，同设备链零传输
- **静默回退**：GPU 不可用 / 算子未 GPU 化 / 显存超预算 / dispatch 失败 → 自动回退 CPU，不影响正确性

## 1. 设计约束（硬约束，实施必须遵守）

### 1.1 布局（Layout）约束（用户强调，取自《新算子与架构演进方案.md》）
算子须遵守**布局约束**，这是 `core/layout.{h,cpp}`（`LayoutKind { image, sequence }`）已实施、取自 [新算子与架构演进方案.md](../../开发手册/ai/neural_network/新算子与架构演进方案.md) 第 3 节的硬约束。GPU 化后同样适用且**更为关键**：

- 注册器在 `register_operator` 时记录 `类型 → LayoutKind` 映射作为**硬约束元信息**，算子不得运行期自报；`OperatorBase::layout()` 默认 `image`
- **布局声明决定算子内存布局**：GPU 算子的显存 buffer 排布、shader 线程/索引映射、Tensor 维度解释必须与该算子声明的布局语义一致——
  - `image`：`[B,C,H,W]`（CNN，当前栈；stride C·H·W / H·W / W）
  - `sequence`：`[B,T,C]`（LLM，预留；步进 T·C / C）
- 不同布局的算子**默认不直接连边**；跨布局须经**显式布局转换算子**桥接（Image↔Sequence 压平/透视），不允许隐性混边（DAG 构建时校验相邻节点兼容性）
- GPU 路径同样遵守：跨布局的 GPU buffer 不得直接互相借用/直连，须经相应布局转换算子（转换算子可走 GPU 或 CPU）
- `ComputeOutput` / `gpu_tensor` 应携带布局标记，供 GPU 上下文在 dispatch 时选择与布局一致的 buffer 排布与线程映射

> 补充：算子抽象层仍保持纯净——**设备 / 显存 / 传输细节不注入 `OperatorBase`**，GPU 能力经独立 `GpuOperator` 基类承载，基类仅留带默认回退的钩子（`supports_gpu()==false`、`forward_device()` 默认转 `forward`），保证纯 CPU 算子零负担。

### 1.2 计算设备不参与网络配置
- 计算设备（`compute_device`）**不进入 `NetworkConfig`**（不污染配置驱动的网络结构）[config.h](../../../include/AI/neural_network/core/config.h)
- 计算设备只承载于**推理 / 训练结构体**：
  - `training/dag_trainer.h` 的 `TrainConfig`
  - `training/trainer.h` 的 `TrainConfig`
  - `InferenceEngine::set_device()`（推理侧无独立配置结构，用 setter 承载）

### 1.3 设备一致性 + 最少传输（逻辑约束，映射到算子内双通道缓存）
每层算子假设后层与自身设备一致；前层设备不同由后层自行管理（upload/download）。**新分支为整批一次前向 + 算子自持缓存**，故该约束由**算子内双通道缓存**承载，而非旧框架的执行层两数组：

- GPU 算子持有：`gpu_input_cache_`（复用前层 GPU 输出，共享 `rhi::buffer`）、`gpu_output_cache_`（本次 GPU 输出）、`cpu_output_`（CPU 通道）/ `cached_input_`（供反向）
- 前向按目标设备走 GPU 或 CPU 通道；跨设备边界才 `upload/download`；同设备链零传输
- **最少上传保证**：`CPU→GPU` 链首个 GPU 层自传 1 次；`GPU→GPU` 链 0 次；`GPU→CPU` 由 CPU 层自 download；`CPU→CPU` 0 次
- dispatch 成功 → 保留 GPU 输出并填充 CPU 通道为空（不下载）；dispatch 失败 → CPU 回退，产出真实 CPU 数据，**不上传，由后层决定**

### 1.4 大图保护
整批 `[B,C,H,W]` + GPU 下大图显存溢出风险需三重保护：

- **显存预算检查**：`compute_context` 持有显存预算，dispatch 前估算本轮输入+输出+权重 buffer 字节，超预算 → 该算子在现场改走 CPU（静默、按算子回退）
- **image 布局算子优先保护**：`LayoutKind::image` 算子（Conv/Pool/Upsample 等对空间维敏感）设独立阈值，超出走 CPU 通道
- **缓冲池兜底**：`gpu_tensor` 分配走 RHI `buffer_pool`，分配失败（显存不足）→ 自动 CPU 回退，不崩溃

### 1.5 RHI 就繁原则与后端策略（沿用既有约定）
- 后端差异按各后端最优实现（DX12 有则 DX12 直接实现，GL 做软/无操作实现；反之亦然），RHI 抽象差异，用户对后端无感知
- `compute_shader.h` 是**弃用文件**，不得往其内新增/填充 shader；新算子 shader 独立成文件（见 5.x）

## 2. 现状调研摘要

| 项 | 现状 | 依据 |
|---|---|---|
| Tensor | 纯 CPU `aligned_vector<float>` + `grad_`，无 GPU 形态 | [tensor.h](../../../include/AI/neural_network/core/tensor.h) |
| 算子契约 | `OperatorBase::forward(const Tensor&)` / `backward`，返回 `Tensor`；算子内已有 `cached_input_` 供反向 | [operator.h](../../../include/AI/neural_network/core/operator.h) |
| 执行 | `DAGTrainer`（逆序手动 backward）+ `InferenceEngine`；整批 `[B,C,H,W]` 一次前向 | [dag_trainer.h](../../../include/AI/neural_network/training/dag_trainer.h)、[inference_engine.h](../../../include/AI/neural_network/inference/inference_engine.h) |
| CMake | `mylib_ai_neural_network` **未依赖 rhi** | [CMakeLists.txt](../../../src/AI/neural_network/CMakeLists.txt) |
| 旧框架参考 | `AI/network/gpu/gpu_backend.h` 的 `gpu_tensor`（共享 `rhi::buffer`）、`select_best_backend`、CPU/GPU 对拍、静默回退——仅作参考，不搬运 | [gpu_backend.h](../../../include/AI/network/gpu/gpu_backend.h) |

## 3. 核心架构决策（已确认）

### 3.1 forward 返回值如何承载"最少传输" → 方案 A
现有 `forward` 返回 `Tensor`（纯 CPU），若 GPU dispatch 后必须立刻 download 成 `Tensor` 再传后层，则 GPU→GPU 链每层都 download+upload，违背最少传输。故：

- **新增设备感知入口** `forward_device(ComputeInput, device) -> ComputeOutput`（`ComputeOutput` 可承载 CPU Tensor 或 `gpu::GpuTensor` + 设备标记）
- `DAGTrainer` / `InferenceEngine` 在 `device=RHI` 时走 `forward_device`；`device=CPU` 时原样走 `forward`
- 原 `forward` 契约**完全保留**，纯 CPU 路径行为不变

### 3.2 GPU 逻辑接入形态 → 算子内嵌分发层（独立 GPU 算子基类）
- GPU 逻辑封装在独立 GPU 算子基类 `GpuOperator`（见 5.3），算子抽象层仅留默认回退钩子，符合 1.1 层抽象约束
- 每个 GPU 算子内部实现"读前层 → 按边界 upload/download → dispatch → 缓存 → CPU 回退"模板逻辑

### 3.3 首批算子与 shader 后端（已确认）
- 首批：**热点算子先行** —— Conv2d / BatchNorm / 激活 / Dense / Pooling（YOLOv8 计算密集热区）
- shader：**GLSL 先行**，DX12 后补（沿用旧框架"直接写 HLSL"手法，按算子推进）
- 反向（梯度）与训练一起覆盖：首批算子同时提供 `backward` GPU 路径（grad_input / grad_weights / grad_bias）

## 4. 公共枚举与设备接入

### 4.1 compute_device（新增 `compute/`)
```cpp
enum class compute_device { CPU, RHI };   // RHI 内部按 select_best_backend 选 DX12/GL
```

### 4.2 设备字段落点（不进入 NetworkConfig）
- `training/dag_trainer.h` → `TrainConfig`：`compute_device device = compute_device::CPU;`
- `training/trainer.h` → `TrainConfig`：`compute_device device = compute_device::CPU;`
- `InferenceEngine`：`void set_device(compute_device d);`

## 5. 改动范围与模块划分

### 5.1 新增目录结构
```
include/AI/neural_network/
├── compute/
│   ├── compute_device.h      # enum compute_device { CPU, RHI }
│   └── compute_context.h     # 单例：RHI 设备选择/初始化/回退态 + rhi::device + compute_shader_dispatcher + 显存预算
├── gpu/
│   ├── gpu_tensor.h          # 显存缓冲包装（走 RHI buffer_pool，含 element_count / 代次 / size_bytes / LayoutKind 布局标记）
│   ├── compute_input.h       # 输入：CPU Tensor 或 gpu_tensor + device + LayoutKind 布局标记
│   ├── compute_output.h      # 输出：CPU Tensor 或 gpu_tensor + device + LayoutKind 布局标记
│   ├── gpu_operator.h        # GPU 算子基类：双通道缓存 + forward_device + CPU 回退模板
│   └── shaders/              # GLSL（DX12 后补 HLSL）：按算子分文件
│       ├── gemm_shader.h
│       ├── elementwise_shader.h   # 激活 / BN 融合
│       ├── pooling_shader.h
│       └── dfl_shader.h           # 检测头（后续批次）
```

### 5.2 算子抽象层钩子（最小、默认回退，守住 1.1）
```cpp
// core/operator.h —— 仅新增带默认回退的可选虚，不注入设备/显存细节
virtual bool supports_gpu() const { return false; }     // 纯 CPU 算子不 override
virtual mylib::result<gpu::ComputeOutput>
forward_device(const gpu::ComputeInput& in);            // 默认 = 回退到 forward 并标记 CPU
```
- `forward` 签名**不变**；`forward_device` 不传入设备参数，设备由执行侧 `compute_context` 读取（符合 1.2）

### 5.3 GPU 算子基类 `GpuOperator`（内嵌分发 + 双通道缓存）
```cpp
class GpuOperator {
  mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in);
  mylib::result<Tensor> forward_gpu(const Tensor& input);   // 各算子实现
  mylib::result<Tensor> backward_gpu(const Tensor& grad);   // 各算子实现
 protected:
  gpu::GpuTensor gpu_input_cache_;    // 复用前层 GPU 输出（共享 buffer）
  gpu::GpuTensor gpu_output_cache_;   // 本次 GPU 输出
  Tensor cpu_output_;                 // CPU 通道（回退后层用）
};
```
- 设备一致性 / 最少传输 / CPU 回退模板逻辑统一在 `forward_device` 中实现（1.3）
- `GPU 算子`继承 `OperatorBase` + 组合 `GpuOperator` 提供 GPU 快路径；（或 GpuOperator 直接继承 OperatorBase 提供公共模板）

### 5.4 执行框架接入（DAG / 推理）
- `DAGTrainer` 与 `InferenceEngine` 在 `device=RHI` 时按 DAG 拓扑逐层调 `forward_device`
- 利用 RHI 命令批录：训练/推理一轮前向 `begin_batch()` … 各 GPU 算子 dispatch（仅录制）… `end_batch_submit()` 批尾一次同步，最大化"少同步"
- 反向在逆序循环中批录反向 dispatch

### 5.5 CMake
- `src/AI/neural_network/CMakeLists.txt`：`mylib_ai_neural_network` 的 `DEPENDS` 增加 `rhi`（含后端注册目标，参考旧框架链接方式）
- 新增 `compute/`、`gpu/`、`gpu/shaders/` 头/source 进源列表

## 6. 实施步骤（全部已完成 ✅）
1. ✅ `compute_device` + `compute_context` 单例（后端自动最优：Win 优先 DX12→GL；接入 rollback 态 + 显存预算）
2. ✅ `gpu_tensor`（含形状信息）+ `compute_input` / `compute_output`
3. ✅ `GpuOperator` 基类模板（上传/下载/回退/最少传输 + backward_device）
4. ✅ `OperatorBase` 增加默认回退钩子（`supports_gpu` / `forward_device`）
5. ✅ 首批算子 GPU 实现在 `gpu/shaders/`（GLSL）：Conv2d、BatchNorm、激活、Dense、Pooling；各算子 forward/backward GPU 核
6. ✅ `DAGTrainer` / `InferenceEngine` 设备感知接入 + 命令批录（begin_batch/end_batch_submit）
7. ✅ 训练/推理结构体设备字段 + `set_device`
8. ✅ CMake 依赖与源列表
9. ✅ 测试验证（14 项 GPU 对拍全通过）+ 文档维护

## 7. 测试计划
- **算子级对拍**：每个 GPU 算子 vs CPU 算子，输出 `max_diff < 阈值`（沿用旧框架 CPU/GPU 对拍思路，新增 `gpu_cpu_debug` 开关）
- **端到端一致**：同网络 CPU vs GPU 训练/推理结果一致
- **最少传输断言**：构造 `CPU→GPU→GPU`、`GPU→CPU→GPU` 等链路，验证上传次数符合约束表（0~1 次）
- **大图保护**：超预算 case 验证静默回退 CPU
- 注册入 `tests/ai/neural_network/` 目标

## 8. 风险与回退
| 风险 | 缓解 |
|---|---|
| forward 契约调整侵入 | 方案 A 仅新增入口，纯 CPU 路径不变 |
| shader 双后端成本 | 首批仅 GLSL，DX12 按算子后补（直接写 HLSL） |
| 整批显存占用 / 大图溢出 | 显存预算 + image 算子阈值 + 缓冲池失败回退 |
| 反向数值不匹配 | GPU dispatch 后与 CPU 参考对拍验证（阈值判定），超标该算子回退 CPU |
| compute_shader.h 误改 | 明确其为弃用文件，新 shader 独立成文件 |

## 9. 与旧框架（AI/network）的关系
- 旧框架仅作参考：复用 `gpu_tensor` 共享 buffer 思路、`select_best_backend`、CPU/GPU 对拍、静默回退
- **不搬运代码**；新分支按自身"配置驱动 + 整批前向 + 算子自缓存"结构自行实现
- 新增目录 `compute/` + `gpu/` 不与旧 `AI/network/gpu/` 冲突

## 10. 已完成 / 后续

### 已完成（2026-09-01）

- [x] compute_device + compute_context 单例（后端自动最优 + 显存预算大图保护）
- [x] gpu_tensor（显存缓冲 + 主机镜像 + LayoutKind 布局标记 + 形状信息）
- [x] ComputeInput / ComputeOutput 设备感知 IO
- [x] GpuOperator 基类（forward_device + backward_device + 内嵌分发 + 最少传输）
- [x] OperatorBase 钩子：supports_gpu() / forward_device() 默认回退
- [x] 激活算子 GPU 核（ReLU/Sigmoid/Tanh/LeakyReLU）— forward + backward
- [x] Pooling GPU 核（Max/Avg 2×2 stride=2）— forward
- [x] Dense GPU 核 — forward + grad_input/grad_weights/grad_bias
- [x] BatchNorm GPU 核 — batch_stats_forward + bn_output + backward
- [x] Conv2d GPU 核 — forward direct + grad_input/grad_weights/grad_bias
- [x] DAGTrainer / InferenceEngine 端到端 GPU 前向接入
- [x] DAGTrainer backward GPU 接入
- [x] 命令批录优化（begin_batch / end_batch_submit）
- [x] GpuTensor 形状信息（解决 BN B>1 问题）
- [x] 14 项 GPU 对拍全通过（max_diff < 5e-7）
- [x] GLSL 约束遵守：push_constant_1_N + int 类型

### 待后续

- C2f / SPPF / DetectHead / DFL 等复合算子 GPU 化
- 其余算子 DX12 HLSL：conv2d / dense / pooling / activation 仍仅 GLSL、DX12 下回退 CPU（**silu 与 CBS 已 DX12 原生落地，2026-09-02**：`cbs_shader.h` 新增 `k_conv_bn_silu_forward_hlsl`、`elementwise_shader.h` 新增 silu 前/反向 HLSL，新增双后端测试 `test_gpu_dx12_cbs_silu`）
- 多后端（Vulkan/Metal，若有）按 RHI 就繁原则演进
- 最少传输深度优化（router 存 ComputeOutput，GPU buffer 跨层共享）
- test_inference 既有缺陷排查
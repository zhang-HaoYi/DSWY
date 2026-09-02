# YOLOv8 融合算子方案（GPU 全 DAG 贯通）

> 日期：2026-09-01
> 模块：AI/neural\_network（神经网络分支）
> 状态：**方案已实施，部分落地**（自动推导融合 + CPU 首轮已落地；**推理融合 CBS GPU 已生效，2026-09-01**（dispatch 0→16 实证）；**训练端 GPU 全 DAG 尚未达成**（GL batch 录制 0x1282 与反向贯通两遗留待办）；C2f/SPPF 等 GPU 化仍在待后续）
> 文档类型：spec（设计方案）

## 0. 背景：GPU 全 DAG 崩溃问题描述

对真实单图数据集跑 `test_gpu_cpu_benchmark`（device=RHI/OpenGL）时，完整 YOLOv8 DAG 走 GPU 在 dispatch 处报 `GL_INVALID_OPERATION(0x1282)` 并崩溃。

**根因（结构层面）**：YOLOv8 DAG = `conv2d → batch_norm → silu`（主干反复）+ `c2f` + `sppf` + `upsample` + `concat` + `detect_head`。当前仅 **conv2d / batch\_norm** 有 GPU 核；而 **silu（独立 CPU 算子，activation GPU 核只有 relu/sigmoid/tanh/leaky）、c2f、sppf、upsample、concat、detect\_head 均未 GPU 化**。于是 GPU 路径变成「GPU conv/bn ↔ CPU silu/复合算子」每层 ping-pong：GPU conv/bn 产出 → `get_as_cpu` 批内下载（触发 `flush`）→ CPU silu → 下一 GPU conv 再上传……这些往返穿插在同一 `begin_batch` 录制中，反复切换/污染 GL pipeline 状态与 buffer 生命周期，最终 dispatch 报 0x1282 并崩溃。**关键被忽视断点：silu 是每层 conv 后必有的一环，却从未 GPU 化。**

## 1. 目标

让 YOLOv8 **backbone+neck 前向全程驻留 GPU**，消除 GPU↔CPU 每层往返与上述 GL 状态冲突；merge/correct 推理与训练**前向**在 GPU 上跑，使全 DAG 不再崩溃、推理时间可比。detect 末段仍转 CPU 解码（少下载）。

## 2. 核心决策（已与用户敲定）

| 决策点      | 结论                                                                                                                                   |
| -------- | ------------------------------------------------------------------------------------------------------------------------------------ |
| 融合算子接入方式 | **自动推导融合**：DAGBuilder 按 `connections` 拓扑序做模式匹配，把连续 `conv2d→batch_norm→silu` 三连自动降级为单一 `conv_bn_silu` 融合算子（config 不变，符合"配置驱动、不污染结构"）。 |
| 首轮范围     | **先主干贯通**：`CBS(ConvBnSiLU+Silu GPU 核)` + `Concat GPU` + `Upsample GPU`；C2f / SPPF / DetectHead GPU 留待后续。                             |
| 训练反向     | **暂缓 GPU**：融合算子只做前向 GPU；反向回退到保留的 CPU 子算子链（GPU 反向见"待后续"）。                                                                             |

> 自动推导可行性依据：配置内算子必须按先后顺序经 connections 构成拓扑序，`conv→bn→silu` 是"单入单出叶子链"（bn 仅一个上游 conv、一个下游 silu），模式唯一、易匹配。

## 3. 融合算子设计

### 3.1 自动推导（构建期 pass）

- 位置：`runtime/dag_builder.cpp`（或新增独立 pass，在 `DAGBuilder::build` 内、算子实例化前）。

- **开关字段**：是否执行该自动融合 pass 由 `NetworkConfig::operator_fusion`（默认 `true`）控制——开启则自动折叠（推理态 CBS 快路径），关闭则保留原始独立的 conv/bn/silu 算子（供训练态走各自 GPU forward+backward）。底层的 pass 辅助函数名 `fuse_conv_bn_silu(config)`（DAG 内部实现函数）不随字段改名变动。

- 判定：以拓扑序扫描，匹配 `type==conv2d → type==batch_norm → type==silu` 且均为单入单出（各自上游/下游唯一）。

- 命中后：合并为单个 `conv_bn_silu` 算子节点，**保留原 conv/bn/silu 三个算子对象**（供 CPU 回退 / 反向委托），DAG connections 重连（三连的输入直连融合算子、融合算子输出接管原 silu 的下游）。

### 3.2 CBS（conv\_bn\_silu）融合算子

- **参数**：conv 权重 `W[OC,IC,K,K]`、bias `b[OC]`；bn `γ,β,running_mean,running_var`（训练态用 batch 统计）。

- **前向公式**（推理/前向，消去 BN 到 conv）：
  `y = σ(Wx+b )` 之后再应用 BN+SiLU 简化 —— 更稳的写法是不合并权重，shader 内分步：

  1. `z[oc] = conv(x, W, b)` → 2) `z' = (z - μ[oc])·inv_std[oc]·γ[oc] + β[oc]` → 3) `y = z'·σ(z')`（SiLU/σ=sigmoid）。
     或**权重融合**（推理态可预合成 `W'=γ/σ·W, b'= (b-μ)·γ/σ + β`）只跑一步 conv+silu。训练态因 batch 统计须分步。首版建议：shader 分步（传入 W,b,γ,β,μ,var），一个线程一个输出像素，复用 conv2d 前向思路 + BN + silu。

- **shader**：独立 `cbs_shader.h`（GLSL 430，`push_constant_1_N` + `int`，batch-major `[B,C,H,W]`）。

- **silu GPU 核**：给 `activation_operator`（或独立）补 `act==4`（silu/swish `x·σ(x)`），消除每层断点。

### 3.3 Concat GPU 核

- 沿通道维（dim=1）batch-major 拼接，多输入 → 单输出 `[B, ΣCi, H, W]`。shader 按输出 (b,c,h,w) 计算源输入索引。独立 `concat_shader.h`。

- 多输入 `ComputeInput`：框架需支持多输入 GPU 前向（现有 `forward_device` 为单输入，需扩展多输入路由或作为独立算子接受 vector 输入）。

### 3.4 Upsample GPU 核（最近邻×2）

- `y[b,c,2*hy,2*wx] = x[b,c,hy,wx]`，每线程一个输出像素。独立 `upsample_shader.h`。

## 4. 训练反向策略（暂回退 CPU）

- 融合算子 `forward_device` 走 GPU 前向（含缓存该层输入，供反向）。

- `backward`：委托给**保留的 CPU 子算子链**（conv→bn→silu 的 CPU backward），用融合前向缓存的输入喂给子链以得到与 GPU 前向一致的梯度。逐子 CPU 反向，保证梯度正确（数值可能与前向 GPU 有微小浮点差，阈值内）。

- **已知注意**：GPU 前向与 CPU 子链反向之间的缓存一致性是实现要点；若实现过复杂，首版可退化为「训练整体仍走非融合 CPU 链」、融合算子仅用于**推理** GPU 前向——二选一，实施时先保正确。

## 5. 接入 / CMake

- 新算子类 `operators::ConvBnSiLUOperator`（多继承 `OperatorBase(CompositeOperator)` + `gpu::GpuOperator`，复合算子承载子算子管理/参数收集/级联 set\_training/反向委托）+ `ConcatGpuOperator` / `UpsampleGpuOperator`，注册进 `operator_registry`；shader 独立成 `gpu/shaders/{cbs,concat,upsample}_shader.h`。

- 自动推导 pass 输出 `resolved_config` 传入 `DAGBuilder`；CMake `mylib_ai_neural_network` 源列表加入新算子/shader（头为主，源若有则登记）。

### 5.1 融合算子 GPU 化（提交 964de7b，2026-09-01，已落地）

- **silu GPU 核**：`SiluOperator` 多继承 `OperatorBase + gpu::GpuOperator`，`supports_gpu()=true`、`gpu_kernel_supported()=true`，实现 `forward_device`（forward + backward，仿 activation 样板）；`elementwise_shader.h` 新增 silu 前向 `y=x·σ(x)` / 反向 `dX=dY·(σ+x·σ·(1−σ))` 两段 GLSL。

- **CBS GPU 接入**：`ConvBnSiLUOperator` 增加 `supports_gpu()=true`、`gpu_kernel_supported()=true`、`forward_device()`、`forward_gpu_impl()`：

  - **训练态** `forward_device → training_gpu_forward()`：逐子算子（conv2d/batch\_norm/silu）调 `forward_device` 委托各自 GPU 核（设备一致性 + 最少传输，后层自管理）。

  - **推理态** `forward_device → run_gpu_forward() → forward_gpu_impl()`：权重预合成（`W'=γ·inv_std·W`、`b'=γ·inv_std·(b−μ)+β`）+ 单一 CBS shader（新 `gpu/shaders/cbs_shader.h`，每线程一个输出像素，`glDispatchCompute(OW, OH, B*OC)`）。

  - GPU 失败回退 CPU forward。

- **conv2d 访问器**：`conv2d_operator.h` 新增公开结构访问器 `get_in_channels()/get_out_channels()/get_kernel_size()/get_stride()/get_padding()`，供 CBS 预合成读取卷积结构参数。

- **dispatch 观测**：`rhi/compute_shader.h` 的 `compute_shader_dispatcher` 增加线程安全的 dispatch 计数（`std::atomic dispatch_count_` + `dispatch_count()/reset_dispatch_count()`，`dispatch_global` 内自增）；`test_gpu_cpu_benchmark` 的训练/推理用例打印 "GPU 真实 dispatch 次数"（`TrainBench/InferBench.dispatches_gpu`），用于判别 GPU 算子是否真实分发（而非 CPU 回退）。

## 6. 风险与回退

| 风险                        | 缓解                                                                                                                                                                         |
| ------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 自动匹配误伤无关三连                | 仅对单入单出叶子链、类型精确匹配；保留原算子可回退                                                                                                                                                  |
| GPU 前向 / CPU 反向缓存不一致      | 融合 forward 显式缓存输入；不达标则训练整体退回非融合 CPU                                                                                                                                        |
| 多输入 GPU 前向（Concat）框架缺失    | 现有 `forward_device` 为单输入；Concat 的 GPU 多输入需扩路由或单独多输入接口                                                                                                                      |
| 训练损失基线漂移                  | 训练路径保持 CPU 基线（24.36→8.68），融合只加速前向；回归用 `test_yolov8_real_train` 复核                                                                                                          |
| **GL 后端 batch 录制 0x1282** | 首次真走 GPU 训练才暴露：启用 batch 录制时 GL dispatch 前报 `GL_INVALID_OPERATION(0x1282)` 崩溃（疑似描述符集/管线 bind、pipeline 裸指针）；禁用 batch 后无 GL 错误。属既有框架深层 GL 后端批处理 bug，非本方案引入，待专项修复（训练态 GPU 遗留①） |
| **训练态 GPU 反向未贯通**         | GPU 子链前向（conv2d/bn/silu 子链在跑）结果/反向委托未贯通训练循环，训练 loss=0（训练态 GPU 遗留②）；反向 GPU 委托与 loss 贯通后训练态 GPU 全 DAG 方达成                                                                    |

## 7. 待后续

> **已落地**：推理 DAG GPU 混合路径（设备一致性 + 最少传输）已于 2026-09-01 修复并接通——`execute_dag_forward_` 的 source/单输入 GPU 前向 `store_compute` 保留 GPU、单输入后层自管理（`from_gpu` 零传输共享 / `from_cpu` 自上传 / `get_as_cpu` 自动下载回退 CPU）、多输入逐个 `get_as_cpu` 后层自下载；`test_gpu_cpu_benchmark` 推理端放开"GPU 全 DAG 待修"guard，GPU 推理 30 轮跑通不再崩溃、GPU/CPU 输出 `max_diff=0` 完全一致、时间比 1.01x。**该"最少传输深度优化"的推理侧已落地。**

> **已落地（提交 964de7b，2026-09-01）——推理融合 CBS GPU 已生效**：silu GPU 核（forward+backward，`elementwise_shader.h` 增 silu 前/反向 GLSL）+ CBS 推理 GPU 路径（BN 权重预合成 `W'=γ·inv_std·W, b'=γ·inv_std·(b−μ)+β` + 单一 `cbs_shader.h`，`glDispatchCompute(OW,OH,B*OC)`）+ 训练态子链 forward\_device 委托 + dispatch 计数观测。**实测（test\_gpu\_cpu\_benchmark）**：推理端 GPU dispatch 从 0 → 16（CBS 等 GPU 核真实运行），GPU/CPU 输出一致（推理用例 PASSED），推理融合 CBS GPU 已生效。**训练端** GPU dispatch 非 0（conv2d\_forward/bn\_stats\_forward/bn\_output/silu\_forward 子链在跑），但**训练端 GPU 全 DAG 尚未达成**（见下述两遗留）。

> **已落地（2026-09-02）——DX12(HLSL) 补齐 CBS 与 silu（silu/CBS 已领跑 DX12 原生支持）**：`gpu/shaders/cbs_shader.h` 新增 `k_conv_bn_silu_forward_hlsl`（DX12 原生 HLSL，含 push\_constant\_1\_9/10/11 占位对齐 cbuffer），算子按 `compute_context.backend()==directx12` 选 HLSL 否则 GLSL；`gpu/shaders/elementwise_shader.h` 新增 silu 前向/反向 HLSL。新增测试 `test_gpu_dx12_cbs_silu`（tests/ai/neural\_network/test\_gpu\_dx12\_cbs\_silu.cpp，OpenGL+DX12 双后端 SiLU/CBS 前向反向对拍，验证 PASSED，max\_diff\~1e-7），CMakeLists 已登记。**说明**：silu 与 CBS（融合算子推理态）已 DX12 原生；而 conv2d / batch\_norm / dense / pooling / activation 等其他算子仍仅 GLSL，DX12 下会回退 CPU。

**仍待办**：

- C2f / SPPF GPU 融合（含内部 conv/bn/silu + maxpool + concat + shortcut）

- DetectHead GPU 解码

- **训练态 GPU 反向与 loss 贯通（训练端 GPU 遗留②）**：GPU 子链前向结果/反向委托未贯通训练循环，训练 loss=0；需打通训练态 GPU 反向 + 梯度回传后训练端 GPU 全 DAG 方达成

- **GL 后端 batch 录制 0x1282 修复（训练端 GPU 遗留①）**：启用 batch 录制时 GL dispatch 前报 `GL_INVALID_OPERATION(0x1282)` 崩溃（疑似描述符集/管线 bind、pipeline 裸指针），禁用 batch 后无 GL 错误；`train_30_epochs_cpu_vs_opengl` 训练态 GPU 混合链路仍受此阻

- 其余算子 DX12 HLSL：conv2d / dense / pooling / activation 仍仅 GLSL，DX12 下回退 CPU（silu 与 CBS 已 DX12 原生，见上）

## 8. 验收

> **误报纠正（提交 964de7b，2026-09-01）**：此前文档（本 spec §7/§8、CHANGELOG、CONTEXT）曾声称"训练端 GPU 全 DAG 验收达成"，**该结论错误**——当时融合算子纯 CPU、全走 CPU 回退，"GPU 可运行"只是 CPU 回退不崩溃，并不能证明 GPU 生效。本轮为 `compute_shader_dispatcher` 增加 dispatch 计数观测后实测：推理端 GPU dispatch 0→16（CBS 等 GPU 核真实运行）、训练端 GPU dispatch 非 0（conv2d/bn/silu 子链在跑）但训练 loss=0 且遇 GL batch 0x1282。**据此纠正：推理融合 CBS GPU 已生效；训练端 GPU 全 DAG 尚未达成。**

- **推理融合 CBS GPU（本轮验收，✅ 已达成）**：`test_gpu_cpu_benchmark` 推理端 GPU dispatch 从 0 → 16（推理融合 CBS shader + silu/conv2d/bn 等 GPU 核真实 dispatch），GPU/CPU 输出一致（推理用例 PASSED），推理 DAG 混合链路跑通不再崩溃。**推理融合 CBS GPU 已生效。**

- **训练端 GPU 全 DAG（❌ 未达成）**：训练态 GPU dispatch 非 0（conv2d\_forward/bn\_stats\_forward/bn\_output/silu\_forward 子链在跑），但仍有两个遗留——① 启用 batch 录制时 GL dispatch 前 `0x1282` 崩溃（GL 后端批处理底层 bug，禁用 batch 后无 GL 错误）；② 训练 loss=0（GPU 子链前向结果/反向委托未贯通训练循环）。`train_30_epochs_cpu_vs_opengl` 训练端 GPU 验收待两项打通后方达成。

- `test_gpu_cpu_benchmark` 推理端从"待修跳过"改为可运行：GPU 推理 30 轮完整跑通不再报 `0x1282`/崩溃，GPU/CPU 输出 `max_diff = 0.000000` 完全一致，时间比 1.01x（推理侧已达成，2026-09-01）。

- 前向数值对拍：融合 DAG vs 非融合 DAG 输出 `max_diff < 阈值`；**✅ 推理侧已达成足够容差**（GPU/CPU 对拍 `max_diff < 5e-2`，实测 0）。

- `test_yolov8_real_train` CPU 基线不漂移（24.36→8.68）；推理（融合 GPU）与 CPU 结果一致。**✅ 已达成（CPU 训练基线不漂移：首轮 24.3560 → 末轮 8.6814；推理 GPU/CPU 结果一致）。**

### 8.1 推理融合双模式性能对拍（实测，2026-09-02）

为量化「融合开/关」在推理端的时间与 dispatch 差异，`test_gpu_cpu_benchmark` 推理基准扩展为双模式 × 双端（CPU/OpenGL）四组对拍，实测通过（benchmark 2 PASSED，GPU/CPU 输出 `max_diff=0.000000`）。

**实测环境**：真实单图检测数据集；推理 30 轮、空白模型（YOLOV8N，输入 640×640，显式 1 类）；CPU 为 AVX-512。

| 推理模式                                                  | 端           | 总耗时           | 平均每轮                | GPU dispatch | GPU/CPU 时间比   |
| ----------------------------------------------------- | ----------- | ------------- | ------------------- | ------------ | ------------- |
| 融合开（`operator_fusion=true`，conv\_bn\_silu/CBS 单 pass） | CPU         | 7694\~7710 ms | 约 256.5\~257.0 ms/轮 | -            | -             |
| 融合开                                                   | OpenGL(GPU) | 约 8522 ms     | 约 284.1 ms/轮        | 2730         | 约 1.09\~1.11x |
| 融合关（`operator_fusion=false`，独立 conv/bn/silu 算子）       | CPU         | 7679\~7742 ms | 约 256\~258 ms/轮     | -            | -             |
| 融合关                                                   | OpenGL(GPU) | 约 8401 ms     | 约 280.0 ms/轮        | 3570         | 约 1.09x       |

**结论**

- **融合确实减少了 dispatch 次数**：融合关 GPU dispatch（3570）高于融合开（2730）。

- 但整体推理时间两者相当（GPU 端融合开仅略慢约 1.09x）——融合的推理加速收益在「空白模型/小图」下不明显，与既有 CHANGELOG 记载的「CPU 融合推理净收益 <100ms/轮」一致。

- GPU 端此时比 CPU 略慢（\~1.1x），因 GPU 小图推理仍受每轮同步/多算子开销主导。

- 两端 GPU/CPU 输出 `max_diff=0.000000`，数值完全一致。


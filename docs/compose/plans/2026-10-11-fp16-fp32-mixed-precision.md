# fp16 与 fp32 混合精度加速 实施方案

> 目标：为 YOLOv8 训练路径引入 **fp16/fp32 混合精度**（主权重 fp32、前向/反向 fp16），缓解 batch=20 下 1 batch 3.8s 的训练耗时与显存/带宽压力（成熟库同场景基准约 1.6s，数据来源=任务输入，**待实现者复测**）。
>
> 核心约束：**配置驱动网络**不变——精度是**训练行为**，开关进 `TrainConfig`；网络结构（NetworkConfig）、损失数学（loss 白名单）、RHI 抽象（无类型字节缓冲）三者一律不动其配置面与哲学。

> **实施状态**：阶段 1（本方案书）已完成，**代码零改动**。全部结论分【已核实】（file:line 实读）与【待验证】两类，供下一任实现者照此施工。**修复轮（2026-10-11，用户质量审查五项意见已并入）**：① 终端 logits 低 conf 分布对拍升为开 ON 轨前置闸门（新增 §10「P2-前置」）；② §9.2⑤ 带状容差 ε₁/ε₂ 量化定死；③ fp16 权重缓存每步回写一致性（§3.3 #10 + §9.2⑦）；④ P4 增已修项 ON 下保持验证；⑤ P5 预期管理写死判据。

## 0. 硬约束总表（全文依据，逐条对应第 1~12 章）

| # | 约束 | 落点章节 |
|---|---|---|
| C1 | 开关 = `TrainConfig::autocast`（`dag_trainer.h:44` 现无此字段）；**主权重 fp32、前向/反向 fp16**，非全切 fp16；默认 false；**autocast=0 时与现状位级一致**（本仓纪律：`denom_scope=sample` 缺省、`size_select_gamma=0` 缺省、`RHI_*` 环境变量回退先例） | §2 / §8 / §9 |
| C2 | loss scaling——防小梯度 fp16 下溢 | §4 |
| C3 | BN 在 fp16 下数值稳定性——BN 正常性 1.14.31 刚定案（stale x_hat 缓存已修），改精度必须重验 | §5 |
| C4 | 归约 fp32 累积——softmax/layernorm/BN/GEMM 归约必须 fp32（存储可 half） | §6 |
| C5 | 自定义算子逐个过：c2f / detect_head / ciou / dfl 各给明确结论 | §7 |
| C6 | 与 hex/FNV 位级基线兼容——fp16 开启后位级对拍仅 ON 轨失效，重建**双轨**回归体系 | §9 |
| C7 | RHI 抽象路径不变（buffer 无 dtype、dispatcher 公有接口不动）；**RHI 代码允许扩展**（如给 DX12 加 DXC 编译路径），抽象哲学不变 | §3 / §8 |
| C8 | AI/神经网络「配置驱动网络」核心哲学不变（NetworkConfig / LossConfig 白名单 / 注册表插件化 / TrainConfig 训练行为） | §2 |

## 1. 背景与目标

- 【任务输入·待复测】yolov8n 实际 batch=20 下 1 batch 耗时 **3.8s**，成熟库同场景基准 **1.6s**。
- 【已核实】全仓 C++ 代码**零 autocast / loss_scale / GradScaler 实现**（repo 级 grep `autocast|loss_scale|GradScaler` 于 `*.h/*.cpp` 零命中）。唯一参照是官方参考源 `src/AI/neural_network/training/official_upstream/loss.py:16`（import autocast）与 `:45`（`with autocast(enabled=False, ...)`——官方 loss 计算强制 fp32，佐证「loss 不进 fp16」是业界同款语义）。
- 【已核实】现状全链 fp32：`core/tensor.h:36` Tensor 存储 = `aligned_vector<float>`；`basic/parameter.h` 主权重 fp32 + `version()` 版本号（`:60`/`:63`/`:67`，优化器更新置脏、GPU 权重驻留缓存靠它失效——**fp16 化不改变该机制**）。
- 【已核实·归因隔离】demo 训练 **3.9→4.2 s/step** 回退正在取证（跨 exe 阶跃、γ 均 0、非 `size_select_gamma` 引入，根 `README.md:93`）——**与本任务无关**，性能 A/B 必须同 exe 同构建，禁止把该回退归因于 fp16 或反向归因。

### 性能路线与如实预期（分阶段 A→B）

| 路线 | 内容 | 收益 | 局限 |
|---|---|---|---|
| **路线 A**（先做） | **存储 fp16 + 计算仍 fp32**：张量在 GPU 缓冲以半精度存放，着色器读入即转 float 计算、写出转 half | 激活/col 缓冲显存与带宽**减半**，批内 IO 字节减半，先解显存压力与传输瓶颈 | ALU 吞吐不变（fp32 速率）→ 对 3.8s 的**计算段**改善有限 |
| **路线 B**（主攻 1.6s） | **原生 fp16 计算**：GEMM/卷积以 fp16 乘加（fp32 累加器） | 现代 GPU fp16 ALU/tensor 吞吐 2×~8×——冲 1.6s 的主路 | 需 GL 扩展 + DX12 引入 DXC（SM6.2），见 §8 / §11 |

阶段顺序 A→B：A 先把数据布局、边界转换、回归双轨建好，B 只换着色器计算形态，风险递进可控。

## 2. 开关与配置面

### 2.1 `TrainConfig::autocast`（唯一总开关）

【已核实】主 `TrainConfig` 在 `include/AI/neural_network/training/dag_trainer.h:44`（epochs/batch_size/device/lr/…/export_cfg/vis_cfg/report_cfg，**通读 :45-140 无任何精度字段**）。建议增量（风格对齐既有 `std::optional` 字段群 :65-74）：

```cpp
// ── 混合精度（fp16/fp32）──
bool  autocast = false;                 ///< fp16 混合精度训练：主权重 fp32、前向/反向 fp16。
                                        ///  false（缺省）= 与现状位级一致（C1）
float loss_scale_init = 0.0f;           ///< 动态 loss scale 初值（0=默认 65536；仅 autocast=1 生效）
int   loss_scale_growth_interval = 0;   ///< 连续健康 N 步后 scale×2（0=默认 2000；见 §4）
```

> ⚠️ 脚注【已核实】：`include/AI/neural_network/training/trainer.h:29` 存在**同命名空间同名**的旧版 `struct TrainConfig`。两者直接 include 无重叠（`trainer.h` 直接包含者 5 个 TU：`trainer.cpp`/`test_detection_loss`/`test_overfit_single_image`/`test_trainer`/`test_yolov8_train`；`dag_trainer.h` 29 个——逐一核对无同含；**传递包含未逐一证明**）。**autocast 只加到 `dag_trainer.h:44` 主结构**；给旧 `trainer.h` 加字段属范围外，若未来同 TU 相遇先解决重定义再谈。

### 2.2 传播链（demo → run → RAII 精度状态）

```
examples/yolov8_demo/train_yolov8.cpp:197  build_train_config()
    + cfg.autocast = app_cfg.autocast        （TrainAppConfig :61 同步加字段，默认 false）
        │
        ▼
dag_trainer.cpp:243  DAGTrainer::run(dataset, cfg)          （:2215 为 run(cfg) 薄包装）
    + compute::precision_scope scope(                        （新增 RAII，见 §3.2）
        cfg.autocast && cfg.device != compute_device::CPU);
        │  device==CPU && autocast==1 → 打一次 _war「autocast 仅 GPU 路径生效，本设备 no-op」，
        │  scope 不激活（零行为变化）
        ▼
compute::compute_context::instance()   （compute_context.h:41 单例，精度状态成员挂这里）
    + bool fp16_storage_ = false;      （缺省 false；仅 scope 生活期内为 true）
        │
        ├── allocate_gpu_tensor / upload_to_gpu / download_from_gpu 消费（§3.3 收口）
        ├── 算子着色器选择点消费（backend × precision 两轴选变体，§7/§8）
        └── 析构复位 false
```

- 【已核实】`compute_context` 单例被**推理共用**（`inference/inference_engine.cpp:115` `instance()`；全 src 20+ 文件引用）⇒ 精度状态**必须 RAII 设置/恢复包在 `DAGTrainer::run` 内**，`InferenceEngine` 不构造 scope ⇒ 推理零影响。
- 【已核实】设备枚举仅 `CPU`/`RHI` 两种（`compute/compute_device.h:17-19`）；demo 映射 `train_yolov8.cpp:201-203`（None→CPU，OpenGL/DirectX12→RHI）。

### 2.3 配置驱动哲学对照表（C8）

| 配置面 | 放什么 | 不放什么 | 理由 |
|---|---|---|---|
| `TrainConfig`（dag_trainer.h:44） | `autocast`、`loss_scale_*` | —— | 精度是**训练行为**，与 `device`/`optimizer`/`max_grad_norm` 同层 |
| `NetworkConfig` / `OperatorConfig` | ——（本方案零新增） | 精度字段 | 网络结构与精度正交；同一 JSON 应可 OFF/ON 双跑对拍（否则 ON 轨无法与 OFF 轨同配置对照） |
| loss 白名单（`yolov8_loss.cpp:117-130`，24 键 = 19 分配器 + 5 loss 侧） | ——（**不新增精度键**） | `autocast`/`fp16`/`loss_scale` | 精度不改变损失数学；新增键会污染白名单累积语义与 `serialize_config` 回环（`:1754`），且违反「精度归 TrainConfig」分层 |
| RHI 配置面 | —— | 精度语义 | `rhi::buffer` 无 dtype（`include/rhi/resources.h:15` 起只有 map/unmap/get_size/readback 字节接口）⇒ 精度是 **AI 层数据布局问题**，RHI 只管字节（C7） |
| RHI 环境变量 | 仅路线 B 敌障回退开关（§8） | 训练主开关 | 先例：`gl_command.h:28-32`（`RHI_GL_DISPATCH_DEBUG_LOG`/`RHI_GL_FULL_ERROR_CHECK`/`RHI_GL_LEGACY_ALL_BARRIERS`） |

## 3. 总体架构

### 3.1 精度策略表（逐类张量，autocast=1 时）

| 张量类 | OFF（缺省） | ON | 依据/备注 |
|---|---|---|---|
| CPU `Tensor`（数据、梯度、loss 输入） | fp32 | **fp32 不变** | loss/assigner 全 CPU（C5） |
| `Parameter` 主权重 | fp32 | **fp32 不变** + `version()` 失效机制不动 | C1 硬约束「主权重 fp32」 |
| GPU 激活（router 流转的 feature/logits） | fp32 存储 | **fp16 存储**（A：packed half，计算 fp32；B：half 计算） | 主收益点 |
| GPU 权重缓存（`ensure_params_on_gpu`） | fp32 | **fp16 存储**（P2 后期；读入转 fp32/直接 half 乘） | 省权重显存；主权重仍 fp32，**每步回写触发点见 §3.3 #10**（step 更新 `version++` → 下一前向按 version 失效重传，禁多步复用旧缓存） |
| 参数梯度 pending scratch（`gpu_pending_dw_/db_`） | fp32 | **fp32 不变** | 量小（每算子 OC×IC）；loss scale 解除/扫描在 CPU 侧（§4），fp32 保扫描语义 |
| BN 统计 mean/var/std + gamma/beta + running_* | fp32 | **fp32 不变**（硬约束 C3/C4） | `batch_norm_operator.h:132-153` 缓存群全部保持 |
| loss + assigner + ciou + dfl | CPU fp32 | **CPU fp32 不变** | C5；官方同款（loss.py:45 `enabled=False`） |
| 终端预测下载（`get_as_cpu` → loss） | fp32 | **fp16→fp32 转换后进 loss** | 标准 AMP 语义：loss 在 fp32 吃上游舍入后的输入；**受 §10「P2-前置」低 conf 分布预检门控**，偏移则先启用「终端 logits 强制 fp32」开关再开 ON |
| 终端反向梯度上传（Prologue） | fp32 | **fp32 清洗均值化 → ×S → fp16 转换上传** | §4 缩放点 |
| 输入图像上传 | fp32 | fp32→fp16（转换收口） | 归一化 0..1 数据，half 足够 |

### 3.2 数据流图（autocast=1，路线 A 形态）

```
数据集样本 [C,H,W] fp32
   │  upload_to_gpu（compute_context 边界：fp32 → packed fp16）        ← 转换收口①
   ▼
forward_device 链（dag_trainer.cpp:653/:724）—— 全程 fp16 存储驻留
   conv2d / bn / silu / c2f / sppf / detect_head(6×1x1) ...
   （着色器：unpack half → float 计算/归约 → pack half 写回；Route B 直接 half 乘 + float 累加）
   ▼
终端 get_as_cpu（dag_trainer.cpp:1493 "terminal_dl"）                  ← 转换收口②（fp16→fp32）
   ▼
CPU loss/grad（fp32：isfinite 清洗 + ×1/nb，:1591/:1640；assigner/ciou/dfl 全 fp32）
   ▼
×loss_scale S（fp32，唯一缩放点：:1653 store 前 / :1724 store 前）     ← §4
   ▼
backward_once（Prologue 终端梯度上传 :841-864：fp32×S → fp16 转换）    ← 转换收口③
   GPU 常驻反向链（conv2d backward 三核 / bn backward / c2f 编排…）
   Epilogue 参数梯度批尾读回（:1363-1386 collect→download_multi→finish→Parameter::grad，fp32）
   ▼
÷S + inf/nan 扫描（唯一解除点：:1725 backward 全部完成后、:1734 optimizer.step 前）← §4
   ▼
optimizer.step()（dag_trainer.cpp:1734；optimizer.cpp:70 在 step()（:67）首部调 compute_clip_scale_
   = NaN/inf 置零防御 + max_grad_norm 全局裁剪 —— S 已还原，裁剪阈值语义不变）
```

### 3.3 改造点清单（file:line，均已实读）

| # | 文件:行 | 现状 | 改造 |
|---|---|---|---|
| 1 | `gpu/gpu_tensor.h:65` | `size_bytes() = element_count_ * sizeof(float)` 写死 | 加 `dtype` 成员（缺省 fp32）；`size_bytes()` 按 dtype（fp16=packed ⇒ `element_count_*2`）；`share_buffer`（`:75`）连带传播 |
| 2 | `compute/compute_context.h:176-204` | `allocate_gpu_tensor` 按 `element_count * sizeof(float)` 分配（:180-181） | 加 dtype 参数（缺省=当前精度状态）；预算/大缓冲日志字节随 dtype |
| 3 | `compute/compute_context.h:207-230` | `upload_to_gpu` 按 `gt.size_bytes()` 裸传 float host（:217-218） | fp16 张量：host fp32 → 临时 packed 缓冲转换后传；`note_bytes_up` 自动随 `size_bytes` |
| 4 | `compute/compute_context.h:273-289` | `download_from_gpu` host resize float + 按 size_bytes 裸读（:285-289） | fp16 张量：读 packed → 展开 fp32 进 host；**loss 永远拿到 fp32** |
| 5 | `training/dag_trainer.h:44` | 无 autocast | §2.1 三字段 |
| 6 | `training/dag_trainer.cpp:243` | run 入口 | RAII `precision_scope` + CPU no-op 告警 |
| 7 | `examples/yolov8_demo/train_yolov8.cpp:197` | build_train_config 无精度 | 透传 `app_cfg.autocast`（默认 false） |
| 8 | 各算子着色器选择点（例：`conv2d_operator.cpp:663-665` `cfg.shader_source = (backend==directx12)? hlsl : glsl`） | 两轴（backend） | 变三轴（backend × precision × GL 扩展），**选中 fp16 变体时 `cfg.name` 必须独立**——见下 |
| 9 | `rhi/compute_shader.h:243-258`（V7 `set_shader`） | 缓存键 = **`config.name` 非空时用 name**，否则源码前 32 字节 | ⚠️【已核实·与常见记忆不同】键**优先是 name**（`:256-258`；concat 变体拆名先例同因）⇒ fp16/fp32 变体若共用 `"conv2d_forward"` 会**错命中缓存**；变体一律独立 name（如 `conv2d_forward_fp16`），描述符指纹 `shader_cache_key_`（:272）随之分离 |
| 10 | 权重缓存链（`warm_prologue_params` 钩子 `gpu_operator.h:116`、各算子 `ensure_params_on_gpu` 缓存、`Parameter::version()` `basic/parameter.h:60/:63`） | fp32 权重缓存，按 `version()` 失效重传 | **fp16 权重缓存 × 每步回写一致性**：触发点 = `optimizer.step` 更新 fp32 主权重（`version++`）→ **下一前向 Prologue** `ensure_params_on_gpu` 按 version 失效**重传**（fp32→fp16 转换发生在此上传边界）；**禁止多步复用旧缓存**；ON 轨一致性断言（任抽张量 `convert(master fp32→fp16) == GPU 缓存位型`）见 §9.2⑦ |

> 转换点**收口在 compute_context 三函数**（#3/#4）的理由：全仓 CPU↔GPU 边界唯一处（批内 IO 审计 `batch_io`、显存预算、缓冲池、Prologue/terminal 计量全挂这里）；算子侧只感知「张量 dtype + 着色器变体」，`run_gpu_forward`（`gpu_operator.h:63`）等钩子**零接口变化**（C7）。

## 4. loss scaling（动态 GradScaler 式）

### 4.1 设计

| 项 | 值/语义 |
|---|---|
| 初值 | `loss_scale_init`（缺省 65536，PyTorch 同款；`0` 字段值=用该默认） |
| 缩放点 | **唯一**：检测分支 `grad_all` 完成 isfinite 清洗 + ×1/nb 之后、`store` 之前（`dag_trainer.cpp:1653` 前；两遍协议 :1591 与缺省路径 :1640 清洗均已落）；非检测分支 :1724 store 前同款（×1/nb 块 :1716-1723 之后）。fp32 乘法，一遍扫 |
| 传播 | 放大后的终端梯度经 Prologue（:841-864）上传进 fp16 反向链 → 下溢被 S 抬出 half 最小规格数 |
| 解除点 | **唯一**：全部 `backward_once` 完成后、`optimizer.step()`（:1734）**之前**——Epilogue 已把参数梯度落进 `Parameter::grad`（`conv2d_operator.cpp:567-583` `finish_pending_param_grads` → `weight_.add_grad_inplace`）。除以 S 后扫描非有限值 |
| inf/nan 处置 | 解除扫描发现非有限 → **丢弃本步**（全部 `Parameter::grad` 置零 + 跳过 `optimizer.step()`，直接 `zero_grad`）、`S ← S/2` |
| 增长 | 连续 `loss_scale_growth_interval`（缺省 2000）步健康 → `S ← S×2`，上限 2^24 |
| OFF | `autocast=0` ⇒ S≡1，缩放/解除两处短路（`if (S!=1)` 分支隔离）⇒ **零开销、位级一致**（C1） |

### 4.2 与既有防御的分工（不重复造轮子）

| 防线 | 位置 | 时点 | 职责 |
|---|---|---|---|
| ① loss 侧 isfinite 清洗 | `dag_trainer.cpp:1591`/`:1640` | 缩放**前** | 既有语义，保证进 backward 的终端梯度干净——**不动** |
| ② GradScaler inf 扫描（本方案新增） | :1734 前 | ÷S 后 | 检测 **fp16 反向链新引入**的溢出；驱动丢步/降档 |
| ③ optimizer NaN/inf 置零 + 范数裁剪 | `optimizer.cpp:34-45`（`compute_clip_scale_`：非有限整体置零）、`:70`（`step()` 首部调用） | step 内 | **最终防线**。⚠️ 关键：③ 会把 inf 置零**毁掉 ② 的信号** ⇒ ② 必须先于 step 执行；且若不先 ÷S 就裁剪，`max_grad_norm`（`optimizer.h:44`，`TrainConfig:56` 默认 10.0）阈值语义被放大 S 倍——**这就是解除点必须在 step 前的硬理由** |

## 5. BN fp16 数值稳定性（C3/C4）

### 5.1 已核实的事实基座

- `eps_ = 1e-5f`（`operators/batch_norm_operator.h:137`）。**fp16 最小规格数 ≈ 6.10e-5** ⇒ `var+eps` 若在 half 域做，eps 落入**非规格化区/被吞**，`sqrt(var+eps)` 直接失真——`var+eps`、`sqrt`、`inv_std` **必须 fp32**。
- 着色器：`gpu/shaders/batch_norm_shader.h` **4 对 GLSL+HLSL**（stats_forward :22/:229、output :88/:298、backward :116/:327、inference :192/:401）。现状 buffer 全 `float`（如 :27-31），eps 经 push constant 以 **fp32 位**传入（`epsilon_bits`，:34）；stats forward = 单线程/通道标量循环 sum/sum_sq（fp32 累积形态天然成立）。
- 【已核实·**与素材的一处出入**】backward 着色器绑定为 `X/dY/gamma/mean/var → dX/dgamma/dbeta`（:118-127），**由原始 X 与 mean/var 现场重算归一化，并不消费 x_hat 缓冲**；算子级 `gpu_xhat_`（`batch_norm_operator.h:152`）的用途是**回退 CPU 时经 `ensure_cpu_backward_cache_from_gpu_stats()` 重建 `cached_xhat_` 等 CPU 反向缓存**。素材「x_hat 供反向」表述需按此修正——两处都是 1.14.31 契约的一部分。
- 1.14.31 契约现状【已核实】：GPU 训练前向成功后**清空** `cached_xhat_/cached_inv_std_/cached_batch_mean_/cached_batch_var_`（`batch_norm_operator.cpp:465-474`，失败路径**不清**），防「cached_xhat_ 非空早退退化为一次性闩锁」的 stale 梯度（头注 `:101-113`）。

### 5.2 fp16 下的实现方式

1. **存储分工**：输入/输出激活（含 normalized 中间量）可 fp16 存储；`mean/var/std_dev`（每通道 C 长）、`gamma/beta`、`running_mean/var`、反向的 `dgamma/dbeta` **全部 fp32 小缓冲**（现有 `allocate_gpu_tensor(C)` 分配点显式传 `dtype=fp32`，不随精度状态）。
2. **归约**：stats forward 变体中，half 输入读入即转 float，`sum`/`sum_sq`/`var` 累积与 `1/sqrt(var+eps)` 全程 float（C4 规则「存储可 half、累加器必 float」，§6）。
3. **running stats 不变性**：【已核实】running 统计**唯一写点**是 CPU 前向 `batch_norm_operator.cpp:189-190`（fp32 滑动平均）；**GPU 训练前向未见任何 running 写点**（`forward_gpu_impl :305-478` 通读无 momentum/running）——此为既有行为，ON 轨**不得顺手改变**（是否属缺陷另案）。fp16 影响面 = batch 统计由 fp16 存储输入算出，经 fp32 更新公式后与 OFF 轨有微小差——进 ON 轨容差，不进 OFF 轨。
4. **1.14.31 缓存契约重验清单（ON 轨必跑）**：
   - [ ] `gpu_xhat_/gpu_stats_mean_/gpu_stats_var_` 的 dtype/shape/element_count 与新存储一致（`share_buffer` 传播 :730 一带）
   - [ ] GPU 前向成功仍清空四 CPU 缓存、失败不清（:465-474 分支对照）
   - [ ] `ensure_cpu_backward_cache_from_gpu_stats()` 惰性重建出的 `cached_xhat_` 是 **fp32 Tensor**（下载转换收口保证）
   - [ ] 连续 ≥2 batch 训练（回归 1.14.31 用例语境）无 stale 梯度、无「第 2 batch 沿用第 1 batch 统计」
   - [ ] GPU 反向 resident 分支与 CPU 回退分支梯度对拍（两分支同批）

### 5.3 专项测试设计

- 输入构造：含接近 eps 量级方差的通道（var≈1e-6、1e-4、1e-2、1）、极端 spatial（N×H×W 大累积）。
- 断言：`mean/var/inv_std` 相对误差 ≤ 按 half eps（2^-11≈4.88e-4）× 累积长度推导的包络，**超限逐元素归因**（禁宽容差掩盖——本仓梯度容差教训）；`var+eps` 在 fp32 域可复现（打印中间位型）。
- 反向：fp16 存储输入 vs 全 fp32 参考的 `dX/dγ/dβ` 对拍 + 1.14.31 stale 回归用例复跑。

## 6. 归约 fp32 累积（C4）——逐着色器清单

**规则：存储可 half、累加器必 float。** 半精度只允许出现在 load 之后的「被加数入口」与 store 之前的「和的出口」；一切 `for` 累加变量、共享内存分块和、内积中间量声明为 `float`。

| 着色器（`gpu/shaders/*.h`，GLSL/HLSL 成对） | 归约点 | fp16 规则 |
|---|---|---|
| `batch_norm_shader.h` stats_forward | 每通道 sum / sum_sq | float 累积（§5） |
| `conv2d_gemm_shader.h` gemm_tiled（BM=BN=BK=8，:9） | K 维分块累加器（共享内存） | **累加器 float**；A/B 操作数可 half 存（路线 B half 乘 + float 累加是 SM6.2 标准形态） |
| `conv2d_shader.h` forward / backward_weight（直接内积核 :23/:156） | K 维内积 | 同上 |
| `dense_shader.h` forward/backward_weight | 内积 | 同上 |
| `pooling_shader.h` avgpool_backward（:339/:670） | 窗口求和 | float；maxpool 无累积问题（比较可 half 保位一致） |
| `elementwise_*` / `concat` / `channel_slice` / `upsample` / `detect_assemble` / `layout_adaptor` / `elementwise_add` | **无归约** | 纯搬运/逐点：A 路线 unpack→float 点算→pack；B 路线 half 逐点 |
| loss Σ / assigner 对齐度（`yolov8_loss.cpp`） | CPU fp32 | 天然满足，不改 |
| **将来 softmax / layernorm**（混合架构 P1，当前缺失） | Σ/exp 归约 | **预留规则同上**；若届时上 fp16，max-subtraction 与分母必须 fp32 |
| `cbs_shader.h`（Conv+BN+SiLU 融合） | 内积 | 仅推理态单 pass——autocast 是训练行为，**推理不进 ON 轨**，N/A |

## 7. 自定义算子逐个结论（C5）

### 7.1 四个点名算子

| 算子 | 结论 | 理由与依据 |
|---|---|---|
| **c2f** | ✅ **进 fp16（经子算子策略自动继承）** | 【已核实】`c2f_operator.h:14-27`：`CompositeOperator + GpuOperator`，`forward_device` 逐子算子委托（cv1→chunk→bottleneck→cat→cv2），`backward_gpu_tensor` 全 GPU 编排。编排层（`_channel_slice`/`_elementwise_add`/concat 搬运）只搬字节 ⇒ 变体按 half 搬；瓶颈 conv/silu 走各自 fp16 策略。**要点**：编排层缓冲 `element_count` 不变、字节数减半，`share_buffer` 的 shape 传递（`gpu_tensor.h:75`）不变；shortcut 残差加法在路线 A 为 fp32 加（读回 float）/路线 B 为 half 加（风险：深链累加舍入——进 ON 轨对拍） |
| **detect_head** | ✅ **头卷积进 fp16；组装半精度搬运；终端输出转 fp32 进 loss；反向保持现状** | 【已核实】`detect_head_operator.h:11-17` 头注：`forward_multi_device` = 6 个 1x1 头 GPU 驻留前向 + `detect_assemble` 组装为与 CPU 同布局 1D logits（`detect_assemble_shader.h:5-7`：不做 NMS/DFL 解码，loss 吃 raw logits 布局）；**反向仍走 CPU `backward_multi`（阶段 1）**（:16，`:54` 声明、`.h:79` flush 恒空注释）⇒ 反向梯度在 CPU fp32，仅 Prologue 上传段（:841-864）涉 fp16 转换。组装核无归约（§6 表），可直接 half 搬运。头 1x1 卷积权重缓存 fp16 后 `warm_prologue_params`（`:76`）走转换收口。**终端 logits 低 conf 段舍入影响受 §10「P2-前置」闸门把关**（偏移即输出边界强制 fp32） |
| **ciou** | ⛔ **保持 fp32，零改动** | 纯 CPU loss 侧（`yolov8_loss.cpp` + `core/ciou_geometry.h` ρ² 单源，头注 :1-14「位级一致约定」）；**无 GPU 实现**。autocast=0 位级不变；autocast=1 时输入经终端 fp16→fp32 舍入，但 **CIoU 数学全程 fp32** |
| **dfl** | ⛔ **保持 fp32，零改动** | 同上——纯 CPU loss 侧（`yolov8_loss.cpp` DFL 分支），无 GPU 实现；logits 输入经终端转换已 fp32 |

### 7.2 其余 GPU 算子就绪矩阵

| 算子/着色器 | GLSL/HLSL 覆盖【已核实】 | 进 fp16 改动点 | 风险 | 结论 |
|---|---|---|---|---|
| conv2d 直接核（forward/backward_input/weight/bias ×2） | `conv2d_shader.h` :23/:89/:156/:223 + :262/:334/:403/:470 | 新增 fp16 变体 8 份（独立 name）；累加器 float | backward_weight 双重求和精度 | P2 进 |
| conv2d im2col+GEMM | `conv2d_gemm_shader.h` :32/:103 + :171/:241 | col 缓冲 fp16（**K² 放大，收益最大点**，头注 :11）；GEMM 累加器 float | im2col 与 GEMM **两阶段 dtype 必须联动**（col 半精度则 GEMM 读端同步改） | P2 进 |
| batch_norm ×4 对 | `batch_norm_shader.h`（§5） | stats/output/backward 变体；统计缓冲显式 fp32 | C3 全部 | P3 专项进 |
| silu/elementwise activation | `elementwise_shader.h` :17/:49/:90/:113 + :138/:163/:189/:222 | 逐点变体 | 低（fp16 输出范围覆盖 SiLU） | P2 进 |
| elementwise_add（shortcut） | `elementwise_add_shader.h` :29/:50 | 逐点变体 | 累加舍入（同 c2f） | P2 进 |
| pooling ×4 对 | `pooling_shader.h` :47/:115/:234/:339 + :433/:480/:575/:670 | 逐点/窗口变体；avg 归约 float | MaxPool first-max 与 CPU 逐位一致契约在 ON 轨放宽容差、OFF 轨不动 | P2 进 |
| concat / channel_slice | `concat_shader.h` :43/:129、`channel_slice_shader.h` :31/:74/:122/:161 | 纯搬运 half 变体 | 曾有前缀布局静默错值史（1.14.27）⇒ 变体必须复跑 `test_gpu_concat_layout` 14 用例 | P2 进 |
| upsample | `upsample_shader.h` :31/:76/:129/:171 | 双线性插值：**插值系数/坐标计算 fp32**，采样值 half | 坐标 half 化会错位 | P2 进（坐标强制 float） |
| detect_assemble | `detect_assemble_shader.h` :33/:127 | 纯重排 half 搬运 | 低 | P2 进 |
| dense | `dense_shader.h` :26/:61/:95/:129 | 同 conv | 内积累加 float | P2 进 |
| layout_adaptor | `layout_adaptor_shader.h` :23/:66/:108/:152 | 纯搬运变体 | 低（骨架功能） | P3 随需 |
| cbs（融合 Conv+BN+SiLU） | `cbs_shader.h` :21/:87 | **推理态专用**（头注 :2-9） | —— | **N/A**（autocast 不进推理） |
| center_weight | `center_weight_shader.h` :22/:43 | —— | 保留资产、**无生产调用者**（CONTEXT 登记） | **N/A** |
| SPPF | 无独立 shader（组合 pooling/slice 等） | 随子算子 | 链序契约（silu→bn→conv）不碰 | 随子算子继承 |
| sp4：将来 softmax/layernorm（Attention） | 尚不存在（混合架构缺失项） | 届时按 §6 规则 | —— | 范围外预留 |

## 8. 技术路线

### 8.1 路线 A：存储 fp16 + fp32 计算（零新工具链）

- **存储格式**：packed 2×half / uint32（要真实 2B/element 收益；放 1 half 进 4B 槽无意义）。
  - GLSL 430：`packHalf2x16` / `unpackHalf2x16` core【规范层面已知 4.x core；**真机运行可用性待验证**】；buffer 声明 `uint[]`，元素 i → word `i/2`、分量 `i&1`（奇数长度末字半空，手工索引无对齐假设）。
  - HLSL SM5.1（现状 fxc，见下）：无 pack 内建——`f32tof16(a) | (f32tof16(b)<<16)` 手工打包，读端 `(v>>16)→f16tof32` / `v&0xffff→f16tof32`（`f16tof32/f32tof16` 为 SM4+ 内建，**零新工具链**）。
- **边界转换**：全部收口 `compute_context` upload/download（§3.3 #3/#4），CPU 侧复用已验证的打包数学（§8.3）。
- **计算**：着色器内 unpack→`float` 运算→pack；归约按 §6。
- **GEMM col 缓冲**（收益之王）：`conv2d_gemm_shader.h` 头注 :11「col buffer 显存放大 K² 倍」——im2col 输出 fp16 直接把最大中间缓冲砍半。

### 8.2 路线 B：原生 fp16 计算（RHI 扩展，抽象不变）

- **GL**：运行时扩展探测选变体——探测点 `glew_init.h:57` `is_extension_supported`。候选扩展：`GL_EXT_float16` / `GL_NV_gpu_shader5` / `GL_AMD_gpu_shader_half_float`。探测结果（哪张卡支持哪个）**【待真机验证】**：目标机 RTX 5090（NV 路径）与 Radeon 610M（AMD 路径）需各跑一次探测探针。
- **DX12**：【已核实】现状 `dx12_shader.h:600` `compile_shader` → `D3DCompile`（:637）`target cs_5_1`（:618）= **fxc**；`cmake/Platform.cmake:192` 只链 `d3dcompiler`；**全仓 grep `dxcompiler|DXC|DirectXShaderCompiler` 零命中**，`vcpkg.json` 无 directx-dxc。原生 half 类型需 **DXC + SM6.2 `cs_6_2` + `-enable-16bit-types`**：
  - 扩展点 = `dx12_shader.h` `compile_shader` 内部（新增 DXC 分支，SM5.1 旧路径保留为回退）——**只动实现，不动 `rhi::device`/`compute_shader` 公有接口**（C7）；`Platform.cmake` `mylib_link_directx` 增 dxcompiler 链接（::192 一带）。
  - SM5.1 保底：即使不上 DXC，`f32tof16/f16tof32` 内建让路线 A 在 DX12 全通——**B 是 A 的增量，不是替换**。
- **回退开关**（延续 `RHI_*` env 先例，`gl_command.h:28-32`）：`RHI_FP16_LEGACY_FP32=1` → 全部着色器变体强制回 fp32 路径（着色器选择点直读该 env），与 `TrainConfig::autocast` 正交（autocast=0 本就不进变体）；用于路线 B 上线后真机故障的分钟级回退。

### 8.3 半精度转换工具（P0 首件）

- 【已核实】`src/CV/gpu/gpu_backend.cpp:178-252` 已有验证过的 `float_to_half_bits`（RNE，含 denormal/inf/NaN 处理，有 R2 修复轮历史）与 `half_bits_to_float`（:178/:228，调用点 :263/:277），inline 于 CV 内部。
- 方案：抽出为共享头（建议 `include/AI/neural_network/core/fp16.h`；或更底层共用头，**CV 侧同步转发——实施时与 CV 归属一并裁决**），单测覆盖：round-trip、denormal 边界、RNE 进位、inf/NaN、packed 打包/解包奇偶索引。**AI 模块与 CV 模块共用同一实现，禁止复制两份**（ρ² 单源同款教训，`ciou_geometry.h:7-10`）。

## 9. 回归体系重建（双轨，C6）

**核心论点：「fp16 后位级对拍失效」只发生在 ON 轨；OFF 轨（autocast=0 缺省）是生产契约，任何挪动即缺陷。**

### 9.1 OFF 轨（autocast=0，缺省）——现有一切原样作门禁

| 基线 | 值 | 位置【已核实】 |
|---|---|---|
| task_aligned hex 位级 | `total=0x41B8CA1C box=0x3F551B71 dfl=0x41300FC2` | 打印 `tests/ai/neural_network/test_yolov8_loss.cpp:447`；登记根 `README.md:93` |
| 测试基线 | 10 套件 **241 用例**全绿（R1 验收口径） | 根 `README.md:93`（test_assigner 40 / test_yolov8_loss 34 / targeted 54+38 / dose 15 / assign_state 6 / cand_pool 2 / size_select 9 …） |
| FNV-1a64 全权重金标 | 断言值 `0x7eef06dda455951e`（`test_batch_grad_scale.cpp:580`）——**已知预存失效**：HEAD 实测 `0xf14b8c5450fc0b08`（stash 双向取证，非本任务引入，**勿归咎 fp16**）；`test_cqglw_taa_size_select_probe.cpp:578` 已改断 `kHeadMeasuredBaseline=0xf14b8c5450fc0b08` | 取证注释 `:571-577` |
| GPU/CPU 对拍 | 14 项 `max_diff<5e-7`；e2e 推理 `<5e-2`（实测 0） | `06_operators.md:814`；`test_gpu_cpu_benchmark.cpp:390/:405`、`_dx12.cpp:453/:468` |

**保证机制（P0 落地即验）**：autocast=0 ⇒ 精度 scope 不激活 ⇒ `GpuTensor` dtype 恒 fp32 ⇒ 分配字节/传输字节/着色器源码/name 全部与现状**逐位一致**——以「OFF 轨 241 用例 + hex + FNV 现状状态（含预存红项）零变化」为完成判据。实现纪律同 `denom_scope=sample`：**分支隔离**（`if (two_pass)` 同构），禁止「重构顺手改变缺省路径运算顺序」。

### 9.2 ON 轨（autocast=1）——新建分层容差体系

| 层 | 内容 | 门 |
|---|---|---|
| ① 转换工具 | `fp16.h` round-trip / denormal / RNE 进位 / packed 奇偶 | 全 0 误差（位级） |
| ② 逐算子 | 每个 fp16 变体 vs fp32 参考同输入输出对拍；容差按 **half eps（2^-11≈4.88e-4）× 累积长度**推导包络，紧容差起步、**逐超限归因**（通道/分组/元素），无法解释=残余 bug 禁止放宽（本仓梯度容差教训：旧 1.5e-2 贴住掩盖 1.49e-2 系统错 5 周） | 每算子独立用例 |
| ③ BN 专项 | §5.3 全套 + 1.14.31 契约清单 | 独立用例 |
| ④ loss scaling | 人为微梯度（如 1e-7 输入链）验证 S 抬起后无下溢；注入 inf 验证丢步+S 减半；连续健康步 S 增长翻倍；`max_grad_norm` 在 S=1 后裁剪语义不变 | 独立用例（可在纯 fp32 下先行测） |
| ⑤ 短程 e2e（**带状量化，定死**） | 同数据同 seed，**逐轮断言三闸**：ⓐ 单步 loss `\|ON−OFF\|/OFF < ε₁`，推导式 `ε₁ = k·2^-12·√n_eff`（每存储点 RNE 半 ulp 相对误差 = 2^-12；n_eff = 单步有效独立舍入点数，独立舍入按随机游走 √ 累积；k=2 余量；线性保守上界 `k'·2^-12·n_chain`），**建议初值 ε₁ = 5e-3（≈10× half eps 2^-11）**，首轮实测后按「实测最大相对偏差 ×2」校准一次并留归因记录；ⓑ 累积 loss `\|ΣON−ΣOFF\|/ΣOFF < ε₂`（**独立定标，不从 ε₁ 线性外推**——逐轮正负舍入部分抵消），**建议初值 ε₂ = 1e-2**；ⓒ 检测指标 **mAP 落差 < 2%**（条件可测时；短轮次不可测则记 N/A 并说明）；外加全程无 NaN + PR 曲线低阈值段不塌 | `test_yolov8_e2e` 短轮次 |
| ⑥ 性能 A/B | batch=20 步耗时（`segment_timer` 既有分段：`cpu_taa_loss` :1521、`opt_step` :1733、`terminal_dl` :1493、`grad_epilogue` :1369）；**同 exe 同构建**，与 3.8s/1.6s 对照，如实设预期（路线 A 预期主要降显存/IO，计算段收益留给路线 B）；注意与 3.9→4.2 回退取证隔离 | 实测报告 |
| ⑦ 权重缓存一致性 | 任抽张量断言 **`convert(master fp32→fp16) == GPU 缓存位型`**（RNE 确定性复算逐位比对）；连跑 ≥2 step 验证 `version++` 后缓存**必重传**、无多步复用旧缓存（§3.3 #10 触发链） | 独立用例（P2 落地） |

**纪律（⑤ 量化前置）**：ε₁/ε₂ 必须**先量化定死再开 ON 轨**，禁止跑完看差距再「顺手放宽」——未量化的事后容差 = 重蹈 ciou 梯度对拍旧 1.5e-2 容差贴住 1.49e-2 系统错、掩盖 5 周的覆辙（与 §9.2② 同源教训）。

## 10. 分阶段实施路线图（依赖序）

> 每阶段：改动文件 → 测试门 → 完成判据。**真机** = 需真实 GPU（GL/DX12 后端）验证，纯 CPU 可完成的明确标注。

### P0 — 基础设施：转换工具 + 开关 + 精度状态管道（**零行为变化**，纯 CPU 可验）

- **改动**：新建 `core/fp16.h`（抽 `gpu_backend.cpp:178-252` 数学）+ 单测；`dag_trainer.h:44` 加三字段；`compute_context.h` 加 `precision_scope` RAII + `fp16_storage_`（缺省 false）+ `GpuTensor` dtype 化（`gpu_tensor.h:65`，缺省 fp32）+ allocate/upload/download 加 dtype 形参（**缺省分支 = 旧代码路径逐位不变**）；`dag_trainer.cpp:243` 挂 scope + CPU no-op 告警；demo `train_yolov8.cpp:197/:61` 透传字段。
- **测试门**：OFF 轨全量（10 套件 241 用例 + hex 打印 + FNV 现状状态）零变化；新 `fp16` 单测绿；`autocast=1 && device=CPU` 打告警且全绿。
- **判据**：diff 中缺省路径无任何运算顺序改动；dtype=fp32 时 `size_bytes()` 与旧公式输出相等的单测断言。
- 真机：**不需要**。

### P1 — loss scaling 先行（与 fp16 解耦，纯 fp32 可测 S=1 恒等与缩放行为）

- **改动**：`dag_trainer.cpp` :1653/:1724 前缩放、:1734 前解除+扫描+丢步/增长（§4）；`optimizer.step` 调用点加「sampler 判定跳步」分支；测试开关恒 S=1 路径。
- **测试门**：OFF 轨零变化（S≡1 短路）；ON 轨 scaler 行为 4 用例（§9.2④）；`max_grad_norm` 语义回归（人为 S=65536 手动缩放验证裁剪阈值不漂移）。
- 真机：**不需要**。

### P2-前置 — 终端 logits 低 conf 分布预检（开 ON 轨闸门，修复轮①）

- **执行时点**：P2 的终端下载转换落地之后、P2 完成判据（ON 轨放开）之前——即**挂在 P2 收尾的强制闸门**，非独立并行阶段（不重排 P0-P6 编号）。
- **动机**：当前正在排查的 **apple 小目标问题恰是低幅值 logit 场景**——fp16 新舍入可能**掩盖已有 conf 层修复（A2 选样键 EMA / `min_pos_iou` / `size_select_gamma`）的效果**，或**加重小目标 conf 塌陷**；原「P4 e2e 观察」事后看不够，升为前置。
- **内容**：同数据同 seed 跑一轮 **OFF vs ON 终端 logits 低 conf 段分布对拍**（按 conf 分桶统计 logits/置信度分布偏移，重点低 conf 段 + 小目标 GT 关联桶；终端下载 fp32 化后逐样本切片对照）。
- **判据/分支**：分布无显著偏移 → 放开 ON 轨；**若分布偏移 → 先提供「终端 logits 强制 fp32」开关**（detect head 输出到 loss 下载边界保持 fp32 存储/传输，链路其余部分仍 fp16），以该开关形态再开 ON；开关进 `TrainConfig`（训练行为，同 §2.3 分层），ON 轨 e2e 按开关两臂各留一档。
- **测试门**：对拍报告（分桶偏移表）+ （若启用）开关 OFF/ON 分支各一臂回归。
- 真机：**必须**（属 P2 真机序列内的前置闸门）。

### P2 — 路线 A 存储管线 + 热路径算子变体（**首个真机阶段**）

- **改动**：`compute_context.h` 上传/下载 packed 转换收口；热路径变体（按收益序）：① `conv2d_gemm` im2col+GEMM（col fp16）② conv2d 直接核 ③ elementwise/silu/add ④ pooling ⑤ concat/channel_slice/upsample ⑥ detect_assemble ⑦ dense；每变体独立 `cfg.name`（`compute_shader.h:256` 键规则）；权重缓存 fp16（`ensure_params_on_gpu` 路径，`parameter::version` 机制不动）；终端下载转换（loss 得 fp32）。
- **测试门**：OFF 轨全绿；ON 轨层②逐算子容差用例逐个上（每算子一个 `test_gpu_*_fp16` 或既有测试加 ON 臂）；`test_gpu_concat_layout` 14 用例（布局错值史）；权重缓存一致性断言（§9.2⑦：`convert(master) == GPU 缓存位型` + version 失效重传）；**P2-前置低 conf 分布对拍过闸后方可判 ON 轨放开**；批内 IO 字节观测（`note_batch_io`）应随存储减半——与既有审计数字对照。
- **判据**：ON 轨 conv 链端到端 vs fp32 参考在包络内；显存占用实测下降（`query_vram` 既有诊断）。
- 真机：**必须**（GL + DX12 双后端）。

### P3 — BN fp16 专项（C3/C4 核心）

- **改动**：`batch_norm_shader.h` 4 对变体（统计缓冲显式 fp32、归约 float、eps fp32 域）；`batch_norm_operator.cpp` 分配点 dtype 标注；1.14.31 缓存契约清单过一遍。
- **测试门**：§5.3 专项全绿；连续 ≥2 batch stale 回归；GPU 反向 vs CPU 回退对拍；**running 统计写点仍唯一**（grep 复核 :189-190 无新增）。
- 真机：**必须**。

### P4 — 自定义算子收口 + ON 轨 e2e（C5 落点）

- **改动**：c2f ON 臂验证（子算子自动继承——**预期零编排层改动**，若需改=设计回退信号）；detect_head 头卷积接入 + 终端转换联调（反向仍 CPU，不动 `:16` 阶段1 语义）；ciou/dfl **确认零 diff**（源码不动 + ON 轨输入仅值舍入）；§9.2⑤ e2e 带状容差用例新建。
- **测试门**：ON 轨 e2e 短轮次 loss 带状三闸（§9.2⑤ ε₁/ε₂ + mAP）+ 无 NaN + 检测指标对照；**已修项 ON 下保持验证（修复轮④）**：ON 轨叠 A2（选样键 EMA）/`min_pos_iou`/`size_select_gamma`（`denom_scope` 键已合入（`f578f8bd`，缺省 `sample` 位级保旧）——ON 轨按缺省 sample 现状跑；是否叠 batch 臂待 apple A/B 实训定案（用户执行中））/fp16 多重叠加下重跑——① **换人探针**（Jaccard 阈值 0.7 是否仍成立）、② **候选池探针**（成员资格/面积比分布不漂移）、③ **`min_pos_iou` 过滤边界漂移检查**（ON vs OFF 同数据对照），验证已修项收益不被 fp16 舍入掩盖/吃掉（与 P2-前置动机同源，此处为训练全程回归性复验）；OFF 轨全绿。
- 真机：**必须**。

### P5 — 性能 A/B 与调优（如实报告）

- **内容**：batch=20 步耗时分段对比（`segment_timer` 分项）、显存水位、批内 IO 字节；路线 A 预期收益如实写（显存/带宽为主）；与 1.6s 差距的剩余部分归因给「计算吞吐待路线 B」；**同 exe 同构建**，与 3.9→4.2 取证互不污染。
- **判据（预期管理，修复轮⑤写死）**：路线 A 的收益在**显存 / IO / 带宽**而非 GEMM 吞吐——**「A 路线达不到 1.6s」是正常结论、不是失败**；冲 1.6s 的主路是路线 B（P6）。报告必须分列三项：「显存降幅 / 批内 IO 字节降幅 / 步耗时变化」，**禁止用步耗时单项否定 A 路线**；步耗时未达 1.6s 时按本条正常归因给 B 待承接，不触发返工。
- 真机：**必须**（目标机 RTX 5090 + Radeon 610M 各一轮）。

### P6 — 路线 B 原生 fp16 计算（RHI 扩展阶段）

- **改动**：GL 扩展探测（`glew_init.h:57`）+ 探针用例打印双卡扩展矩阵；GL 原生 half 变体（EXT/NV/AMD 三候选按探测降级）；`dx12_shader.h:600` 加 DXC 分支（SM6.2 `cs_6_2 -enable-16bit-types`）+ `Platform.cmake:192` 链接 dxcompiler + DXC 缺席时自动回 fxc 路线 A 变体；`RHI_FP16_LEGACY_FP32` 回退开关（:28-32 先例同款 env 读法）；GEMM/conv 计算核 half 乘 + float 累加。
- **测试门**：OFF 轨全绿；ON 轨层②容差按 B 形态重标；`RHI_FP16_LEGACY_FP32=1` 时与路线 A 数值一致（回退链反证）；DXC/fxc 双路编译产物共存缓存（独立 name）。
- **判据**：计算段吞吐实测提升，向 1.6s 收敛的量化报告。
- 真机：**必须**（DXC 可得性 + 双卡扩展矩阵先行探针，见 §11）。

## 11. 风险与开放问题

| # | 风险/问题 | 状态 | 处置 |
|---|---|---|---|
| R1 | **DXC 可得性**：本机 vcpkg（`vcpkg.json` 现无 directx-dxc）/ Windows SDK `dxcompiler.dll` 是否可用、版本能否 SM6.2 | 【待验证】 | P6 前置探针：独立小程序 `DxcCreateInstance` 编译一条 cs_6_2；不可得则走 vcpkg `directx-dxc` 或降级路线 A-only |
| R2 | **GL 扩展覆盖**：RTX 5090（NV_gpu_shader5/EXT_float16？）与 Radeon 610M（AMD_gpu_shader_half_float？）实际支持面 | 【待验证】 | P6 探针跑 `is_extension_supported` 矩阵；按最弱卡决定变体降级链 |
| R3 | **col 缓冲 dtype 联动**：im2col 写 fp16 与 GEMM 读 fp16 必须同批切换，单侧改=静默错值 | 设计已锁定 | P2 同一提交内两阶段一起换，`test_gpu_c2f`/conv 对拍把关 |
| R4 | **终端 logits fp16 舍入对小目标 cls 的影响**：低幅值 logit（sigmoid 前）half 舍入相对误差大；恰逢 apple 小目标排查，可能掩盖 A2/`min_pos_iou`/`size_select_gamma` 的 conf 层修复效果或加重塌陷 | **已升级为前置闸门** | **处置 = §10「P2-前置」**：开 ON 轨前先跑 OFF vs ON 终端 logits 低 conf 段分布对拍；偏移即先上「终端 logits 强制 fp32」开关（detect head 输出→loss 下载边界保 fp32）再开 ON。原「P4 e2e 事后观察」废止，P4 仅保留训练全程回归性复验（见 P4 测试门） |
| R5 | **3.9→4.2 s/step 取证混淆** | 进行中（范围外） | 性能 A/B 全部同 exe 同构建；文档与报告显式声明隔离 |
| R6 | **set_shader 缓存键 = name 优先**（`compute_shader.h:256`）：变体忘改 name → fp32/fp16 错命中 | 【已核实】 | 变体命名规范入测试（断言 name 含 `_fp16` 后缀 + 双变体同 name 必红） |
| R7 | **BN GPU 训练前向不更新 running 统计**（唯一写点 CPU 前向 :189-190） | 【已核实·既有】 | 本方案**不改**；ON/OFF 两轨同态；是否缺陷另案 |
| R8 | packed 索引（i/2, i&1）奇数长度、`share_buffer` shape 传播、`upload_batch` 批内窗口与转换缓冲生命周期 | 设计风险 | P2 实现时随 `test_gpu_*` 覆盖奇数元素/非连续 shape 用例 |
| R9 | detect_head **反向仍 CPU**（阶段1）：ON 轨反向大头在 CPU fp32 ⇒ 反向 fp16 加速收益有限，性能主要来自前向与存储 | 【已核实】 | 如实设预期；头反向 GPU 化属既有「阶段2 预留」（`.h:79-84`），不在本方案范围 |
| R10 | 转换工具抽头触碰 CV 文件归属 | 实施决策 | §8.3；与 CV 模块负责人一并裁决，禁双份实现 |

## 12. 附录

### 12.1 关键文件索引（全部实读）

| 主题 | 位置 |
|---|---|
| TrainConfig（主/旧） | `include/AI/neural_network/training/dag_trainer.h:44` / `training/trainer.h:29` |
| demo 映射 | `examples/yolov8_demo/train_yolov8.cpp:197`（build_train_config）、`:61`（TrainAppConfig）、`:201-203`（device） |
| 训练主循环 | `src/AI/neural_network/training/dag_trainer.cpp:243`（run）、`:653/:724`（forward_device）、`:841-864`（Prologue 梯度上传）、`:1363-1386`（grad Epilogue）、`:1493/:1677`（terminal_dl）、`:1591/:1640`（isfinite）、`:1653/:1654`（检测分支 store/backward）、`:1716-1725`（非检测 ×1/nb/store/backward）、`:1733-1734`（opt_step/step） |
| 优化器防御 | `training/optimizer.h:44`（max_grad_norm）、`src/.../optimizer.cpp:34-45`（compute_clip_scale_：非有限置零）、`:67/:70`（step 首部调用） |
| 边界转换收口 | `compute/compute_context.h:41`（单例）、`:176-204`（allocate）、`:207-230`（upload）、`:273-289`（download） |
| GpuTensor | `gpu/gpu_tensor.h:65`（size_bytes 写死 float）、`:34`（set_buffer）、`:75`（share_buffer） |
| GPU 钩子 | `gpu/gpu_operator.h:63`（run_gpu_forward）、`:116/:126/:134/:135/:141/:153/:177` |
| 着色器选择/缓存 | `operators/conv2d_operator.cpp:663-665`、`rhi/compute_shader.h:243-258`（V7 name 优先键） |
| 着色器清单 | `include/AI/neural_network/gpu/shaders/`（14 文件；§6/§7 表内逐文件行号） |
| BN | `operators/batch_norm_operator.h:137`（eps）、`:101-153`（契约与缓存）；`operators/batch_norm_operator.cpp:189-190`（running 唯一写点）、`:305-478`（GPU 前向）、`:465-474`（缓存清空）、`:565`（forward_device） |
| detect_head | `operators/detect_head_operator.h:11-17/:54/:72-90` |
| c2f / sppf | `operators/c2f_operator.h:14-27`、`operators/sppf_operator.h:52/:75` |
| loss 白名单 | `src/.../loss/yolov8_loss.cpp:117-130`（24 键）、`:1754`（serialize_config） |
| CIoU 单源 | `core/ciou_geometry.h:1-14` |
| 官方参照 | `src/.../training/official_upstream/loss.py:16/:45` |
| RHI 抽象 | `include/rhi/resources.h:15`（buffer 无 dtype）、`rhi/opengl/gl_shader.h:354`（glCompileShader 运行时编译）、`glew_init.h:57`（扩展探测）、`rhi/directx12/dx12_shader.h:600/:618/:637`（fxc cs_5_1/D3DCompile）、`cmake/Platform.cmake:192`（仅 d3dcompiler）、`rhi/opengl/gl_command.h:28-32`（env 回退先例） |
| 转换工具 | `src/CV/gpu/gpu_backend.cpp:178/:228/:263/:277` |

### 12.2 既有基线值表

| 类别 | 值 | 归属轨道 |
|---|---|---|
| hex（task_aligned） | `0x41B8CA1C` / `0x3F551B71` / `0x41300FC2` | OFF（ON 轨不适用） |
| FNV 金标（bs1） | 规格 `0x7eef06dda455951e`（**预存失效**）/ HEAD 实测 `0xf14b8c5450fc0b08` | OFF（预存红项原样，勿动勿归咎 fp16） |
| 用例总数 | 10 套件 241 用例 | OFF 全量 / ON 增量另计 |
| GPU/CPU 对拍 | 14×`<5e-7`；e2e `<5e-2` | OFF；ON 新建包络 |
| loss 白名单 | 24 键（19+5） | 两轨相同（不加精度键） |

### 12.3 术语

- **autocast**：本方案语境 = 「激活/权重 GPU 存储与前向反向按 fp16 执行，主权重、loss、归约保持 fp32」的训练开关。
- **loss scale / GradScaler**：前向反向前把梯度乘 S 抬出 fp16 下溢区，step 前 ÷S 还原，按 inf 信号动态降档/增长的机制（§4）。
- **RNE（round-to-nearest-even）**：fp32→fp16 舍入模式，`fp16.h` 转换工具的既定语义（CV 侧实现历史已验）。
- **非规格化数（denormal）**：fp16 数值 < 2^-14 ≈ 6.1e-5 的区域——BN `eps=1e-5` 落此区是 C3 的直接原因。
- **SM6.2 / DXC**：HLSL Shader Model 6.2 引入原生 16-bit 类型（`-enable-16bit-types`），需 DXC 编译器（现状 fxc 仅 SM5.1）。
- **OFF 轨 / ON 轨**：autocast=0（位级门禁）/ autocast=1（容差门禁）两套并行回归体系（§9）。
- **双轨保证的关键机制**：分支隔离 + dtype 缺省 fp32 + 变体独立 name——三者任一缺失都会让 OFF 轨失守。

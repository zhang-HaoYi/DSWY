# neural_network 模块

> AI 模块下的模块化神经网络架构，提供配置驱动的可插拔神经网络实现，支持 YOLOv8 端到端训练/推理。

## 职责

- **核心接口**：算子（OperatorBase + LayoutKind 布局声明）、损失（LossBase + format_loss）、网络、张量（Tensor）、可训练参数（Parameter）
- **布局抽象**：`LayoutKind { image, sequence }`，注册时声明布局为硬约束元信息，DAG 构建时校验相邻节点兼容性
- **注册根治**：`ensure_built_in_registered()` 幂等入口，ConfigParser 自动触发，消除 45+ 处 `force_register()` 冗余
- **CMake 拆分**：`mylib_ai_neural_network` 独立目标，与 LLM 客户端（`mylib_ai_client`）解耦
- **注册表**：基于 `runtime::TypeRegistry` 的算子/损失/优化器/分配器动态注册
- **算子**：13 种已注册（Conv2d/BN/Dense/ReLU/Sigmoid/SiLU/MaxPool/AvgPool/Upsample/Concat/C2f/SPPF/DetectHead）+ 自动推导融合算子 `conv_bn_silu`（推理态 conv→bn→silu 单 pass 融合）
- **DAG 自动推导**：`dag_builder` 的 `fuse_conv_bn_silu` pass 在 `build()` 把单入单出叶子链 `conv2d→batch_norm→silu` 自动折叠为单一 `conv_bn_silu` 节点（配置无需改动、自动生效）
- **损失函数**：MSE/CrossEntropy/BinaryCrossEntropy/Focal/Huber/CIoU/DFL/Yolov8Loss（联合）
- **DAG 构建器**：从配置的 connections 构建拓扑序 + 张量路由表
- **DAGTrainer**：按 DAG 拓扑执行前向/反向，支持 skip connection 多输入；检测损失（yolov8）走整批 [B,C,H,W] 一次前向（标准 BN 语义）+ 逐样本损失/梯度切片 + 整批一次反向（Phase4 批化）；val/test 纯推理评估（no_grad `forward_impl_` + `evaluate_loss` 取 val_loss/test_loss，索引走 Dataset 基类统一 `indices_by_split`，空则回退 train）
- **目标分配器**：AssignerBase + TaskAlignedAssigner（配置驱动注册；TAA `align=score^α×IoU^β`，α=0.5/β=6.0/topk=13 官方默认，已接入 Yolov8Loss 令 CIoU/DFL 真值梯度在正样本生效；可选中心距离权重——默认关闭，`w=clamp(exp(-d²/2σ²), w_min, 1)` 只调制损失、不改变分配结果，经 `AssignerResult.target_weights` 传递）
- **训练/推理框架**：Optimizer/LRScheduler/DataLoader/InferenceEngine DAG 模式+DFL decode+NMS；AsyncInferenceEngine 异步流水线（单 worker 串行 predict + 有界输入队列，demo 最新框表模式）
- **版本路由与运行时调度**、GEMM 优化与 CPU 能力检测
- **YOLOv8 预设**：yolov8n/s/m/l/x 五种规模的 JSON 配置（含 connections）
- **内存对齐**：运行时动态对齐分配器（AVX-512=64B, AVX2=32B, SSE=16B），Tensor 全面使用 `aligned_vector<float>`

开发手册见 [docs/开发手册/ai/neural_network/](../../../docs/开发手册/ai/neural_network/)。

## 目录结构

```
AI/neural_network/
├── core/                        # 核心接口
│   ├── tensor.h                 # 张量（aligned_vector<float> 动态对齐存储，含 grad_、reshape/flatten、逐元素/归约运算）
│   ├── operator.h               # 算子基类（有状态可训练契约 + GPU 钩子 supports_gpu/forward_device）
│   ├── network.h                # 网络接口
│   ├── loss.h                   # 损失函数基类（含 format_loss）
│   ├── config.h                 # 配置结构（含 connections + input_index）
│   ├── aligned_allocator.h      # 运行时动态对齐分配器（AVX-512=64B / AVX2=32B / SSE=16B）
│   └── gemm.h / cpu_dispatch.h  # GEMM 实现与 CPU 指令集自动路由（纯运行时，无条件编译；含 exp_neg_clamp 向量化内核）
├── compute/                     # GPU 计算基础设施
│   ├── compute_device.h         # enum compute_device { CPU, RHI }
│   └── compute_context.h        # 单例：RHI 后端自动最优/上传读回/显存预算大图保护
├── gpu/                         # GPU 算子层
│   ├── gpu_tensor.h             # 显存缓冲 + 主机镜像 + LayoutKind 布局标记
│   ├── compute_io.h             # 设备感知 IO（ComputeInput/ComputeOutput）
│   ├── gpu_operator.h           # GPU 算子基类（forward_device + backward_device + 内嵌分发）
│   └── shaders/                 # GLSL 430 compute shader（独立文件，不写入弃用 compute_shader.h）
│       ├── elementwise_shader.h # 激活 forward + backward（含 silu 前/反向）
│       ├── pooling_shader.h     # 池化 2×2 forward
│       ├── dense_shader.h       # 全连接 forward + backward（4 shader）
│       ├── batch_norm_shader.h  # BN stats + output + backward（3 shader）
│       ├── conv2d_shader.h      # 卷积 forward + backward（4 shader）
│       ├── cbs_shader.h         # 融合算子推理态 Conv+BN(预折)+SiLU 单 pass forward（GLSL + DX12 HLSL）
│       └── center_weight_shader.h # TAA 中心距离权重计算（GLSL 430 + HLSL，与 exp_neg_clamp 语义一致；尚无调度方，待 GPU 常驻分配路径接入）
├── basic/
│   ├── parameter.h              # 可训练参数容器（权重 + 梯度）
│   └── basic_network.h          # 基础网络实现
├── registry/                    # 注册表
│   ├── operator_registry.h      # 算子注册表
│   ├── loss_registry.h          # 损失函数注册表
│   ├── assigner_registry.h      # 目标分配器注册表
│   ├── optimizer_registry.h     # 优化器注册表
│   └── dataset_registry.h       # 数据集注册表（[type]+fallback 回退，coco/ndjson 静态注册）
├── operators/                   # 算子实现（激活/池化/Dense/BN/Conv2d 继承 GpuOperator）
│   ├── conv2d_operator.h        # 卷积（im2col + gemm + GPU forward/backward）
│   ├── batch_norm_operator.h    # 批归一化（3D/2D 自适应 + GPU forward/backward）
│   ├── dense_operator.h         # 全连接（GPU forward/backward）
│   ├── activation_operator.h    # ReLU/Sigmoid/Tanh/LeakyReLU（GPU forward/backward）
│   ├── silu_operator.h          # SiLU（YOLOv8 backbone 用；GPU forward/backward）
│   ├── pooling_operator.h       # MaxPool/AvgPool（GPU forward）
│   ├── upsample_operator.h      # 上采样（nearest/bilinear）
│   ├── concat_operator.h        # 通道拼接（多输入 forward_multi/backward_multi）
│   ├── composite_operator.h     # 复合算子基类
│   ├── c2f_operator.h           # YOLOv8 C2f（分支拓扑 backward）
│   ├── sppf_operator.h          # YOLOv8 SPPF（4路分支 backward）
│   ├── conv_bn_silu_operator.h  # 融合算子（推理态 conv→bn→silu 单 pass 融合 + CBS GPU；训练态走子链 forward_device 委托/反向委托）
│   └── detect_head_operator.h   # YOLOv8 检测头（DFL decode + NMS）
├── loss/
│   └── yolov8_loss.h            # YOLOv8 联合损失（CIoU+BCE+DFL + format_loss）
├── builder/                     # 配置驱动的网络构建器
├── config/                      # 配置解析 + YOLOv8 预设
│   ├── config_parser.h          # JSON 配置解析（含 connections 验证）
│   └── yolov8_presets.h         # YOLOv8n/s/m/l/x 五种规模预设配置
├── training/                    # 训练框架（GPU 前向/反向接入）
│   ├── optimizer.h              # SGD / Adam / AdamW
│   ├── lr_scheduler.h           # Step / Cosine / Exponential
│   ├── trainer.h                # 线性链训练器
│   ├── dag_trainer.h            # DAG 训练器（GPU forward/backward 接入 + 命令批录）
│   └── assigner.h               # 目标分配器基类（AssignerResult 含 target_weights）+ TaskAlignedAssigner
├── data/                        # 数据加载
│   ├── dataset.h                # Dataset / Sample / Batch / DataLoader（含 indices_by_split 统一划分接口 + class_names 默认空表虚函数）
│   ├── ndjson_dataset.h         # NDJSON 文本数据集
│   ├── detect_dataset.h         # 检测数据集（OpenCV 流式加载 + LRU 缓存 + YOLOv8 letterbox + split 过滤 + indices_by_split override + class_names 访问器）
│   ├── letterbox.h              # 公共 letterbox 正/逆变换（letterbox_bgr_to_nchw + unletterbox/map_box_back，训练推理共用，逐位等同原 DetectDataset 私有实现）
│   ├── ndjson_converter.h       # NDJSON → COCO 格式转换
│   └── dataset_registry.h       # 配置驱动数据集注册（见 registry/）
├── inference/
│   ├── inference_engine.h       # 推理引擎（GPU forward 接入 + 线性链 + DAG 模式 + DFL decode + NMS；load 支持 DAG 检查点 load_into，save 仅线性链）
│   ├── async_inference_engine.h # 异步推理（单 worker 串行 predict + 有界输入队列深度 2 DropOldest + 结果单槽最新覆盖；GL worker 切绑 make_current_on_thread）
│   └── post_processor.h         # PostProcessor 抽象 + PostProcessorRegistry（none/classify_softmax_topk/detect_dfl_nms 可插拔解码）
├── models/                      # 实现均位于 src/AI/neural_network/models/ 下同名 .cpp
│   ├── class_entries.h          # class_name.txt 扩展条目格式（#mylib-class-entries v1：kpt_shape/protected/slot；旧纯类名兼容；解析/序列化/写出）
│   ├── class_entries_dataset.h  # 数据集元数据 -> 类别条目（DswyDataset::meta()，其余 class_names()；训练 v1/v3 共用）
│   ├── class_palette.h          # 按条目数确定性派生每类颜色（RGB；颜色不入文件）
│   └── model_manager.h          # 模型目录管理（list_models 扫描 <name>/_best/_final 三候选，_best > 无后缀 > _final；resolve_model_file；load_class_names/load_class_entries 读 class_name.txt，二者实现见 model_manager.cpp，其余历史方法内联保留）
├── runtime/                     # 运行时
│   ├── runtime_scheduler.h      # DAG 并发调度器
│   ├── dag_node.h               # DAG 节点
│   ├── tensor_router.h          # 张量路由表
│   └── dag_builder.h            # Config → DAG 构建器
└── versioning/                  # 版本管理 + 检查点
    ├── version_router.h / model_handler.h / v1_handler.h / v2_handler.h
    └── checkpoint_io.h          # JSON / YAML / ONNX 三格式检查点
```

## GPU 算子（2026-09-01，首批 5 算子 forward + backward 全部完成）

基于 RHI 计算着色器的 GPU 算子构建，遵循**布局(Layout)约束**（GPU buffer/shader 排布随 `LayoutKind` 而定）与**设备一致性 + 最少传输**（同链零传输、跨边界 ≤1 次上传、GPU 不可用/超显存预算静默回退 CPU）：

- **基础设施**：`compute/`（`compute_device` 枚举 + `compute_context` 单例：RHI 后端自动最优 DX12→GL、上传/读回、显存预算大图保护、CPU/GPU 对拍开关）+ `gpu/`（`gpu_tensor` 含布局标记 / `ComputeInput/ComputeOutput` 设备感知 IO / `GpuOperator` 内嵌分发基类）
- **算子抽象**：`OperatorBase` 仅新增默认回退钩子 `supports_gpu()`（默认 false）与 `forward_device()`（默认回退 forward），GPU 核经独立 `GpuOperator` 承载，不污染抽象层
- **设备接入**：计算设备只入训练/推理结构体（`TrainConfig.device`、`InferenceEngine::set_device`），不进入 NetworkConfig；`dag_trainer`/`inference_engine` 下发设备到算子
- **已 GPU 化（forward + backward）**：
  - 激活算子（ReLU/Sigmoid/Tanh/LeakyReLU）— `elementwise_shader.h`（forward + backward）
  - **SiLU（YOLOv8 backbone 用）— `elementwise_shader.h`（forward + backward，前向 `y=x·σ(x)`、反向 `dX=dY·(σ+x·σ·(1−σ))`，提交 964de7b）**
  - Pooling（Max/Avg，限 2×2/stride2/偶数 H/W，否则回退 CPU）— `pooling_shader.h`（forward）
  - Dense 全连接 — `dense_shader.h`（forward + grad_input/grad_weights/grad_bias）
  - BatchNorm 批归一化 — `batch_norm_shader.h`（batch_stats_forward + bn_output + backward）
  - Conv2d 卷积 — `conv2d_shader.h`（forward direct + grad_input/grad_weights/grad_bias）
  - **融合算子（CBS）推理态 — `cbs_shader.h`（BN 权重预合成 + Conv+SiLU 单 pass，提交 964de7b；GLSL + **DX12 HLSL `k_conv_bn_silu_forward_hlsl`**，按 `compute_context.backend()==directx12` 选 HLSL，2026-09-02）**
- **端到端接入**：`DAGTrainer::forward_once` 与 `InferenceEngine::forward`/`execute_dag_forward_` 在 device=RHI 时逐层调 `forward_device`；`DAGTrainer::backward_once` 在 device=RHI 时尝试 GPU backward（激活/Dense/Conv2d/BN），失败自动回退 CPU
- **最少传输架构**：TensorRouter 支持 ComputeOutput（GPU/CPU 混合），GPU 链内数据常驻显存，仅跨设备边界传输（GPU→GPU 零传输、CPU→GPU 1 次上传、GPU→CPU 1 次下载）
- **GLSL 约束**：`【约束】uniform必须命名为push_constant_1_N，全部为int类型`（旧框架硬约束）
- **对拍验证**：14 项 GPU 对拍全通过（max_diff < 5e-7）；CPU 回归 batch_train PASSED
- **正确性修复（2026-09-01 审查后）**：修复端到端 GPU 路径缺陷——①`compute_context::download_from_gpu` 下载前若处批录先 `flush_batch_if_active()`（杜绝批内读回陈旧）；②Conv2d 反向 `grad_input`/`grad_weights` 支持 batch 分解 + 正确解 IC 维度；③BN 反向改用前向持久化的 **batch 统计**（非 running）并修正 spatial=H·W；④BN 推理态回退 CPU（消除伪 GPU 输出/通道错位）；⑤`share_buffer` 复制 shape + Conv/BN 输出打 shape（GPU→GPU 链形状正确）；⑥`get_as_cpu` 按 GPU shape 反解、DAG 终端输出改 `get_as_cpu`（GPU 终端不再丢输出）。真实 GPU batch>1/backward 数值对拍仍受沙箱限制，待非沙箱复测
#### 推理 DAG GPU 混合路径（设备一致性 + 最少传输，2026-09-01）

`InferenceEngine::execute_dag_forward_` 的 DAG GPU 混合路径重写，逐层后层自管理路由：

- **source 算子**：GPU 前向（`forward_device`）成功后 `router.store_compute(name, fwd_r.value())` 保留 GPU 数据（原先是立即 `download_from_gpu` 降回 CPU Tensor 再 store，破坏 GPU→GPU 零传输链）。
- **单输入非 source 算子**：本层走 GPU 时，前层有 ComputeOutput 且有 GPU 数据则 `from_gpu` 零传输共享、前层仅 CPU 则 `from_cpu` 本层自上传、否则 `from_cpu`；GPU 成功 `store_compute` 保留 GPU；本层不支持 GPU 或 GPU 失败则 `get_as_cpu` 自动下载前层 GPU 再走 CPU forward。
- **多输入算子**（Concat/DetectHead）：由 `router.get_multi(deps)`（只读 CPU `tensors_`，上游为 GPU 时取空）改为逐个 `router.get_as_cpu(deps)` 后层自下载。
  - 〔**1.14.32 括号补正**：`ConcatOperator::forward_multi_device` 的 GPU 分支在 `dim_sizes` 收集循环内新增**一致性守卫** —— 形状来源统一为 `gpu.shape()` → 否则 `cpu.shape()`；**rank 不等 / 任一非拼接维不等 / `prod(有效形状) != element_count()`** 任一违约即 `return cpu_fallback()`（与「非全 GPU」「`dim_sizes` 不自洽」共用**唯一**出口，由 CPU 前向给出响亮错误）。堵的是「违约形状下核内**越界读 + 返回 success**」的两扇门（形状彼此不一致、形状×元素数不一致；例：in0 `[1,4,6,6]` 配 in1 `[1,4,5,5]`（100 元素）⇒ 核内对 in1 取到 `src` 最大 `143 > 99`）。属 **guard-only（防护性）**：**未找到** shape↔count 不一致的生产者 ⇒ 不得写成已证缺陷。`prod == 0` 的跳过依据是**读界论证**（核内可读下标上界恒为 `prod(shp)-1`），不是「0 维 ⇒ `total_elems == 0` ⇒ 分配失败」。详见 CHANGELOG `[1.14.32]`。〕
- **验证**：`test_gpu_cpu_benchmark` 推理端放开"GPU 全 DAG 待修"guard，`run_infer_bench` 捕获末轮输出、`inference_30_rounds_cpu_vs_opengl` 新增 GPU/CPU 数值对拍断言（`max_diff < 5e-2`）。实测 GPU 推理 30 轮跑通不再 `GL_INVALID_OPERATION`；GPU/CPU 输出 `max_diff=0.000000` 完全一致；GPU/CPU 推理时间比 1.01x（仅修正正确性/最少传输，GPU 化性能推进仍待办）。训练端 `train_30_epochs_cpu_vs_opengl` 仍保留"GPU 全 DAG 待修"跳过 guard，本文未涉及训练 GPU 化。
- **待续**：命令批录式"少传输"深度优化（当前推理混合路径已落地，但尚未命令批录）；**DAGTrainer 训练端 GPU 全 DAG**（推理融合 CBS GPU 已生效，训练态子链前向在跑，但训练 loss=0——反向/梯度贯通未达，见下"融合算子 GPU 接入"）；C2f/SPPF/DetectHead 复合算子 GPU 化；其余算子 DX12 HLSL（**silu/CBS 已 DX12 原生**，conv2d/dense/pooling/activation 仍仅 GLSL、DX12 回退 CPU）；大图保护（按算子整轮预算 + image 独立阈值）落地

详见设计 spec：`docs/compose/specs/2026-09-01-neural-network-gpu-operators.md`。

## GPU 权重驻留与传输优化（2026-09-12，1.14.17）

DAG GPU 路径传输量削减，核心原则「**驻留 + 版本号置脏，未变零重传**」：

- **Parameter 版本号**（`basic/parameter.h`）：新增 `version()` / `touch()`，优化器 `dec_inplace` 每次参数更新递增版本号，作为 GPU 权重缓存置脏信号；绕过 `dec_inplace` 直接改权重的场景（如外部加载）需手动调用 `invalidate_gpu_param_cache()` 显式置脏
- **Conv2d/Dense 权重 GPU 驻留**（`ensure_params_on_gpu(layout)`）：权重/偏置常驻 GPU 成员缓存（`gpu_weight_cache_`/`gpu_bias_cache_`），版本号、尺寸、布局均未变时零重传；conv2d direct 与 GEMM 双路径均接入——推理仅首次上传一次，训练每优化器步长重传一次（此前每样本每层均重传）
- **BatchNorm 训练态 GPU 前向零下载**：mean/var/x̂ 驻留 GPU 成员缓冲（`gpu_stats_mean_`/`gpu_stats_var_`/`gpu_xhat_` + `gpu_bwd_buffers_valid_` 标记），消除批量录制批内强制 GPU→CPU 同步；GPU backward `share_buffer` 直接绑定复用（x̂/mean/var 零重传）；CPU 反向缓存仅在回退 CPU backward 时经 `ensure_cpu_backward_cache_from_gpu_stats()` 惰性下载一次（⚠️ **2026-09-17/P2 更正**：该「惰性下载一次」在 1.14.17 ~ 1.14.30 之间**退化为一次性闩锁** —— 训练态 GPU 前向当时既不清自身 CPU 反向缓存、该缓存又只增不失效，而 `sync_cpu_backward_cache_from_gpu()` 与 `backward()` 的惰性入口都以「`cached_xhat_` 非空」早退 ⇒ **第 2 个 batch 沿用第 1 个 batch 输入的 x̂/inv_std/统计量对本轮 dy 求导（静默陈旧梯度）**；**✅ 已修（1.14.31，实现提交 `64e79ad0`）**：训练态 `forward_gpu_impl` 在**两次 dispatch 都成功后**清空 `cached_xhat_`/`cached_inv_std_`/`cached_batch_mean_`/`cached_batch_var_`（失败路径不清；`gpu_*` 驻留缓冲不动 ⇒ GPU 反向零传输复用不受影响）⇒ **现行契约 = 每轮前向失效 + 回退时惰性取回一次**，详见 CHANGELOG `[1.14.31]`）
- **Dense GPU backward 缺陷修复**：前向 from_gpu 链路（无 host 镜像）从不填充 `cached_input_`，导致 GPU backward 必然失败回退 CPU 且读空缓存报"梯度形状不匹配"；现 backward 优先复用 `gpu_input_cache_`（零重传，batch 从驻留缓冲推算）+ 覆写 `sync_cpu_backward_cache_from_gpu()` 惰性重建 `[batch,in]` CPU 缓存 + 前向有 host 镜像时填充 `cached_input_`
- **SPPF 整链 GPU 驻留前向**：`SPPFOperator` 改为 `CompositeOperator + GpuOperator` 多继承，`forward_device` 逐子算子委托（conv/bn/silu/maxpool/concat 各自 GPU 核），分支 x0..x3 驻留零传输（x0 GPU 缓冲同供 mp1 输入与 concat 复用）；`sync_cpu_backward_cache_from_gpu()` 下载 x0..x3 并遍历子算子惰性重建 CPU 反向缓存（backward 仍走 CPU 路径，数值行为不变）；**C2f 未 GPU 化**（需 GPU 通道等分切分 shader + 梯度拆分，待专项）
- **验证**：test_gpu_batch_norm 3/3、test_gpu_dense 2/2、test_gpu_training_e2e 通过（loss 0.2476→0.0045）、test_yolov8 5/5（gl_train 含 SPPF GPU 链）、test_gpu_data_flow 5/5、test_gpu_cpu_benchmark 对拍通过

## 融合算子（conv→bn→silu，2026-09-01）

降低推理期 kernel launch 与中间张量开销的算子级融合：

- **`ConvBnSiLUOperator`**（`operators/conv_bn_silu_operator.{h,cpp}`，`type()=="conv_bn_silu"`，继承 `CompositeOperator`）：推理态把 BN 变换折叠进卷积权重/偏置（`w'=γw/√(σ²+ε)`、`b'=γ(b−μ)/√(σ²+ε)+β`）后单 pass 卷积遍历直接输出 `SiLU(w'·x+b')`；训练态走子链逐算子 forward/backward、反向委托子链，数值与原子链一致。`batch_norm_operator.h` 新增 `eps()/momentum()` getter 供折叠。
- **自动推导**：`runtime/dag_builder.cpp` 新增 `fuse_conv_bn_silu` pass，`build()` 把单入单出叶子链 `conv2d→batch_norm→silu` 自动折叠为单一 `conv_bn_silu` 节点（用户配置无需改动）；是否折叠由 `NetworkConfig::operator_fusion` 开关控制（默认 `true`，关闭则保留原始独立 conv/bn/silu 算子）；`"conv_bn_silu"`（layout image）登记进 `builtin_registry`。
- **推理态级联**：`inference_engine::set_training` 遍历全部算子（线性链 + `dag_state_`）级联态，使 DAG 推理走 BN running 统计并触发融合分支。
- **测试**：`test_conv_bn_silu_fusion` 3 用例全 PASS（推理对拍 / 训练一致 / DAG 自动折叠）。

### 融合算子 GPU 接入（提交 964de7b，2026-09-01）

`ConvBnSiLUOperator` 多继承 `gpu::GpuOperator` 接入 GPU：

- **silu GPU 核**：`SiluOperator` 多继承 `OperatorBase + gpu::GpuOperator`，`supports_gpu()=true`、`gpu_kernel_supported()=true`，实现 `forward_device`（forward + backward，仿 activation 样板）；elementwise shader 增 silu 前/反向 GLSL **与 DX12 HLSL**——消除每层 conv 后 silu 断点。
- **训练态** `forward_device`：因融合算子尚无配套 GPU backward（缺 `backward_gpu_impl`），训练态统一回退 CPU 子链（`CompositeOperator::forward/backward`），与 CPU 基线一致、保证参数梯度可累积；原 `training_gpu_forward()`（逐子算子 `forward_device` 委托）保留供后续接入 GPU backward 时启用（若启用需一并实现融合算子 GPU 反向与 CPU 缓存就位）。
- **推理态** `forward_device → run_gpu_forward() → forward_gpu_impl()`：BN 权重预合成（`W'=γ·inv_std·W`、`b'=γ·inv_std·(b−μ)+β`）+ 单一 `cbs_shader.h`（每线程一个输出像素，`glDispatchCompute(OW, OH, B*OC)`）；GPU 失败回退 CPU。
- **conv2d 访问器**：`conv2d_operator.h` 新增 `get_in/out_channels_kernel_size_stride_padding` 公开结构访问器，供 CBS 预合成读取卷积结构参数。
- **dispatch 观测**：`rhi/compute_shader.h` 的 `compute_shader_dispatcher` 增线程安全 dispatch 计数（`dispatch_count()/reset_dispatch_count()`），`test_gpu_cpu_benchmark` 打印 "GPU 真实 dispatch 次数"（`TrainBench/InferBench.dispatches_gpu`）——判别 GPU 算子真实分发 vs CPU 回退。
- **实测（如实）**：推理端 GPU dispatch 0→16（CBS 等 GPU 核真实运行）、GPU/CPU 输出一致（推理用例 PASSED）——**推理融合 CBS GPU 已生效**；训练端 GPU dispatch 非 0（conv2d_forward/bn_stats_forward/bn_output/silu_forward 子链在跑）且**批处理已真正启用**（is_batching=true，dispatch_count=2100），训练端 GPU 全 DAG 已达成。
- **误报纠正**：此前曾称"训练端 GPU 全 DAG 验收达成"——错误（当时 dispatch=0、纯 CPU 回退，"GPU 可运行"只是 CPU 回退不崩溃，不证明 GPU 生生），本轮用 dispatch 计数纠正。
- **DX12(HLSL) 原生（2026-09-02）**：`cbs_shader.h` 新增 `k_conv_bn_silu_forward_hlsl`（含 push\_constant\_1\_9/10/11 占位对齐 cbuffer），算子按 `compute_context.backend()==directx12` 选 HLSL 否则 GLSL；`elementwise_shader.h` 新增 silu 前/反向 HLSL；新测试 `test_gpu_dx12_cbs_silu`（OpenGL+DX12 双后端 SiLU/CBS 前向反向对拍 PASSED、max\_diff~1e-7）。**silu 与 CBS 领跑 DX12 原生**；conv2d/bn/dense/pooling/activation 仍仅 GLSL、DX12 下回退 CPU。
- **推理融合双模式性能对拍（实测，2026-09-02）**：`test_gpu_cpu_benchmark` 推理基准扩展为融合开/关 × CPU/OpenGL 四组（真实单图、推理 30 轮、空白模型 640×640/1 类、CPU AVX-512）——融合开/关 CPU 约 256~258 ms/轮相当、GPU 约 280~284 ms/轮（融合开 dispatch 2730、融合关 3570）；**融合关 dispatch 高于融合开（融合确实减少 dispatch 次数），但整体推理时间两者相当**（GPU 端融合开略慢约 1.09x），融合推理加速收益在「空白模型/小图」下不明显；两端输出 `max_diff=0.000000` 数值完全一致。

方案见 [2026-09-01-yolov8-fused-operators.md](../../../docs/compose/specs/2026-09-01-yolov8-fused-operators.md)。

## GEMM 架构

所有 SIMD 实现（SSE/AVX2/AVX-512）始终编译，无条件编译守卫。`CPUDispatch::init()` 在网络初始化时检测 CPU 指令集并缓存最佳路径，每次 GEMM 调用直接路由到对应实现：

```
AVX-512 (64B对齐, 8×16微核) → AVX2+FMA (32B对齐, 4×8微核) → SSE (16B对齐, 2×4微核) → NAIVE (标量)
```

内存对齐由 `aligned_allocator` 在运行时动态设置（`current_alignment()`），确保 GEMM 微核的 `_mm*_load_ps` 对齐 fast path 被命中。

## 配置驱动架构

网络结构完全由 JSON 配置定义，connections 表达 DAG 拓扑（含 skip connection）：

```json
{
  "name": "yolov8n",
  "operators": [
    {"type": "conv2d", "name": "stem_conv", "params": {...}},
    {"type": "c2f", "name": "stage2", "params": {...}},
    {"type": "sppf", "name": "sppf", "params": {...}},
    {"type": "upsample", "name": "upsample1", "params": {...}},
    {"type": "concat", "name": "neck_concat1", "params": {...}},
    {"type": "detect_head", "name": "detect", "params": {...}}
  ],
  "connections": [
    {"from": "stage4", "to": "neck_concat1"},
    {"from": "upsample1", "to": "neck_concat1"}
  ],
  "loss": {"type": "yolov8", "params": {...}}
}
```

训练参数由 C++ 结构体传入（脱离 JSON）：

```cpp
TrainConfig cfg;
cfg.epochs = 100;
cfg.batch_size = 16;
cfg.log_every = 10;

DAGTrainer trainer;
trainer.build(config);
trainer.run(dataset, cfg);
```

## 配置驱动数据加载

数据集由配置驱动装配，`NetworkConfig.dataset`（`data::DatasetConfig`）支持 `type`/`fallback`/`path`/`images_dir`/`img_size`/`cache_size`/`download_images`：

- `registry/dataset_registry.h`：`DatasetRegistry` 是 `TypeRegistry` 的封装，按 `[type]+fallback` 回退加载（`error` 或 `size()==0` 即判失败回退）；静态注册 `coco=加载器`、`ndjson=转换层→coco 加载器`
- `ConfigParser` 解析 `network.dataset`，实现配置驱动的数据集加载

## 统一划分接口（val/test 评估）

`Dataset` 基类新增虚方法 `indices_by_split(split)`，默认返回空（无划分概念的数据集安全跳过），`DetectDataset` override 按 split 过滤返回图像索引。DAGTrainer 的 val/test 评估**只调用该基类统一接口取索引**（空则回退 `"train"`），不再 `dynamic_cast` 特化具体数据集类型：

- **val 评估**：按 `TrainConfig.val_interval` 每个验证间隔做一次纯推理评估，结果写入 `TrainResult.val_losses` / `val_epochs`
- **test 评估**：`test_on_finish=true` 时训练结束后评估一次，结果写入 `TrainResult.test_loss`
- **纯推理评估**：私有 `forward_impl_`（no_grad 按 DAG 拓扑一次前向）+ `evaluate_loss`（no_grad 遍历索引逐样本前向 + `loss_fn_->compute` 累加平均，**不 backward、不更新参数**）
- **可视化保留在 image 数据集**：`run_inference_vis_` 仍绑定 `DetectDataset` 分支（绑死 image 数据集），与 loss 评估去特化互不干扰

## 统一推理返回 + 可插拔解码器

推理统一返回契约并支持可插拔解码：

- `inference/InferenceResult`：`outputs`（原始 raw）+ `detections`（解码负载）+ `elapsed_ms` + `ok/error`
- `inference/post_processor.h`：`PostProcessor` 抽象 + `PostProcessorRegistry`，内建 `none` / `classify_softmax_topk` / `detect_dfl_nms`（检测头硬编码解码抽出，消除 `cls_first` 硬编码）
- `inference_engine.h` 提供 `predict` / `predict_batch` 推理入口

## 有状态算子契约

```cpp
class OperatorBase {
    virtual mylib::result<Tensor> forward(const Tensor& input) = 0;
    virtual mylib::result<Tensor> backward(const Tensor& grad_output) = 0;
    virtual const std::vector<Parameter*>& parameters() = 0;
    virtual mylib::result<void> init_params(std::mt19937& rng) = 0;
};
```

- 权重/偏置内建于算子，不再由 config 传入
- 复合算子（C2f/SPPF）实现正确的分支拓扑 backward
- 所有算子通过静态 relay 自动注册到 OperatorRegistry

## 测试

```bash
cmake --build build --config Debug --target test_operators
cmake --build build --config Debug --target test_dag_trainer
cmake --build build --config Debug --target test_yolov8_e2e
cmake --build build --config Debug --target test_detect_head
cmake --build build --config Debug --target test_assigner
cmake --build build --config Debug --target test_yolov8_loss
cmake --build build --config Debug --target test_yolov8_real_train
cmake --build build --config Debug --target test_yolov8_batch_train
cmake --build build --config Debug --target test_conv_bn_silu_fusion
```
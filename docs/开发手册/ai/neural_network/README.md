# 神经网络模块 (neural\_network) 开发手册

## 模块概述

`neural_network` 是 AI 模块下的新神经网络架构，提供模块化、可插拔的神经网络实现。与旧的 `ai_network` 模块相比，新模块具有更好的可扩展性和配置驱动能力。

## 架构特点

1. **布局抽象**：`LayoutKind`（image/sequence）在注册时声明，DAG 构建时校验相邻节点布局兼容性，为 CNN 与未来 LLM 序列算子共存铺路
2. **模块化设计**：算子、损失函数、优化器均为独立模块
3. **配置驱动**：通过 JSON 配置文件定义网络结构（含 `num_classes: "auto"` 自动推断）
4. **注册根治**：`ensure_built_in_registered()` 幂等入口，ConfigParser 自动触发，消除 45+ 处 `force_register()` 冗余
5. **CMake 拆分**：`mylib_ai_neural_network` 独立目标，与 LLM 客户端（`mylib_ai_client`）解耦
6. **插件化架构**：基于 `runtime::TypeRegistry` 实现算子和损失函数的动态注册
7. **版本路由**：支持多版本模型的加载和转换
8. **内存对齐**：运行时动态对齐分配器，根据 CPU 指令集自动选择 64B/32B/16B 对齐
9. **可视化辅助**：`batch_visualizer` 配置驱动的训练批预览，非图片数据集安全跳过
10. **val/test 评估去特化**：loss 评估走 Dataset 基类统一 `indices_by_split` 接口（no\_grad 纯推理取 val\_loss/test\_loss，不 backward、不更新参数），可视化保留在 image 数据集（`DetectDataset` 分支）
11. **融合算子 + DAG 自动推导**：新增 `ConvBnSiLUOperator`（推理态把 conv2d→bn→silu 折叠为单 pass 融合 forward，训练态走子链/反向委托子链）；`dag_builder` 提供 `fuse_conv_bn_silu` 自动推导 pass，`build()` 把单入单出叶子链 `conv2d→batch_norm→silu` 自动折叠为单一融合节点（由 `NetworkConfig::operator_fusion` 开关控制，默认 true；不改变用户配置自动生效）

### 配置驱动约束审计（2026-09-02，仅记录未改代码）

对「配置驱动网络、无特化区域」约束的架构审计：网络结构完全由 `NetworkConfig` 定义；新增算子应经注册表自动接入，无需改 Builder/执行框架。审计确认约束两大支柱成立，但存在 2 个特化缺口 + 2 个可接受的特化点。

**符合点**：算子按名称经注册表实例化（`builtin_registry.cpp` 的 `register_operator`），新增原子/复合算子接入注册表即可被配置驱动创建；网络拓扑由 `NetworkConfig.connections` 推导（DAGTopo），非硬编码；GPU 设备下发用 `dynamic_cast<gpu::GpuOperator*>`（抽象接口，非具体算子）；`dag_builder.cpp` 的 `fuse_conv_bn_silu` pass 在配置拷贝上做图折叠，不污染原始 config 结构。

**特化缺口 1（主要风险）——算子 setup 的类型分派**：`inference_engine.cpp` 的 `configure_operator()`（约 L41-62）、`trainer.cpp` 的 `configure_operator()`（约 L30-49）、`dag_builder.cpp` 的 `try_setup_operator()`（约 L46-73）三处各按具体类型 dynamic_cast 分派 setup（Dense/Conv2d/BatchNorm/Silu/Upsample/Concat/C2f/SPPF/DetectHead），`try_setup_operator` 并以 fallback「无需 setup 直接成功」覆盖 Silu/Concat/Upsample/Pooling/Activation。影响：新增需要 setup 的算子须在这 3 处各加一个 dynamic_cast 分支，违背「注册表即用、无需改 Builder」；根因是 setup 不在 `OperatorBase` 公共接口（setup 签名类型特定）。潜在改进：把 setup 抽象进 `OperatorBase` 虚函数（如 `virtual mylib::result<void> setup(const OperatorConfig&)`）+ 注册表携带「是否需要 setup」元数据，收敛 3 处特化。

**特化缺口 2——多输入算子的执行特化**：`inference_engine.cpp` 约 L352-373 用 `dynamic_cast<DetectHeadOperator/ConcatOperator>` 识别多输入算子走 `forward_multi`；`dag_trainer.cpp` 约 L543、L861 用 `is_detect = (loss_fn_->type()=="yolov8")` 决定整批前向/逐样本损失。影响：新增多输入算子或新损失需框架层硬编码识别，非配置驱动；若误按单输入 forward 会取空多输入。潜在改进：注册表携带「输入数量/多输入」元数据 + 算子暴露统一 `forward_dispatch(inputs)` 接口。

**可接受的类型特化（不算破坏约束）**：`composite_operator.cpp` 的 `create_sub`（约 L168-218）按 type 字符串创建 + 按名 dynamic_cast setup，与注册表模式一致；`inference/post_processor.cpp` L36 `dynamic_cast<DetectHeadOperator>` 做检测头后处理；`dag_builder.cpp` fuse pass 匹配 `conv2d→bn→silu` 模式串。后三点均属有意的领域优化，非通用框架逻辑。

### 配置审查改进（2026-09-03 计划，2026-09-04 落地）

基于 2026-09-03 全面配置审查（34 项发现），完成布局系统、注意力算子、位图调度、GPU 调度、算子约束、配置层面六大模块的改进。

**布局系统完善（image/sequence 双布局）：**
- `Tensor` 携带 `LayoutKind layout_` 字段 + `layout()`/`set_layout()` 访问器（`tensor.h`），CPU 链路不再丢失布局信息
- `OperatorBase` 新增 `accepted_input_layouts()` 虚方法（`operator.h`），算子声明接受的输入布局列表
- DAG 构建期自动布局适配器插入（`dag_builder.cpp` Step 2.5→2.6）：检测相邻节点布局不匹配时自动插入 `LayoutAdaptor`（image→seq / seq→image），用户配置无需手写转换节点
- 运行期布局断言（`operator.h` check_layout 辅助方法），构建期漏网的布局不匹配在运行期被拦截
- input 节点布局从 `NetworkConfig::input_layout` 动态读取（默认 image，允许 sequence 模型以 [B,T,C] 输入）

**注意力算子 + 布局转换算子：**
- `AttentionOperator`（`operators/attention_operator.{h,cpp}`）：sequence 布局锚点，QKV 投影 + scaled dot-product attention + output 投影，完整前向/反向，测试 4/4 PASSED
- `LayoutAdaptorOperator`（`operators/layout_adaptor_operator.{h,cpp}`）：image↔sequence 双向转换，IMAGE_TO_SEQ（flatten spatial）和 SEQ_TO_IMAGE（reshape），DAG 自动插入测试 6/6 PASSED

**位图调度统一：**
- `RuntimeScheduler` 持有 `bitmap_manager*`（可选），通过 `set_bitmap()` 接入位图感知（P0-3）
- `bitmap_manager` 滑动窗口操作加 `std::mutex` 线程安全（P0-4）
- `DAGNode` 新增 `set_subtasks_by_bitmap()` 便捷方法（P2-2），bitmap 可用时 num_subtasks 由位图动态决策

**异步路径环检测：**
- `RuntimeScheduler::compile_graph()` 新增 Kahn 算法环检测（P1-3b），保护 async（CPU_DAG/AUTO）和 serial（GPU_SERIAL）两条执行路径，5 个新测试全绿

**GPU 调度完善：**
- `sync_cpu_backward_cache_from_gpu` 返回值检查（P0-5），失败时 warning + 跳过该算子 backward
- `BatchNorm::sync_cpu_backward_cache_from_gpu` 从空实现改为真实 GPU→CPU 下载（P0-6），4 测试通过

**算子约束修复：**
- Conv2d stride=0 校验（P0-7）
- C2f NaN/inf 梯度置零后打印 warning（P1-7）
- DetectHead 单输入 fallback（P1-8），forward(input) 退化为 forward_multi({input})
- LeakyReLU 负斜率可配置（P2-6），setup() 从 params 读取 negative_slope
- Sigmoid/Tanh 数值稳定（P2-7），避免 exp 溢出
- BN momentum 可配置（P2-5），setup() 从 params 读取 momentum
- DAG 构建期通道匹配校验（P1-6），尽力而为 warning（不阻断）

**配置层面修复：**
- `NetworkConfig::training` 幽灵字段移除（P0-8），训练参数完全由 TrainConfig 控制
- `DatasetConfig::type` 默认值修复为空串（P0-9），未配置数据集时报明确错误
- `download_images` 默认值统一为 true（P0-10）
- `loss.params` 类型扩展支持 int/bool/数组（P1-10）
- `num_classes="auto"` 统一为 int(-1) 表达，支持 string("auto")/int(-1)/double(<0) 三种解析（P1-11）
- NMSConfig 统一到 `common/nms_config.h`（P1-9），消除 training/inference 重复定义
- input_index 合法性校验（P2-9）
- **vis_dir 默认路径修复**：从 `config_.dataset.path.parent_path().parent_path()`（推导到盘符根）改为 `ModelManager::get_validation_dir()` 标准路径（`res/models/<name>/validation/epoch_N/`）；TrainConfig 新增 `model_name` 字段可选覆盖

**搁置项（3 项，复杂度过高）：**
- P2-1 GpuTensor 布局分支：需修改 15+ 个 shader 文件
- P2-3 多输入算子 GPU 路由：需新建 GPU concat kernel + OperatorBase 新增 forward_multi_device
- P2-4 GPU backward 保持 GPU 链：需双向接口变更 ~17 文件

## 目录结构

```
neural_network/
├── models/                 # 模型管理
│   └── model_manager.h     # 模型管理器（header-only，保存/加载/列表/删除模型）
├── core/                   # 核心接口定义
│   ├── operator.h          # 算子基类（含 virtual LayoutKind layout() const）
│   ├── layout.h            # 布局抽象（LayoutKind 枚举 + 兼容性校验）
│   ├── loss.h              # 损失函数基类
│   ├── network.h           # 网络接口
│   ├── config.h            # 配置结构（NetworkConfig / OperatorConfig / Connection）
│   ├── tensor.h            # 张量类（aligned_vector<float> 动态对齐存储，含 grad_ 梯度、逐元素运算）
│   ├── gemm.h              # 通用矩阵乘法（纯运行时路由，无条件编译）
│   ├── aligned_allocator.h # 运行时动态对齐分配器（AVX-512=64B / AVX2=32B / SSE=16B）
│   └── cpu_dispatch.h      # CPU 运算分发（单例，init 时检测指令集并设置对齐值；含 exp_neg_clamp 向量化内核：AVX-512F/AVX2/标量路由）
├── registry/               # 注册表
│   ├── operator_registry.h # 算子注册表（含布局声明 + get_layout 查询）
│   ├── builtin_registry.h  # 内置组件统一注册入口（ensure_built_in_registered 幂等）
│   ├── loss_registry.h     # 损失函数注册表
│   ├── loss_operators.h    # 损失算子组合注册
│   ├── assigner_registry.h # 目标分配器注册表
│   └── optimizer_registry.h# 优化器注册表
├── operators/              # 算子实现
│   ├── conv2d_operator.h   # 2D 卷积算子
│   ├── dense_operator.h    # 全连接算子
│   ├── activation_operator.h # 激活函数算子（ReLU / Sigmoid / Tanh / LeakyReLU）
│   ├── batch_norm_operator.h # 批归一化算子（训练/推理两态）
│   ├── pooling_operator.h  # 池化算子（MaxPool / AvgPool）
│   ├── silu_operator.h     # SiLU 激活函数（x * sigmoid(x)）
│   ├── upsample_operator.h # 上采样算子（nearest / bilinear）
│   ├── concat_operator.h   # 通道拼接算子（多输入支持）
│   ├── composite_operator.h # 复合算子基类（子算子链管理）
│   ├── c2f_operator.h      # YOLOv8 C2f 复合算子（forward/backward 整批 4D）
│   ├── sppf_operator.h     # YOLOv8 SPPF 复合算子（空间金字塔池化 - Fast；整批 4D 反向缓存）
│   ├── conv_bn_silu_operator.h # 融合算子（推理态 conv→bn→silu 单 pass 融合 forward，训练态走子链）
│   └── detect_head_operator.h # YOLOv8 检测头（cls + reg 1x1 Conv2d；strides/block_order 配置化，整批 4D 前向 + backward_multi 重写）
├── builder/                # 网络构建器
│   └── network_builder.h   # 配置驱动的网络构建
├── config/                 # 配置解析
│   ├── config_parser.h     # JSON 配置解析
│   └── yolov8_presets.h    # YOLOv8 预设：YOLOV8N_JSON（官方参数，~2.5M）/ YOLOV8_SMALL_JSON（窄通道，~0.2M），共享尾宏去重
├── basic/                  # 基础实现
│   ├── parameter.h         # 可训练参数容器（权重 + 梯度）
│   └── basic_network.h     # 基础网络实现
├── versioning/             # 版本管理 + 检查点
│   ├── version_router.h    # 版本路由器
│   ├── model_handler.h     # 模型处理器接口
│   ├── v1_handler.h        # 旧版本处理器
│   ├── v2_handler.h        # 新版本处理器
│   └── checkpoint_io.h     # JSON / YAML / ONNX 三格式检查点
├── training/               # 训练框架
│   ├── optimizer.h         # SGD / Adam / AdamW（权重衰减 + 梯度裁剪 + NaN 防御）
│   ├── lr_scheduler.h      # Step / Cosine / Exponential 学习率调度
│   ├── trainer.h           # 训练器（梯度积累 + MSE + 检查点）
│   ├── dag_trainer.h       # DAG 训练器（build 支持 dataset 参数自动解析 num_classes auto；val/test no_grad 纯推理评估 val_loss/test_loss；vis_dir 默认走 ModelManager 标准路径）
│   ├── assigner.h          # 目标分配器基类（GT→预测框 正负样本分配；AssignerResult 含 target_weights 中心距离权重）
│   ├── task_aligned_assigner.h # Task-Aligned 分配器（纯官方 TAA：center-in-GT + align Top-K + soft 归一化）
│   └── cqglw_taa_assigner.h # CQGLW_TAA 两阶段分配器（置信度Top-K+CIoU门控 → EMA降阈 → align+q_ema 顶升，新默认）
├── loss/                   # 损失函数
│   └── yolov8_loss.h       # YOLOv8 联合损失（CIoU + BCE + DFL；format_loss 含 pos/negHi/negMax 诊断）
├── data/                   # 数据加载
│   ├── dataset.h           # Dataset / Sample / Batch / DataLoader（含 supports_visualization 与 indices_by_split 虚方法）
│   ├── ndjson_dataset.h    # NDJSON 文本数据集
│   ├── ndjson_converter.h  # NDJSON → COCO 格式资源准备器
│   ├── detect_dataset.h    # 检测图像数据集（懒加载真实图像，supports_visualization=true，indices_by_split override）
│   └── batch_visualizer.h  # 训练批可视化辅助（对齐旧分支 draw_batch_preview，全量 GT 框绘制）
├── inference/
│   └── inference_engine.h  # 推理引擎（前向 / 批量 / softmax+topk / set_training / DAG 模式）
└── runtime/                # 运行时
    ├── runtime_scheduler.h # 运行时调度器（DAG 并发执行引擎）
    ├── dag_node.h          # DAG 节点
    ├── dag_builder.h       # DAG 构建器（拓扑排序 + 算子实例化 + 调度器初始化）
    └── tensor_router.h     # 张量路由表（节点间数据传递）
```

> 算子已迁移为**有状态可训练**契约（`forward(input)` / `backward(grad_output)` / `parameters()` / `init_params`），Tensor 增强梯度与逐元素/归约运算，详见 [10\_training\_inference.md](10_training_inference.md)。

## 运行时 DAG 并发调度

`runtime/` 下 `RuntimeScheduler`（`runtime_scheduler.{h,cpp}`）的 `build_dag` / `forward` / `backward` 已由空壳桩实现为完整 DAG 并发执行引擎：

- **`build_dag(const Network&)`**：从各 `DAGNode` 的 `dependencies` 真正编译依赖图，构建 `prereq`（前驱）/`dependents`（后继），校验依赖索引与自依赖，失败置 `last_error`。
- **`forward`** **/** **`backward`**：各触发一次 DAG 执行并 `wait` 完成。
- **并发模型（非阻塞 Continuation）**：`CPU_DAG` / `AUTO` 异步入线程池（inter-op 执行 `prepare_fn` 后分发 intra-op 子任务，最后一个子任务触发 `on_node_complete` 并按权重优先派生就绪下游）；`GPU_SERIAL` 拓扑序串行。
- **接口**：`wait()` 阻塞至全部节点完成；新增 `last_error()` 返回最近一次执行的首个错误；异常在节点回调内捕获不崩溃。

实现参考了旧 `dag_scheduler` 的非阻塞 Continuation 算法但独立实现，不依赖旧分支 `bitmap_manager`。配套测试见 [08\_runtime.md](08_runtime.md)，`test_runtime_scheduler` 共 23 项全绿。

## 融合算子（conv→bn→silu）

为降低推理期 kernel launch 与中间张量开销，新增 YOLOv8 融合算子：

- **`ConvBnSiLUOperator`**（`operators/conv_bn_silu_operator.{h,cpp}`，`type()=="conv_bn_silu"`，继承 `CompositeOperator`）：推理态把 `conv2d→bn→silu` 折叠为单 pass 融合 forward——把 BN 变换 `(x-μ)/√(σ²+ε)·γ+β` 预折叠进卷积权重/偏置形成 `w'/b'`，一次卷积遍历直接输出 `SiLU(w'·x+b')`；训练态走子链逐算子 forward/backward、反向委托子链，数值与原子链一致。`batch_norm_operator.h` 暴露 `eps()/momentum()` getter 供折叠。
- **自动推导 pass `fuse_conv_bn_silu`**（`runtime/dag_builder.cpp`）：`build()` 入口自动检测单入单出的叶子链 `conv2d→batch_norm→silu` 并将其折叠为单一 `conv_bn_silu` 节点，`try_setup` 分支支持其建链；用户配置无需改动（是否执行由 `NetworkConfig::operator_fusion` 开关控制，默认 `true`，关闭则保留原始独立算子），`"conv_bn_silu"`（layout image）已登记进 `builtin_registry`。
- **推理态级联**：`inference_engine::set_training` 遍历全部算子（线性链 + `dag_state_`）级联训练/推理态，使 DAG 推理走 BN running 统计并真正进入融合分支。
- **测试**：`test_conv_bn_silu_fusion` 3 用例全 PASS（推理融合与原子链对拍、训练路径与子链一致、DAG 自动折叠）。
- **性能实测与路由一致性（bf6459c）**：`DAGBuildResult` 新增 `connections`（融合后生效连接），`dag_trainer`/`inference_engine` 的 DAG 前向由原始 `config.connections` 改用 `dag->connections`——修复融合算子上线后"前向路由缺失 'silu_1'/'bn_1'"、真实训练无法执行的问题。下探性能（Release/真实单图/CPU，仅作参考）：`test_yolov8_real_train` 30 轮 loss 24.36→8.68（总 27924ms 含每 5 轮 val）基线不漂移；`test_gpu_cpu_benchmark` CPU 融合推理平均 258ms/轮，融合相对非融合净收益 <100ms/轮。
- **GPU 化（提交 964de7b）**：silu GPU 核（forward+backward）+ CBS 推理融合 shader（`cbs_shader.h`，BN 权重预合成 + Conv+SiLU 单 pass）+ 训练态子链 forward\_device 委托；推理融合 CBS GPU 已生效（dispatch 0→16 实证）；训练端 GPU 全 DAG 已达成（批处理已真正启用，is_batching=true，dispatch_count=2100）。⚠️ **2026-09-15 口径修订**：`dispatch_count` 是粗粒度代理，「训练端 GPU 全 DAG 已达成」**不等于**算子级 GPU 覆盖——YOLOv8n 的 55 个卷积中有 48 个位于当时尚未 GPU 化的 C2f 内；C2f 落地后同一 GL 基准的 GPU 真实 dispatch 由 `11190 → 20910`，详见下「C2f GPU 前向+反向 + 反向设备感知路径」。
- **DX12(HLSL) 原生（2026-09-02）**：`cbs_shader.h` 新增 `k_conv_bn_silu_forward_hlsl`（含 push\_constant\_1\_9/10/11 占位对齐 cbuffer）、`elementwise_shader.h` 新增 silu 前/反向 HLSL，按 `compute_context.backend()==directx12` 选 HLSL；新测试 `test_gpu_dx12_cbs_silu`（OpenGL+DX12 双后端 SiLU/CBS 前向反向对拍 PASSED、max\_diff~1e-7）。**silu/CBS 已领跑 DX12 原生**；conv2d/bn/dense/pooling/activation 仍仅 GLSL、DX12 下回退 CPU。
- **推理融合双模式性能对拍（实测，2026-09-02）**：`test_gpu_cpu_benchmark` 推理基准扩展为融合开/关 × CPU/OpenGL 四组（真实单图、推理 30 轮、空白模型 640×640/1 类、CPU AVX-512）：融合开 CPU 约 256.5~257.0 ms/轮、GPU 约 284.1 ms/轮（dispatch 2730）；融合关 CPU 约 256~258 ms/轮、GPU 约 280.0 ms/轮（dispatch 3570）。结论：融合关 dispatch（3570）高于融合开（2730），融合确实减少 dispatch 次数；但整体推理时间两者相当（GPU 端融合开略慢约 1.09x），融合推理加速收益在「空白模型/小图」下不明显；两端 GPU/CPU 输出 max_diff=0.000000 数值完全一致。

详见方案 [2026-09-01-yolov8-fused-operators.md](../../../compose/specs/2026-09-01-yolov8-fused-operators.md)。

## GPU 常驻训练性能优化 P0–N3（2026-09-22）

方案：[2026-09-22-gpu-resident-training-perf-optimization.md](../../../compose/plans/2026-09-22-gpu-resident-training-perf-optimization.md)。还原点 `411d2410`；实现 `4fa2113b` + `c1cfe499` + N1–N3。

### 硬约束（全程）

1. **C1 设备一致性**：算子假设前驱/自身/后继设备一致；GPU 算子的 CPU 回退按纯 CPU 跑。
2. **C2 最小上下载**：默认读写本侧；仅本侧缺默认数据才自行上传/下载。

### 训练步三段式

| 段 | 时机 | 允许 |
|----|------|------|
| Prologue | `begin_batch` 前 | 输入/权重批外预热（version 未变 0 字节）；DX12 `begin_upload_batch` 合并 fence |
| Compute | 批录制 | **仅 GPU↔GPU**；禁止 download / 权重 upload（观测 `batch_io` 全 0） |
| Epilogue | `end_batch` 后 | 终端预测 `get_as_cpu`；参数梯度 `flush_param_grads_to_parameters`（全网可 multi 一次读回） |

### 关键落地

- **观测**：`gpu_path_telemetry` — flush / bytes / weight_reupload / batch_io(kind) / term_mid / split_site / fence_wait / uav_barrier / prologue_up / multi_dl
- **参数梯度**：核内写 pending，Epilogue 统一读回累加（消除批内逐层 download）
- **关批策略**：中间层 CPU 读先 `end_batch` 再取；连续 CPU 段共用窗口；反向 case2 关批窗口 drain 预传
- **算子 GPU 化**：upsample nearest 前向+反向；Detect 阶段 1（6×1x1 头卷积 + `detect_assemble` shader 驻留前向，反向仍 CPU sync）
- **RHI 配套**：DX12 批量上传窗口；多缓冲合并读回；UAV dirty∩+去重（可开关）；描述符条件 clear

### 观测基线（训练 30 轮，优化后）

`flush=dl=wu=up=term_mid=0` · `multi_dl=0` · `batch_split=150` · `fence_wait(DX12)=3092` · `uav_barrier=23152` · `dispatch≈22380`

### 墙钟（用户空闲机，非噪声）

| | 优化前 | P0–P3 后 | DX+N 后 | 方案目标 |
|--|--------|----------|---------|----------|
| DX12 bs=1 | 3.1s | 2.2s | **2.1s** | ≤1.5s **未达** |
| DX12 bs=16 | 6.6s | 5.8s | **5.1s** | ≤4.5s **未达** |
| GL | 慢于 CPU | — | **与 CPU 持平** | 不劣化 ✅ |

**结论**：软件门（批内 IO/fence/拆批）已兑现；N 后 DX12 秒数未再降 ⇒ 下一步只读排查 **RHI 基层**（`submit_and_wait` / 三队列 / 批提交），本轮未改 RHI 语义。

### 测试

`test_gpu_upsample` 14/14 · `test_gpu_detect_head` 10/10 · 两 benchmark · `test_gpu_c2f` 22/22 · `test_dag_trainer` · `test_optimizer` · `test_gpu_training_e2e`

## 推理 DAG GPU 混合路径（设备一致性 + 最少传输）

为了在推理 DAG 混合链路（GPU 算子 + CPU 复合算子并存）中保持设备一致性并按最少传输完成转发，`InferenceEngine::execute_dag_forward_` 重写为**逐层后层自管理路由**（2026-09-01）：

- **source 算子**：GPU 前向（`forward_device`）成功后 `router.store_compute(name, fwd_r.value())` 保留 GPU 数据（原先是立即 `download_from_gpu` 降回 CPU Tensor 再 store，破坏 GPU→GPU 零传输链）。
- **单输入非 source 算子**：本层走 GPU 时，前层有 ComputeOutput 且有 GPU 数据则 `from_gpu` 零传输共享、前层仅 CPU 则 `from_cpu` 本层自上传、否则 `from_cpu`；GPU 成功 `store_compute` 保留 GPU；本层不支持 GPU 或 GPU 失败则 `get_as_cpu` 自动下载前层 GPU 再走 CPU forward。
- **多输入算子**（Concat/DetectHead）：由 `router.get_multi(deps)`（只读 CPU `tensors_`，上游为 GPU 时取空）改为逐个 `router.get_as_cpu(deps)` 后层自下载。

**验证**（`test_gpu_cpu_benchmark` 推理端放开"GPU 全 DAG 待修"guard）：GPU/OpenGL 推理 30 轮完整跑通不再 `GL_INVALID_OPERATION`/崩溃；`inference_30_rounds_cpu_vs_opengl` 捕获末轮输出并对拍 GPU/CPU 数值（断言 `max_diff < 5e-2`，实测 `max_diff=0.000000` 完全一致）；GPU/CPU 推理时间比 **1.01x**——说明本次仅修正混合路径正确性/最少传输，性能相当，GPU 化整体性能推进仍属待办。CPU 训练基线不漂移（首轮 24.3560 → 末轮 8.6814）。注意：**训练端**（`train_30_epochs_cpu_vs_opengl`）仍保留"GPU 全 DAG 待修"跳过 guard，训练 GPU 化未涉及。（⚠️ **2026-09-15 更新：训练端 guard 已放开**，GL 基准已可跑「30 轮训练对比（真实单图）」的 CPU vs GPU 对比，见下「C2f GPU 前向+反向 + 反向设备感知路径」。）

## GPU 加速完备性（2026-09-04）

完善 `neural_network` 模块 GPU 加速覆盖，解决四大缺口：

### 算子 GPU 覆盖率

| 算子 | Forward GPU | Backward GPU | GLSL | HLSL |
|------|:-----------:|:------------:|:----:|:----:|
| Activation (ReLU/Sigmoid/Tanh/LeakyReLU) | ✅ | ✅ | ✅ | ❌ |
| SiLU | ✅ | ✅ | ✅ | ✅ |
| Conv2d | ✅ | ✅ | ✅ | ❌ |
| Dense | ✅ | ✅ | ✅ | ❌ |
| BatchNorm | ✅（训练+推理） | ✅ | ✅ | ❌ |
| MaxPool / AvgPool | ✅（任意 kernel） | ✅ | ✅ | ❌ |
| ConvBnSiLU（融合） | ✅（推理态） | 委托子链 | ✅ | ✅ |
| C2f（YOLOv8 复合，1.14.24） | ✅（GPU 驻留，全链子算子委托） | ✅（`backward_gpu_tensor`，梯度不出 GPU） | ✅ | ✅ |
| `_channel_slice` / `_elementwise_add`（内部原语，1.14.24） | ✅ | ✅（反向复用前向核：`copy_into_gpu` 部分写 / `add_gpu` 梯度累加） | ✅ | ✅ |
| SPPF（YOLOv8 复合） | ✅（GPU 驻留，全链子算子委托；P4 起转活） | ✅（`backward_gpu_tensor`；链序 2026-09-22 修为 silu→bn→conv；**D5 门禁已开，gather 核 DX12 可用**） | 子算子链 | GL ✅ / DX12 ✅ |
| Upsample | ❌ | ❌ | - | - |
| Concat | ❌ | ❌ | - | - |

### 新增着色器

| 着色器 | 文件 | 说明 |
|--------|------|------|
| `k_bn_inference_forward_glsl` | `batch_norm_shader.h` | BN 推理态单 pass per-element 归一化 |
| `k_pooling_general_glsl` | `pooling_shader.h` | 任意 kernel_size 池化前向 |
| `k_maxpool_backward_glsl` | `pooling_shader.h` | MaxPool backward（atomicAdd 散射） |
| `k_avgpool_backward_glsl` | `pooling_shader.h` | AvgPool backward（均匀分配） |
| `k_conv2d_im2col_glsl` | `conv2d_gemm_shader.h` | im2col 展开 |
| `k_conv2d_gemm_tiled_glsl` | `conv2d_gemm_shader.h` | 共享内存分块 GEMM（BM=BN=BK=8） |

### Conv2d GEMM 优化

旧框架的 im2col + shared-memory tiled GEMM 已移植到新框架。阈值 `IC*K*K*OH*OW > 1024` 自动切换 GEMM 路径，小输入保留朴素 fallback。

### 大图切分保护（设备限制感知，2026-09-12）

GEMM 路径在大图 / 大 batch（如 YOLOv8 batch=16）下，col 全量缓冲与 dispatch 组数可能超出设备上限，触发 GL `0x1281`（GL_INVALID_VALUE）。为此引入**设备限制感知**的切分保护：

- **RHI 设备限制查询**：`device_info` 新增 `max_compute_work_group_count[3]` 与 `max_storage_buffer_size`。GL 后端真实查询（`GL_MAX_COMPUTE_WORK_GROUP_COUNT` / `GL_MAX_SHADER_STORAGE_BLOCK_SIZE`）；DX12 暂填保守默认（真实查询挂起）。
- **设备限制统一出口**：`compute_context` 缓存设备限制，暴露 `device_limits()` 与 `max_tile_elements()`——按 SSBO 上限换算单 tile 元素预算，查询失败时以 16M 元素兜底。
- **col 缓冲按 tile 分配**：conv2d GEMM 路径的 col 缓冲从全量 `R * S_total` 一次性分配改为**单 tile 复用分配**，切分预算由 `max_tile_elements()` 按设备限制推导（不再硬编码），峰值显存随 tile 数而非全量 K 维增长。
- **dispatch 组数夹紧**：每组 dispatch 数量按 `max_compute_work_group_count` 夹紧，避免超出设备可调度上限。
- **shader 适配**：im2col / GEMM shader 的 col 索引改为块内局部 stride（配合单 tile col 缓冲布局）；`CompositeOperator::subs_` 访问权限放宽为 protected（供复合算子子链 GPU 委托访问）。

### 显存监控（2026-09-12）

`compute_context` 新增 `query_vram(vram_info&)` 显存监控，实现位于 GPU 专属编译单元 `compute_context_vram.cpp`——仅该 TU 引入重量级 GL 头（`gl_vram_monitor.h` → glew/dxgi），避免 `compute_context.h` 的 CPU 侧包含者（如 tensor_router）被拖入 GL 依赖。

**后端支持**：
- GL 后端：经 `gl_vram_monitor` 查询，优先 `GL_NVX_gpu_memory_info` 扩展，回退 DXGI 适配器查询，均不可用返回 false；
- DX12 后端：真实查询挂起，当前返回不可用。

**用法**：

```cpp
auto& ctx = compute::compute_context::instance();
compute::compute_context::vram_info vi;   // total_bytes / used_bytes
if (ctx.query_vram(vi)) {
    // 仅 GL 后端且查询成功时进入；可用作大图前显存预算前置检查
}
```

**日志行为**（`create_gpu_buffer` 内置，无需调用方干预）：
- 分配 ≥64MB 大缓冲：以 `_log` 级别写盘记录缓冲大小与当前显存水位（`<NN_Compute> 大缓冲分配 N MB, 显存 used/total MB`），默认控制台过滤、日志文件可见；
- 分配失败（显存不足）：以 `_war` 级别输出请求大小 + 当前显存水位，同时 `last_error_` 置"GPU 缓冲分配失败（显存不足）"。

监控器生命周期由 `compute_context` 管理：惰性创建，`shutdown()` 转发 `release_vram_monitor()` 在 GL 上下文关闭前释放。

### 批处理缓冲生命周期（DX12 悬垂修复，2026-09-13）

**必须遵守的规则**：批处理录制模式（`begin_batch()` → 算子 dispatch 仅录制 → `end_batch_submit()`）下，被 dispatch 引用的 storage buffer **必须活到批尾执行**。

**背景（根因）**：`compute_shader_dispatcher::record_batch_dispatch()` 会把本次 dispatch 的屏障目标快照进一个**延迟执行**的 lambda。而神经网络分支的 GPU 缓冲经 `compute_context::create_gpu_buffer` → `dx12_device::create_staging_buffer` **直接创建、不经任何缓冲池**，由算子局部 `GpuTensor` 的 `shared_ptr` 独占——算子返回后缓冲对象即析构。若批 lambda 只持有裸 `buffer*`，批尾执行时 `dx12_command_buffer::uav_barrier(buffer&)` 内部的 `dynamic_cast` 就会打到悬垂内存，MSVC 抛 `std::__non_rtti_object`（异常消息即 `Access violation - no RTTI data!`，易被误读为空指针解引用）；又因其发生在 `ensure_descriptor_set()`（位于 `dispatch()` 的 `try` 之外）中，异常会逃逸整个前向，表现为测试框架的 "Unexpected exception"。

**修复后的现状**：`compute_shader.h` 新增 `bound_storage_buffer_owners_`（`std::vector<std::shared_ptr<buffer>>`），`bind_buffer()` 的 `shared_ptr` 重载在登记屏障目标的同时登记强引用；`record_batch_dispatch()` 快照该集合并捕获进批 lambda，使被引用的 storage buffer 存活到本批执行结束——描述符堆引用的 GPU 资源随之保持有效。

**编写算子时的注意点**：
- 走 GPU 的算子请用 `disp->bind_buffer(binding, &tensor.buffer(), ...)`（`shared_ptr` 重载）——这是唯一能随批保活的形式；
- 若用 `unique_ptr<buffer>*` 重载，无共享所有权，须自行保证缓冲在批尾提交前不被释放（当前 AI 各路径均未使用该重载）；
- GPU 训练/推理链路强制 `operator_fusion = false`（融合算子尚无配套 GPU backward），独立 conv/bn/silu 各自 dispatch，屏障与描述符均在批内。

**相关回归**：`test_gpu_cpu_benchmark_dx12`（修复前两端必崩；修复后 2/2 PASSED，训练 CPU/DX12 loss 均 22.8506→14.2169、推理 `max_diff=0.000000`）；GL 侧 `test_gpu_cpu_benchmark` 2/2 PASSED。

**可考量（未在本次改动）**：
- `ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外，任何构造期异常都会中断整个前向，而非降级为 `result.error_message`；
- 神经网络分支 DX12 全程未使用 `dx12_buffer_pool`（日志无 `<DX12_Buffer_Pool>`），与 GL 侧"池化 + 延迟退役"模型不对称——这是本次悬垂问题得以出现的结构性背景。

### C2f GPU 前向+反向 + 反向设备感知路径（2026-09-15）

YOLOv8n 的绝大多数卷积位于 C2f 内——C2f 未 GPU 化时，「GPU 后端确实在工作」与「GPU 覆盖≈0、速度与 CPU 相当」可以并存。本轮把 C2f 整链搬上 GPU，并让反向也留在 GPU 上：

- **两个新的配置驱动内部原语**（经注册表注册、由 `CompositeOperator::create_sub` 构造，**刻意不入 `subs_`**，避免污染 `parameters()`/`init_params`/`sync_cpu_backward_cache_from_gpu` 的遍历）：
  - `_channel_slice`（`operators/channel_slice_operator.h`）：通道区间拷贝，`set_slice(src_off, dst_off, count)` 为唯一配置入口；`forward_device` 整缓冲覆盖（区间外写 0），另提供 `copy_into_gpu` **部分写**路径（`k_channel_slice_into_*`，区间外保留目标原值）——C2f 的 chunk 拆分与梯度拆/回填都复用它。
  - `_elementwise_add`（`operators/elementwise_add_operator.h`）：`out = a + b`，结果非有限（NaN/±inf）时置 0（与 shader 同源约定）；恰好 2 输入的多输入契约（`forward_multi`/`backward_multi`）；静态助手 `add_gpu` 供 `DAGTrainer` 直接做 GPU 梯度累加。
- **`GpuOperator::backward_gpu_tensor`**（新增接口）：GPU 张量进、GPU 张量出，**梯度不出 GPU**；参数梯度仍由各子算子核内下载并累积到 `Parameter`。已实现：`conv2d` / `batch_norm` / `silu`。
- **`C2fOperator`** 改为 `CompositeOperator + gpu::GpuOperator` 多继承，实现 **GPU 驻留前向与反向**（全链子算子委托）——前向 cv1 → 各 bottleneck（shortcut 走 `_elementwise_add`）→ `_channel_slice` 拆分 → concat → cv2；反向 cv2 逆序 → 拆 grad_cat → 各 bottleneck 逆序 + 梯度累加 → 链尾 sanitize。
- **`DAGTrainer::backward_once` 新增「GPU 常驻反向路径」**（设备一致性契约：上游梯度优先复用 GPU 数据零传输、GPU 侧缺失则本层自上传一次、两侧皆无则落到既有 CPU 路径）。CPU 侧取值点改 `get_as_cpu` + 「权威标记」，并收成单出口 `store_gpu_authoritative`：**`TensorRouter` 单一权威** = `store_compute` 必须配新增的 `erase_cpu`（让 CPU 侧失效），否则 CPU 残留旧值会被 `get_as_cpu` 优先命中 ⇒ 少累加、**静默丢梯度**。`use_gpu == false` 时该块整段不执行（纯 CPU 训练逐位不变）。
- **静默回退可见化**：新增 `compute/gpu_path_telemetry.{h,cpp}`，按 **(算子, 类别)** 去重、首次 `_war` 打印 + 其后仅在 2 的幂（2/4/8…）提示（对数级日志）；埋点 5 类，含 `C2fOperator` 内部的 `if (!want_gpu)` 回退（DAG 层观察不到）与框架层 6 处；计数可被测试直接断言，见 [06\_operators.md](06_operators.md) 的「静默回退可见化」。
- **证据**：`test_gpu_c2f` **22/22 PASSED**（含 DX12/HLSL 夹具、0 跳过；新增 fan-out DAG 的 CPU vs RHI 门禁：`gpu_resident_backward_attempts("conv2d") == 64` **精确值** + loss 轨迹 `max_diff < 1e-4`（当时实测 `2.98e-08`；**P0 修复后于 2026-09-16 重测为 `1.49e-08`**））；GL benchmark A/B：**GPU 真实 dispatch `11190 → 20910`（+87%）**（「新路径确实被走到」用**计数**而非计时证明），同一测量 **CPU 30 轮 loss `22.8506 → 14.2169` 与改动前逐位相同**（CPU 路径零回归）。**端到端性能本轮不下结论**（计时受本机并发负载污染，待空闲机复测）。
- **口径修订**：此前「训练 CPU/DX12 loss 均 22.8506→14.2169（两端 4 位小数完全相同）」曾被当作 GPU 链路正确的依据——**两端完全相同恰是 GPU 未有效参与的旁证**，不得再作此用；改用「GPU 利用率 / dispatch 计数上升 + 端到端优于 CPU + loss 稳定下降」口径。
- **缺陷台账（详见 `CONTEXT.md`「已知问题」）**：① ✅ **已修（P0，2026-09-16，commit `3d451ede`）** —— `Optimizer::add_parameters` 此前每次都 `params_.clear()/state_.clear()`，而 `DAGTrainer` 在算子上循环调用 ⇒ **只有拓扑序末位算子的参数被更新**（训练本身是坏的；「loss 对拍」也观测不到上游参数梯度错误）。现为**累加注册**语义（`optimizer.cpp:24-32`）⇒ 全部算子的参数均参与更新，loss 对拍重新具备观测上游反向累加的能力（`test_optimizer` 用例 + `test_dag_trainer` 无参末端图用例守住契约）；⚠️ 该修复会**整体移动训练数值基线**（`max_grad_norm` / `weight_decay` 的作用域也从「仅末位算子」变为「全部参数」），文档数值刷新留待单独一次「基线刷新」提交（✅ 该次刷新已随 1.14.26 / 1.14.27 落地）。② ✅ **已修（1.14.27**，实现 `382782b9` + 修复轮 `fb58228f`/`71ad9837`**）** —— **Concat 全 GPU 输入时前向静默错值**（旧 `concat_shader.h:74`/`:156`，实测 `max_diff=105`）：两处根因（写侧按「每输入一段连续 `gid`」枚举 ⇒ 等价 `[i][p][c_i][s]`，而 CPU 参考是 `[p][c][s]`，故 `prefix > 1` 时后段从未写入；读侧 `row * prefix + col` —— ⚠️ 旧记的「应为 `row * suffix + col`」**仅 `prefix == 1` 时成立**）⇒ 按 CPU 语义重写 GLSL/HLSL 两份 kernel（`src = (p*ds_i + (c-cum_i))*suffix + s`）。修复轮追加：宿主 `dim_sizes` 不自洽收敛到**单一 CPU 回退出口**（旧 `all_gpu = false; break;` 是门禁后的死赋值 ⇒ 缺 shape/host 的输入被**静默丢弃**）、push constant `[2]` 由死槽位 `prefix` 改放 `total_dim`、GL/HLSL 变体拆名（`set_shader` 缓存键只有 `name`）。**验收**：`test_gpu_concat_layout` **14/14**（含 3 输入全 GPU = 生产同形 + DX12/HLSL 真跑）、`test_gpu_c2f` 22/22、两 benchmark 各 2/2、`test_gpu_training_e2e` 1/1、`test_dag_trainer` 6/6；**基线移动**：GL `13.8194 → 14.7069`、DX12 `15.1286 → 15.2509`（CPU `14.4215` 不变 —— GL 改前的「更低」是静默错值下的假象，非更优）。

### 测试覆盖

| 测试 | 用例数 | 验证内容 |
|------|--------|---------|
| `test_gpu_batch_recording` | 7 | GL batch 录制各种场景 |
| `test_gpu_backward_routing` | 6+ | 所有算子 backward GPU 路径 |
| `test_gpu_training_e2e` | 1 | 端到端训练 loss 收敛 |
| `test_gpu_batch_norm_inference` | 3 | BN 推理态 GPU vs CPU |
| `test_gpu_pooling_general` | 16 | 通用池化多尺寸 |
| `test_gpu_pooling_backward` | 12 | 池化 backward 梯度 |
| `test_gpu_conv2d_gemm` | 6 | GEMM 正确性 |
| `test_gpu_conv2d_benchmark` | 9 | GEMM 性能基准 |
| `test_gpu_cpu_benchmark_dx12` | 2 | CPU vs DX12 训练+推理基准（DX12 批处理悬垂缓冲回归） |
| `test_gpu_c2f` | 22 | C2f GPU 前向/反向（GL+DX12） + `_channel_slice`/`_elementwise_add` 内部原语 + 单一权威语义 + fan-out DAG 运行时计数门 + 回退可见化台账 |

## GEMM 运行时路由与内存对齐

### 路由架构

所有 SIMD 实现（SSE/AVX2/AVX-512）**始终编译**，不使用 `#ifdef` 条件编译。`CPUDispatch::init()` 在网络初始化时通过 `runtime::device::CpuProbe` 检测 CPU 指令集并缓存最佳路径：

```
AVX-512 (64B对齐, 8×16微核) → AVX2+FMA (32B对齐, 4×8微核) → SSE (16B对齐, 2×4微核) → NAIVE (标量)
```

每次 `gemm()` 调用直接读取缓存的路由结果，无分支预测开销。

### 动态对齐分配器

`aligned_allocator.h` 提供运行时动态对齐的 `std::vector` 替代品：

```cpp
// CPUDispatch::init() 根据 CPU 能力设置对齐值
if (has_avx512_) set_current_alignment(64);   // AVX-512: 64字节
else if (has_avx2_) set_current_alignment(32); // AVX2: 32字节
else set_current_alignment(16);                 // SSE: 16字节

// Tensor 内部使用 aligned_vector<float>
core::aligned_vector<float> data_;  // 每次 allocate 查询 current_alignment()
```

GEMM 微核的 `_mm*_load_ps` 对齐 fast path 命中率从 0% 提升到 100%，AVX-512 性能提升约 13%。

## 训练数据流与可插拔架构

### 总体训练流程图

DAG 训练器是配置驱动的端到端流水线：**配置 → 注册表选择实现 → DAG 构建 → 数据流转 → 前向/损失/反向/优化 → val/test 评估 → 结果**。其中算子、损失、目标分配器、优化器、数据集均为可插拔组件，由配置文本决定具体实现，训练器本身不特化任何具体类型。

```mermaid
flowchart TB
    subgraph C["① 配置驱动（JSON 文本）"]
        NC["NetworkConfig<br/>operators / connections / loss / assigner / nms"]
        TC["TrainConfig<br/>epochs / batch_size / lr / optimizer /<br/>val_interval / test_on_finish / ..."]
        DC["DatasetConfig<br/>type / path / ..."]
    end

    subgraph B["② build() 构建阶段"]
        R["runtime::TypeRegistry 注册表（可插拔）<br/>OperatorRegistry / LossRegistry / AssignerRegistry<br/>OptimizerRegistry / DatasetRegistry"]
        D["DAGBuilder::build()<br/>拓扑排序 + 算子实例化 + 调度器"]
        L["loss_fn_ = LossRegistry::create(loss.type)"]
        DS["dataset = DatasetRegistry::create(ds.type)<br/>num_classes 'auto' 从数据集推断"]
    end

    subgraph T["③ run() 训练循环（每 epoch × 每 batch）"]
        DL["DataLoader::load_batches<br/>batch + shuffle"]
        F["forward_once<br/>整批 [B,C,H,W] DAG 一次前向"]
        LC["loss_fn_->compute<br/>yolov8: 整批前向 + 逐样本损失切片<br/>通用: 逐样本前向"]
        BW["backward_once<br/>逆拓扑反向（手动梯度累加）"]
        O["Optimizer.step / zero_grad"]
        LR["LRScheduler.step（warmup + 退火）"]
    end

    subgraph V["④ val/test 评估（no_grad 纯推理）"]
        VI["indices_by_split('val'/'test')<br/>基类统一划分接口，空则回退 train"]
        E["evaluate_loss<br/>逐样本前向 + loss 累加平均<br/>不 backward、不更新参数"]
    end

    subgraph R2["⑤ 输出"]
        Res["TrainResult<br/>losses / val_losses / val_epochs / test_loss"]
    end

    NC --> R
    DC --> R
    TC --> R
    R --> D
    R --> L
    R --> DS
    D --> F
    L --> LC
    L --> E
    DS --> DL
    DS --> VI
    DL --> F
    F --> LC --> BW --> O
    TC --> LR
    TC --> O
    TC --> V
    VI --> E
    F --> E
    O --> Res
    E --> Res
    LR --> O
```

### 数据流转说明

1. **数据加载**：`DetectDataset`/`NdjsonDataset` 继承 `Dataset` 基类，提供统一的 `size()/get()/indices_by_split()` 接口。训练时 `DataLoader` 按 `batch_size` + shuffle 切分批次；`indices_by_split` 负责取 train/val/test 划分索引（val 数量为 0 时由加载器内部回退到 train）。
2. **前向**：`forward_once` 按 DAG 拓扑序执行一次前向，yolov8 路径把 batch 内样本堆叠为 `[B,C,H,W]` 整批一次前向（标准 BN 语义）。
3. **损失**：`loss_fn_->compute` 由 `LossRegistry` 按 `loss.type` 可插拔选择（Mse / CrossEntropy / Ciou+Dfl / Yolov8 联合），yolov8 逐样本切片计算并累加 epoch loss。
4. **反向与更新**：`backward_once` 逆拓扑手动累加梯度 → `Optimizer.step`（可插拔 sgd/adam/adamw）→ `zero_grad`；学习率由 `LRScheduler` 按配置调度。
5. **val/test 评估**：按 `val_interval`/`test_on_finish` 触发，走基类 `indices_by_split` 取划分索引，`evaluate_loss` 在 `no_grad`（`inference_mode_`）下逐样本前向 + loss 平均，分别写入 `val_losses`/`test_loss`，全程不特化数据集类型。

### 可插拔组件（配置驱动选择）

| 可插拔组件 | 注册表                 | 配置字段               | 作用                                                |
| ----- | ------------------- | ------------------ | ------------------------------------------------- |
| 算子    | `OperatorRegistry`  | `operators[].type` | DAG 节点实例化（conv2d/bn/relu/c2f/sppf/detect\_head 等） |
| 损失    | `LossRegistry`      | `loss.type`        | 训练/val/test 的损失计算与评估                              |
| 目标分配器 | `AssignerRegistry`  | `assigner`         | GT→预测框 正负样本分配（task\_aligned 等）                    |
| 优化器   | `OptimizerRegistry` | `optimizer`        | 参数更新（sgd/adam/adamw）                              |
| 数据集   | `DatasetRegistry`   | `dataset.type`     | 数据加载与划分（ndjson/coco 等，均落到 `Dataset` 基类）           |

> 新增数据集只需继承 `Dataset` 基类并实现 `indices_by_split`，即可零改动接入 DAGTrainer 的 val/test 评估。

## 快速开始

### 0. 使用 ModelManager 管理模型

```cpp
#include "AI/neural_network/models/model_manager.h"

// 创建模型管理器（默认路径：程序所在目录/res/models/）
AI::neural_network::ModelManager mgr;

// 保存 ONNX 模型
std::vector<uint8_t> model_data = /* 模型数据 */;
mgr.save_onnx("my_model", model_data.data(), model_data.size());

// 加载 ONNX 模型
auto loaded = mgr.load_onnx("my_model");

// 保存 JSON + 伴生 .bin 模型
nlohmann::json metadata = {{"name", "my_model"}, {"version", "1.0"}};
std::vector<float> weights = /* 权重数据 */;
parser::json::ModelJsonParser::save(
    mgr.get_model_path("my_model", "json"),
    metadata,
    weights.data(),
    weights.size() * sizeof(float)
);

// 列出所有模型
auto models = mgr.list_models();
for (const auto& m : models) {
    std::cout << m.name << " (" << m.format << ")" << std::endl;
}

// 获取验证图片目录
auto val_dir = mgr.get_validation_dir("my_model", 1);
// -> 程序所在目录/res/models/my_model/validation/epoch_1
```

### 1. 从 JSON 配置构建网络

```cpp
#include "AI/neural_network/builder/network_builder.h"

std::string json = R"({
    "name": "my_network",
    "version": "1.0",
    "operators": [
        {
            "type": "conv2d",
            "name": "conv1",
            "params": {
                "in_channels": 3,
                "out_channels": 64,
                "kernel_size": 3
            }
        },
        {
            "type": "relu",
            "name": "relu1"
        }
    ],
    "connections": [
        {"from": "input", "to": "conv1"},
        {"from": "conv1", "to": "relu1"},
        {"from": "relu1", "to": "output"}
    ]
})";

auto result = AI::neural_network::builder::NetworkBuilder::from_json(json);
if (result.ok()) {
    auto& network = result.value();
    // 使用网络...
}
```

### 2. 使用 DAGTrainer 训练检测模型

```cpp
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/config/yolov8_presets.h"

using namespace AI::neural_network;

// 1. 加载预设配置（num_classes 设为 "auto" 自动推断）
//    YOLOV8N_JSON=官方参数版（~2.5M）；窄通道快速版用 YOLOV8_SMALL_JSON（~0.2M）
auto* json = yolov8::presets::YOLOV8N_JSON;

// 2. 解析为 NetworkConfig
auto cfg_result = builder::ConfigParser::parse(json);
if (!cfg_result.ok()) return;
auto& net_cfg = cfg_result.value();

// 3. 准备数据集（num_classes 从 annotations 推断）
auto ds = data::DetectDataset::create(ndjson_path, 640, 32, true);
if (!ds.ok()) return;

// 4. 构建 DAG（传入 dataset 自动解析 auto num_classes）
training::DAGTrainer trainer;
auto build_result = trainer.build(net_cfg, &ds.value());
if (!build_result.ok()) return;

// 5. 配置训练参数
training::TrainConfig train_cfg;
train_cfg.epochs = 100;
train_cfg.batch_size = 16;
train_cfg.optimizer = "sgd";
train_cfg.learning_rate = 0.01f;
train_cfg.visualize = true;        // 启用训练可视化（cv::imshow「训练样本」窗口，原图+GT 框）
train_cfg.visualize_every = 1;     // 可视化开关：1=每个传入网络的 batch 都可视化，0=关闭
train_cfg.val_interval = 5;        // 每 5 epoch 做一次 val 纯推理评估（val_loss）
train_cfg.val_samples = 4;         // val 抽样数（0=全部 val）
train_cfg.test_on_finish = true;   // 训练结束后做 test 纯推理评估（test_loss）
train_cfg.test_samples = 0;        // test 抽样数（0=全部 test）

// 6. 执行训练循环
auto result = trainer.run(ds.value(), train_cfg).value();
// result.val_losses / result.val_epochs：每个验证间隔的 val_loss 与对应 epoch（1-based）
// result.test_loss：训练结束后的 test 集平均损失（未评估为 0）
```

### 3. 注册自定义算子

```cpp
#include "AI/neural_network/registry/operator_registry.h"

class MyCustomOperator : public AI::neural_network::OperatorBase {
    // 实现接口...
};

// 注册时显式声明布局（推荐）
AI::neural_network::registry::OperatorRegistry::register_operator(
    "my_custom_op",
    []() { return std::make_unique<MyCustomOperator>(); },
    AI::neural_network::LayoutKind::image  // 或 sequence
);

// 内置算子已通过 ensure_built_in_registered() 统一注册，
// 无需手动调用；仅自定义算子需要手动注册。
```

### 4. 使用 YOLOv8 预设配置

```cpp
#include "AI/neural_network/config/yolov8_presets.h"

// 直接使用预设 JSON 构建网络（官方参数版，~2.5M）
const char* json = AI::neural_network::yolov8::presets::YOLOV8N_JSON;
auto result = AI::neural_network::builder::NetworkBuilder::from_json(json);

// 窄通道快速版（~0.2M，原窄通道内容原样保留）
const char* json2 = AI::neural_network::yolov8::presets::YOLOV8_SMALL_JSON;

// 两份预设共享 version/loss/connections 尾宏（MYLIB_YOLOV8_SHARED_TAIL 编译期拼接），
// 仅 operators 段（通道/c2f n/detect in_channels）不同；类型均为 constexpr char[]，
// 可直接传 ConfigParser::parse_json
```

## 文档列表

| 文档                                                                 | 说明                                                                                                                        |
| ------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------- |
| [01\_architecture.md](01_architecture.md)                          | 架构设计与核心概念                                                                                                                 |
| [02\_core\_interfaces.md](02_core_interfaces.md)                   | 核心接口详解                                                                                                                    |
| [03\_registry\_system.md](03_registry_system.md)                   | 注册表系统                                                                                                                     |
| [04\_config\_parser.md](04_config_parser.md)                       | 配置解析器                                                                                                                     |
| [05\_network\_builder.md](05_network_builder.md)                   | 网络构建器                                                                                                                     |
| [06\_operators.md](06_operators.md)                                | 内置算子                                                                                                                      |
| [07\_versioning.md](07_versioning.md)                              | 版本管理                                                                                                                      |
| [08\_runtime.md](08_runtime.md)                                    | 运行时调度                                                                                                                     |
| [09\_migration\_guide.md](09_migration_guide.md)                   | 从 ai\_network 迁移指南                                                                                                        |
| [10\_training\_inference.md](10_training_inference.md)             | 训练与推理框架（Optimizer/Trainer/DAGTrainer/DataLoader/InferenceEngine/CheckpointIO/Assigner/Yolov8Loss 与有状态化改造）                 |
| [11\_yolov8\_4d\_config\_driven.md](11_yolov8_4d_config_driven.md) | YOLOv8 训练路径统一 4D + 配置驱动化实施方案（Phase0-4 已全部落地：基类多输入契约 / 布局配置化 / DetectHead 反向重写 / 损失数学移植+TAA接入 / 整批 \[B,C,H,W] 批化+标准 BN 语义） |

## 依赖关系

- `runtime` 模块：提供 `TypeRegistry`、`result<T>` 等基础能力
- `nlohmann/json`：JSON 解析（通过 vcpkg）
- `thread` 模块：线程池支持

## 编译配置

在 CMakeLists.txt 中添加：

```cmake
# 神经网络模块
add_subdirectory(src/AI/neural_network)

# 测试（可选）
if(BUILD_TESTS)
    add_subdirectory(tests/ai/neural_network)
endif()
```

## 测试

```bash
# 构建所有测试
cmake --build build --config Release --target test_gemm           # GEMM SIMD 正确性 + 路由 + 性能
cmake --build build --config Release --target test_operators       # 算子前向/反向
cmake --build build --config Release --target test_config_parser   # 配置解析 + 验证
cmake --build build --config Release --target test_network_builder # 网络构建器
cmake --build build --config Release --target test_network_integration
cmake --build build --config Release --target test_dag_trainer     # DAG 训练器
cmake --build build --config Release --target test_yolov8_e2e      # YOLOv8 端到端
cmake --build build --config Release --target test_detect_head     # 检测头
cmake --build build --config Release --target test_assigner        # 目标分配器
cmake --build build --config Release --target test_yolov8_loss     # YOLOv8 损失
cmake --build build --config Release --target test_cqglw_taa_targeted  # CQGLW_TAA 针对性（49 例，2026-10-05）
cmake --build build --config Release --target test_yolov8_loss_targeted # Yolov8Loss 针对性（37 例，梯度对拍/指纹/batch>1 专项）
cmake --build build --config Release --target test_yolov8_ciou_probe   # CIoU 分项对拍 + clamped 金标 + 退出 AV 取证 VEH（7 例）
cmake --build build --config Release --target test_yolov8_real_train  # 真实训练
cmake --build build --config Release --target test_yolov8_batch_train  # 整批 [B,C,H,W] 训练（Phase4）
cmake --build build --config Release --target test_conv_bn_silu_fusion  # 融合算子（推理对拍/训练一致/DAG 自动折叠）
cmake --build build --config Release --target test_model_manager   # 模型管理器（17项）
cmake --build build --config Release --target test_model_manager_integration  # 模型管理器集成测试（15项）
```


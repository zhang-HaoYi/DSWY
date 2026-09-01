# My_lib 项目上下文

C++ 工具库，含 AI 网络、RHI 渲染、Audio 音频、CV 视觉、兼容层、UI 六大模块。

## 当前状态

| 维度 | 状态 |
|------|------|
| 最新版本 | 1.14.25 (2026-08-29) |
| 活跃开发 | **YOLOv8 融合算子路由修复 + CPU 推理性能实测（2026-09-01，bf6459c）**：`DAGBuildResult` 新增 `connections`（融合后生效连接），`dag_trainer` 保存 `dag_state_->connections = dag->connections`、`inference_engine` 的 `execute_dag_forward_` 由原始 `config.connections` 改用 `dag->connections`——修复融合算子上线后"前向路由缺失 'silu_1'/'bn_1'"、真实训练无法执行的问题。性能实测（Release/真实单图/CPU，仅作参考）：`test_yolov8_real_train` 30 轮 loss 24.36→8.68（final 8.681449，总 27924ms 含每 5 轮 val）CPU 训练基线不漂移；`test_gpu_cpu_benchmark` 训练 30 轮 16072ms（~536ms/轮）、CPU 融合推理平均 258ms/轮；融合相对非融合推理净收益 <100ms/轮，加速主要体现在 CPU 推理（训练态走子链，推理态才融合）。此前为 **YOLOv8 融合算子 ConvBnSiLU + DAG 自动推导（2026-09-01，CPU 首轮）**：新增融合算子 `ConvBnSiLUOperator`（继承 `CompositeOperator`，`type()=="conv_bn_silu"`）——推理态把 `conv→bn→silu` 折叠为单 pass 融合 forward（BN 折叠进卷积权重/偏置并内联乘法，一次遍历输出已过 SiLU），训练态走子链、反向委托子链；`dag_builder` 新增 `fuse_conv_bn_silu` 自动推导 pass，`build()` 入口把 `conv2d→batch_norm→silu` 叶子链自动折叠为单一融合节点；`batch_norm_operator.h` 新增 `eps()/momentum()` getter；`inference_engine::set_training` 改为遍历全部算子（线性链+`dag_state_`）级联态（含融合算子与子 bn）；`builtin_registry` 注册 `"conv_bn_silu"`；test_conv_bn_silu_fusion 3 用例全 PASS（推理对拍/训练一致/DAG 自动折叠）。此前为 **neural_network 端到端 GPU 路径正确性修复（2026-09-01 代码审查后）**：审查发现"全量 forward/backward + 端到端接入已实施"表述虚高——真实端到端 GPU 路径存在系统缺陷，已修复：①批内读回陈旧（`compute_context::download_from_gpu` 下载前批内 `flush_batch_if_active`）；②Conv2d 反向 shader 缺 batch/漏解 IC 维度（`grad_input`/`grad_weights` 批量分解 + host 传 B）；③BN 反向用 running 而非 batch 统计且 spatial 错（前向持久化 batch mean/var、spatial=H·W）；④BN 推理态伪 GPU 输出→回退 CPU；⑤`share_buffer` 丢 shape 致 GPU→GPU 链形状错→复制 shape；⑥路由 `get_as_cpu` 反解 shape 越界/GPU 终端丢输出→按 GPU shape（退化一维）。验证：编译全过，`test_dag_trainer` 5/5，5 个 GPU 对拍 14/14 PASSED（无崩溃、CPU 回退正确）。真实 GPU batch>1/backward 数值对拍仍受沙箱限制待非沙箱复测。此前为 **neural_network GPU 算子全量 forward + 端到端训练接入（2026-09-01）**：首批 5 算子（激活/池化/Dense/BN/Conv2d）GPU 核全部落地（GLSL 430，uniform `push_constant_1_N` + `int` 类型），14 项 GPU 对拍全通过（max_diff < 5e-7）；`DAGTrainer`/`InferenceEngine` 端到端 GPU 前向接入（device=RHI 逐层 `forward_device`，失败回退 CPU）；CPU 回归 PASSED。待续：backward GPU 接入、命令批录优化、GpuTensor 形状信息（BN B>1）、test_inference 既有缺陷排查。此前为 **DAG 训练器 val/test 纯推理评估去特化（2026-08-31）**：`Dataset` 基类新增虚方法 `indices_by_split(split)`（默认返回空，无划分概念的数据集安全跳过；`DetectDataset` 现有实现补 `override`）；`DAGTrainer` 新增私有 `forward_impl_`（no_grad 按 DAG 拓扑纯推理前向）与 `evaluate_loss`（no_grad 遍历索引逐样本前向 + `loss_fn_->compute` 累加平均，**不 backward、不更新参数**）；`run()` 的 val 段与 test 段由 `dynamic_cast<DetectDataset>` 改为走基类统一接口 `dataset.indices_by_split("val"/"test")`（空则回退 `"train"`）取索引并记录 val_loss/test_loss；可视化 `run_inference_vis_` 保留在 DetectDataset 分支（绑死 image 数据集）；`TrainResult` 新增 `val_losses`（每 val 间隔）/`val_epochs`（对应 epoch）/`test_loss`（训练结束）；验证：`mylib_AI` 编译通过、`test_dag_trainer` 5/5、`test_yolov8_real_train` 输出 `[val] Epoch 5/10 val_loss` 与 `[test] final test_loss` 且训练收敛（loss 24.56→19.00）。**此前为** **YOLOv8 训练整批 [B,C,H,W] 前向（Phase4）**：`DAGTrainer::run` 重构训练循环，新增复用 lambda `forward_once`（按拓扑一次前向，输入可 [1,C,H,W] 或整批 [B,C,H,W]）、`backward_once`（按逆拓扑一次反向）、`stack_batch_inputs`（批内样本堆叠 [B,C,H,W]）；损失 `type=="yolov8"` 走**检测整批路径**（整批一次前向——Backbone 卷积/BN/C2f/SPPF/DetectHead 支持 [B,C,H,W]，BN 采用 batch 内跨样本统计=标准训练语义 → 输出 [B*total_per_sample] → 逐样本按边界切片 compute/gradient 保持 TAA 逐图分配语义 → 整批梯度一次 backward_once，梯度切片 NaN/inf 置 0；删除原逐样本 unsqueeze([1,C,H,W])+反复前向/反向），其余损失保持逐样本前向+反向（等价重构）；新增 `test_yolov8_batch_train`（YOLOV8n+合成双样本 64×64，batch_size=2，单 epoch，断言 run ok、loss 有限非 NaN）通过（`mylib_AI` 编译通过；nb=2 avg_loss=50.997，box=0.886/dfl=11.09 正样本触发）；**语义口径**：整批 BN 为标准语义，与 batch=1×N **严格不等价**（Phase4 目标特性，非回归，原 batch 等价说明按此更新）。**此前为** **YOLOv8 训练路径接入 TaskAlignedAssigner（Phase3 部分3）**：忠实 Task-Aligned 分配器（`assigner.h` 接口改 vector 输入、`task_aligned_assigner.{h,cpp}`，`align=sigmoid(score)^α×IoU^β`，α=0.5/β=6.0/topk=13 官方默认，center-in-GT 过滤 + soft 标签按该 GT 最大对齐度归一化）；Yolov8Loss 新增 `assigner_` 成员、`setup()` 经 `assigner_type/topk/alpha/beta/eps` 配置驱动创建，`compute_loss_impl(_with_grad)` 统一像素坐标（由最粗尺度推导 S 替代硬编码 640、stride=S/H、GT 归一化缩放像素与 anchor 同系）、用 soft 标签做 cls、正样本触发 CIoU/DFL，修复 with_grad 分支 `block_order` 忽略 `reg_first` 的 bug，新增无正样本贪心 IoU 兜底；DAGTrainer::run 下发 `cfg.assigner/assigner_params`；test_assigner 9/9、test_yolov8_loss 11/14（4 失败为基线既有遗留）。**此前为** **parser 模块新增通用 YAML 解析分支（parser::yaml）**：自研通用 YAML 解析器（`include/parser/yaml/` + `src/parser/yaml_parser.cpp`，并入 `mylib_parser`，零第三方依赖）：`yaml_value`（std::variant，`null/boolean/number/string/sequence/mapping`，映射保序容器保留源键顺序）+ `yaml_parser`（`parse`/`parse_file` 返回 `parser_result<yaml_value>`，失败带行号不抛异常）；支持标量自动类型识别、映射/序列、缩进嵌套块、内联 `[...]`/`{...}`、注释/空行/文档标记跳过、引号与行内注释剥离；CMake SOURCES/HEADERS 登记，test_yaml_parser 18/18 通过（Debug/MSVC）。此前为**标准 ONNX 通用解析落地（parser/onnx + AI 模块后端全线接入，1.14.23）**：parser 模块新增自研标准 ONNX protobuf 解析/序列化（`include/parser/onnx/` + `src/parser/onnx_parser.cpp`/`onnx_writer.cpp`，并入 `mylib_parser`，零第三方依赖，完整解析 Model/Graph/Node/Tensor/Attribute/ValueInfo/Type/Shape，支持 raw/packed 数据与 metadata_props，测试 3/3）；model_io 的 `export_onnx` 升级为真实标准 ONNX、新增 `load_onnx` 通用加载、`convert()` 补齐 ONNX 源分支（json/bin↔onnx 对称互转）；YOLOv8 ONNX 改标准格式（实现移至 `src/ai_network/Compatible/yolov8/yolov8_onnx_io.cpp`，config 存 metadata_props、权重存 initializer，自包含重建）；推理统一加载新增 `onnx_adapter`（注册 model_registry，yuniform 识别标准 ONNX，yolov8 委托、其它架构指引走 model_io），`yolo_adapter::can_load` 改标准 ONNX 识别；`mylib_ai_network` 增加 mylib_parser 依赖与 /bigobj；test_onnx/test_model_save(4)/test_inference_framework(6)/test_ai_network/ai_cli+tools 全部通过 ；**mylib runtime 新增 device / registry 两个子模块（runtime v1.1.0）**：device（设备能力检测，编译目标 mylib_runtime_device）：CPU 指令集特性检测（x86 CPUID 含 SSE~AVX2~AVX-512 并校验 OS XCR0；ARM 编译宏 + Linux /proc/cpuinfo 运行时特征；物理核心数尽力而为）、GPU 可插拔探测（GpuProbe/GpuProbeService，默认无后端不探测、跨平台不依赖 RHI）、PerformanceMonitor 性能监视（std::chrono 全平台）、`query_device()`/`cached_device()` 统一入口；registry（通用注册表，编译目标 mylib_runtime_registry，header-only + 占位 TU）：RegistryValue（std::variant 多态值）+ KeyValueRegistry（线程安全 set_*/get/has_key/remove/clear/size/keys/dump + 全局 registry(pattern)/thread_registry()）、TypeRegistry（register_creator/create/unregister/has/names/clear/size + register_type<T>/create_typed<T> 模板 + 全局 type_registry_index()）；CMake 集成：src/runtime/CMakeLists.txt add_subdirectory(device/registry)、InstallRules 导出 mylib_runtime_device/mylib_runtime_registry；测试 test_device 6/6、test_registry 12/12 通过（Release/MSVC） |
| 搁置示例 | `my-cloud`（功能未完善，待底层稳定后恢复） |
| 新模块 | **neural_network 模块（模块化神经网络架构）**：在 `ai/neural_network/` 下创建新模块，替代原有的 `ai_network` 模块，提供模块化、可插拔的神经网络架构。核心组件：① 核心接口（OperatorBase/LossBase/Network）；② 注册表系统（基于 runtime::TypeRegistry）；③ 基础算子（Conv2d/Dense/Activation）；④ 配置解析器（JSON 配置驱动）；⑤ 网络构建器（NetworkBuilder）；⑥ 版本管理（VersionRouter）；⑦ 运行时调度（RuntimeScheduler + DAG 执行）；⑧ **GEMM优化**（AVX-512/AVX2/SSE/NAIVE自动路由）；⑨ **CPU能力检测**（集成 runtime::device::CpuProbe，网络初始化时完成定性）。开发手册已创建：`docs/开发手册/ai/neural_network/`（11 个文档，含 10_training_inference）。当前状态：核心接口、注册表、配置解析、网络构建、版本管理、运行时调度、GEMM优化、CPU能力检测已完成；**运行时 DAG 并发调度已落地（build_dag/forward/backward，2026-08-29）**：`RuntimeScheduler::build_dag` 真正编译依赖图（从 DAGNode 依赖构建 prereq/dependents，校验依赖索引与自依赖）、`forward`/`backward` 触发一次 DAG 执行并 `wait` 完成、`CPU_DAG`/`AUTO` 为异步入线程池的非阻塞 Continuation（inter-op 执行 prepare_fn 后分发 intra-op 子任务，末个子任务触发 on_node_complete 按权重优先派生就绪下游）、`GPU_SERIAL` 为拓扑序串行、新增 `last_error()` 返回最近首个错误、异常在节点回调内捕获不崩溃（参考旧 dag_scheduler 独立实现，不依赖 bitmap_manager）；`test_runtime_scheduler` 新增 6 个 DAG 执行用例共 23 项全绿；**训练/推理框架已完成（1.14.26）**：Tensor 增强（grad/reshape/逐元素与归约）、算子有状态化（forward(input)/backward(grad_output)、parameters()、init_params）、Parameter、Optimizer(SGD/Adam/AdamW)+LRScheduler、Trainer、DataLoader+NDJSON 数据集、InferenceEngine、CheckpointIO(JSON/YAML/ONNX 三格式)；**待办**（GPU）：首轮激活/Pooling 前向核已落地；续：Conv2d/Dense/BN GPU 核、端到端 GPU 训练接入+命令批录、GPU 运行时对拍（需非沙箱环境，`test_gpu_activation` 就绪） |
| 已知问题 | **GPU 完整 YOLOv8 DAG 路径崩溃（2026-09-01 新发现）**：单算子 GPU 核（conv/bn/act/dense/pool）在 OpenGL 对拍全通过，但整条 DAG（GPU 核 + CPU 复合算子的混合链路）走 GPU 时 OpenGL 报 `GL_INVALID_OPERATION(0x1282)` 并崩溃。基准 `test_gpu_cpu_benchmark` 当前 GPU 端置跳过，仅 CPU 基线（训练 30 轮 16072ms/loss 24.36→8.68 与 real_train 一致、CPU 融合推理 30 轮平均 258ms/轮）。GPU→CPU 复合算子跨 buffer 混合链路的 GL 状态/缓冲复用问题需独立排查。其余为既有问题：`conv2d_forward_dx.h:124/238` 与 `gl.h:248` 遗留 3 处 "ReLU6" 过时注释（代码已是普通 ReLU）；`test_theme_animation` 窗口动画 crash（未改动）；DX12 GLSL→HLSL 翻译器不完善（X3000，DX12 一律直接写 HLSL）；batch=8/16 显存容量超 8GB；缓冲池存储替换残留 ~40MB/轮；test_gpu_data_flow/test_yolov8 退出期 teardown 栈溢出为既有问题。DFL 已回退像素单位，`test_yolov8_real_train` 回归恢复收敛（30 轮 loss 22.85→8.68，尚未彻底到 5，疑受像素 DFL 15px 半宽上限与大目标 CIoU 受限影响）；较改动前每轮 +0.1s 的性能回退根因待查 |

## 架构决策记录

- [2026-09-01] **neural_network DAG 运行时路由改用融合后连接（bf6459c）**：`DAGBuildResult` 新增成员 `connections`（保存融合后的生效连接），`dag_trainer.cpp` 保存 `dag_state_->connections = dag->connections`，`inference_engine.cpp` 的 `execute_dag_forward_` 由原始 `config.connections` 改用 `dag->connections`；→ 原因：`build()` 的 `fuse_conv_bn_silu` pass 会改写连接（conv2d→bn→silu 折叠），训练/推理仍按未融合的原始连接路由导致"前向路由缺 'silu_1'/'bn_1'"、真实训练无法执行；→ 影响：路由与融合结果一致，融合算子上线后真实训练复现 CPU 基线（30 轮 loss 24.36→8.68，不漂移）。**性能实测**（Release/真实单图/CPU，仅作参考）：`test_yolov8_real_train` 30 轮总 27924ms（含每 5 轮 val）；`test_gpu_cpu_benchmark` 训练 30 轮 16072ms（~536ms/轮）、CPU 融合推理平均 258ms/轮，融合相对非融合净收益 <100ms/轮，加速主要在 CPU 推理（训练态走子链，推理态才融合）。
- [2026-09-01] **neural_network 引入 YOLOv8 融合算子 ConvBnSiLU（推理态单 pass 融合）**：新增 `ConvBnSiLUOperator`（继承 `CompositeOperator`）：推理态把 conv2d→bn→silu 折叠为单 pass 融合 forward（把 BN 的 `(x-μ)/√(σ²+ε)·γ+β` 折叠进卷积权重/偏置形成 `w'/b'`，一次卷积遍历直接输出 `SiLU(w'·x+b')`），训练态走子链逐算子、反向委托子链，数值与原子链一致；`batch_norm_operator.h` 暴露 `eps()/momentum()` getter 供折叠；`dag_builder` 新增 `fuse_conv_bn_silu` 自动推导 pass，`build()` 把单入单出叶子链 `conv2d→batch_norm→silu` 自动折叠为融合节点（不改变用户配置、自动生效）；`inference_engine::set_training` 改为遍历全部算子（线性链 + dag_state_）级联态使推理真正走 running 统计并触发融合分支；添加 `"conv_bn_silu"` 到 builtin 注册（layout image）；→ 原因：推理期消除冗余 kernel launch 与中间张量、降低内存带宽占用；→ 影响：CPU 首轮落地（测试 3/3 PASS），后续 GPU shader 融合、预合成权重折叠、单独卷积（不 fusion）不折叠策略待办。
- [2026-09-01] **neural_network 引入 GPU 算子（RHI 路径，算子内嵌分发层）**：新增 `compute/`（`compute_device` + `compute_context` 单例：后端自动最优 Win 优先 DX12→GL、上传/读回、显存预算大图保护）+ `gpu/`（`gpu_tensor` 含 `LayoutKind` 布局标记 / `ComputeIO` / `GpuOperator`）；算子抽象仅留默认回退钩子 `supports_gpu()`/`forward_device()`，GPU 核经独立 `GpuOperator` 基类承载（不污染 OperatorBase）；布局约束决定 GPU buffer/shader 排布；计算设备只入训练/推理结构体不入 NetworkConfig；`dag_trainer`/`inference_engine` 下发设备到算子；→ 原因：复用成熟 RHI 计算着色器能力（命令批录/描述符缓存/UAV barrier）+ 设备一致性最少传输；→ 影响：激活/Pooling 已 GPU 化（编译通过、CPU 零回归），剩余算子 GPU 核 + DAG 端到端 GPU 接入（命令批录）待续，GPU 运行时对拍需非沙箱环境。
- [2026-08-29] **neural_network 算子改为有状态可训练模型**：废弃旧签名 `forward(input, config)`，改为 `forward(input)` / `backward(grad_output)`，权重内建于算子（Parameter）并经 `parameters()` 暴露，供优化器与检查点统一访问；→ 原因：配置驱动权重导致自动微分/优化器无法持有梯度与状态；→ 影响：优化器状态（Adam m/v/t、SGD 动量）由 Optimizer 在外部 map 维护，不写入算子；Tensor 增加 grad_ 字段与 reshape/逐元素/归约运算。
- [2026-08-29] **RuntimeScheduler 采用非阻塞 Continuation DAG 并发模型**：`build_dag` 从各 DAGNode 依赖编译 prereq/dependents 依赖图并校验依赖索引/自依赖；`CPU_DAG`/`AUTO` 异步入线程池（inter-op 执行 prepare_fn 后分发 intra-op 子任务，末个子任务触发 on_node_complete 按权重优先派生就绪下游），`GPU_SERIAL` 拓扑序串行；`forward`/`backward` 触发一次执行并 `wait` 完成，新增 `last_error()` 返回最近首个错误；→ 原因：最大化节点间并行、避免忙等轮询，异常隔离在节点回调内；→ 影响：CPU 路径非阻塞可背压、错误可查询且不崩溃；参考旧 `dag_scheduler` 非阻塞算法但独立实现，不依赖旧分支 `bitmap_manager`。
- [2026-08-30] **算子多输入契约化**：`OperatorBase` 新增非纯虚默认 `forward_multi(vector<Tensor>)` / `backward_multi(Tensor)`，concat/detect_head 显式 `override`；→ 原因：训练代码取消 `dynamic_cast` 类型特化、统一多态调用，新增/配置化算子零改训练循环，符合配置驱动；→ 影响：基类确立多输入协议，DAGBuilder/DAGTrainer 不再感知具体算子类型（Phase0）。
- [2026-08-30] **变点进配置**：检测头 `strides/block_order` 等布局变点收敛进配置，检测头与损失函数同读单一事实源；→ 原因：布局可配置、消除硬编码复制；→ 影响：DetectHead 与 Yolov8Loss 共享同一 `block_order`，Layout 由配置驱动（Phase1-2）。
- [2026-08-30] **损失数学移植旧分支**：CIoU 完整解析梯度与 DFL 真值损失梯度移植自生产验证的旧分支 `detect_head::ciou_loss`；→ 原因：复用已验证实现，避免重造验证成本；→ 影响：Yolov8Loss 真实 box/DFL 分支替代占位 `+=0.1`（Phase3 部分1-2）。
- [2026-08-30] **Task-Aligned 目标分配接入损失**：Yolov8Loss 经 `assigner_type/topk/alpha/beta/eps` 配置驱动创建 `TaskAlignedAssigner`（`align=score^α×IoU^β`，topk=13 官方默认），分配器输入统一像素坐标，配置下发走 `cfg.assigner/assigner_params`；→ 原因：原贪心 IoU 在 1 图 1 框场景常得 num_pos=0 使 CIoU/DFL 分支永不触发，TAA 选 topk 后真值梯度才在正样本上生效；→ 影响：正样本触发 box/DFL 训练，无正样本时新增贪心 IoU 兜底（Phase3 部分3）。
- [2026-08-30] **检测训练整批 [B,C,H,W] + 标准 BN 语义**：`DAGTrainer::run` 检测损失（yolov8）整批一次前向（BN 采用 batch 内跨样本统计）→ 逐样本按边界切片 compute/gradient（保持 TAA 逐图分配语义）→ 整批梯度一次 backward_once，梯度切片 NaN/inf 置 0；→ 原因：Backbone 卷积/BN/C2f/SPPF/DetectHead 均已支持 [B,C,H,W]，从逐样本 `unsqueeze([1,C,H,W])`+反复前向/反向收敛为整批执行，符合 4D 契约；→ 影响：整批 BN 为标准训练语义，与 batch=1×N **严格不等价**（Phase4 目标特性，非回归；原「batch 等价」口径按此修订），通用/回归路径保持逐样本前向+反向不变（Phase4）。
- [2026-08-30] **DAGTrainer::run 训练循环复用 lambda**：新增 `forward_once`/`backward_once`/`stack_batch_inputs` 三个复用 lambda，训练循环按损失类型分支（yolov8 整批路径 / 通用逐样本路径）；→ 原因：消除训练循环反复前向/反向与维度翻译的重复代码；→ 影响：检测整批路径与通用路径共享同一拓扑执行入口，行为对齐（Phase4）。
- [2026-08-31] **val/test loss 评估走 Dataset 基类统一划分接口（去特化）**：`Dataset` 基类新增虚方法 `indices_by_split(split)`（默认返回空，无划分概念数据集安全跳过），`DetectDataset` override；`DAGTrainer` 新增 no_grad 纯推理 `forward_impl_` 与 `evaluate_loss`（逐样本前向 + loss 累加平均，不 backward、不更新参数），`run()` 的 val/test 段由 `dynamic_cast<DetectDataset>` 改为经基类接口取索引（空回退 train）记录 val_loss/test_loss，可视化 `run_inference_vis_` 保留在 DetectDataset 分支；→ 原因：数据集类型配置驱动且基类不得特化，训练器不应感知具体数据集类型（与算子去 dynamic_cast 同构）；→ 影响：新数据集类型接入 val/test 评估零改动，loss 评估与可视化职责分离。
- [2026-08-31] **DFL 回归单位由格单位回退为像素**：`decode`、DFL 真值目标 `dfl_gt`、反传链 `d_dec` 去掉 `×stride`/`÷stride`，DFL 分布直接学「像素·锚点相对 ltrb」（保留画布系 ltrb 坐标与 `(grid+0.5)*stride` anchor）；→ 原因：格单位使 CIoU→DFL 反传 reg 梯度被放大 stride（8~32）倍、与 DFL 真值量级失衡，导致回归几乎不收敛（`test_yolov8_real_train` 30 轮 loss 从 22 仅降到 14.8）；→ 回退像素后 30 轮 22.85→8.68，回归学习效率恢复。
- [2026-08-31] **检测坐标统一为画布系 ltrb，测试全面对齐**：`target`/`Target`/`DetectDataset::Box`/`Detection`/NMS 等一律 `[class] + {l,t,r,b}`（画布系归一化 0~1），center-in-GT 由 `(l+r)/2,(t+b)/2` 得中心、IoU 直接对 l/t/r/b 计算、`pred_boxes` 为绝对像素 ltrb、DFL 解码输出为格单位锚点相对 ltrb（绝对=anchor±dec×stride）；→ 原因：检测样本原 `[xc,yc,w,h]` 与解码/分配层坐标系混乱，统一 ltrb 消除歧义；→ 影响：`tests/ai/neural_network/` 下相关测试的 `target`/`Target`/NMS 构造全部改 ltrb 并校准断言；`test_yolov8_loss`/`test_assigner`/`test_detect_head`/`test_yolov8_batch_train`/`test_overfit_single_image`/`test_yolov8_train` 全绿（其余见 CHANGELOG；`test_yolov8_e2e` 编译失败因引用已移除 `get_preset`、`test_yolov8_real_train` 因缓存数据集 `num_classes=0`，均既有）。
- [2026-04-06] **TensorResult 通用返回体设计（待落地）**：当前 DetectHead 返回1D flat tensor，DAGTrainer 手动切片，loss 手动解析，全是 YOLO 专属逻辑。设计方案：NetworkConfig 加 `outputs` 字段声明输出规格（name/layout/channels），TensorResult 结构化输出（data + output_names + shape metadata），各层按 config outputs 的 layout 字段（per_anchor/per_class/sequence）自动切片/路由，换模型只改 config 不改代码。→ 原因：框架日后不止跑 YOLO（可能 LLM），需通用返回体；→ 影响：DetectHead/DAGTrainer/Yolov8Loss 均需适配，较大架构改动。
- [2026-04-06] **num_classes auto 配置驱动**：配置 `"num_classes": "auto"` → DAGTrainer::build() 从 DetectDataset.num_classes() 推断实际类别数 → 注入 detect head + loss params（LossBase 新增虚 setup()）。→ 原因：换数据集不改配置；→ 影响：cls_loss 从55→0.69（正确 ln2），总 loss 与旧分支对齐。

## 当前里程碑

| 阶段 | 状态 | 要点 |
|------|------|------|
| **neural_network 模块化神经网络架构** | 🟡 | **新模块创建**：在 `ai/neural_network/` 下创建模块化神经网络架构，替代旧的 `ai_network` 模块。**已完成**：① 核心接口定义（OperatorBase/LossBase/Network/Config）；② 注册表系统（基于 runtime::TypeRegistry，OperatorRegistry/LossRegistry）；③ 基础算子（Conv2dOperator/DenseOperator/ActivationOperator）；④ 配置解析器（JSON 配置驱动）；⑤ 网络构建器（NetworkBuilder + BasicNetwork）；⑥ 版本管理（VersionRouter + V1Handler/V2Handler）；⑦ 运行时调度（RuntimeScheduler + DAGNode）。**测试**：128 个测试全部通过。**开发手册**：`docs/开发手册/ai/neural_network/`（10 个文档）。**待实现**：训练循环、前向/反向传播实际实现、优化器（SGD/Adam/AdamW）、数据加载、GPU 算子迁移、YAML 配置支持（parser::yaml 已就绪）。**设计文档**：`docs/compose/specs/2026-01-27-neural-network-modularization-design.md` + `docs/compose/plans/2026-01-27-neural-network-modularization-plan.md` |
| **mylib runtime 设备能力检测 + 通用注册表子模块（runtime v1.1.0）** | ✅ | 新增 `include/runtime/device/`（types/cpu_info/gpu_info/performance_monitor/device）+ `src/runtime/device/`（编译目标 `mylib_runtime_device`）：CPU 指令集跨平台检测（x86 CPUID 含 AVX-512并校验 XCR0、ARM 编译宏+Linux /proc/cpuinfo）、`CpuProbe::query()/supports()`；GPU 可插拔探测抽象 `GpuProbe`/`GpuProbeService`（默认无后端不探测、不依赖 RHI）；`PerformanceMonitor`（std::chrono 帧时间/均值最值/帧率 + `register_gpu_timer` 扩展点）；`query_device()`/`cached_device()` 统一入口。新增 `include/runtime/registry/`（registry/type_registry，header-only + `src/runtime/registry/registry.cpp` 占位 TU，编译目标 `mylib_runtime_registry`）：`RegistryValue`（std::variant 多态值）+ `KeyValueRegistry`（线程安全 set_int/set_double/set_string/set_bool/set_blob/get_value/get<T>/has_key/remove/clear/size/keys/dump + 全局 `registry(pattern)`/线程局部 `thread_registry()`）+ `TypeRegistry`（`register_type<T>`/`create_typed<T>` 模板 + 全局 `type_registry_index()`）。CMake：src/runtime 挂载 device/registry、InstallRules 导出两目标；tests 链接 debug_test；test_device 6/6、test_registry 12/12 通过（Release/MSVC） |
| **ai_cli vision 目标检测真实推理接入** | ✅ | 新增常驻工具 `examples/ai_cli/tools/vision.cpp`（`tools_vision` 目标，`OUTPUT_NAME=vision`，输出 `tools/`，post_build 复制 `tools/res`，链 ai_network/ai_network_gpu/message/parser/file + RHI + OpenCV）：`--model/--conf/--device`（cpu/rhi-gl/rhi-dx）；模型目录 `tools/res/models/<模型名>/`，工具用 `AI::inference::from` 逐个探测 `.pt/.json/.onnx`；stdin 每行=图像 base64（置信度由 `--conf` 固定），`exit/quit` 退出；stdout 协议行 `[result]<JSON>[result/]`（JSON 含 `time_ms`/`image` 标注图 base64/`detections[{bbox,class,confidence}]`），错误 `[error]<msg>[error/]`，日志走 stderr；推理复用 `AI::inference`，解码/画框用 OpenCV；服务端 `src/server/vision_ipc.h/cpp`（已入主 CMake SOURCES）：`get_exe_dir()/tools/vision(.exe)`、工作目录 `tools/`，`start_vision`（按模型切换重启）、`stop_vision`（stdin 写 exit）、`submit_vision_detect`（写屏并等待结果行回填，超时 60s）、`get_vision_task` 查询历史、`vision_tool_available`；`server_http`：`POST /api/vision/model`（加载/切换常驻模型，校验 `<ai_cli>/tools/res/models/<模型名>/` 存在，入参 model_path/device[cpu|rhi-gl|rhi-dx]/confidence）、`POST /api/vision/detect`（校验已加载否则 409、需 image base64、同步返回 detections/inference_time_ms/annotated_image）、`GET /api/vision/result|stdout/{task_id}`（404 TASK_NOT_FOUND）、保留旧 `POST /api/vision`（未加载且带 model_path 先加载，返回旧格式 detections+inference_time）；`/api/status` 的 `modules.vision.available` 改用 `vision_tool_available()`；`run_server` 关闭前 `stop_vision()`；前端 `run_vision_page`（`frontend.cpp`）：选模型(默认 yolov8)→POST /api/vision/model→循环输图片路径→读取→base64→POST /api/vision/detect→控制台打印 detections/耗时，`annotated_image` 非空时用 OpenCV imshow 显示（USE_OPENCV 守卫）；文档 API.md 版本 1.1.0→1.2.0 |
| **AI 黑盒推理框架（核心已实施）** | ✅ | 新增 `include/AI/inference/` + `src/ai_network/inference/`（并入 `mylib_ai_network`）：`model_adapter_base` + `model_registry`（文件→适配器黑盒路由，`REGISTER_MODEL_ADAPTER`）+ `device_selector`（auto/cpu/rhi-gl/rhi-dx，RHI 最优 + CPU 回退）+ `inference_builder`（`from()` 链式 API，延迟加载）+ `inference_result`（`tensor_data`/`detect_result`/`classify_result`，`as<T>()`/`output<T>()`）；`yolo_adapter` 复用 `yolov8_network::load/predict` + `parse_detections`，自实现 letterbox(640) 预处理 + 逆映射回原图，注册宏置于头文件末尾规避静态库注册对象丢失；CMake 源列表登记 5 个 .cpp；测试 `tests/ai/test_inference_framework.cpp` 6 项通过，已入 `test_ai` 聚合；设计文档 Draft → 核心已实施（S11 步骤 1-3）；MLP 适配器为后续（ai_cli HTTP 端点 / CLI 工具已随 vision 真实推理接入落地） |
| **ai_cli 实时日志自动滚动偏移修复（UI v3.11.1）** | ✅ | **根因**：`terminal_console_output::append()` 追加新行后直接调 `scroll_.scroll_to_bottom()`，但 `scroll_to_bottom` 用的是尚未刷新的旧 `content_height_`（该值仅在 render 循环处理 `update()` 阶段才由 `set_content_height(lines_.size())` 刷新），追加行越多滚动偏移越偏低，auto_scroll 停在历史/中间位置、最新行不在视口内——致 ai_cli 前端"实时日志"区滚动不正确（后台日志页因增量小、视口大不明显）；**修复**：在 `scroll_to_bottom()` 之前先 `scroll_.set_content_height(lines_.size())`，保证贴底基于最新行数；代码已编译通过 |
| **Terminal UI 渲染优化（v1.1.0）** | ✅ | **跨平台原子写入**：`console_writer` 封装 Win32 `WriteFile()` / POSIX `write()`，绕过 iostream 虚函数调度和缓冲层；**ANSI 状态缓存**：`ansi_optimizer` 跟踪终端状态，仅在状态变化时输出转义序列，减少解析开销 ~30-50%；**canvas 集成**：`render()` / `render_region()` 使用新引擎，API 不变；**性能**：80×24 终端 22.9ns、120×40 终端 32.2ns；**测试**：41 个测试通过 |
| **ai_cli 训练实时日志断裂修复（ProcessPipe EOF 误判 + stderr 回传）** | ✅ | **根因**：`ProcessPipe` Windows 读线程 `read_pipe_data` 把 `PeekNamedPipe` 的 `bytes_avail==0`（瞬时无数据）误判为 EOF，CloseHandle 丢弃 stdout 读句柄并将 `handles[0]` 替换为进程句柄，被拉起子进程（train_models）后续输出全部堆积管道 FIFO 无人读取；**表象**：前端实时日志空白、Epoch/batch/网络参数解析不出、后台日志页刷「[DBG] 管道断开/EOF」、服务端空等退出标识；**修复**：`bytes_avail==0` 保持句柄并返回 true 让 WFMO 等下批数据，真正的管道断开以 `PeekNamedPipe` 返回 FALSE 为准；**training_ipc**：train_models 子进程管道补 `set_error_callback(handle_train_output)`，stderr 输出（argparse 报错/库告警）归入统一解析入口，日志不再丢失。文档（communication README / ai_cli README / API.md / CHANGELOG）同步 |
| **ai_cli API 前缀统一 + 终端「后台日志」页** | ✅ | **训练接口迁移 `/tools/*` → `/api/*`**：`POST /tools/train_models`（提交）与 `GET /tools/train_models_log?since=N`（拉取日志）统一改同一路径 `POST/GET /api/train_models`（方法区分语义）；服务端路由（`src/server/server_http.cpp`）注册 `server.post/get("/api/train_models", ...)`，旧 `/tools/*` 返回 404；终端前端 `frontend_send_train`/`poll_train_once` 调用 URL 同步更新；相关注释（`server_http.h`/`training_parser.h`/`frontend.h`）清理；**新增终端「后台日志」界**：`run_frontend` 菜单第 7 项「后台日志」，`frontend_view_backend_logs()` 全屏终端日志面板轮询 `GET /api/logs` 实时渲染服务端日志环，级别（DEBUG/INFO/WARN/ERROR）映射终端着色、仅内容变化重绘避免闪烁；**web 界面 `res/main.html` 完全不动**；**关键修复**：① 修复 `src/message/print.cpp` 全局输出回调失效（`set_output_callback` 与 `get_output_callback` 各持不同局部 static，设置/读取非同一变量→回调从未触发，日志环只有手动 add 的 boot 一条；现统一文件级 static，`LOG_*` 经回调真正镜像进 `/api/logs`）；② 移除 `handle_logs` 每次轮询自加的 `[DEBUG][api:logs] GET /api/logs` 噪音（日志环满 1000 覆盖最旧）；③ 服务端启动 `MES::set_log_enable(true)` 放开 `_log`(DEBUG) 级别；④ `terminal_ui` v1.0.2：主题背景传播到画布工厂/菜单、`console_output` 滚动视口修复（`scroll_` bounds=0 致黑屏）+ 手动滚动条 + `scroll_up/down`；⑤ 后台日志端到端验证：`/api/train_models?since=0` 正确、旧路径 404、`/api/logs` 真实回传服务端多线程日志；文档（API.md/README/CHANGELOG/开发手册）同步 |
| **ai_cli train_models 训练入口统一与适配性修复** | ✅ | **训练入口统一**：`tools/train_models.cpp` 的 `run_training` 调用点由 `AI::network::api::full_trainer::run(config)` 改为纯转发封装 `AI::network::network::train_from_config(config)`（与 `tests/ai/test_yolov8.cpp` 对齐）；**download_images 强制开启**：`run_training` 内无条件置 `true`，规避 NDJSON 数据集加载时不下载图像导致训练无数据；**device 归一化**：新增 `if (config.device == "rhi-dx") config.device = "rhi-dx12"`，解决前端下拉提供的 `rhi-dx` 与训练器契约 `rhi-dx12` 不一致致训练失败（覆盖前端 / JSON / CLI 全部来源）；**model_format 补 onnx**：`load_config_from_file` 解析分支新增 `else if (fmt_str == "onnx") cfg.model_format = save_format::ONNX`，使 JSON 侧 json/binary/onnx/pytorch/all 与 CLI 分支完全对齐（此前缺 onnx 会静默落 AUTO） |
| **ai_cli 前后端职责划分与模块化拆分（1.14.20）** | ✅ | **main.cpp 瘦身**仅保留前后端区分（`main`/`run_server`/`run_frontend` 分派 + 信号 + init），其余职责拆分为模块归档至 `examples/ai_cli/src/`：`common/`（common 平台工具 + log_ring 线程安全日志环全局 g_log_ring）、`server/`（training_parser 表驱动解析 map「每个 tool 一张正文特征→事件令牌表」+ 残尾缓冲 + TrainingState 状态库、training_ipc 用 ProcessPipe 拉起 tools/train_models、sysinfo 性能采集 + 服务端定时缓存、server_http 路由/模拟 AI/run_server）、`frontend/`（前端只读 + 只发送）；**职责划分**：前端只上报与取回展示、客户端不再自执行系统命令、性能监控从前端进程迁移至服务端；**新增 GET /api/sysinfo**（返回服务端每约 1 秒定时缓存的 CPU/内存/GPU/显存，前端轮询取回）；**新增 docs/API.md**（各 API 职责/期望输入输出结构）；**修复训练监控页**误读本地空状态致网络名称/进度条恒空——改消费 `GET /tools/train_models_log` 响应的 `current{}` 与 `logs[]`；验证：Release 下 ai_cli.exe/train_models.exe 构建成功、/api/status 与 /api/sysinfo 返回正确 |
| **full_trainer 头/源分离 + 训练 val/test 分流（1.14.19）** | ✅ | `network.h` 中 full_trainer 全部方法实现迁移至新文件 `src/ai_network/api/full_trainer.cpp`（7 个方法去 inline，保留完整签名），network.h 原位置替换为迁移注释；`streaming_dataset.h` 头/源分离（header-only → 纯声明，实现迁至 `.cpp`）+ split 支持（`coco_image_entry::split`、`load_from_ndjson`/`load_coco` 新增 `split_filter` 空串=不过滤、新增 `count_splits`）；CMakeLists 追加 `api/streaming_dataset.cpp` 与 `api/full_trainer.cpp`；类型层：`full_train_result::test_loss`（-1=未执行）、`training_history::test_loss` + `to_csv` 增加 test_loss 列、`full_training_config::run_test`；**bug 修复**：add_epoch 级联（val_loss 误填 train_acc 参数位致 history.val_loss 永远为空 → 修正 train_acc=0.0f、val_l 正确传验证损失）、CSV 13 列 vs 10 列不匹配（补全 val_backend/val_saved_images/val_labels + 新增 test_loss 列）、train_loop 中 load_from_ndjson 把 max_samples 误传 split_filter（修正为 `("", max_samples)`）；**val 分流**：run_validation 优先从 `split=="val"` 抽样（count_splits + load_coco("val")，val_count 默认取 10% 上限 10），无 val 保留随机抽全量 fallback；**test 评估**：训练完成后 run_test=true 且存在 `split=="test"` 时流式加载 + 分批推理计算 test_loss 写入 result/history；**NDJSON 自动分流**：ndjson_converter 无 split 字段且样本数 ≥30 时固定 seed42 打乱按 7/1/2 划分写入 COCO `images[].split`（<30 不划分走 fallback；触发日志 `<AI_ndjson>未检测到分流标签，自动分流，{}张train，{}张val，{}张test。`）；**训练集仅用 train split**：train_loop 检测到 `"train"` 划分时仅加载 train 照片训练（val/test 隔离），无 split（小数据集）回退全量，`load_coco` 加载日志追加各 split 照片数（`COCO 加载完成: {} 张图像，{}张train，{}张val，{}张test`）；编译验证：mylib_ai_network.lib、test_ai_network.exe、ai_cli.exe、train_models.exe 全部通过 |
| **模型保存核心重构（1.14.18）** | ✅ | 移除自定义 YOLOV8PT 格式（魔数+JSON+raw float），新增 ONNX 导出（`export_onnx`/`load_onnx`，`.onnx` 扩展名）；AUTO 路由 YOLOv8 → `save_format::ONNX`；修复 `get_parameters()` 遗漏 DETECT 头 cv2/cv3 权重（此前仅含 CONV/C2F/SPPF）；`detect_head.h` 头/源分离（2670→669 行 .h + 2035 行 .cpp）；`model_io.h` 头/源分离（620→557 行 .h + 129 行 .cpp）；YAML 加载逻辑抽取至核心 `model_config_loader.h`（零调用方改动）；`model_exporter::export_onnx` 从占位实现升级为完整 ONNX 写入；test_model_save 4/4 通过 |
| **YOLOv8 pt 模型外部验证（1.14.17）** | ✅ | 在 `../../python/` 新增 Python 验证工具链：`dump_pt_meta.py`（解析 YOLOV8PT 魔数/元数据/参数量/大小）、`verify_yolov8_pt.py`（按 C++ 结构重建参数流逐层切分验证自洽 + 参数有效性统计 + 与 ultralytics 差异报告）、`infer_yolov8n.py`（官方 yolov8n 推理 4 图可视化）；新建虚拟环境 `../../python/.venv-12`（Python 3.12.7，torch 2.12.0+cu132 + ultralytics 8.4.127）。**结论**：① 结构：best/final 魔数 YOLOV8PT、元数据一致（nc=1、d=0.33、w=0.25、640×640、23 层）、参数量 1835264、大小 7343259B；② 参数流按 C++ 结构（scale_ch/scale_depth + head concat + C2f bottleneck 1x1+3x3）重建 = 1835264，逐层切分完整消费无越界残留；③ 无 NaN/Inf、非零率 99.98%、best≠final（训练产物）；④ 局限：pt 无 DETECT 头（cv2/cv3）与 BN 参数无法端到端推理，C++ Bottleneck 1x1+3x3 vs ultralytics 8.4.127 默认 3x3+3x3 参数量差 419840 无法直接逐层对齐/推理。官方 yolov8n（COCO 80 类）对 4 张测试图推理成功（检出 person），可视化输出至 `../../python/output/infer_yolov8n/run/` |
| **训练集 Batch 预览优化（1.14.16）** | ✅ | 新增 `core::image_save_router::draw_batch_preview()`：动态网格布局 `ceil(sqrt(N))×ceil(sqrt(N))`，将当前 batch 所有图片紧凑排列到 640×640 窗口；预览位置从训练前一次性执行转移至每个 batch 加载后刷新；旧 4 图横向拼接预览已移除 |
| **YOLOv8 GPU batch>1 训练诊断与修复（1.14.15）** | ✅ | **根因（双层）**：① Task 10 批量命令下 activation/bn 反向 shader 录制未同步执行→梯度断链；② DETECT head 前向输出"scale 外层"布局与 per_sample 连续均分"sample 外层"假设冲突→样本错位。**修复**：① ReLU 统一普通 ReLU；② 反向 dispatcher flush_batch_if_active()；③ conv2d backward batch>1 download+删/=batch；④ NaN 防御；⑤ 诊断插桩；⑥ lr 缩放改用户配置；⑦ DETECT 组装引入 per_sample_detect 按样本收集→sample 外层 gpu_output，跨样本块 MSE 对拍全部期望对齐。**验证**：batch=1 正常；batch=4 前后向等价；跨样本块对齐；固定 lr 4 图 30 轮 loss→19.6 收敛 |
| **DX12 计算 buffer 原生化 + 独立有界暂存池（1.14.11）** | ✅ | 新增 `staging_buffer_type::device`（计算 buffer 仅 DEFAULT-heap 一份）+ `dx12_transfer_staging_pool`（独立有界暂存池：UPLOAD/READBACK 单角色、常驻映射、512 对齐分桶复用、软上限 256MB 驱逐、互斥锁并发安全）；`dx12_device` 上传/读回改走暂存池（保持三队列两段式）。**修复生产反向路径 X3000**：batched 反向 3 处 conv2d_backward getter 漏传 `backend_type_` 补参。验证：编译通过、test_all_gpu --dx12 通过、test_yolov8（rhi-dx12）训练启动不再 E_OUTOFMEMORY 且反向正常，真机（RTX 5060）验证通过 |
| **RHI command_queue 抽象化 + DX12 三队列（RHI v1.4.0, L2-A）** | ✅ | `command_queue` 升级为抽象接口 + `submitter`（按 active backend 自动路由，纯 CPU 排队沉入 gl_submitter）；`command_queue_type{graphics,compute,copy}`（GL 三枚举值多对一软映射）；`dx12_context` 创建 DIRECT/COMPUTE/COPY 三硬件队列 + 独立 fence；`dx12_command_buffer/pool` 命令列表类型参数化；上传/读回走 COPY 队列（两段式：DIRECT 转状态 + COPY 仅 CopyBufferRegion）；`dx12_submitter::submit_transfer_compute_readback` fence 跨队列衔接；**修复 COPY 列表内 TRANSITION 屏障非法致 DEVICE_REMOVED**（test_copy_isolate 隔离实验铁证）。验证：test_command_queue_triple 3/3、test_all_gpu --dx12/--opengl 双臂 16/16 |
| **YOLOv8 GPU 路由完善（1.14.10, L2-B）** | ✅ | DETECT 头权重 GPU 常驻缓存（detect_gpu_weights_，backward 随步清理）+ DETECT 特征图惰性读回（全 GPU 链不重复下载 CPU 副本，backward 兜底重下）+ CONCAT CPU 回退去重下载（saved 有数据优先用）。验证：test_yolov8_variant 4/4、test_gpu_data_flow 5/5 |
| **终端 UI 主题 + 鼠标交互（1.14.9）** | ✅ | **主题向 OpenCode 官方靠拢**：`colors::opencode` 改为深黑背景 `#0a0a0a` + 暖橙主色 `#fab283` + 灰阶/边框/面板背景/次级蓝/紫，与 opencode TUI 视觉一致（color.h/theme.h）；**鼠标点击支持**（terminal_ui.h）：`terminal_mouse_event`/`input_event` 统一事件模型 + `poll_event_nowait()` 统一轮询（按键/鼠标）+ `read_mouse_nowait()`；`enable_raw_mode()` 启用 `ENABLE_MOUSE_INPUT` 并关闭 `QUICK_EDIT_MODE`（配合 `ENABLE_EXTENDED_FLAGS`），否则点击变文本选择工字形光标；修复 `read_key()` 句柄无效无限空转；**interactive_menu**（interactive_menu.h）：`handle_mouse()` 左键点击激活/右键取消/滚轮滚动/**悬停高亮**（MOUSE_MOVED→move 事件→`hover_select` 移动选中）；**text_input**（text_input.h）：左键点击定位光标；验证：test_terminal_ui 11/11 通过（新增鼠标事件/菜单鼠标/悬停/输入框鼠标用例）、ai_cli 编译链接通过 |
| **测试目录系统化重组 + 按模块构建配置** | ✅ | **按功能模块分目录**：117 个测试文件迁移至 `tests/ai`、`message`、`runtime`、`network`、`communication`、`parser`、`ui`、`rhi`、`cv`、`mycloud`、`core`、`misc`（仅变位置、命名不变）；**各模块独立 CMakeLists.txt**（顶层收敛共享函数 + `add_subdirectory` 挂载）；**`test_ai` 聚合目标**一键编译 AI 全部测试 + `--target <测试名>` 选择性编译；**输出统一至 `tests/release/<模块>/`**；相对 include 修正为 `../../include/`（11 文件）；补接线 test_dx12_buffer_pool/test_hlsl_compile/test_runtime_integration；验证：配置全通过、`test_ai` 26/40 编译成功（14 个失败为重组前已存在的过期测试——aligned_allocator API 漂移/`debug` 歧义/image_save_router.h 库头缺陷）、各模块代表目标构建成功、test_message 运行 PASS |
| **ai_cli 终端 UI 交互修复 + 训练参数持久化** | ✅ | **训练参数持久化**：配置保存至 `res/train_models.config`，启动时自动加载；**device 选择列表**：`cpu`/`rhi-gl`/`rhi-dx` 选项菜单替代手动输入；**长按崩溃修复**：移除 `ENABLE_VIRTUAL_TERMINAL_INPUT`（VT 序列与 `_getch()` 扫描码冲突）；**输入框不可见修复**：`text_input::run()` 改用非阻塞 `ReadConsoleInput`（`read_key_nowait()`），渲染循环持续刷新；**返回按钮**：训练参数配置菜单新增「← 返回主菜单」+ ESC 返回；禁用 `ENABLE_MOUSE_INPUT`/`ENABLE_WINDOW_INPUT` 防止非键盘事件干扰 |
| **DX12 缓冲池落地（RHI 铺路）** | ✅ | **`dx12_buffer_pool`**（dx12_staging_buffer.h）：精确尺寸分组（4 字节对齐）+ pending 延迟退役（提交序号门控，GPU 确认由调用方 dispatcher 联动保证）+ gpu_tensor 自定义删除器自动回池 + `stats_summary()`；**不照搬 GL 的分桶/LRU/溢出卸载/代次标记**（用户明确要求后端按自身语义实现统一接口）；gpu_backend directx12 分支创建池并 set_pool_linkage；test_dx12_buffer_pool 3/3 真实 GPU 通过；test_all_gpu --dx12 matmul/elementwise/conv2d 经池化路径 PASS；GL 侧零改动 |
| **UI 统一控件树 + 终端 HTML 解析** | ✅ | **`ui::widget` 控件文本模块**：后端无关控件树（widget_node/widget_tree）+ HTML parse/serialize + `ui_target` 目标路由（`<window>`→窗口、`<terminal>`→终端、target 属性/调用方覆盖）；**Window 接入**：`ui_html_loader/serializer` 重构经统一控件树工作，`ui_html_mapping` 新增 widget 提取重载；**终端丰富化**：theme（opencode/minimal/light/ocean/monokai）+ animation（easing+tween）+ `terminal_widget` 统一基类 + 控件集（label/button/checkbox/progress_bar/slider/dropdown/status_bar/text_input/list_view/tree_view/panel）+ 帧动画接入；**终端 HTML 解析**：`terminal_html.h` 将统一控件树翻译为终端控件树（渲染/焦点 Tab/按键/按名查找），支持 window 布局解析为终端；**可视化验证**：test_terminal_html_visual（文本快照断言）+ example_terminal_html_visual（真彩渲染+快照+主题）；测试 6+7+3+13 通过；示例 demo_terminal_html / visual_terminal_html |
| **ai-cli 模型训练落地** | ✅ | **开发重点**：暂时剥离网页HTML开发，专注核心功能完善与优化；**train_models 工具**：`examples/ai_cli/tools/train_models.cpp` + 独立 CMake（target 名 `tools_train_models`，`OUTPUT_NAME=train_models`），输出至主程序 `tools` 子目录；结构化训练日志 `[train][事件]{json}`；**服务端**：`file` 定位工具 + `ProcessPipe` IPC + 训练互斥（`TrainingState.running`）+ 日志解析（派生 `progress_percent`/`best_accuracy`）+ `POST /tools/train_models`、`GET /tools/train_models_log` 实时广播；**前端**：库内 Terminal UI 菜单重构，默认退出自动关后端 + `--persist` 常驻后端选项；GPU 符号经 `mylib_ai_network_gpu` + RHI opengl/dx12（WHOLE_ARCHIVE）解析 |
| **GL 加速链优化（11 任务计划）** | ✅ | **T13 真 GEMM**：im2col+tile shader（conv2d_gemm_tiled_gl.h）、小特征图/1x1 直卷特判、统一 16M 分块调度器（tiling_dispatcher.h，大图保护全覆盖）；**T14 Buffer 池**：buffer_pool.h + gl_buffer_pool.h（2 幂分桶 + 提交序号退役队列），gpu_tensor 分配走池；**T15 Descriptor 池**：GL 绑定状态镜像缓存 + descriptor_set 指纹复用 + DX12 视图脏检查；**T16 命令批处理**：compute 接入 command_queue，训练链 forward/backward/参数更新三分批、批尾统一同步；**P0 修复**（bb68a44）：批处理空批次 flush 丢 recorder 录制状态（SPPF 6 次 download 后 UPSAMPLE/CONCAT/head C2F dispatch 静默丢弃→head 全零→loss 恒定）+ descriptor_set 缓存随池退役失效；GL loss 22.30→7.30；新增 test_gl_command_batch 隔离测试 6/6 |
| **AI网络模块32字节内存对齐重构** | ✅ | **aligned_allocator**：32字节对齐分配器模板，MSVC/POSIX双平台，含rebind和类型别名；**全面aligned_vector替换**：conv2d/dense/batch_norm/optimizer/loss + YOLOv8兼容层（c2f/sppf/detect_head/concat/upsample/yolov8_network）所有计算向量改为aligned_vector；**GEMM/im2col对齐检测**：运行时检测数据对齐状态，对齐时用load_ps/store_ps，否则回退loadu_ps/storeu_ps；**GPU路径边界转换**：compatible_gpu_manager API保持std::vector，边界处临时复制 |
| **GL Forward GPU常驻路径** | 🟡 | **forward_gpu_sequential**：逐层串行，CONV走GPU GEMM+CPU BN/Activation（避免fused shader跳过bn->forward导致backward crash），非CONV层（C2F/SPPF/UPSAMPLE/CONCAT/DETECT）走GPU dispatch；**已修复6个crash根因**：off-by-one（resolve_from_index双重+1）、workspace未填充、output尺寸覆盖、C2F GPU常驻workspace状态丢失、BN backward normalized/std_dev为空、**batch>1时MaxPool/Concat/Upsample着色器缺少batch维度导致CV2输入大小不匹配**（着色器+Dispatcher添加batch参数，plane=b*IC+ic索引）；**C2F GPU常驻路径**：bottleneck_block和c2f_layer的forward_gpu_resident每个conv执行后保存full_input/full_output到成员变量；**性能问题**：CPU 20.7s vs GL 33.4s（C2F每个conv多一轮download+CPU BN+upload）；GL loss收敛差距<3%（22.5 vs 21.9） |
| **RHI-GL AI网络Backward GPU加速** | ✅ | **gpu_backward_dispatcher**：新建backward分块调度器，支持所有backward操作GPU加速；**TDR防护**：通用元素数阈值分块策略（16M元素/块）；**着色器文件夹重构**：`include/AI/network/gpu/shaders/`独立文件管理；**gpu_backend重命名**：`gpu_backend`→`gpu_device_manager`，保留deprecated别名；**RHI直连路径**：backward dispatcher直接使用RHI设备；**GL uniform命名约束修复**：所有着色器uniform改为`push_constant_1_N`格式（与DX12 push constants同类根因），shader_registry.h和06章文档记录约束 |
| **Runtime 模块：内存池 + 线程池统一架构** | ✅ | **三层内存分配器**：MemoryToken（预算控制）→ MemoryAllocator（全局池）→ BufferPool / Arena / TypedPool；**Runtime 统一入口**：协调线程池和内存池；**向后兼容**：thread::thread_pool 接口保持不变；20+ 测试用例；**MemoryToken 扩容+归还**：expand_budget() 级联扩容、子令牌析构强制释放+归还 budget_、live_allocs_ 跟踪、多级嵌套支持 |
| **YOLOv8 线程架构重构** | ✅ | **单调度器 + 算子内并行**：废除"一个样本一个线程"外层分发；新增 `forward_batch()` 单调度器入口；Batch 降维（N 个 [C,H,W] 拼接为 [N,C,H,W]）；Mini-batch SGD；算子内 fork-join 通道切片 GEMM；`predict_batch()` 一次处理整个 batch；接口签名完全不变；**backward_dag() 三阶段全 DAG 并行**（forward/backward/weight_update） |
| **Thread 线程池优化** | ✅ | **核心线程状态位图**（`core_thread_busy_` + `idle_core_count_`）；**智能临时线程调度**（仅核心线程满载时创建）；**内存安全修复**（析构顺序问题 + 线程退出同步）；AddressSanitizer验证通过 |
| **AI 模块关键Bug修复** | ✅ | **bias Broadcasting错误修复**（`matrix[i*ldc+j] += bias[i]`而非`bias[j]`）；col_buffer预分配防止GEMM访问错误；AddressSanitizer验证通过 |
| AI 模块 Im2Col + GEMM 优化 | ✅ | 核心组件gemm.h/im2col.h实现；conv_layer全连接层集成；1x1卷积特判优化；内存安全增强（5个致命坑排查）；防御性检查（边界断言、指针验证） |
| **Conv 通道级并行** | ✅ | **forward/backward GEMM 按输出通道切片并行**（线程池 `pool.submit()`）；**两级并行架构**（batch_size × conv_threads，自动适配硬件）；**并行权重更新**（23层并行）；**数据竞争修复**（Concat/Detect set_input_shapes + Detect forward_training 成员变量竞争）；**col_buffer 预分配复用**；全量 assert 防护 |
| **Backward-phase forward 通道级并行** | ✅ | **forward_features() 透传 conv_threads**：backward 阶段 forward 从全串行变为通道级并行；`forward_cpu` 通道级并行（im2col 串行预处理 + GEMM 按输出通道切片并行，`scheduler.submit_intra()`）；C2f/SPPF 子层全链路 num_threads 穿透；默认兼容旧调用 |
| **YOLOv8 Backward 数据流修复** | ✅ | **SPPF 3-pool 对齐**：forward_batch_slice 从2路pool改为3路pool与forward_cpu对齐；**C2F backward 数据流**：full_input/full_output 保存 + concat_out move 到 cv2_->full_input + 诊断打印；**conv backward**：改用 full_input 替代 input_ + max_bw_threads 限制 + lambda 捕获修复；**bottleneck 残差梯度丢失修复**（shortcut 在 cv1_->backward 前被清零覆盖）；**C2F merge 布局错误修复**（split_a/split_b 交错合并）；**route_gradient 梯度覆盖修复**（新增重载直接传 grad_input 路由，不写 grad_buffers_[li]）；**thread_pool submit_lightweight 并发竞争修复**（temp_workers_.push_back 在 mutex 保护下执行）；**C2F forward_batch_slice 冗余拷贝消除**（~1GB）；**SPPF/C2F backward printf→print** |
| **DAG workspace 重构 + backward 全链路修复** | ✅ | **prepare_fn 状态分离**：layer_workspace 结构，prepare_fn 只写 workspace + layer_outputs；**DETECT backward 修复**：调用 detect->backward() 计算 C2f 维度输入梯度 + 从 workspace 重建 feature maps；**workspace-aware backward**：conv/sppf 重载接受 forward_input/output；**workspace 生命周期**：saved_layer_outputs_ 保存 → backward_dag 重建 → 完成后清理；**MemoryToken 移动修复** + 编译错误修复 |
| NDJSON 训练集兼容 | ✅ | ndjson_converter 解析/转换/缓存；YOLO→COCO 坐标转换；dataset_paths 路径管理；图像下载 |
| Network SSL/TLS 支持 | ✅ | http_connection HTTPS 连接；ssl_context OpenSSL 集成；tcp_client DNS 解析；http_client download/upload/execute 全通道 SSL 感知；CMake 链接 OpenSSL |
| GPU 后端全量测试 | ✅ | test_all_gpu.cpp：16项测试全部通过（OpenGL+DX12双后端）；修复GLSL shader uniform命名/类型、OpenGL内存屏障、dispatch参数 |
| ai-cli 第 1 阶段 | ✅ | 单二进制前后端分离架构；状态监控/目标检测/LLM对话/语音合成/日志查询；零第三方依赖；Phase 1 模拟数据对齐真实 API 契约 |
| ai-cli Training API | ✅ | 训练 API 落地：`POST /tools/train_models`（互斥提交）+ `GET /tools/train_models_log`（实时广播）；结构化日志解析含字段依赖派生（progress_percent/best_accuracy）；配套 `tools/train_models` 命令行工具（MLP/XOR 合成数据训练） |
| YOLOv8 GPU 训练测试 | ✅ | test_yolov8.cpp 完成；50轮训练验证；CPU/OpenGL/DirectX12 三后端测试；损失曲线生成；标签检出显示 |
| YOLOv8 from 索引修复 | ✅ | forward_features DAG 数据流修复（off-by-one + 相对索引）；Concat 通道数传递；Detect 训练/推理模式分离；GPU 后端初始化链路修复 |
| Network 统一训练 API | ✅ | full_trainer 黑盒训练器；network::train_from_config()；full_training_config；自动验证/保存/可视化；test_yolov8 简化为三后端对比入口 |
| Docker IPC 子模块 | ✅ | 仿 aria2c 架构 Docker 进程间通信；Linux 完整实现、Windows 空桩；命令注入防护 + sudo 危险命令过滤；统一 `mylib::result<T, docker_error>` |
| JSON 本地化 + QuickJS-ng 引擎集成 | ✅ | parser::json 完整实现、QuickJS-ng[libc] 桥接、JS 动画桥接器、事件循环集成；71 项测试通过 |
| argparse 模块完整迁移 | ✅ | 完整命令行解析器；30 项测试通过；ai_cli 验证通过 |
| Window UI HTML 布局保存/加载器 | ✅ | HTML 文本化布局桥接层；panel/container 嵌套序列化；13/13 单元测试通过 |
| debug::test 单元测试框架 | ✅ | 自动注册、EXPECT_*/ASSERT_* 宏族、全局崩溃拦截；51 个测试程序迁移到 tests/ |
| DX12 Compute Shader 全零诊断 | ✅ | 07-13 定位到命令执行层；07-15 提交根因修复（readback buffer、push constants）；代码已修复，待 DX12 后端全量回归验证 |

## 历史里程碑

### 工程基础
- **GPU 后端 OpenGL 修复**：download_buffer_from_gpu 内存屏障、uav_barrier 实现、GLSL shader uniform 命名/类型修复
- **GPU 后端测试框架**：test_all_gpu.cpp 使用 debug::test 框架，支持 --opengl/--dx12 命令行选择
- **统一错误处理**：config / network/platform / ai_network / AI/client / communication 接入 `mylib::result<T, E>`，ADL 中文错误描述
- **头文件循环依赖清理**：AI/network、UI/Window control 双向循环解除；RHI shader_loader Pimpl 化
- **CMake 构建优化**：默认 MSVC /MP 多线程编译；`MYLIB_*` 变量统一；vcpkg 全局/清单模式自动回退
- **MSVC /W3 零警告**：全项目 Rebuild 无 warning C / error C
- **日志归档逻辑修复**：严格匹配归档文件名，排除 `log_manager.txt` 误归档
- **Windows 编译修复**：`socklen_t` typedef、MSVC 警告抑制；docker-helper Windows 构建零 error 零 warning

### UI 模块
- **Window UI 审查修复**：P0-P3 共 20+ 项（布局引擎、Sidebar、控件 API 重构、Mock 渲染器）
- **Window UI 动画引擎**：easing 函数、tween 补间、animation_manager，6 项引导式测试
- **Window UI 控制台输出**：console_output 控件、环形缓冲、ANSI 色、精确搜索高亮
- **Window UI Markdown 优化**：代码块渲染、块展开动画、标题装饰线/阴影/引用块
- **Window UI 控件动画增强**：button/checkbox/slider/progress_bar/popup/text_editor 动画
- **Window UI TreeView 控件**：多级节点、键盘导航、搜索过滤
- **Dock 停靠系统**：可拖拽停靠面板、dock_layout JSON 布局持久化；17/17 测试通过
- **终端 UI 重构 + 控件扩展**：代码量 -53%，Canvas 差异渲染；新增 Spinner/ListView/TreeView
- **主题动画恢复与兼容验证**：8/8 主题动画测试通过

### AI / RHI 模块
- **AI 客户端框架 v2**：5 后端统一 HTTPS、SSE 解析器、LRU 缓存、并发池、注册式工厂
- **RHI 抽象去后端词汇**：Step 9-10，GPU 后端隔离、字形图集、公有头 GL 泄漏修复
- **RHI 文本渲染增强**：text_metrics wrap_text/align_x、字体 fallback 链、SDF 圆角矩形 + 文本渲染
- **RHI 描述符集修复**：gpu_dispatch.h 补齐 `create_and_bind_descriptor_set`，GPU dispatch 不再回退 CPU
- **GPU 反向传播完整实现**：7 种 backward 着色器、dispatch 调用、CPU/GPU 基准测试
- **YOLOv8 功能完善**：真实数据集训练、推理接口、GPU 后端
- **CV_frame C++20 Concepts API**：ReadableImage/ContiguousImage concept、GpuImage 容器
- **CV 图像哈希子模块**：4 种哈希算法、二进制持久化、并行搜索

### 通信 / 工具模块
- **Message Node 第三方库剥离**：httplib 替换为自实现网络库、组播发现、跨进程通信；14 项测试通过
- **RHI WebUI 后端重写**：分层架构、网络模块集成、WebGL 2.0 命令翻译
- **parser 文本解析模块**：HTML 宽容解析/DOM 树/序列化、JS 桥接、通用文本流；31 项测试通过
- **my-cloud 私有云系统**：分离架构、自定义轻量级数据库、仿百度网盘 UI（**当前已搁置**）
- **AI CLI 终端 UI 模式**：交互式主菜单 + 参数表单（**已归档，待重新开题**）

## 进行中

- **neural_network 模块化神经网络架构**：核心接口与训练/推理框架已完成
  - 已完成：核心接口、注册表、算子（含有状态化改造）、配置解析、网络构建、版本管理、运行时调度、GEMM、训练/推理框架（Optimizer/Trainer/DataLoader/InferenceEngine/CheckpointIO）
  - 测试：核心/算子/优化器/调度/训练/推理/检查点等测试编译通过
  - 开发手册：`docs/开发手册/ai/neural_network/`（11 个文档 + 方案 11_yolov8_4d_config_driven.md）
  - **YOLOv8 训练路径 4D+配置驱动化（Phase0-4 已全部落地，2026-08-30）**：算子多输入契约（forward_multi/backward_multi，取消训练代码 dynamic_cast）、检测头 strides/block_order 配置化 + 整批 4D 前向 + backward_multi 重写、backbone（C2f/SPPF）4D 化——YOLOv8 端到端训练跑通（`test_yolov8_real_train` 收敛）；Yolov8Loss 接入 CIoU 完整解析梯度与 DFL 真值损失梯度，并接入 **TaskAlignedAssigner（Phase3 部分3，`align=score^α×IoU^β`，topk=13）** 令 CIoU/DFL 真值梯度在正样本上真正生效、统一损失像素坐标；**Phase4 整批 [B,C,H,W] 训练**：`DAGTrainer::run` 检测损失走整批一次前向（标准 BN 语义）+ 逐样本损失/梯度切片（保持 TAA 逐图分配）+ 整批一次反向，新增 `test_yolov8_batch_train` 验证 B>1 整批路径可用、损失有限非 NaN。**val/test 纯推理评估（2026-08-31）**：`Dataset` 基类新增统一划分接口 `indices_by_split`（默认空，DetectDataset override），`DAGTrainer` val/test 段走基类接口取索引（空回退 train）、`forward_impl_` + `evaluate_loss` no_grad 纯推理取 val_loss/test_loss（不 backward、不更新参数），可视化保留在 image 数据集；`TrainResult` 新增 `val_losses`/`val_epochs`/`test_loss`；验证 `test_dag_trainer` 5/5、`test_yolov8_real_train` 收敛（loss 24.56→19.00）。**待实现**：GPU 算子迁移、YAML 配置支持

- **bitmap_manager 负载感知全线接入**：已完成，dag_scheduler 集成 bitmap、decide_subtask_count 全线启用（forward/backward/权重更新）
  - 解决了 dag_scheduler 跳过 ai_scheduler 导致 bitmap 无感知的问题
  - 从"死代码"变为核心切片决策函数，根据 pending_intra 堆积自动削减切片数
  - **滑动窗口平滑**（v1.17.0）：`pending_intra_avg()` 5次采样均值平滑削减决策，恢复仍用瞬时值；dag_scheduler 同步改用窗口均值
  - 所有 7 项测试通过，test_yolov8 编译零错误

- **DAG workspace 重构 + backward 全链路修复**：已完成
  - prepare_fn 状态从层对象分离到 workspace，避免 DAG 并发践踏
  - DETECT backward 调用 detect->backward() 计算 C2f 维度输入梯度
  - feature maps 从 workspace 重建（DAG forward 不调用 save_feature_maps）
  - workspace 生命周期：saved_layer_outputs_ → backward_dag 重建 → 完成后清理
  - MemoryToken 移动语义修复 + 编译错误修复

## 待完成

### 高优先
- **neural_network 模块训练/推理功能**：✅ 已完成（1.14.26，Optimizer/Trainer/DataLoader/InferenceEngine/CheckpointIO）；含 YOLOv8 检测损失（ciou/dfl，配置驱动）与 LRScheduler 线性 warmup；NDJSON 转换/缓存/下载逻辑已复制搬迁并共享旧分支缓存（`data/ndjson_converter.{h,cpp}` + `DetectDataset` 懒加载，单图过拟合测试通过）
- **new_test_yolov8 既有 3 个失败用例**：✅ 已修复（2026-08-29）——算子/损失实现并入 AI 库、ConfigParser 补解析 training 字段、测试内强制触发静态注册；6 用例全过
- **YOLOv8 接入 TaskAlignedAssigner（Phase3 部分3）**：✅ 已完成（2026-08-30）——忠实 TAA（`align=score^α×IoU^β`，topk=13）接入 Yolov8Loss，CIoU/DFL 分支在正样本上真正触发；test_assigner 9/9、test_yolov8_loss 11/14（4 失败为基线既有遗留）。下一步最高优先级：**YOLOv8 Phase4 数据流批化**（数据流统一 [B,C,H,W] 批化，训练循环删逐样本 `si` 与维度翻译）
- **YOLOv8 Phase4 数据流整批 [B,C,H,W] 批化**：✅ 已完成（2026-08-30）——`DAGTrainer::run` 检测损失走整批一次前向（标准 BN 语义）+ 逐样本损失/梯度切片（保持 TAA 逐图分配）+ 整批一次反向；验证 `test_yolov8_batch_train` 通过（`mylib_AI` 编译通过；nb=2 单 epoch avg_loss=50.997 有限非 NaN，box=0.886/dfl=11.09 正样本触发）。语义：整批 BN 为标准语义，与 batch=1×N 严格不等价（Phase4 目标特性，非回归）。下一步：GPU 算子迁移 / YAML 配置支持

### 中优先
- **TensorResult 通用返回体落地**：NetworkConfig 加 outputs 字段（name/layout/channels），TensorResult 结构化输出，DAGTrainer 按 layout 自动切片，loss 按 config 解析，消灭 YOLO 专属 1D flat 逻辑
- **num_classes auto 功能**：✅ 已完成——配置 "auto" → 从 DetectDataset（unique class_id count）推断 → 注入 detect head + loss
- **训练批可视化辅助函数（batch_visualizer）**：✅ 已完成——`data::draw_batch_preview` 对齐旧分支接口（CHW float + flat GT，全量绘制所有框，动态网格）；`to_batch_inputs/to_batch_targets` Tensor 转换；`Dataset::supports_visualization()` 虚方法（DetectDataset override）；`TrainConfig.visualize` 配置驱动；DAGTrainer epoch 结束条件调用，不含绘制逻辑
- **BN eval 模式 + 检测接口改造 + DAGTrainer 推理可视化**：✅ 已完成（2026-08-31）——① OperatorBase 加 `set_training` 虚函数 + CompositeOperator 级联 + SPPF `add_sub_operator` bug 修复；② `InferenceResult.detections` 改为 `vector<vector<Detection>>` per-sample 分组 + DetectDflNmsDecoder 逐样本 NMS（修正全局 NMS 语义 bug）；③ DAGTrainer `inference_mode_` 开关复用 forward_once + val/test 推理可视化（val_interval/test_on_finish + draw_inference_preview）；④ `fill_detect_config` 独立函数 + `yolov8_decode` 别名；⑤ DetectDataset 新增 `count_splits/load_coco/split_counts` 对齐旧分支；⑥ ndjson 工厂 `images_dir` 为空时自动从 COCO 路径推导。验证：test_inference 17/17, test_dataset 17/17, test_dag_trainer 5/5, test_yolov8_real_train 4/4（loss 24.56→19.00 收敛，warmup+cosine 调度正常）
- **neural_network 模块 GPU 算子迁移**：从 ai_network_gpu 迁移 GPU 加速算子（Conv2d/Dense/Activation）
- **融合算子下探（2026-09-01 后置，CPU 首轮已落地）**：推理态 `conv→bn→silu` 折叠已在 CPU 层实现（ConvBnSiLUOperator + DAG 自动推导）。待办：① GPU shader 融合核（把 SiLU/已折叠 BN 写进 conv shader）；② 预合成权重折叠（把 BN 参数预合成进 conv 权重避免每次前向重折叠）；③ **单独卷积不融合**：保留"孤立 conv"不折叠策略（仅 conv→bn→silu 三连才 fusion，distinct conv 维持原子 forward）
- **推理态融合净收益优化（2026-09-01 实测）**：CPU 融合推理平均 258ms/轮，相对非融合净收益 <100ms/轮，加速尚有限。待办：① 分析融合收益瓶颈（预合成权重折叠、减少中间张量分配）；② 补推理态融合 vs 非融合**专项基准**（当前数据混在 `test_gpu_cpu_benchmark`，可单独用例量化净收益）
- **neural_network 模块 YAML 配置支持**：集成 parser::yaml 解析器，支持 YAML 格式配置文件
- 剩余 GLSL 着色器 uniform 命名迁移（concat/dfl_decode/sort/batchnorm/layernorm forward shaders）

### 已知问题
- **test_dag_trainer 的 `multi_epoch_loss_recorded` 基线既有崩溃（0xC0000005）**：经 stash 对照基线确认与 YOLOv8 4D 化改动无关，待独立修复。
- **quickjs-ng 静态库链接**：vcpkg 安装的 quickjs-ng 包名是 `qjs`（非 `quickjs-ng`），Debug 库路径为 `debug/lib/qjs.lib`。CMake 需显式 `target_link_libraries` + `target_link_directories`，且必须用 PUBLIC 链接以传递给所有 parser 消费者。`JS_NewClassID` 参数顺序为 `(JSRuntime*, JSClassID*)`。`JS_NewCFunction` 回调中 `this_val` 是全局对象，需用 `JSClassDef.call` handler 实现回调绑定。
- **JS 动画桥接待完善**：on_click 绑定未生效（bridge 能通过 find_control 找到子控件，但点击回调未触发）；QuickJS-ng 无内置 setTimeout/setInterval；container 坐标转换导致子控件 hit_test 偏移（偏下一个控件高度）；set_style 动画效果未完全验证。
- **docker-helper 侧边栏导航无响应**：`docker-web.html` 重构后，`querySelectorAll('.nav-item')` 能选中 8 个导航项，事件监听器正常注册，但点击后页面切换失效。改用 `style.display` 直接操作仍无效。待排查方向：CSS 层叠上下文 / flex 布局对 `display` 切换的干扰，或 HTML 某处未闭合标签导致 DOM 树异常。不影响后端 API 功能（14 个 API 端点均通过测试）。
- **DX12 全量回归验证待完成**：DX12 compute shader 全零问题代码已修复（07-15），但 `test_rhi_dx12` / `test_gpu_backward` DX12 后端全量回归尚未执行。

### 长期
- popup 多实例支持 / split_panel 完善

## AI 模块算力优化路线图

| 阶段 | 目标 | 关键技术 | 依赖 | 状态 |
|------|------|----------|------|------|
| 1. Im2Col + GEMM | 实现并验证标准卷积计算流程 | im2col 矩阵展开 + 通用矩阵乘法 | 无 | ✅ |
| 2. Data Packing + 线程池 | 矩阵分块布局 + 多核并行调度 | packing 缓存友好布局 + 工作窃取线程池 | 阶段 1 | 待启动 |
| 3. AVX2 微内核 | x86 SIMD 加速 GEMM 核心 | AV2 向量指令 + 寄存器分块 | 阶段 2 | 待启动 |
| 4. 算子融合 + 内存池 | 减少 kernel launch 和内存分配开销 | Conv+BN+ReLU 螃合 + arena allocator | 阶段 3 | 待启动 |
| 5. GPU Shader 优化 | DX12/OpenGL 计算着色器加速 | Tile-Based 卷积 / Winograd 变换 / Texture 采样 | 阶段 4 | 待启动 |

## 技术架构

```
音频: audio_manager → audio_factory → audio_backend_registry → audio_system
GPU:  compatible_gpu_manager → gpu_dispatch_helper → compute_shader_dispatcher → GPU后端
RHI WebUI: webui_context → webui_device → command_bridge → network::tcp_server
Window UI: 窗口适配器 → 核心抽象 → 控件体系 → 主题系统 → 动画引擎
终端 UI: terminal_ui_manager → canvas → primitives → control
Parser: text_stream → html_parser → dom_node → serializer
Parser JS: js_bridge → quickjs_ng_context → js_animation_bridge → animation_manager
ai-cli Training: HTTP请求 → training_task_manager → unified_trainer → AI::network::trainer → 模型训练
```

## 关键文件

| 模块 | 文件 |
|------|------|
| AI 客户端 | `include/AI/client/client.h`, `include/AI/client/llm_http_client.h` |
| AI 黑盒推理 | `include/AI/inference/inference.h`, `inference_builder.h`, `model_registry.h`, `device_selector.h`, `src/ai_network/inference/*.cpp` |
| ai-cli vision | `examples/ai_cli/tools/vision.cpp`, `examples/ai_cli/src/server/vision_ipc.h/cpp`, `examples/ai_cli/src/server/server_http.cpp`（/api/vision/*）, `examples/ai_cli/src/frontend/frontend.cpp`（`run_vision_page`）, `tools/res/models/<模型名>/` |
| **neural_network 模块** | `include/AI/neural_network/core/operator.h`, `loss.h`, `network.h`, `config.h`, `tensor.h` |
| neural_network 注册表 | `include/AI/neural_network/registry/operator_registry.h`, `loss_registry.h`, `src/AI/neural_network/registry/*.cpp` |
| neural_network 算子 | `include/AI/neural_network/operators/conv2d_operator.h`, `dense_operator.h`, `activation_operator.h`, `src/AI/neural_network/operators/*.cpp` |
| neural_network 构建器 | `include/AI/neural_network/builder/network_builder.h`, `src/AI/neural_network/builder/network_builder.cpp` |
| neural_network 版本管理 | `include/AI/neural_network/versioning/version_router.h`, `model_handler.h`, `v1_handler.h`, `v2_handler.h`, `src/AI/neural_network/versioning/*.cpp` |
| neural_network 运行时 | `include/AI/neural_network/runtime/runtime_scheduler.h`, `dag_node.h`, `src/AI/neural_network/runtime/*.cpp` |
| AI 调度器 | `include/AI/network/core/scheduler.h`, `include/AI/network/core/bitmap_manager.h`, `include/AI/network/core/dag_scheduler.h` |
| GPU 兼容层 | `include/AI/network/Compatible/gpu_dispatch.h`, `compatible_gpu_backend.h` |
| GPU backward | `include/AI/network/gpu/compute_shaders.h` |
| RHI | `include/rhi/compute_shader.h`, `include/UI/Window/backend/glyph_atlas.h`, `include/UI/Window/core/text_metrics.h` |
| RHI 缓冲池 | `include/rhi/buffer_pool.h`（接口）、`include/rhi/opengl/gl_buffer_pool.h`（GL）、`include/rhi/directx12/dx12_staging_buffer.h`（DX12 `dx12_buffer_pool`） |
| RHI WebUI | `include/rhi/webui/core/webui_context.h`, `webui_device.h`, `bridge/command_bridge.h`, `protocol/http_server.h` |
| 音频 | `include/audio/audio_factory.h`, `include/audio/sdl2/sdl2_audio.h` |
| Window UI | `include/UI/Window/core/animation.h`, `control/base.h`, `control/mixin/*.h`, `scene.h`, `control/model/console_output.h`, `control/model/tree_view.h` |
| 终端 UI | `include/UI/Terminal/terminal_ui.h`, `canvas.h`, `control/text_input.h` |
| CV 哈希 | `include/CV_frame/image_hash/image_hash.h`, `hash_database.h` |
| CV Concepts | `include/CV_frame/concepts/image_concepts.h`, `cv_mat_adapter.h`, `gpu_image.h` |
| Message Node | `include/message/node/http_transport.h`, `src/message/node/http_transport.cpp`, `include/network/core/multicast_discovery.hpp` |
| Parser | `include/parser/parser_error.hpp`, `include/parser/core/text_stream.h`, `include/parser/html/dom_node.h`, `html_parser.h`, `js_bridge.h`, `serializer.h` |
| Parser YAML | `include/parser/yaml/yaml_parser.h`, `yaml_value.h`, `src/parser/yaml_parser.cpp` |
| Parser JS | `include/parser/html/js_bridge.h`, `include/parser/html/quickjs_ng_context.h`, `include/UI/Window/html/js_animation_bridge.h` |
| Runtime 设备能力 | `include/runtime/device/types.hpp`, `cpu_info.hpp`, `gpu_info.hpp`, `performance_monitor.hpp`, `device.hpp`, `src/runtime/device/*.cpp` |
| Runtime 通用注册表 | `include/runtime/registry/registry.hpp`, `type_registry.hpp`, `src/runtime/registry/registry.cpp` |
| 测试 | `tests/`（按模块分目录：ai/message/runtime/network/communication/parser/ui/rhi/cv/mycloud/core/misc，117 个测试程序）、`include/debug/test.hpp`、`include/debug/test/test_assertions.h` |
| Docker IPC | `include/communication/docker/docker_ipc.hpp`, `docker_error.hpp`, `detail/docker_transport.hpp`, `src/communication/docker/docker_ipc.cpp` |

## 开发环境

- **编译器**: MSVC 14.44 / GCC (MinGW64)
- **包管理**: vcpkg (`E:\Environment\c++\vcpkg`)
- **构建**: CMake 3.20+, C++20
- **规范**: 全中文注释、任务完成即提交、README/CHANGELOG 同步更新

## 相关文档

- [CHANGELOG](./CHANGELOG.md)
- [Window UI 审查报告](./docs/window_ui_code_review_2026-06-16.md)
- [Window UI 开发日志](./docs/window_ui_dev_log.md)
- [Sidebar 设计文档](./docs/sidebar_dock_design.md)
- [AI network](./include/AI/network/README.md) | [RHI](./include/rhi/README.md) | [Audio](./include/audio/README.md) | [Window UI](./include/UI/Window/README.md) | [Terminal UI](./include/UI/Terminal/README.md) | [Debug 测试框架](./docs/debug_dev_log.md)


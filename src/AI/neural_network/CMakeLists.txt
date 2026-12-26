# ==============================================================================
# Neural Network 模块构建配置
# 生成 mylib_ai_neural_network 静态库
# ==============================================================================

# Neural Network 运行时模块
set(AI_NN_RUNTIME_SOURCES
    runtime/runtime_scheduler.cpp
    runtime/dag_node.cpp
    runtime/tensor_router.cpp
    runtime/dag_builder.cpp
)

# Neural Network 核心计算模块（GEMM + CPU 路由 + 算子内多线程块执行器 + T4c 宽度决策器）
set(AI_NN_CORE_SOURCES
    core/gemm.cpp
    core/cpu_dispatch.cpp
    core/operator_base.cpp
    core/intraop_parallel.cpp
    # T4c：负载/规模感知的算子内并行宽度决策器（取代 conv2d/pooling/concat 三处静态阈值）
    core/intraop_scheduler.cpp
    # T8/S1-b：算子内并行「异步 continuation」执行器（调用线程不干活不等待；
    # 含 §6.6 F3 三道防线与 g_parallel_sections 弹性份额）
    core/intraop_continuation.cpp
)

# Neural Network 版本路由模块
set(NN_VERSIONING_SOURCES
    versioning/version_router.cpp
    versioning/v1_handler.cpp
    versioning/v2_handler.cpp
)

# Neural network 模块源文件（注册表、构建器、基础网络实现）
set(AI_NEURAL_NETWORK_SOURCES
    registry/loss_registry.cpp
    registry/loss_operators.cpp
    loss/yolov8_loss.cpp
    registry/operator_registry.cpp
    registry/optimizer_registry.cpp
    registry/dataset_registry.cpp
    registry/assigner_registry.cpp
    registry/builtin_registry.cpp
    training/task_aligned_assigner.cpp
    training/cqglw_taa_assigner.cpp
    operators/conv2d_operator.cpp
    operators/dense_operator.cpp
    operators/activation_operator.cpp
    operators/silu_operator.cpp
    operators/pooling_operator.cpp
    operators/batch_norm_operator.cpp
    operators/upsample_operator.cpp
    operators/concat_operator.cpp
    operators/composite_operator.cpp
    operators/conv_bn_silu_operator.cpp
    operators/c2f_operator.cpp
    operators/sppf_operator.cpp
    operators/detect_head_operator.cpp
    # T5（纯追加）：pose_head 关键点复合头（CPU 前向阶段 1；三尺度 CBS + 1×1 尾 +
    # 图内已解码语义）。既有源文件与 target 零改动。
    operators/pose_head_operator.cpp
    operators/layout_adaptor_operator.cpp
    operators/attention_operator.cpp
    operators/channel_slice_operator.cpp
    operators/elementwise_add_operator.cpp
    compute/compute_context_vram.cpp
    compute/gpu_path_telemetry.cpp
    config/config_parser.cpp
    basic/basic_network.cpp
    builder/network_builder.cpp
    training/optimizer.cpp
    training/lr_scheduler.cpp
    training/trainer.cpp
    training/dag_trainer.cpp
    training/training_metrics_collector.cpp
    training/training_visualizer.cpp
    inference/inference_engine.cpp
    inference/async_inference_engine.cpp
    inference/post_processor.cpp
    # T4a：推理引擎抽象接口的工厂（缺省 V1 / V2 = ParallelInferenceEngine）+ 多帧在途异步封装
    inference/inference_factory.cpp
    inference/async_parallel_engine.cpp
    # T4a 第 2 子轮：V2 并行推理引擎本体（单引擎单套算子单权重 + 每帧独立路由/执行状态
    # + 每算子守卫 + 帧内 inter-op + 算子内 GEMM 并行接线）
    inference/parallel_inference_engine.cpp
    data/dataset.cpp
    data/ndjson_dataset.cpp
    data/ndjson_converter.cpp
    data/detect_dataset.cpp
    data/dswy_dataset.cpp
    data/letterbox.cpp
    data/batch_visualizer.cpp
    versioning/checkpoint_io.cpp
    # T1：ONNX 自描述补全（属性映射表 + 图输入/输出维度推断）与单 onnx 重建入口
    versioning/onnx/onnx_selfdesc.cpp
    versioning/onnx/onnx_network_config.cpp
    # T2：标准算子图双形态导出（IR + 内部算子⇄标准算子映射表 + 标准子图展开器）
    versioning/onnx/graph_ir.cpp
    versioning/onnx/standard_exporter.cpp
    # T3：标准算子图反向识别（ultralytics 检测图 → 内部融合 DAG + 权重）
    versioning/onnx/ultralytics_recognizer.cpp
    # T3：class 条目格式/调色板/数据集构造与 ModelManager 新增读取实现的头源分离
    #（头文件只留声明/类型，实现落在 src/AI/neural_network/models/）
    models/class_entries.cpp
    models/class_entries_dataset.cpp
    models/class_palette.cpp
    models/model_manager.cpp
)

mylib_add_library(
    NAME ai_neural_network
    TYPE STATIC
    DEPENDS message config file network runtime rhi ai_network CV parser debug
    SOURCES ${AI_NEURAL_NETWORK_SOURCES} ${AI_NN_CORE_SOURCES} ${AI_NN_RUNTIME_SOURCES} ${NN_VERSIONING_SOURCES}
)

# nlohmann_json：配置解析（JSON → NetworkConfig）
find_package(nlohmann_json QUIET REQUIRED)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_neural_network PUBLIC nlohmann_json::nlohmann_json)
endif()

# OpenCV：detect_dataset 图像加载依赖
find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(mylib_ai_neural_network PUBLIC ${OpenCV_LIBS})
    target_compile_definitions(mylib_ai_neural_network PUBLIC USE_OPENCV)
    message(STATUS "[Mylib] AI神经网络模块: OpenCV ${OpenCV_VERSION} 已找到，图像加载已启用")
else()
    message(STATUS "[Mylib] AI神经网络模块: OpenCV 未找到 - detect_dataset 将无法加载真实图像")
endif()

# ==============================================================================
# SIMD 加速（GEMM 核心计算模块）
# ==============================================================================
if(MYLIB_ENABLE_AVX)
    if(MSVC)
        target_compile_options(mylib_ai_neural_network PUBLIC /arch:AVX2)
        target_compile_definitions(mylib_ai_neural_network PUBLIC MYLIB_HAS_AVX)
        message(STATUS "AI神经网络模块: AVX2 SIMD加速已启用 (MSVC)")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(mylib_ai_neural_network PUBLIC -mavx2 -mfma)
        target_compile_definitions(mylib_ai_neural_network PUBLIC MYLIB_HAS_AVX)
        message(STATUS "AI神经网络模块: AVX2+FMA SIMD加速已启用 (GCC/Clang)")
    endif()
else()
    message(STATUS "AI神经网络模块: AVX2 加速未启用，使用标量 + 缓存分块 GEMM")
endif()

# ==============================================================================
# V3 引擎（T1：v3 IR 与注册表契约）—— 独立静态库
# 只追加新 target，不改动上方既有 target 的任何内容（C1/C14）
# ==============================================================================
set(AI_NN_V3_SOURCES
    v3/ir/ir.cpp
    v3/ir/hash.cpp
    v3/ir/serialize.cpp
    v3/ir/validate.cpp
    v3/ir/multitask.cpp
    v3/registry/registry.cpp
    # T2：IR→ExecPlan 编译管线（8 段 pass + plan_hash/缓存键 + 权重重排回填）
    v3/compile/exec_plan.cpp
    v3/compile/lower.cpp
    v3/compile/compile.cpp
    v3/compile/weight_layout.cpp
    # T2：参考解释器（只消费 ExecPlan，顺序执行，复用 v1 算子数值内核）
    v3/run/interpreter.cpp
)

mylib_add_library(
    NAME ai_neural_network_v3
    TYPE STATIC
    SOURCES ${AI_NN_V3_SOURCES}
)

# nlohmann_json：规范化 IR 序列化（确定性 dump）
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_neural_network_v3 PUBLIC nlohmann_json::nlohmann_json)
endif()

# ==============================================================================
# V3 T3：前端（JSON→IR / ONNX→IR，规则化展开）—— 新独立静态库（只追加）
# 为什么单独成库：前端要读 v1 冻结件（ConfigParser / 自研 ONNX parser /
# ultralytics 参考识别器），若把源文件塞进 ai_neural_network_v3 就必须给既有
# target 追加 DEPENDS（违反「既有 target 零改动」）。单独库对既有 target 零改动。
# ==============================================================================
set(AI_NN_V3_FRONTEND_SOURCES
    v3/registry/builtin_rules.cpp
    v3/frontend/frontend.cpp
    v3/frontend/json/frontend_json.cpp
    v3/frontend/json/task_config.cpp
    v3/frontend/onnx/frontend_onnx.cpp
    v3/frontend/onnx/matcher.cpp
    v3/frontend/onnx/export_ir.cpp
    v3/frontend/weight_bind.cpp
)

mylib_add_library(
    NAME ai_neural_network_v3_frontend
    TYPE STATIC
    SOURCES ${AI_NN_V3_FRONTEND_SOURCES}
    DEPENDS ai_neural_network_v3 ai_neural_network parser
)

# nlohmann_json：canonicalize/诊断文本与 T2 编译链同源（PUBLIC 传递）
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_neural_network_v3_frontend PUBLIC nlohmann_json::nlohmann_json)
endif()

# ==============================================================================
# V3 T4：并行执行器（就绪队列 + 块任务 + 交付策略）—— 新独立静态库（只追加）
# 为什么单独成库：执行器要复用库统一线程池（runtime）与 v1/v2 算子数值内核
# （ai_neural_network），若塞进 ai_neural_network_v3 就必须给既有 target 追加
# DEPENDS（违反「既有 target 零改动」）。独立库对既有 target 零改动。
# ==============================================================================
mylib_add_library(
    NAME ai_neural_network_v3_executor
    TYPE STATIC
    SOURCES
        v3/run/executor.cpp
        # T10.3（末尾纯追加）：单帧 GPU 执行器 + 后端计划。两者只消费 ExecPlan
        # 与 compute_context 的只读事实，不改既有执行器语义；复用 v1 GPU 内核。
        v3/run/gpu_executor.cpp
        v3/compile/gpu_device_plan.cpp
        # T2（末尾纯追加）：V3 性能调试层。编译期开关 MYLIB_V3_PROFILE（缺省 0），
        # 关闭时本 TU 整段被 #if 剔除 ⇒ 空目标文件、零 schema 串（C1/C7：不经
        # CMake option、不改顶层 CMakeLists / cmake/）。
        v3/run/profile_layer.cpp
    DEPENDS ai_neural_network_v3 ai_neural_network
)

# nlohmann_json：plan_hash/canonical_json 与 T2 同源（PUBLIC 传递）
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_neural_network_v3_executor PUBLIC nlohmann_json::nlohmann_json)
endif()

# ==============================================================================
# V3 T6：后处理注册化 + 七步管线（含第 6 步 per-stream 时序状态处理器）—— 新独立静态库（只追加）
# 为什么单独成库：T6 只依赖 v3 IR / 注册表（含 HeadLayout 派生）与 nlohmann_json，
# 不碰执行器与 v1/v2 生产路径。单独库对既有 target 零改动（C1/C14）。
# ==============================================================================
set(AI_NN_V3_PROCESSORS_SOURCES
    v3/run/processors/postprocess_types.cpp
    v3/run/processors/postprocess_config.cpp
    v3/run/processors/safety_zone.cpp
    v3/run/processors/decode.cpp
    v3/run/processors/processor.cpp
    v3/run/processors/stream_state.cpp
    v3/run/processors/builtin_processors.cpp
    v3/run/processors/pipeline.cpp
)

mylib_add_library(
    NAME ai_neural_network_v3_processors
    TYPE STATIC
    SOURCES ${AI_NN_V3_PROCESSORS_SOURCES}
    DEPENDS ai_neural_network_v3
)

# nlohmann_json：结构化候选输出的确定性 JSON 序列化（PUBLIC 传递，供用例解析）
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_neural_network_v3_processors PUBLIC nlohmann_json::nlohmann_json)
endif()

# ==============================================================================
# V3 T7：训练计划（train 变体）+ 多输出损失编排 —— 新独立静态库（末尾纯追加）
# 为什么单独成库：T7 只依赖 v3 IR/编译/注册表 + v1 训练基建（training::Optimizer
# 只读复用），不碰执行器、不碰 v3/run/processors/**（T6 语义冻结）与 v1/v2 生产路径。
# ==============================================================================
set(AI_NN_V3_TRAIN_SOURCES
    v3/loss/loss.cpp
    v3/train/train_plan.cpp
    v3/train/train_runner.cpp
    # T1（末尾纯追加）：训练执行体 TrainSession（driver 单形态前向 + plan 反向序）。
    # 与 train_runner 同库：只消费 TrainPlan，需要 plan.memory 的梯度槽与 operator 实例，
    # 不给既有 target 追加 DEPENDS（避免循环依赖）；runtime 池经 ai_neural_network 传递。
    v3/run/train_session.cpp
    # T2（末尾纯追加）：v1 语义桥（Yolov8Loss + CQGLW-TAA + batch 分母两遍协议）。
    # 与 train_runner/train_session 同库：消费 NetworkConfig 与 det 输出张量，产 dPred；
    # 不新增对既有 target 的 DEPENDS（v1 损失注册表经 ai_neural_network 传递）。
    v3/train/loss_bridge.cpp
    # T3（末尾纯追加）：生产训练器（配置→IR→train 计划→TrainSession+LossBridge 编排，
    # epoch/batch/LR/验证/检查点）。与前三者同库：只消费 TrainPlan/NetworkConfig/Dataset，
    # 不新增对既有 target 的 DEPENDS（v1 优化器/调度器/DataLoader 经 ai_neural_network 传递）。
    v3/train/trainer.cpp
)

mylib_add_library(
    NAME ai_neural_network_v3_train
    TYPE STATIC
    SOURCES ${AI_NN_V3_TRAIN_SOURCES}
    DEPENDS ai_neural_network_v3 ai_neural_network
)

# nlohmann_json：plan params / canonical_json 的序列化同源（PUBLIC 传递，供用例解析）
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_neural_network_v3_train PUBLIC nlohmann_json::nlohmann_json)
endif()

# ==============================================================================
# V3 T8：数据集解析 + 点级几何 + 类条件 mask + 合成噪声生成器（数据层，末尾纯追加）
# 为什么单独成库：只依赖 v3 IR / multitask（HeadLayout 派生）与 nlohmann_json，
# 不碰 v3/train/**、v3/loss/**（T7 语义冻结）、v3/run/processors/**（T6 冻结）与 v1/v2。
# 指标层（mAP/OKS/PCK/混淆矩阵/时序稳定率/漏打率/否决率）不在本库范围（T8 后半）。
# ==============================================================================
set(AI_NN_V3_DATA_SOURCES
    v3/data/schema.cpp
    v3/data/dataset.cpp
    v3/data/geometry.cpp
    v3/data/synthetic.cpp
    v3/data/target_adapter.cpp
)

mylib_add_library(
    NAME ai_neural_network_v3_data
    TYPE STATIC
    SOURCES ${AI_NN_V3_DATA_SOURCES}
    DEPENDS ai_neural_network_v3
)

# nlohmann_json：NDJSON/COCO 解析与 metadata 序列化同源（PUBLIC 传递，供用例解析）
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_neural_network_v3_data PUBLIC nlohmann_json::nlohmann_json)
endif()

# ==============================================================================
# V3 T3（末尾纯追加）：生产训练器消费 v3 JSON 前端（frontend::lower_json_config），
# 故 train 库对前端库建立 PUBLIC 依赖。用 target_link_libraries 追加声明而不改既有
# mylib_add_library 块（保持既有块逐字不变）；PUBLIC ⇒ 所有链 train 库的目标自动
# 获得前端库，不需要各自记忆这条隐式依赖。
# ==============================================================================
if(TARGET mylib_ai_neural_network_v3_frontend)
    target_link_libraries(mylib_ai_neural_network_v3_train PUBLIC mylib_ai_neural_network_v3_frontend)
endif()

# ==============================================================================
# T6（末尾纯追加）：训练路径性能调试层 TU。
# 与推理调试层同开关（MYLIB_V3_PROFILE，缺省构型决定），关闭态整段被 #if 剔除 ⇒
# 空 TU、零符号零字符串；产物独立（v3_train_profile.*），不碰推理 13 字段 schema。
# 用 target_sources 追加而不改上方既有 mylib_add_library 块（保持既有块逐字不变）。
# ==============================================================================
target_sources(mylib_ai_neural_network_v3_train PRIVATE v3/train/train_profile.cpp)

# ==============================================================================
# T2（末尾纯追加）：训练产物落盘器（<name>.onnx / _best / _final 快照 +
# validation/epoch_N 验证图 + visualization/ 曲线与混淆矩阵）。
# 与 trainer 同库：消费 Trainer 的验证预览与 save_onnx；det 解码走 v3 公共合并适配
# （raw_merge.h，header-only）+ run/processors 的 det NMS 解码，故对 processors 库
# 追加 PUBLIC 链接——processors 只依赖 v3 IR，无循环依赖。用 target_sources /
# target_link_libraries 追加，不改上方既有 mylib_add_library 块。
# ==============================================================================
target_sources(mylib_ai_neural_network_v3_train PRIVATE v3/train/artifacts.cpp)
target_link_libraries(mylib_ai_neural_network_v3_train PUBLIC mylib_ai_neural_network_v3_processors)

# ==============================================================================
# T6（末尾纯追加）：v3 检测评估指标（P/R/mAP50/mAP50-95），纯计算 TU，只被
# artifacts.cpp 的验证轮诊断表消费；与 artifacts 同库，不改上方既有块。
# ==============================================================================
target_sources(mylib_ai_neural_network_v3_train PRIVATE v3/train/validation_metrics.cpp)
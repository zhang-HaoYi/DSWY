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
)

mylib_add_library(
    NAME ai_neural_network
    TYPE STATIC
    DEPENDS message config file network runtime rhi ai_network CV parser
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

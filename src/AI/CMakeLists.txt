# ==============================================================================
# AI 模块构建配置
# 包含 LLM 客户端（混和模式：头文件 + 源码）和神经网络模块（注册表等编译单元）
# ==============================================================================

set(AI_CLIENT_SOURCES
    client/llm_http_client.cpp
    client/llm_sse_parser.cpp
    client/llm_cache.cpp
    client/client_pool.cpp
    client/factory.cpp
    client/openai_backend.cpp
    client/anthropic_backend.cpp
    client/ollama_backend.cpp
    client/mimo_backend.cpp
    client/lmstudio_backend.cpp
)

# Neural Network 运行时模块
set(AI_NN_RUNTIME_SOURCES
    neural_network/runtime/runtime_scheduler.cpp
    neural_network/runtime/dag_node.cpp
    neural_network/runtime/tensor_router.cpp
    neural_network/runtime/dag_builder.cpp
)

# Neural Network 核心计算模块（GEMM + CPU 路由）
set(AI_NN_CORE_SOURCES
    neural_network/core/gemm.cpp
    neural_network/core/cpu_dispatch.cpp
)

# Neural Network 版本路由模块
set(NN_VERSIONING_SOURCES
    neural_network/versioning/version_router.cpp
    neural_network/versioning/v1_handler.cpp
    neural_network/versioning/v2_handler.cpp
)

# Neural network 模块源文件（注册表、构建器、基础网络实现）
set(AI_NEURAL_NETWORK_SOURCES
    neural_network/registry/loss_registry.cpp
    neural_network/registry/loss_operators.cpp
    neural_network/loss/yolov8_loss.cpp
    neural_network/registry/operator_registry.cpp
    neural_network/registry/optimizer_registry.cpp
    neural_network/registry/dataset_registry.cpp
    neural_network/registry/assigner_registry.cpp
    neural_network/training/task_aligned_assigner.cpp
    neural_network/operators/conv2d_operator.cpp
    neural_network/operators/dense_operator.cpp
    neural_network/operators/activation_operator.cpp
    neural_network/operators/silu_operator.cpp
    neural_network/operators/pooling_operator.cpp
    neural_network/operators/batch_norm_operator.cpp
    neural_network/operators/upsample_operator.cpp
    neural_network/operators/concat_operator.cpp
    neural_network/operators/composite_operator.cpp
    neural_network/operators/c2f_operator.cpp
    neural_network/operators/sppf_operator.cpp
    neural_network/operators/detect_head_operator.cpp
    neural_network/config/config_parser.cpp
    neural_network/basic/basic_network.cpp
    neural_network/builder/network_builder.cpp
    neural_network/training/optimizer.cpp
    neural_network/training/lr_scheduler.cpp
    neural_network/training/trainer.cpp
    neural_network/training/dag_trainer.cpp
    neural_network/inference/inference_engine.cpp
    neural_network/inference/post_processor.cpp
    neural_network/data/dataset.cpp
    neural_network/data/ndjson_dataset.cpp
    neural_network/data/ndjson_converter.cpp
    neural_network/data/detect_dataset.cpp
    neural_network/data/batch_visualizer.cpp
    neural_network/versioning/checkpoint_io.cpp
)

mylib_add_library(
    NAME AI
    TYPE STATIC
    DEPENDS message config file network runtime
    SOURCES ${AI_CLIENT_SOURCES} ${AI_NEURAL_NETWORK_SOURCES} ${AI_NN_CORE_SOURCES} ${AI_NN_RUNTIME_SOURCES} ${NN_VERSIONING_SOURCES}
)

# LLM 客户端所需的外部依赖
find_package(nlohmann_json QUIET REQUIRED)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_AI PUBLIC nlohmann_json::nlohmann_json)
endif()

find_package(httplib QUIET REQUIRED)
if(httplib_FOUND)
    target_link_libraries(mylib_AI PUBLIC httplib::httplib)
endif()

find_package(OpenSSL QUIET REQUIRED)
if(OpenSSL_FOUND)
    target_compile_definitions(mylib_AI PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(mylib_AI PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    mylib_log_status("AI模块: OpenSSL已找到，HTTPS支持已启用")
else()
    message(FATAL_ERROR "AI模块: OpenSSL未找到！llm_http_client 强制要求 HTTPS (CPPHTTPLIB_OPENSSL_SUPPORT)")
endif()

# OpenCV：detect_dataset 图像加载依赖
find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(mylib_AI PUBLIC ${OpenCV_LIBS})
    target_compile_definitions(mylib_AI PUBLIC USE_OPENCV)
    message(STATUS "[Mylib] AI模块: OpenCV ${OpenCV_VERSION} 已找到，图像加载已启用")
else()
    message(STATUS "[Mylib] AI模块: OpenCV 未找到 - detect_dataset 将无法加载真实图像")
endif()

# ==============================================================================
# SIMD 加速（GEMM 核心计算模块）
# MSVC: /arch:AVX2 定义 __AVX__ __AVX2__ __FMA__ 宏
# GCC/Clang: -mavx2 -mfma 启用编译器 SIMD 支持
# 注意：Debug 模式也需要启用，否则 SIMD intrinsics 生成的代码可能不正确
# ==============================================================================
if(MYLIB_ENABLE_AVX)
    if(MSVC)
        # MSVC: 所有配置启用 /arch:AVX2（确保 SIMD intrinsics 正确生成）
        target_compile_options(mylib_AI PUBLIC /arch:AVX2)
        target_compile_definitions(mylib_AI PUBLIC MYLIB_HAS_AVX)
        message(STATUS "AI模块: AVX2 SIMD加速已启用 (MSVC)")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(mylib_AI PUBLIC -mavx2 -mfma)
        target_compile_definitions(mylib_AI PUBLIC MYLIB_HAS_AVX)
        message(STATUS "AI模块: AVX2+FMA SIMD加速已启用 (GCC/Clang)")
    endif()
else()
    message(STATUS "AI模块: AVX2 加速未启用，使用标量 + 缓存分块 GEMM")
endif()

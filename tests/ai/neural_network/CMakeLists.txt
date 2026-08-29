# ==============================================================================
# Neural Network 核心接口测试
# 覆盖：OperatorBase、LossBase、Network、Config 等接口定义 + 配置解析器 + 版本路由 + 算子实现 + 集成测试
#
# 编译方式：
#   cmake --build build --target test_neural_network_core
#   cmake --build build --target test_operator_registry
#   cmake --build build --target test_loss_registry
#   cmake --build build --target test_config_parser
#   cmake --build build --target test_version_router
#   cmake --build build --target test_operators
#   cmake --build build --target test_network_integration
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/neural_network
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/neural_network")

# ------------------------------------------------------------------------------
# 核心接口测试（纯接口定义，无外部依赖）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_neural_network_core
    SOURCES test_core_interfaces.cpp
    DEPENDS debug_test
)
add_test(NAME test_neural_network_core COMMAND test_neural_network_core)

# ------------------------------------------------------------------------------
# 算子注册表测试（OperatorRegistry 基于 runtime::TypeRegistry）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_operator_registry
    SOURCES test_operator_registry.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_operator_registry COMMAND test_operator_registry)

# ------------------------------------------------------------------------------
# 损失函数注册表测试（LossRegistry 基于 runtime::TypeRegistry）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_loss_registry
    SOURCES test_loss_registry.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_loss_registry COMMAND test_loss_registry)

# ------------------------------------------------------------------------------
# 配置解析器测试（需要 nlohmann/json + config_parser.cpp）
# 编译 config_parser.cpp 源码并链接 nlohmann_json
# ------------------------------------------------------------------------------
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_config_parser
        SOURCES
            test_config_parser.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/config/config_parser.cpp
        DEPENDS debug_test
    )
    target_link_libraries(test_config_parser PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_config_parser PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME test_config_parser COMMAND test_config_parser)
endif()

# ------------------------------------------------------------------------------
# 版本路由器测试（VersionRouter + V1Handler + V2Handler）
# 需要 nlohmann/json 解析模型版本 + AI 库中的版本路由实现
# ------------------------------------------------------------------------------
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_version_router
        SOURCES
            test_version_router.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/versioning/version_router.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/versioning/v1_handler.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/versioning/v2_handler.cpp
        DEPENDS debug_test
    )
    target_link_libraries(test_version_router PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_version_router PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME test_version_router COMMAND test_version_router)
endif()

# ------------------------------------------------------------------------------
# 基础算子测试（Conv2dOperator、DenseOperator、ActivationOperator）
# 验证算子创建、注册和基本接口
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_operators
    SOURCES test_operators.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_operators COMMAND test_operators)

# ------------------------------------------------------------------------------
# Conv2d 有状态算子数值测试（真实前反向，对标朴素卷积）
# 依赖 AI 库（含 conv2d_operator + gemm 实现）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_conv2d_op
    SOURCES test_conv2d_op.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_conv2d_op COMMAND test_conv2d_op)

# ------------------------------------------------------------------------------
# BatchNorm 有状态算子数值测试（前反向 + 训练/推理模式）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_bn_op
    SOURCES test_bn_op.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_bn_op COMMAND test_bn_op)

# ------------------------------------------------------------------------------
# 网络构建器测试（NetworkBuilder + ConfigParser + BasicNetwork）
# 验证从 JSON 配置驱动的网络构建流程
# 需要 nlohmann/json 解析配置 + config_parser.cpp + basic_network.cpp + network_builder.cpp
# ------------------------------------------------------------------------------
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_network_builder
        SOURCES
            test_network_builder.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/config/config_parser.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/basic/basic_network.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/builder/network_builder.cpp
        DEPENDS debug_test
    )
    target_link_libraries(test_network_builder PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_network_builder PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME test_network_builder COMMAND test_network_builder)
endif()

# ------------------------------------------------------------------------------
# 优化器 + 学习率调度器测试（SGD/Adam/AdamW + Step/Cosine/Exponential）
# 依赖 AI 库（含 optimizer.cpp、lr_scheduler.cpp）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_optimizer
    SOURCES test_optimizer.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_optimizer COMMAND test_optimizer)

mylib_add_executable(
    NAME test_lr_scheduler
    SOURCES test_lr_scheduler.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_lr_scheduler COMMAND test_lr_scheduler)

# ------------------------------------------------------------------------------
# 运行时调度器测试（RuntimeScheduler + DAGNode）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_runtime_scheduler
    SOURCES test_runtime_scheduler.cpp
    DEPENDS debug_test AI
)
add_test(NAME test_runtime_scheduler COMMAND test_runtime_scheduler)

# ------------------------------------------------------------------------------
# GEMM 核心组件测试（各 SIMD 实现正确性 + 自动路由 + 性能对比）
# 依赖 AI 库（包含 gemm.cpp、cpu_dispatch.cpp）和 debug_test 框架
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gemm
    SOURCES test_gemm.cpp
    DEPENDS debug_test AI
)
add_test(NAME test_gemm COMMAND test_gemm)

# ------------------------------------------------------------------------------
# 集成测试（ConfigParser + NetworkBuilder + OperatorRegistry + LossRegistry + BasicNetwork）
# 验证所有组件协同工作的端到端流水线
# ------------------------------------------------------------------------------
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_network_integration
        SOURCES
            test_integration.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/config/config_parser.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/basic/basic_network.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/builder/network_builder.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/registry/operator_registry.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/registry/loss_registry.cpp
        DEPENDS debug_test
    )
    target_link_libraries(test_network_integration PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_network_integration PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME test_network_integration COMMAND test_network_integration)
endif()

# ------------------------------------------------------------------------------
# 数据加载测试（Dataset / DataLoader / Augmentor / NdjsonDataset）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_dataset
    SOURCES test_dataset.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_dataset COMMAND test_dataset)

# ------------------------------------------------------------------------------
# 训练器端到端测试（Trainer：MSE/梯度积累/保存加载）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_trainer
    SOURCES test_trainer.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_trainer COMMAND test_trainer)

# ------------------------------------------------------------------------------
# 推理引擎测试（InferenceEngine：前向/批处理/postprocess/保存加载）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_inference
    SOURCES test_inference.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_inference COMMAND test_inference)

# ------------------------------------------------------------------------------
# 检查点三格式回环一致性测试（CheckpointIO：json/yaml/onnx）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_checkpoint
    SOURCES test_checkpoint.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_checkpoint COMMAND test_checkpoint)

# ------------------------------------------------------------------------------
# YOLOv8 新模块测试（使用新的 neural_network 模块）
# 验证网络构建、配置解析、注册表等功能
# ------------------------------------------------------------------------------
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME new_test_yolov8
        SOURCES
            new_test_yolov8.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/config/config_parser.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/basic/basic_network.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/builder/network_builder.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/registry/operator_registry.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/registry/loss_registry.cpp
        DEPENDS debug_test runtime
    )
    target_link_libraries(new_test_yolov8 PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(new_test_yolov8 PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME new_test_yolov8 COMMAND new_test_yolov8)
endif()

# ------------------------------------------------------------------------------
# YOLOv8 兼容配置端到端测试（conv2d+batch_norm+relu 顺序链：训练→检查点→推理）
# 依赖 AI 库（含 trainer、inference_engine、checkpoint_io、batch_norm_operator）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_train
    SOURCES test_yolov8_train.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_yolov8_train COMMAND test_yolov8_train)

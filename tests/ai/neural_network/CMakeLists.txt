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
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_operator_registry COMMAND test_operator_registry)

# ------------------------------------------------------------------------------
# 损失函数注册表测试（LossRegistry 基于 runtime::TypeRegistry）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_loss_registry
    SOURCES test_loss_registry.cpp
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_loss_registry COMMAND test_loss_registry)

# ------------------------------------------------------------------------------
# 目标分配器测试（AssignerRegistry + TaskAlignedAssigner）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_assigner
    SOURCES test_assigner.cpp
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_assigner COMMAND test_assigner)

# ------------------------------------------------------------------------------
# CQGLW_TAA 分配器针对性测试（6 组逐值金标：数值公式/状态机时序/配置守卫/
# 记忆身份/输入防御/多 GT 竞争）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_cqglw_taa_targeted
    SOURCES test_cqglw_taa_targeted.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_operators/test_trainer）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_cqglw_taa_targeted PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）：
    # WHOLE_ARCHIVE opengl 触达 backend_registry 须链全部已构建后端，否则 LNK2001
    target_link_libraries(test_cqglw_taa_targeted PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_cqglw_taa_targeted COMMAND test_cqglw_taa_targeted)

# ------------------------------------------------------------------------------
# CQGLW_TAA 换人定量化探针（逐步正样本 Jaccard/GT 归属翻转率：阶段A/B ×
# 单框/密集场景基线 + 冲突翻转金标 + IoU>0 门槛触发率 + align_ema 方向对照；
# 纯只读测试侧，零 src 改动）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_cqglw_taa_churn_probe
    SOURCES test_cqglw_taa_churn_probe.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_cqglw_taa_targeted）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_cqglw_taa_churn_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）：
    # WHOLE_ARCHIVE opengl 触达 backend_registry 须链全部已构建后端，否则 LNK2001
    target_link_libraries(test_cqglw_taa_churn_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_cqglw_taa_churn_probe COMMAND test_cqglw_taa_churn_probe)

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
        DEPENDS ai_neural_network debug_test
    )
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_config_parser PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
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
    DEPENDS ai_neural_network debug_test
)
# 补接线（复审修复轮 M6）：mylib_ai_neural_network 含 GPU 专属 TU compute_context_vram.cpp
# （引用 __imp_glewIsSupported / __imp_glGetIntegerv），纯 CPU 测试目标也会被连带拉入，
# 故与 test_gpu_c2f 同款补链 GL 后端解析 GLEW 符号，否则 LNK2001×2 + LNK1120
target_link_libraries(test_operators PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# 符号面补链（全局存在性宏口径，同 test_async_inference）：WHOLE_ARCHIVE opengl 的
# ensure_backends_registered 引本构建全部后端 register_backend，WIN32 需 dx12 解析
# （2026-10-10 RHI 注册显式化的存量 LNK2001，本刀跑 conv2d CPU 反向回归时恢复）
if(WIN32)
    target_link_libraries(test_operators PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_operators COMMAND test_operators)

# ------------------------------------------------------------------------------
# Conv2d 有状态算子数值测试（真实前反向，对标朴素卷积）
# 依赖 AI 库（含 conv2d_operator + gemm 实现）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_conv2d_op
    SOURCES test_conv2d_op.cpp
    DEPENDS ai_neural_network debug_test
)
# T8-4：补链 GL/DX12 后端解析 GLEW 符号（compute_context_vram TU 的存量 LNK2001，
# 同 test_bn_op / test_conv_bn_silu_fusion 先例，与该测试的算子断言无关）
target_link_libraries(test_conv2d_op PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_conv2d_op PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_conv2d_op COMMAND test_conv2d_op)

# ------------------------------------------------------------------------------
# BatchNorm 有状态算子数值测试（前反向 + 训练/推理模式）
# 补链 GL 后端解析 GLEW 符号（compute_context_vram TU，存量 LNK2001×10，HEAD 对照
# 确认非 BN running 任务引入）——同 test_conv_bn_silu_fusion 先例
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_bn_op
    SOURCES test_bn_op.cpp
    DEPENDS ai_neural_network debug_test
)
target_link_libraries(test_bn_op PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_bn_op PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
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
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_optimizer COMMAND test_optimizer)

mylib_add_executable(
    NAME test_lr_scheduler
    SOURCES test_lr_scheduler.cpp
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_lr_scheduler COMMAND test_lr_scheduler)

# ------------------------------------------------------------------------------
# 运行时调度器测试（RuntimeScheduler + DAGNode）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_runtime_scheduler
    SOURCES test_runtime_scheduler.cpp
    DEPENDS debug_test ai_neural_network
)
add_test(NAME test_runtime_scheduler COMMAND test_runtime_scheduler)

# ------------------------------------------------------------------------------
# DAG构建器测试（DAGBuilder：拓扑排序 + 算子创建 + DAGNode构建 + 环检测）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_dag_builder
    SOURCES test_dag_builder.cpp
    DEPENDS debug_test ai_neural_network
)
add_test(NAME test_dag_builder COMMAND test_dag_builder)

# ------------------------------------------------------------------------------
# GEMM 核心组件测试（各 SIMD 实现正确性 + 自动路由 + 性能对比）
# 依赖 AI 库（包含 gemm.cpp、cpu_dispatch.cpp）和 debug_test 框架
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gemm
    SOURCES test_gemm.cpp
    DEPENDS debug_test ai_neural_network
)
add_test(NAME test_gemm COMMAND test_gemm)

# ------------------------------------------------------------------------------
# GEMM 行块并行测试（Phase 2-P2-A：mt vs st 位级 / 池未初始化回退 / 嵌套强制单线程）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gemm_mt
    SOURCES test_gemm_mt.cpp
    DEPENDS debug_test ai_neural_network
)
add_test(NAME test_gemm_mt COMMAND test_gemm_mt)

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
    DEPENDS ai_neural_network debug_test parser
)
add_test(NAME test_dataset COMMAND test_dataset)

# ------------------------------------------------------------------------------
# T3：DSWY 直读与同名缓存推导测试（type=dswy + R10 增量分支 + §9.3 v 口径隔离）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_dswy_dataset
    SOURCES test_dswy_dataset.cpp
    DEPENDS ai_neural_network debug_test parser
)
add_test(NAME test_dswy_dataset COMMAND test_dswy_dataset)

# ------------------------------------------------------------------------------
# 训练器端到端测试（Trainer：MSE/梯度积累/保存加载）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_trainer
    SOURCES test_trainer.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（Task 6 回归）：mylib_ai_neural_network 含 GPU 专属 TU compute_context_vram.cpp
# （引用 __imp_glewIsSupported / __imp_glGetIntegerv），纯 CPU 测试目标也会被连带拉入
target_link_libraries(test_trainer PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_trainer COMMAND test_trainer)

# ------------------------------------------------------------------------------
# DAG 训练器端到端测试（DAGTrainer：build DAG + Conv→BN→ReLU 训练 + 损失验证）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_dag_trainer
    SOURCES test_dag_trainer.cpp
    DEPENDS ai_neural_network debug_test parser
)
# 补接线（Task 6 回归）：同 test_operators/test_trainer —— 库内 GPU 专属 TU 引 GLEW 符号
target_link_libraries(test_dag_trainer PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# RHI 全局存在性宏符号面补链（2026-10-10 口径，同 test_yolov8_config 等 8 目标先例）：
# WHOLE_ARCHIVE opengl 触达 backend_registry 须链全部已构建后端，否则 LNK2001 register_backend
if(WIN32)
    target_link_libraries(test_dag_trainer PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_dag_trainer COMMAND test_dag_trainer)

# ------------------------------------------------------------------------------
# YOLOv8 检测损失测试（CiouLoss / DflLoss：前向 + 梯度有限差分 + Trainer 配置驱动）
# 依赖 AI 库（含 loss_operators.cpp 的实现与注册）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_detection_loss
    SOURCES test_detection_loss.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_detection_loss PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_detection_loss COMMAND test_detection_loss)

# ------------------------------------------------------------------------------
# Yolov8Loss 联合损失测试（format_loss / type / serialize / compute / gradient）
# 依赖 AI 库（含 yolov8_loss.cpp 的实现与注册）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_loss
    SOURCES test_yolov8_loss.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（Task 6 回归）：同 test_operators/test_trainer —— 库内 GPU 专属 TU 引 GLEW 符号
target_link_libraries(test_yolov8_loss PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_yolov8_loss PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_loss COMMAND test_yolov8_loss)

# ------------------------------------------------------------------------------
# Yolov8Loss 针对性测试（梯度对拍 / 解析金标 / setup 守卫 / R2a-R2b 生命周期 /
# eval 只读 / 异常计数 / 边界 / 指纹区分度+batch>1 专项）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_loss_targeted
    SOURCES test_yolov8_loss_targeted.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_loss_targeted PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_yolov8_loss_targeted PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# 4.ndjson 标注文本定位（专项3 真实双图数据路径；只读标注不读图片）
target_compile_definitions(test_yolov8_loss_targeted PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_yolov8_loss_targeted COMMAND test_yolov8_loss_targeted)

# ------------------------------------------------------------------------------
# CIoU / clamped 分支值-梯度取证探针（问题二修复轮还要用，注册保留）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_ciou_probe
    SOURCES test_yolov8_ciou_probe.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss_targeted）：库内 GPU 专属 TU 引 GLEW 符号
target_link_libraries(test_yolov8_ciou_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# RHI 全局存在性宏符号面补链（2026-10-10 口径，同 test_yolov8_config 等先例）：
# WHOLE_ARCHIVE opengl 触达 backend_registry 须链全部已构建后端，否则 LNK2001 register_backend
if(WIN32)
    target_link_libraries(test_yolov8_ciou_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_ciou_probe COMMAND test_yolov8_ciou_probe)

# ------------------------------------------------------------------------------
# 尺寸加权赌注探针（size_weighted_loss：helper 手算金标 / 缺省位级保旧 /
# 前向-梯度一致性 fdiff / 三臂 SGD 曲线区分 / 键校验与 serialize 回环；纯 CPU 快测）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_size_weighted_loss_probe
    SOURCES test_yolov8_size_weighted_loss_probe.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss_targeted）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_size_weighted_loss_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_yolov8_size_weighted_loss_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_size_weighted_loss_probe COMMAND test_yolov8_size_weighted_loss_probe)

# ------------------------------------------------------------------------------
# 推理引擎测试（InferenceEngine：前向/批处理/postprocess/保存加载）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_inference
    SOURCES test_inference.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_inference PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# RHI 全局存在性宏符号面补链（2026-10-10 口径，同 test_checkpoint）：opengl 须配 dx12 否则 LNK2001
if(WIN32)
    target_link_libraries(test_inference PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_inference COMMAND test_inference)

# ------------------------------------------------------------------------------
# 异步推理引擎测试（submit_frame 裸帧路径 / 运动补偿 / letterbox meta 单源）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_async_inference
    SOURCES test_async_inference.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线：AsyncInferenceEngine 经 InferenceEngine 触达 compute_context 符号面
#（同 test_inference 配方：GLEW + 全局存在性宏下 opengl/dx12 双补链）
target_link_libraries(test_async_inference PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_async_inference PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# T3（C）：GL 真机位级对拍 + 无饿死/无死锁 + grep 断言（推理路径无 make_current_on_thread）。
# 新用例以 debug::test 的 DEBUG_TEST_F / DEBUG_TEST 注册在本目标内，CTest 名即
# test_async_inference（见下）；SOURCE_DIR 供 grep 断言定位推理路径源码。
target_compile_definitions(test_async_inference PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_async_inference COMMAND test_async_inference)

# ------------------------------------------------------------------------------
# 多帧在途异步推理引擎测试（T4a）：假引擎验证 max_inflight 上限 / 保序交付 /
# 满队列丢最旧 + dropped 计数 / 缺省上限 3 且可配 / 单帧失败不破序不死锁 /
# 线程池复用（绝不二次 init）/ InferRev 工厂：缺省 V1、V2 已转正（ParallelInferenceEngine）、
# 未知 rev 返回 nullptr（不静默退化）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_async_parallel
    SOURCES test_async_parallel.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_async_inference）：AsyncParallelEngine 经 IInferenceEngine 触达
# compute_context 符号面（GLEW + 全局存在性宏下 opengl/dx12 双补链）
target_link_libraries(test_async_parallel PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_async_parallel PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# 引擎工厂头按方案落在 src/AI/neural_network/inference/（内部头），测试需 src 根
target_include_directories(test_async_parallel PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME test_async_parallel COMMAND test_async_parallel)

# ------------------------------------------------------------------------------
# V2 并行推理引擎测试（T4a 第 2 子轮）：V1/V2 同输入 ≤1e-5 + 检测框集合一致（C3）、
# 单引擎单套算子单权重（C5 结构断言）、帧内 inter-op 与显式退化、帧隔离、
# AsyncParallelEngine 不把 V2 压成串行、intra-op 行块并行与单线程逐位一致
# （合成确定性小图，无外部模型资产 ⇒ 不需要 SKIP_RETURN_CODE）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_parallel_inference
    SOURCES test_parallel_inference.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_inference）：V2 引擎经算子触达 compute_context 符号面
target_link_libraries(test_parallel_inference PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_parallel_inference PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_include_directories(test_parallel_inference PRIVATE ${CMAKE_SOURCE_DIR}/src)
# T8/S1-b 修复轮 T13：真实 37 节点 office 配置路径定位（只读 config.json）。
# res/ 被 .gitignore 忽略 ⇒ 用例自身做「资产缺失则明确跳过并说明」处理，
# 故不设 SKIP_RETURN_CODE（与 bench_inference_v1v2 的 office 档同口径）。
target_compile_definitions(test_parallel_inference PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_parallel_inference COMMAND test_parallel_inference)

# ------------------------------------------------------------------------------
# T5：V2 DX12 并发提交测试（多槽批提交 / 按帧 fence / 在途帧 epoch 回收 /
# DetectHead get_as_cpu_multi 合并读回 + F 收口证据：RHI 下 inter-op 并发提交
# 无 fence 串行化残留）。合成多分支小图，无外部资产 ⇒ 不设 SKIP_RETURN_CODE；
# DX12 不可用时进程内打印 [跳过] 返回 0（GPU 后端门禁先例）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_v2_dx12_parallel
    SOURCES test_v2_dx12_parallel.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_v2_dx12_parallel PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v2_dx12_parallel PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_include_directories(test_v2_dx12_parallel PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_v2_dx12_parallel PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_v2_dx12_parallel COMMAND test_v2_dx12_parallel)

# ------------------------------------------------------------------------------
# 算子内多线程内核测试（T4b）：conv2d / pooling(max+avg) / concat 三类算子的
# 算子内多线程内核与单线程路径逐位一致（hint 0/1/2/4/8/16 多档 × 小中大形状 ×
# stride/padding × batch × concat 的 dim=1/2/3 多输入），池任务内调用退化为单线程
# 且不崩不死锁（90s 看门狗），观测计数自证「并行真的发生 / 池内退化被计入」。
# 全部用合成确定性数据，不依赖 res/ 资产 ⇒ 不需要 SKIP_RETURN_CODE。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_intra_op_parallel
    SOURCES test_intra_op_parallel.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_operators）：算子 forward 经 compute_context 触达 GPU 符号面
target_link_libraries(test_intra_op_parallel PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_intra_op_parallel PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_include_directories(test_intra_op_parallel PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME test_intra_op_parallel COMMAND test_intra_op_parallel)

# ------------------------------------------------------------------------------
# 算子内并行宽度决策器测试（T4c）：负载/规模感知的 decide_intraop/note/run 三件套——
# 决策字段与观测面计数、高负载削减（feed_load_sample 与 set_frame_context 两条路径）、
# 空闲恢复（load_effective 用瞬时值、宽度立刻恢复）、小块判不值得（grain /
# not_worthwhile / load_saturated 拒绝原因分布）、hint<=1 不计决策（V1 零开销面）、
# 池任务内退化单线程（fallback_in_pool + in_pool_task + 90s 看门狗）、
# conv2d/pooling(max+avg)/concat 走决策路径的逐位对拍、并发 decide/feed 计数守恒。
# 全部用合成确定性数据，不依赖 res/ 资产 ⇒ 不需要 SKIP_RETURN_CODE。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_intraop_scheduler
    SOURCES test_intraop_scheduler.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_intra_op_parallel）：算子 forward 经 compute_context 触达 GPU 符号面
target_link_libraries(test_intraop_scheduler PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_intraop_scheduler PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_include_directories(test_intraop_scheduler PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME test_intraop_scheduler COMMAND test_intraop_scheduler)

# ------------------------------------------------------------------------------
# V1/V2 两臂基准（T4a）：3 帧在途吞吐 / 单帧延迟（在途 1，单独成档）/ dropped，
# 两档到达节奏（真实相机周期 vs 零间隔），必须打印实际后端与并行度 / 适配器与驱动版本。
#
# 图档（`--graphs`）：
#   office    真实 yolov8n 配对产物（onnx + _config.json，**结论以本档为准**）
#   official  真实官方直出 yolov8n.onnx（T3 识别 → 临时融合图 → load）
#   synthetic 合成小图（对照档，无外部资产）
# 真实档需要 `res/` 下的外部资产（`.gitignore` 忽略、不入库）⇒ 缺失时基准返回 77，
# CTest 记 Skipped（`MYLIB_REQUIRE_ASSETS` 置位时返回 1 ⇒ Failed），语义同 asset_skip.h。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME bench_inference_v1v2
    SOURCES bench_inference_v1v2.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_link_libraries(bench_inference_v1v2 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(bench_inference_v1v2 PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
        dxgi   # 打印适配器驱动版本（DXGI CheckInterfaceSupport）
    )
endif()
target_include_directories(bench_inference_v1v2 PRIVATE ${CMAKE_SOURCE_DIR}/src)
# T4：V3 三臂（JSON/ONNX 前端 + 并行执行器）——只追加链接，不改既有 target 内容
target_link_libraries(bench_inference_v1v2 PRIVATE
    mylib_ai_neural_network_v3_executor
    mylib_ai_neural_network_v3_frontend
)
# 仓内真实模型路径定位（office 配对产物 / 官方直出 yolov8n.onnx，只读）
target_compile_definitions(bench_inference_v1v2 PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 短跑自检（合成档）：只验证「框架两臂两档跑通」，不做性能断言（frames<20 ⇒ SHORT 出口）
add_test(NAME bench_inference_v1v2_smoke
         COMMAND bench_inference_v1v2 --graphs synthetic --tiers real,zero,latency
                 --frames 4 --latency-frames 2 --interval-us 2000)
set_tests_properties(bench_inference_v1v2_smoke PROPERTIES
    TIMEOUT 300
    SKIP_RETURN_CODE 77)
# 短跑自检（真实模型档）：确认真实 yolov8n 的载入/建图/两臂两档链路能跑通；
# 资产缺失返回 77 ⇒ Skipped（不把基准当性能门禁，性能断言只在手工 --assert 长跑里做）。
# 输入边长压到 160、轮内预热 2 帧：只为链路自检，跑得快（640 原生在 CPU 上 ≈2637ms/帧）。
add_test(NAME bench_inference_v1v2_real_smoke
         COMMAND bench_inference_v1v2 --graphs office --tiers real,latency
                 --frames 3 --latency-frames 2 --rounds 1 --warmup 10 --round-warmup 2
                 --input-hw 160 --interval-us 3000)
set_tests_properties(bench_inference_v1v2_real_smoke PROPERTIES
    TIMEOUT 600
    SKIP_RETURN_CODE 77)

# ------------------------------------------------------------------------------
# DetectHeadOperator 检测头复合算子测试
# 验证 forward_multi、dfl_decode、nms、setup 等功能
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_detect_head
    SOURCES test_detect_head.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号（同 test_operators）
target_link_libraries(test_detect_head PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# 符号面补链（全局存在性宏口径，同 test_async_inference）：WHOLE_ARCHIVE opengl 的
# ensure_backends_registered 引本构建全部后端 register_backend，WIN32 需 dx12 解析
if(WIN32)
    target_link_libraries(test_detect_head PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_detect_head COMMAND test_detect_head)

# ------------------------------------------------------------------------------
# 检查点三格式回环一致性测试（CheckpointIO：json/yaml/onnx）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_checkpoint
    SOURCES test_checkpoint.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号（同 test_operators/test_trainer）
target_link_libraries(test_checkpoint PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# RHI 全局存在性宏符号面补链（2026-10-10 口径，同文件 8 目标先例）：opengl 须配 dx12 否则 LNK2001
if(WIN32)
    target_link_libraries(test_checkpoint PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_checkpoint COMMAND test_checkpoint)

# ------------------------------------------------------------------------------
# ONNX 自描述格式测试（T1）：属性映射表覆盖全部注册算子类型 / 逐节点 attribute
# 写出与 parser 读回 / graph.input dims=[1,3,640,640]+elem_type / graph.output dims /
# metadata 格式键 / 未登记类型确定性错误 / 声明维度与真实前向一致
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_onnx_format
    SOURCES test_onnx_format.cpp
    DEPENDS ai_neural_network debug_test parser
)
# 补接线（同 test_checkpoint）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_onnx_format PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，同文件 test_checkpoint 先例）
    target_link_libraries(test_onnx_format PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_onnx_format COMMAND test_onnx_format)

# ------------------------------------------------------------------------------
# ONNX 标准算子图双形态导出测试（T2）：标准图 parser 读回 + 拓扑序 /
# 内部⇄标准展开序列不漂移 / 映射表双向覆盖与 unsupported 明确报错 /
# 与仓内真实 yolov8n.onnx 对拍（直方图允许集 + 参数量差额账 + DFL 锚点）/
# 权重重排逐位相等（含 BN 恒等化）/ 双形态并存不破坏 T1 重建与前向（≤1e-5）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_onnx_standard_export
    SOURCES test_onnx_standard_export.cpp
    DEPENDS ai_neural_network debug_test parser
)
# 补接线（同 test_onnx_format）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_onnx_standard_export PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，同文件 test_checkpoint 先例）
    target_link_libraries(test_onnx_standard_export PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# 仓内样板路径定位（examples/…/yolov8n-office-old 配对产物与 tests/ai/demo/…/yolov8n.onnx 只读）
target_compile_definitions(test_onnx_standard_export PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_onnx_standard_export COMMAND test_onnx_standard_export)
# 资产缺失统一跳过语义（T0b，见 asset_skip.h）：真实模型不在库（`res/` 被 .gitignore 忽略）
# 时该测试 main 返回 77 ⇒ CTest 记 Skipped（而不是"0 断言却 Passed"）。
# 置位 MYLIB_REQUIRE_ASSETS 时同一情形返回 1 ⇒ Failed。
set_tests_properties(test_onnx_standard_export PROPERTIES SKIP_RETURN_CODE 77)

# ------------------------------------------------------------------------------
# ONNX 标准图反向识别测试（T3）：仓内真实 yolov8n.onnx 直读建网 → 前向出框，
# 与离线脚本 convert_yolov8n.py 的产物两臂对拍（raw ≤1e-5 + 逐框一致）/
# 与本库 T2 标准图导出往返对称（前向 ≤1e-5）/ 三条失败路径的确定性错误码与
# 未识别节点清单（融合图、未知算子、非检测头形态）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_ultralytics_recognizer
    SOURCES test_ultralytics_recognizer.cpp
    DEPENDS ai_neural_network debug_test parser
)
# 补接线（同 test_onnx_standard_export）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_ultralytics_recognizer PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，同文件 test_checkpoint 先例）
    target_link_libraries(test_ultralytics_recognizer PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# 仓内样板路径定位（tests/ai/demo/…/yolov8n.onnx 与 examples/…/yolov8n-office-old 配对产物只读）
target_compile_definitions(test_ultralytics_recognizer PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_ultralytics_recognizer COMMAND test_ultralytics_recognizer)
# 资产缺失统一跳过语义（T0b，见 asset_skip.h）：main 返回 77 ⇒ CTest 记 Skipped
set_tests_properties(test_ultralytics_recognizer PROPERTIES SKIP_RETURN_CODE 77)

# ------------------------------------------------------------------------------
# YOLOv8 新模块测试（使用新的 neural_network 模块）
# 验证网络构建、配置解析、注册表等功能
# 依赖 AI 库（含全部算子/损失实现与注册框架），无需手动编入 cpp
# ------------------------------------------------------------------------------
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME new_test_yolov8
        SOURCES new_test_yolov8.cpp
        DEPENDS ai_neural_network debug_test
    )
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(new_test_yolov8 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
    target_link_libraries(new_test_yolov8 PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME new_test_yolov8 COMMAND new_test_yolov8)
endif()

# ------------------------------------------------------------------------------
# YOLOv8 兼容配置端到端测试（conv2d+batch_norm+relu 顺序链：训练→检查点→推理）
# 依赖 AI 库（含 trainer、inference_engine、checkpoint_io、batch_norm_operator）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_train
    SOURCES test_yolov8_train.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_train PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_train COMMAND test_yolov8_train)

# ------------------------------------------------------------------------------
# YOLOv8-S 配置驱动端到端测试（ConfigParser + NetworkBuilder + OperatorRegistry + 前向传播）
# 验证 yolov8s_config.json 解析、网络构建、算子注册和算子链前向传播
# 依赖 nlohmann/json 解析配置 + config_parser.cpp + basic_network.cpp + network_builder.cpp
# ------------------------------------------------------------------------------
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_yolov8_config
        SOURCES
            test_yolov8_config.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/config/config_parser.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/basic/basic_network.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/builder/network_builder.cpp
        DEPENDS debug_test ai_neural_network
    )
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_config PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_yolov8_config PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
    target_link_libraries(test_yolov8_config PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_yolov8_config PRIVATE ${CMAKE_SOURCE_DIR}/include)
    target_compile_definitions(test_yolov8_config PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_test(NAME test_yolov8_config COMMAND test_yolov8_config)
    # 资产缺失统一跳过语义（T0b，见 asset_skip.h）：office 外部模型 config 缺失时
    # main 返回 77 ⇒ CTest 记 Skipped（此前同类情形是 FAILED，口径已统一）。
    set_tests_properties(test_yolov8_config PROPERTIES SKIP_RETURN_CODE 77)
endif()

# ------------------------------------------------------------------------------
# 单图过拟合测试（真实检测数据集：NDJSON→COCO 缓存 + DetectDataset 懒加载 + 密度网络）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_overfit_single_image
    SOURCES test_overfit_single_image.cpp
    DEPENDS ai_neural_network debug_test parser
)
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_overfit_single_image PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# 符号面补链（全局存在性宏口径，同 test_operators/test_trainer 等先例）：
# WHOLE_ARCHIVE opengl 触达 backend_registry 须链全部已构建后端，WIN32 需 dx12 解析
# register_backend，否则 LNK2001。此为存量链接缺口，非本轮 DSWY 改动引入。
if(WIN32)
    target_link_libraries(test_overfit_single_image PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
set_target_properties(test_overfit_single_image PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
)
add_test(NAME test_overfit_single_image COMMAND test_overfit_single_image)
# T6 收尾小修：本测试用仓库根相对路径加载真实数据集
# （tests/ai/neural_network/test_overfit_single_image.cpp:48 `examples/ai_cli/tools/res/datasets/123.ndjson`）；
# ctest 缺省 cwd=build 找不到文件而硬失败。固定 cwd=仓库根，不改任何断言/阈值。
# 写法照抄本文件 test_gpu_cpu_benchmark 条目（set_tests_properties + WORKING_DIRECTORY）。
set_tests_properties(test_overfit_single_image PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)

# ------------------------------------------------------------------------------
# 激活算子 GPU/CPU 数值对拍（最少传输/对拍/回退验证）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_activation
    SOURCES test_gpu_activation.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_activation PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_activation PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_activation PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_activation COMMAND test_gpu_activation)

# ------------------------------------------------------------------------------
# SiLU + CBS 跨后端（OpenGL/DX12）GPU/CPU 数值对拍（待验证 DX12 headless compute）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_dx12_cbs_silu
    SOURCES test_gpu_dx12_cbs_silu.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_dx12_cbs_silu PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_dx12_cbs_silu PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_dx12_cbs_silu PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_dx12_cbs_silu COMMAND test_gpu_dx12_cbs_silu)

# ------------------------------------------------------------------------------
# 池化算子 GPU/CPU 数值对拍（MaxPool/AvgPool 2x2 stride=2）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_pooling
    SOURCES test_gpu_pooling.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_pooling PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_pooling PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_pooling PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_pooling COMMAND test_gpu_pooling)

# ------------------------------------------------------------------------------
# 通用池化核 GPU/CPU 数值对拍（多种 kernel_size 3x3/5x5/7x7 + padding）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_pooling_general
    SOURCES test_gpu_pooling_general.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_pooling_general PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_pooling_general PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_pooling_general PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_pooling_general COMMAND test_gpu_pooling_general)

# ------------------------------------------------------------------------------
# 池化算子 backward GPU/CPU 梯度对拍（MaxPool + AvgPool，多种 kernel_size + padding）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_pooling_backward
    SOURCES test_gpu_pooling_backward.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_pooling_backward PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_pooling_backward PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_pooling_backward PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_pooling_backward COMMAND test_gpu_pooling_backward)

# ------------------------------------------------------------------------------
# 上采样算子 GPU/CPU 数值对拍（N1：nearest 前向 + 反向 gather 核，GL/DX12 双后端）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_upsample
    SOURCES test_gpu_upsample.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_upsample PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_upsample PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_upsample PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_upsample COMMAND test_gpu_upsample)

# ------------------------------------------------------------------------------
# Detect 头 GPU 半头路径（N2 阶段 1：全 GPU 组装 + 非全 GPU 回退 + sync 反向）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_detect_head
    SOURCES test_gpu_detect_head.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_detect_head PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_detect_head PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_detect_head PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_detect_head COMMAND test_gpu_detect_head)

# ------------------------------------------------------------------------------
# 全连接算子 GPU/CPU 数值对拍
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_dense
    SOURCES test_gpu_dense.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_dense PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_dense PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_dense PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_dense COMMAND test_gpu_dense)

# ------------------------------------------------------------------------------
# Conv+BN+SiLU 融合算子 + 自动推导对拍测试（推理融合 vs 原子链、训练路径、DAG折叠）
# 补链 GL 后端解析 GLEW 符号（compute_context_vram TU），否则 LNK2001×2 + LNK1120
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_conv_bn_silu_fusion
    SOURCES test_conv_bn_silu_fusion.cpp
    DEPENDS ai_neural_network debug_test
)
target_link_libraries(test_conv_bn_silu_fusion PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_conv_bn_silu_fusion PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_conv_bn_silu_fusion COMMAND test_conv_bn_silu_fusion)

# ------------------------------------------------------------------------------
# 批归一化算子 GPU/CPU 数值对拍
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_batch_norm
    SOURCES test_gpu_batch_norm.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_batch_norm PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_batch_norm PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_batch_norm PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_batch_norm COMMAND test_gpu_batch_norm)

# ------------------------------------------------------------------------------
# BatchNorm 推理态 GPU 核与 CPU 对拍
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_batch_norm_inference
    SOURCES test_gpu_batch_norm_inference.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_batch_norm_inference PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_batch_norm_inference PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_batch_norm_inference PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_batch_norm_inference COMMAND test_gpu_batch_norm_inference)

# ------------------------------------------------------------------------------
# P3 BN fp16 专项（方案 §5.3）：stats/forward/backward/inference ON 轨包络 +
# 1.14.31 stale 回归 ON 臂 + GPU/CPU 回退对拍 + var+eps fp32 域复现
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_batch_norm_fp16
    SOURCES test_gpu_batch_norm_fp16.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_batch_norm_fp16 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_batch_norm_fp16 PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_batch_norm_fp16 PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_batch_norm_fp16 COMMAND test_gpu_batch_norm_fp16)

# ------------------------------------------------------------------------------
# BatchNorm 训练态「批内跨样本依赖」定案测试（DX12 vs CPU，多图不学问题）
# 补链 GL 后端解析 GLEW 符号（compute_context_vram TU），否则 LNK2001×2 + LNK1120
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_bn_batch_crosssample
    SOURCES test_gpu_bn_batch_crosssample.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_bn_batch_crosssample PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_bn_batch_crosssample PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_bn_batch_crosssample PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_bn_batch_crosssample COMMAND test_gpu_bn_batch_crosssample)

# ------------------------------------------------------------------------------
# 卷积算子 GPU/CPU 数值对拍
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_conv2d
    SOURCES test_gpu_conv2d.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_conv2d PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_conv2d PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_conv2d PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_conv2d COMMAND test_gpu_conv2d)

# ------------------------------------------------------------------------------
# Conv2d GEMM 路径正确性测试（小输入朴素路径 + 大输入 GEMM 路径 + 多 batch）
# 验证 GEMM 阈值切换（IC*K*K*OH*OW > 1024）后的 GPU 输出与 CPU 一致
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_conv2d_gemm
    SOURCES test_gpu_conv2d_gemm.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_conv2d_gemm PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_conv2d_gemm PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_conv2d_gemm PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_conv2d_gemm COMMAND test_gpu_conv2d_gemm)

# ------------------------------------------------------------------------------
# Conv2d GEMM 性能基准（CPU im2col+gemm vs GPU GEMM shader，多尺寸对比）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_conv2d_benchmark
    SOURCES test_gpu_conv2d_benchmark.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_conv2d_benchmark PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_conv2d_benchmark PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_conv2d_benchmark PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_conv2d_benchmark COMMAND test_gpu_conv2d_benchmark)

# ------------------------------------------------------------------------------
#  YOLOv8 端到端测试（ConfigParser + DAGBuilder + TensorRouter + DAGTrainer + InferenceEngine）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_e2e
    SOURCES test_yolov8_e2e.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_e2e PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# RHI 全局存在性宏符号面补链（2026-10-10 口径，同 test_yolov8_config 等 8 目标先例）：
# WHOLE_ARCHIVE opengl 触达 backend_registry 须链全部已构建后端，否则 LNK2001 register_backend
if(WIN32)
    target_link_libraries(test_yolov8_e2e PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# 退出阶段间歇 AV 取证：生成 PDB 供 llvm-symbolizer 符号化崩溃帧（诊断用，可后续移除）
target_link_options(test_yolov8_e2e PRIVATE /DEBUG)
add_test(NAME test_yolov8_e2e COMMAND test_yolov8_e2e)

# ------------------------------------------------------------------------------
# YOLOv8 真实数据集训练流水线验证（NDJSON→DetectDataset→DAGBuilder→DAGTrainer→训练循环）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_real_train
    SOURCES test_yolov8_real_train.cpp
    DEPENDS ai_neural_network debug_test parser
)
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_real_train PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_real_train COMMAND test_yolov8_real_train)

# ------------------------------------------------------------------------------
# YOLOv8 整批 [B,C,H,W] 训练路径验证（Phase4：整批前向 + 标准 BN 语义 + 逐样本损失切片）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_batch_train
    SOURCES test_yolov8_batch_train.cpp
    DEPENDS ai_neural_network debug_test parser
)
# 补接线（R1 修复轮实测）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号，
# 无此链接则 LNK2001×10（同 test_operators/test_trainer 既有补线）
target_link_libraries(test_yolov8_batch_train PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10）：触达 backend_registry 须链全部已构建后端
    target_link_libraries(test_yolov8_batch_train PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_batch_train COMMAND test_yolov8_batch_train)

# ------------------------------------------------------------------------------
# 四高危算子 batch>2 样本独立性针对性测试（conv2d/batch_norm/c2f/detect_head：
# 整批 vs 逐样本质地对拍 + BN/c2f 重复样本等价断言 + 朴素 double 金标对拍）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_batch4_operator_targeted
    SOURCES test_batch4_operator_targeted.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_batch_train/test_operators）：库内 GPU 专属 TU
# （compute_context_vram）引 GLEW 符号，无此链接则 LNK2001
target_link_libraries(test_batch4_operator_targeted PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_batch4_operator_targeted COMMAND test_batch4_operator_targeted)

# ------------------------------------------------------------------------------
# 两端(CPU vs OpenGL GPU) 基准：30轮训练(时+loss) + 30轮推理(时)，真实单图数据集
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_cpu_benchmark
    SOURCES test_gpu_cpu_benchmark.cpp
    DEPENDS ai_neural_network debug_test parser rhi
)
target_link_libraries(test_gpu_cpu_benchmark PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_cpu_benchmark PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_cpu_benchmark PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_cpu_benchmark COMMAND test_gpu_cpu_benchmark)
# T10.4：本 bench 用**仓库根相对路径**加载真实数据集
# （tests/ai/neural_network/test_gpu_cpu_benchmark.cpp:69 `examples/ai_cli/tools/res/datasets/123.ndjson`）；
# ctest 缺省 cwd 是 build/tests/ai/neural_network ⇒ 找不到文件而硬失败（实测
# `NDJSON 文件不存在`）。固定 cwd=仓库根，不改任何断言/阈值。
set_tests_properties(test_gpu_cpu_benchmark PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    TIMEOUT 1800
)

# ------------------------------------------------------------------------------
# 两端(CPU vs DX12 GPU) 基准：30轮训练(时+loss) + 30轮推理(时)，真实单图数据集
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_cpu_benchmark_dx12
    SOURCES test_gpu_cpu_benchmark_dx12.cpp
    DEPENDS ai_neural_network debug_test parser rhi
)
target_link_libraries(test_gpu_cpu_benchmark_dx12 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_cpu_benchmark_dx12 PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_cpu_benchmark_dx12 PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_cpu_benchmark_dx12 COMMAND test_gpu_cpu_benchmark_dx12)
# T10.4：同上（数据集按仓库根相对路径加载，ctest 缺省 cwd 找不到）——固定 cwd=仓库根，不动断言。
set_tests_properties(test_gpu_cpu_benchmark_dx12 PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    TIMEOUT 1800
)

# ------------------------------------------------------------------------------
# 训练期显存水位+缓冲池统计逐 epoch 基线探针（GL/DX12 各 30 轮，[vram-baseline] 行）
# 补链照抄 test_gpu_cpu_benchmark 条目（含其口径）：
#   - 库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号 → WHOLE_ARCHIVE mylib_rhi_opengl
#   - RHI 全局存在性宏符号面补链（2026-10-10 口径，见 tests/rhi/CMakeLists.txt 注释段）：
#     触达 backend_registry::instance()/create 的 TU 在 WIN32 须链全部已构建后端 → dx12
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_vram_pool_baseline
    SOURCES test_vram_pool_baseline.cpp
    DEPENDS ai_neural_network debug_test parser rhi
)
target_link_libraries(test_vram_pool_baseline PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_vram_pool_baseline PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_vram_pool_baseline PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_vram_pool_baseline COMMAND test_vram_pool_baseline)

# ------------------------------------------------------------------------------
# T6-R0：epoch 周期事件强制开启分项 + batch 摊薄对照（zhizhi 10 图）
# 补链口径与 test_vram_pool_baseline 相同（WHOLE_ARCHIVE opengl + dx12 符号面）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_epoch_event_cost
    SOURCES test_epoch_event_cost.cpp
    DEPENDS ai_neural_network debug_test parser rhi
)
target_link_libraries(test_epoch_event_cost PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_epoch_event_cost PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_epoch_event_cost PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_epoch_event_cost COMMAND test_epoch_event_cost)

# ------------------------------------------------------------------------------
# ModelManager 测试（模型管理：ONNX/JSON 保存加载 + 列表/存在/删除/验证目录）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_model_manager
    SOURCES test_model_manager.cpp
    DEPENDS debug_test
)
add_test(NAME test_model_manager COMMAND test_model_manager)

# ------------------------------------------------------------------------------
# T3：class_name.txt 类别条目格式（旧纯类名兼容 + 扩展槽位/保护/kpt_shape）、
# 调色板确定性、训练写出共用构造（配方照 test_dswy_dataset）。
# 真实辣椒苗资产缺失时非资产用例照跑，全部通过则 main 返回 77 由 CTest 记为 SKIP
#（SKIP_RETURN_CODE 77，与 test_v3_pose_train 同口径，STANDARDS §4.8）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_class_entries
    SOURCES test_class_entries.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_class_entries PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_class_entries COMMAND test_class_entries)
set_tests_properties(test_class_entries PROPERTIES SKIP_RETURN_CODE 77)

# ------------------------------------------------------------------------------
# ModelManager + ModelJsonParser 集成测试（协同工作验证）
# 需要 nlohmann/json 用于 ModelJsonParser
# ------------------------------------------------------------------------------
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_model_manager_integration
        SOURCES test_model_manager_integration.cpp
        DEPENDS debug_test
    )
    target_link_libraries(test_model_manager_integration PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_model_manager_integration PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME test_model_manager_integration COMMAND test_model_manager_integration)
endif()

# ------------------------------------------------------------------------------
# GL 批次录制崩溃诊断测试（GL_INVALID_OPERATION 0x1282）
# 验证 begin_batch → dispatch → end_batch_submit 流程不崩溃
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_batch_recording
    SOURCES test_gpu_batch_recording.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_batch_recording PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_batch_recording PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_batch_recording PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_batch_recording COMMAND test_gpu_batch_recording)

# ------------------------------------------------------------------------------
# 端到端 GPU 训练验证（Dense→ReLU→Dense 完整训练循环 + GPU dispatch 验证）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_training_e2e
    SOURCES test_gpu_training_e2e.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_training_e2e PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_training_e2e PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_training_e2e PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_training_e2e COMMAND test_gpu_training_e2e)

# ------------------------------------------------------------------------------
# 布局适配器测试（LayoutAdaptorOperator：image↔sequence 转换 + 运行期布局断言）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_layout_adaptor
    SOURCES test_layout_adaptor.cpp
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_layout_adaptor COMMAND test_layout_adaptor)

# ------------------------------------------------------------------------------
# 注意力算子测试（AttentionOperator：前反向 + 数值对拍 + 布局校验）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_attention_operator
    SOURCES test_attention_operator.cpp
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_attention_operator COMMAND test_attention_operator)

# ------------------------------------------------------------------------------
# Concat + LayoutAdaptor GPU/CPU 数值对拍测试
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_concat_layout
    SOURCES test_gpu_concat_layout.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_concat_layout PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_concat_layout PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_concat_layout PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_concat_layout COMMAND test_gpu_concat_layout)

# ------------------------------------------------------------------------------
# 通道区间拷贝（_channel_slice）GPU/CPU 数值对拍测试
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_channel_slice
    SOURCES test_gpu_channel_slice.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_channel_slice PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_channel_slice PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_channel_slice PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_channel_slice COMMAND test_gpu_channel_slice)

# ------------------------------------------------------------------------------
# 逐元素相加（_elementwise_add）GPU/CPU 数值对拍测试
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_elementwise_add
    SOURCES test_gpu_elementwise_add.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_elementwise_add PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_elementwise_add PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_elementwise_add PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_elementwise_add COMMAND test_gpu_elementwise_add)

# ------------------------------------------------------------------------------
# GpuOperator::backward_gpu_tensor（GPU 张量反向，dX 不出 GPU）对拍测试
# 覆盖 conv2d / batch_norm / silu 三个叶子算子，GL 与 DX12 双夹具
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_backward_tensor
    SOURCES test_gpu_backward_tensor.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_backward_tensor PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_backward_tensor PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_backward_tensor PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_backward_tensor COMMAND test_gpu_backward_tensor)

# ------------------------------------------------------------------------------
# C2f 复合算子 GPU 驻留前向（cv1→chunk→bottleneck→cat→cv2 全链子算子委托）对拍测试
# from_cpu / from_gpu 两种输入形态 + CPU 设备回退 + sync 后 CPU backward 可用，GL 与 DX12 双夹具
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_c2f
    SOURCES test_gpu_c2f.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_c2f PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_c2f PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_c2f PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_c2f COMMAND test_gpu_c2f)

# ------------------------------------------------------------------------------
# SPPF 复合算子 GPU 驻留前向（cv1→maxpool×3→cat→cv2 全链子算子委托）对拍测试
# from_cpu 前向对拍 + 两轮 sync/CPU backward（闩锁判据）+ 非 GPU 设备行为，GL 与 DX12 双夹具
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_sppf
    SOURCES test_gpu_sppf.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_sppf PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_sppf PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_sppf PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_sppf COMMAND test_gpu_sppf)

# ------------------------------------------------------------------------------
# YOLOv8 负样本分类梯度诊断探针（cls_loss_on_negatives 开/关两模式对比）
# 复用 DAGTrainer 的 val 推理可视化落 PNG，由外部脚本做像素级量框
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_clsneg_probe
    SOURCES test_yolov8_clsneg_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_clsneg_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_yolov8_clsneg_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_clsneg_probe COMMAND test_yolov8_clsneg_probe)

# ------------------------------------------------------------------------------
# R1 批梯度均值化贯穿测试（grad÷batch：组装镜像位级 + bs=1/bs=2 同副本端到端
# + bs=1 改前基线金标回归）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_batch_grad_scale
    SOURCES test_batch_grad_scale.cpp
    DEPENDS ai_neural_network debug_test parser
)
# 补接线（同 test_yolov8_loss/test_dag_trainer）：库内 GPU 专属 TU 引 GLEW 符号
target_link_libraries(test_batch_grad_scale PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_batch_grad_scale PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_batch_grad_scale COMMAND test_batch_grad_scale)

# ------------------------------------------------------------------------------
# R2a+R2b 分配器状态贯穿测试（单次分配缓存 / evaluate 只读 /
# 跨样本身份隔离 reset_anchor_memory / 单图记忆跨步保留）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_assign_state
    SOURCES test_yolov8_assign_state.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_assign_state PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_yolov8_assign_state PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_assign_state COMMAND test_yolov8_assign_state)

# ------------------------------------------------------------------------------
# 症状2 soft 分布探针（阶段B × 多图重置对照）
# Part1：分配器直调三组对照（MULTI 每次重置+GT 交替 / SINGLE 不重置单图 /
#        POLLUTE 不重置交替=R2b 前旧行为），观测阶段B 正样本 soft 与负样本 w 分布；
# Part2：Yolov8Loss 真实 compute→gradient 链路 target 交替 40 轮，
#        验证换样本重置在生产链路里每次触发。只读诊断，不断言缺陷行为。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_soft_probe
    SOURCES test_yolov8_soft_probe.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_assign_state）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_soft_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# RHI 全局存在性宏符号面补链（2026-10-10 口径，同 test_yolov8_config 等先例）：
# WHOLE_ARCHIVE opengl 触达 backend_registry 须链全部已构建后端，否则 LNK2001 register_backend
if(WIN32)
    target_link_libraries(test_yolov8_soft_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_soft_probe COMMAND test_yolov8_soft_probe)

# ------------------------------------------------------------------------------
# 多图过拟合「解码坐标 vs GT」数值裁决探针（[VAL-VIS] 逐样本 IoU/中心偏差日志
# + val 拼图 + 4 张逐样本原尺寸 PNG）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_multivis_probe
    SOURCES test_yolov8_multivis_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_multivis_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_clsneg_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_multivis_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_multivis_probe COMMAND test_yolov8_multivis_probe)

# ------------------------------------------------------------------------------
# 双臂分配器泛化差距探针（cqglw_taa vs task_aligned，4.ndjson 原生划分
# train=2 训练 / val=2 未见图，同条件对照 [VAL-VIS] meanBestIoU 与 val_loss 曲线）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_gen_gap_probe
    SOURCES test_yolov8_gen_gap_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_gen_gap_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_multivis_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_gen_gap_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_gen_gap_probe COMMAND test_yolov8_gen_gap_probe)

# ------------------------------------------------------------------------------
# falloff_boost（R6 特性C）双臂消融探针（cqglw_taa k=1 关闭 vs 默认 k=5，
# 4.ndjson 原生划分 train=2 训练 / val=2 未见图，同条件对照 [VAL-VIS]
# meanBestIoU 与 val_loss 曲线；产物 build/_falloff_ablation/<arm>/）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_falloff_ablation
    SOURCES test_yolov8_falloff_ablation.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_falloff_ablation PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_gen_gap_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_falloff_ablation PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_falloff_ablation COMMAND test_yolov8_falloff_ablation)

# ------------------------------------------------------------------------------
# lr 放大器四臂消融探针（lr 0.01/0.005/0.0025×warmup3 + lr0.01×warmup10，
# 4.ndjson 原生划分 train=2 训练 / val=2 未见图，同条件对照 [VAL-VIS]
# meanBestIoU / val_loss / nPred / 末轮 dcy；产物 build/_lr_ablation/<arm>/）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_lr_ablation
    SOURCES test_yolov8_lr_ablation.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_lr_ablation PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_gen_gap_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_lr_ablation PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_lr_ablation COMMAND test_yolov8_lr_ablation)

# ------------------------------------------------------------------------------
# 塌缩窗口双臂细粒度探针（lr001_w3 锚臂 vs lr0005_w3 塌缩臂，epochs=60 /
# val_interval=5 共 12 个 val 点覆盖 e25-e50 窗口，4.ndjson 原生 2训2验，
# 同条件对照 [VAL-VIS] meanBestIoU / val_loss / nPred / maxConf / dcx dcy；
# 产物 build/_collapse_window/<arm>/）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_collapse_window_probe
    SOURCES test_yolov8_collapse_window_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_collapse_window_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_gen_gap_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_collapse_window_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_collapse_window_probe COMMAND test_yolov8_collapse_window_probe)

# ------------------------------------------------------------------------------
# train/val 双侧同频评估探针（lr001_w3 锚臂 vs lr0005_w3 塌缩臂，epochs=60 /
# val_interval=5 每评估点 train 2 + val 2 同批出 [VAL-VIS]，4.ndjson 原生 2训2验，
# 判塌缩瞬间 train 侧框位（dcx/dcy）是否与 val 同步跳走；
# 产物 build/_train_side/<arm>/，train 侧逐样本 PNG 名 train_epoch_N_s<idx>.png）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_train_side_probe
    SOURCES test_yolov8_train_side_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_train_side_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_gen_gap_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_train_side_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# C11 续作补链（T1 实现轮）：工作区并行 rhi 改动后 rhi_opengl 注册 TU 引
# rhi::directx12::register_backend，本目标缺 dx12 符号面无法链接——按本文件
# test_postprocess_decode 同配方补 WIN32 dx12 + vulkan 补链，仅修链接不改测试语义
if(WIN32)
    target_link_libraries(test_yolov8_train_side_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_yolov8_train_side_probe PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_yolov8_train_side_probe COMMAND test_yolov8_train_side_probe)

# ------------------------------------------------------------------------------
# C11 逐样本 PNG 落盘开关双取值钉住（vis_cfg.per_sample_dump：false 臂无
# val_epoch_N_s<idx>.png、true 臂有；缺省值断言 true，既有依赖该文件名的测试
# 口径不回退；4.ndjson 取自 examples/model/res，epochs=1 单 val 评估点，
# 产物 build/_vis_per_sample/<arm>/）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_vis_per_sample_dump
    SOURCES training/test_vis_per_sample_dump.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_vis_per_sample_dump PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_postprocess_decode 配方）：WHOLE_ARCHIVE opengl/dx12 符号面
# + if(TARGET mylib_rhi_vulkan) 补链
target_link_libraries(test_vis_per_sample_dump PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_vis_per_sample_dump PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_vis_per_sample_dump PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_vis_per_sample_dump COMMAND test_vis_per_sample_dump)
set_tests_properties(test_vis_per_sample_dump PROPERTIES TIMEOUT 300)

# ------------------------------------------------------------------------------
# 分配时刻聚合监控探针（塌缩臂 lr0005_w3 单臂 + cqglw_taa monitor_interval=5，
# 4.ndjson 原生 2训2验，[CQGLW-TAA] MONITOR 行抓 t/w_geo/锚点指纹三叉判据；
# 产物 build/_t_monitor/，console 重定向 build/_t_monitor_console.txt）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_t_monitor_probe
    SOURCES test_yolov8_t_monitor_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_t_monitor_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_gen_gap_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_t_monitor_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_t_monitor_probe COMMAND test_yolov8_t_monitor_probe)

# ------------------------------------------------------------------------------
# w_geo 死正样本分桶监控探针（apple COCO 741 图 demo 默认 run，epochs=2 /
# batch 16 / device=RHI DX12，cqglw_taa monitor_interval=5 注入；进程内捕获
# build/_wgeo_monitor_console_arm<tag>.txt，解析 [CQGLW-TAA] MONITOR 行按 num_gt 分桶
# 输出 w_geo 对照 + [WGEO-VERDICT] 定案行）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_wgeo_monitor_probe
    SOURCES test_yolov8_wgeo_monitor_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_wgeo_monitor_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_gen_gap_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_wgeo_monitor_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # device=RHI/DX12 复现关键：须链 DX12 后端（同 test_yolov8_train_attrib_probe 写法）
    target_link_libraries(test_yolov8_wgeo_monitor_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_wgeo_monitor_probe COMMAND test_yolov8_wgeo_monitor_probe)

# ------------------------------------------------------------------------------
# conf 动力学定责消融探针（三臂：base 默认 / t_raise soft_gamma=0.001+soft_floor=1
# 抬正锚 t / neg_off 关负样本 cls；cls_monitor_interval=5 [YOLO-CLS] 逐锚统计，
# 4.ndjson 原生 2训2验 lr0005_w3 60ep；产物 build/_cls_decouple/<arm>/，
# console 重定向 build/_cls_decouple_console.txt）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_cls_decouple_probe
    SOURCES test_yolov8_cls_decouple_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_cls_decouple_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_t_monitor_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_cls_decouple_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_cls_decouple_probe COMMAND test_yolov8_cls_decouple_probe)

# ------------------------------------------------------------------------------
# R1 修复验证探针（三臂：A 基线默认 / D 修复臂 pos_cls_denom=13 / C neg_off 参照；
# cls_monitor_interval=5 [YOLO-CLS] 逐锚统计，4.ndjson 原生 2训2验 lr0005_w3 150ep
# val_interval=5 30 点；产物 build/_pos_denom_fix/<arm>/，
# console 重定向 build/_pos_denom_fix_console.txt）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_pos_denom_fix_probe
    SOURCES test_yolov8_pos_denom_fix_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_pos_denom_fix_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_cls_decouple_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_pos_denom_fix_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
add_test(NAME test_yolov8_pos_denom_fix_probe COMMAND test_yolov8_pos_denom_fix_probe)

# ------------------------------------------------------------------------------
# train/eval 双路径前向+解码差异探针（塌缩臂 lr0005_w3 单臂，save_every=5 落
# e15/e20/e25 ckpt；同 ckpt 同图 F1(training)/F2(eval) 双前向 diff + Yolov8Loss
# 生产解码（probe_capture 捕获）vs yolov8_decode 双解码全量配对 diff；
# 产物 build/_te_diff/，console 重定向 build/_train_eval_diff_console.txt）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_train_eval_diff_probe
    SOURCES test_yolov8_train_eval_diff_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_train_eval_diff_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_gen_gap_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_train_eval_diff_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# RHI 全局存在性宏符号面补链（2026-10-10 口径）：opengl 须配 dx12 否则 LNK2001 register_backend
if(WIN32)
    target_link_libraries(test_yolov8_train_eval_diff_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_train_eval_diff_probe COMMAND test_yolov8_train_eval_diff_probe)

# ------------------------------------------------------------------------------
# 批可视化逐格渲染 / 拼图 offset 确定性测试（快测，不训练）
# 钉住「样本 1 的框必须落在画布右半区」→ 排除 compose_grid 坐标错位嫌疑
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_batch_visualizer
    SOURCES test_batch_visualizer.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_operators/test_trainer）：库内 GPU 专属 TU 引 GLEW 符号
target_link_libraries(test_batch_visualizer PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# 补接线（同 test_v3_batch_preview）：opengl/vulkan 后端注册符号引 DX12 register_backend
if(WIN32)
    target_link_libraries(test_batch_visualizer PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_batch_visualizer COMMAND test_batch_visualizer)

# ------------------------------------------------------------------------------
# 「多图不学」数据管线定责探针（apple COCO 741 图，TrainAttribDataset 把评估池
# 换成 train_vis 80 + val 75，device=RHI/DX12 demo 默认 run，epochs=100 /
# batch 16 / val_interval=10 / val_samples=4；smoke 短跑模式 argv[1]=smoke）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_train_attrib_probe
    SOURCES test_yolov8_train_attrib_probe.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_yolov8_train_attrib_probe PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_gen_gap_probe）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_train_attrib_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # device=RHI/DX12 复现关键：须链 DX12 后端（同 test_conv_bn_silu_fusion 写法）
    target_link_libraries(test_yolov8_train_attrib_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_train_attrib_probe COMMAND test_yolov8_train_attrib_probe)

# ------------------------------------------------------------------------------
# 多 GT 剂效应分配器测试（CQGLW_TAA vs 纯官方 task_aligned 同输入对拍：
# 分离大框/小框剂量曲线、簇内顺序偏置置换守恒、状态机阶段A/B 选样键差分、
# 训练轨迹旋转饥饿、样本身份记忆隔离、instances.json 真实几何抽检；
# DOSE/VERDICT 判读行打印，硬断言只覆盖 pos/公式金标/状态机/记忆/守恒）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_assigner_multigt_dose
    SOURCES test_assigner_multigt_dose.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_compile_definitions(test_assigner_multigt_dose PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_cqglw_taa_targeted）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_assigner_multigt_dose PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_assigner_multigt_dose PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_assigner_multigt_dose COMMAND test_assigner_multigt_dose)

# ------------------------------------------------------------------------------
# 多 GT 剂效应 Yolov8Loss 梯度剂量测试（解析梯度归一分母定位：640 合成场景
# nGT=1/2/3/5/7 三权重隔离量 box/cls/dfl 剂量曲线，A/B 四臂 neg_cls_denom/
# cls_loss_on_negatives/assigner_type 对拍，手推金标①-⑩，DOSE_LOSS/VERDICT_LOSS
# 判读行打印；硬断言只覆盖金标与曲线方向 ±5% 宽松断）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_loss_multigt_dose
    SOURCES test_yolov8_loss_multigt_dose.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_yolov8_loss_targeted）：库内 GPU 专属 TU 引 GLEW 符号
target_link_libraries(test_yolov8_loss_multigt_dose PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# RHI 全局存在性宏符号面补链（2026-10-10 口径，同 test_yolov8_config 等先例）：
# WHOLE_ARCHIVE opengl 触达 backend_registry 须链全部已构建后端，否则 LNK2001 register_backend
if(WIN32)
    target_link_libraries(test_yolov8_loss_multigt_dose PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_loss_multigt_dose COMMAND test_yolov8_loss_multigt_dose)

# ------------------------------------------------------------------------------
# CQGLW_TAA 候选池面积比只读探针（R1 size_select_gamma 预研陷阱问题）：
# 密集 25-GT 图三臂合成 pred（pathological/mixed/ideal），统计每 GT 候选池各筛选
# 阶段（center-in-GT/IoU>0/min_pos_iou/Top-K/冲突归属/贪心兜底）候选数、面积比
# ratio 与 f_γ 分布、小 GT（5 个）合理锚计数 + VERDICT 判定行；复刻实现与真实
# assign() 逐锚交叉核对；纯只读统计零行为改动，断言仅覆盖探针自身逻辑
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_cqglw_taa_cand_pool_probe
    SOURCES test_cqglw_taa_cand_pool_probe.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_cqglw_taa_targeted）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_cqglw_taa_cand_pool_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10）：触达 backend_registry::instance()
    # 的目标须链本构建全部已构建后端，否则 LNK2001 register_backend
    target_link_libraries(test_cqglw_taa_cand_pool_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_cqglw_taa_cand_pool_probe COMMAND test_cqglw_taa_cand_pool_probe)

# ------------------------------------------------------------------------------
# R1 size_select_gamma 选样键尺寸因子探针：γ=0 位级保旧（assign 逐位 + FNV 双臂
# == HEAD 实测 0xf14b8c5450fc0b08；旧金标 0x7eef06dda455951e 已预存漂移，stash 取证）、
# 阶段A/B 单调性键序翻转（1× vs 16× gt 面积）、
# topk 选中集合变化可复现、兜底行为不变（全大框池取满 + 空池兜底两臂逐位同）、
# loss 配置回环、γ=0.5×min_pos_iou/A2 交互烟雾
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_cqglw_taa_size_select_probe
    SOURCES test_cqglw_taa_size_select_probe.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_cqglw_taa_targeted）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_cqglw_taa_size_select_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10）：触达 backend_registry::instance()
    # 的目标须链本构建全部已构建后端，否则 LNK2001 register_backend
    target_link_libraries(test_cqglw_taa_size_select_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_cqglw_taa_size_select_probe COMMAND test_cqglw_taa_size_select_probe)

# ------------------------------------------------------------------------------
# fp16/fp32 转换工具 + 精度状态管道单测（P0 基础设施，纯 CPU 快测）：
# round-trip 位级/半 ulp 界 / denormal 边界 / RNE 进位 / inf·NaN /
# packed 奇偶索引与奇数长度 / size_bytes dtype 分支（fp32=旧公式等价）/
# precision_scope RAII；转换实现 = core/fp16.h 共享单源（AI/CV 禁双份）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_fp16_convert
    SOURCES test_fp16_convert.cpp
    DEPENDS ai_neural_network debug_test
)
# 补接线（同 test_cqglw_taa_targeted）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_fp16_convert PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_fp16_convert PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_fp16_convert COMMAND test_fp16_convert)

# ------------------------------------------------------------------------------
# fp16/fp32 混合精度 P1 loss scaling 单测（GradScaler 纯逻辑，纯 CPU 快测）：
# OFF 轨 S≡1 位级恒等 / 微梯度下溢抬起（fp16 round-trip 对拍）/ inf·NaN 丢步减半 /
# 连续健康翻倍与 2^24 封顶 / S=1 下限扫描保持 / max_grad_norm 语义回归
# （解除点先于 step，裁剪阈值不随 S 漂移 + 漏÷S 反臂区分力）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_grad_scaler
    SOURCES test_grad_scaler.cpp
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_grad_scaler COMMAND test_grad_scaler)

# ------------------------------------------------------------------------------
# fp16/fp32 混合精度 P2 层②测试（test_fp16_ops）：
# 组1 pick_shader 独立 name/source 断言（纯 CPU，25 组 46 变体，R6 钉死）；
# 组2 GPU 边界转换位型（upload 原始字 == CPU pack，奇数长度，§9.2⑦ 同路径）；
# 组3 逐算子 ON 对拍（silu 前/反、activation、add、pooling general、channel_slice、
#    concat 布局史（1.14.27）、upsample、conv2d 直接核/GEMM、dense；紧容差包络）；
# 组4 add 双操作数 dtype 错配响亮失败。GL 夹具全量 + DX12 夹具子集；
# 无 GPU 全部 [跳过] 保持绿（真机验证待用户口径）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_fp16_ops
    SOURCES test_fp16_ops.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_fp16_ops PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_fp16_ops PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_fp16_ops PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_fp16_ops COMMAND test_fp16_ops)

# ------------------------------------------------------------------------------
# P2-前置闸门 G-2：真实数据集终端 logits OFF vs ON 分桶对拍
# （test_fp16_lowconf_realdataset，P4 拆解计划 §4 —— 同 seed 位级同权重 + 固定索引
#  + 复刻 forward_impl_ 的 device=RHI 路由 + router.get_as_cpu 终端读口径；
#  幅值轴 5 桶同 preflight × conf 轴 4 桶，全量/小目标两个人群；
#  硬断言只覆盖数学包络 k_dot_eps + 协议自证，业务「显著偏移」判读归用户；
#  GL / DX12 各一用例，任一后端不可用按显示环境阻塞口径记录不判失败；
#  分桶表落 build/tests/Release/neural_network/p2_gate_buckets_<数据集>_<后端>.md）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_fp16_lowconf_realdataset
    SOURCES test_fp16_lowconf_realdataset.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_compile_definitions(test_fp16_lowconf_realdataset PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
# 补接线（同 test_fp16_ops）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_fp16_lowconf_realdataset PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_fp16_lowconf_realdataset PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_fp16_lowconf_realdataset COMMAND test_fp16_lowconf_realdataset)

# ------------------------------------------------------------------------------
# fp16/fp32 P4-r3 e2e 三闸（test_yolov8_fp16_e2e，P4 拆解计划 §3.2/§3.3③-层b）：
# 同进程双臂背靠背（run_arm autocast OFF/ON）+ 同 seed 位级同权重前置断言 +
# OFF-OFF 复现性地板（档A SynthDet 无参跑）+ §9.2⑤ 三闸 ⓐⓑⓒ（初值 5e-3/1e-2/2pp，
# 首轮 ×2 校准纪律）+ 附加 NaN/PR 低阈值不塌；档B apple smoke（argv[1]=apple，
# 不进默认 CTest）含探针层(b) min_pos_iou 过滤带 OFF/ON 同数据对照（测试内注册
# fp16_e2e_capture 分配器 + MONITOR 回调捕获）。
# add_test 只登记档A（无参；档B smoke 为 apple 64 图子采样 / batch4 / epochs2，
# 非全量 741——r3 实测 ~33s 双臂可跑，但仍不进默认 CTest 以免拖慢门禁）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_fp16_e2e
    SOURCES test_yolov8_fp16_e2e.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_compile_definitions(test_yolov8_fp16_e2e PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
# 补接线（同 test_fp16_ops/test_fp16_lowconf_realdataset）：库内 GPU 专属 TU
# （compute_context_vram）引 GLEW 符号
target_link_libraries(test_yolov8_fp16_e2e PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists.txt 注释段）
    target_link_libraries(test_yolov8_fp16_e2e PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_yolov8_fp16_e2e COMMAND test_yolov8_fp16_e2e)

# ------------------------------------------------------------------------------
# fp16/fp32 P5 性能 A/B（test_fp16_perf_ab，方案 §10 P5 + §9.2⑥）：路线 A
# （存储 fp16+fp32 计算）OFF vs ON——同 exe 同构建逐 rep 配对交错双臂，三项分列
# 测量（query_vram 显存 / note_batch_io 记账面 IO 字节 / 逐批行+汇总行+segment_ms
# 步耗时），预期管理按方案修复轮⑤写死（A 收益在显存/IO/带宽，禁步耗时单项否定）。
# add_test 只登记（无参=跳过绿）：性能跑超时敏感，显式 argv[1]=run 才执行
#（可选 batch=/reps=/win=W:M/backend=dx12|gl/probe-md；固定批数窗口口径：
#  epochs 恒 1、默认 batch=8 reps=3 win=5:30，计时窗=批 W+1..W+M）。
# 补链口径同 test_yolov8_fp16_e2e（GLEW 符号 + RHI 全局存在性宏 WIN32 双后端）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_fp16_perf_ab
    SOURCES test_fp16_perf_ab.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_compile_definitions(test_fp16_perf_ab PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
target_link_libraries(test_fp16_perf_ab PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏 2026-10-10，见 tests/rhi/CMakeLists.txt 注释段）
    target_link_libraries(test_fp16_perf_ab PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_fp16_perf_ab COMMAND test_fp16_perf_ab)

# ------------------------------------------------------------------------------
# CPUID AVX512-FP16 扩展矩阵探针（cpu_fp16_probe，CPU 混合精度方案 §5.5 P2-E）：
# __cpuid/__cpuidex 探测 AVX512F / AVX512_FP16 / F16C / AVX2 / FMA + xcr0 OS 支持
# 位，打印 brand/hw_threads 与 [CPUID] 矩阵行 + P2-E VERDICT 判据行（Phase 0 只读
# 探针，纯 CPU 零 GPU 依赖 ⇒ 仅 debug_test，不链 ai_neural_network/RHI）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME cpu_fp16_probe
    SOURCES cpu_fp16_probe.cpp
    DEPENDS debug_test
)
add_test(NAME cpu_fp16_probe COMMAND cpu_fp16_probe)

# ------------------------------------------------------------------------------
# P1-B merge 去深拷贝单测（test_tensor_add_inplace）：
# add_inplace vs add 位级相等 + 形状不符拒绝（同元数异形状回归锚）+ 零变异
# + TensorRouter::get_cpu_mut 谓词与 get_as_cpu CPU 分支对齐（生产 merge 分支选择）
# 依赖 ai_neural_network（tensor_router 实现）——仅 CPU 语义，不触 GPU 后端
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_tensor_add_inplace
    SOURCES test_tensor_add_inplace.cpp
    DEPENDS ai_neural_network debug_test
)
add_test(NAME test_tensor_add_inplace COMMAND test_tensor_add_inplace)
# 补接线（tensor_router → compute_context 链触达 GLEW/RHI 符号）：同
# test_dag_trainer 口径——WHOLE_ARCHIVE opengl + WIN32 dx12 符号面补链
target_link_libraries(test_tensor_add_inplace PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_tensor_add_inplace PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()

# ------------------------------------------------------------------------------
# P2-D CPU 反向缓存 half 存储单测（test_conv2d_half_cache，方案 §5.4）：
#   ① fp16 标量 pack_half2x16 vs F16C pack_half2x16_f16c 位级对拍（边界样本 +
#      生产 pack_half2x16_fast == 标量单源锁死）；
#   ② ON 轨 half 缓存 vs fp32 参考（单测直调 Conv2dOperator::forward/backward
#      绕过 GPU）：前向/dX/dB 逐位相同，仅 dW 受 col half-ulp 包络；
#   ③ OFF 轨（缺省/显式）与朴素 fp32 参考紧容差一致 + 确定性（C1 位级保旧）。
# 纯 CPU（compute_context::precision_scope 置位 fp16_storage，无 GPU 依赖）。
# 补接线：conv2d_operator/compute_context 触达 GLEW 符号（同 test_fp16_convert）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_conv2d_half_cache
    SOURCES test_conv2d_half_cache.cpp
    DEPENDS ai_neural_network debug_test
)
target_link_libraries(test_conv2d_half_cache PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    # 符号面补链口径（RHI 全局存在性宏，见 tests/rhi/CMakeLists 注释段）
    target_link_libraries(test_conv2d_half_cache PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_conv2d_half_cache COMMAND test_conv2d_half_cache)

# ------------------------------------------------------------------------------
# P2-E half 操作数 GEMM 单测（test_gemm_f16，方案 §5.5 + handoff §3 T-next-2）：
#   ① double 金标紧包络（γ_K = K·u/(1−K·u)，u=2^-24，FMA 标准误差模型；硬断言）；
#   ② native（AVX-512F vcvtph2ps 流式转换 + fp32 FMA）vs 强制回退（钩子注入）vs
#      显式 unpack+gemm_with_impl 参考——三者位级一致；
#   ③ 边界形状（1×1×1 / K<UNROLL / 全奇 / 奇 ldb 加宽 stride）+ 非法参数拒绝；
#   ⑤ gemm_mt_f16 mt vs st 位级 + 块数独立复算 + 池任务内嵌套降级不死锁。
# 纯 CPU（gemm.cpp 实现 + 线程池），无 GPU 依赖。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gemm_f16
    SOURCES test_gemm_f16.cpp
    DEPENDS debug_test ai_neural_network
)
add_test(NAME test_gemm_f16 COMMAND test_gemm_f16)

# ------------------------------------------------------------------------------
# P3-A 批预取双缓冲单测（test_batch_prefetch，方案 §6.1 + handoff §3 T-next-3）：
#   ① 预取产物 vs 同步参考堆叠逐元素位级一致（C1；含尾批 batch_count 不整除）；
#   ② 预取开两跑位级确定性；③ 边界（bs=1/单批/越界提交/未提交收割/错序/禁用态）；
#   ④ 坏批失败回退（wait_take=false ⇒ 同步兜底，同款失败语义）；
#   ⑤ env 故障回退键 MYLIB_BATCH_PREFETCH=0 门控 batch_prefetch_allowed()；
#   ⑥ e2e（CPU device，YOLOv8N 5 样本 bs=2 尾批 1 epoch）：ON 两跑 vs OFF 两跑
#      losses/learning_rates/final_loss 逐位一致 + batch_prefetch 分段键增量证据。
# 线程面：runtime::thread_pool 单例 + BatchPrefetcher（dag_trainer.h）。
# 补接线口径同 test_yolov8_batch_train（库内 GPU 专属 TU 引 GLEW 符号）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_batch_prefetch
    SOURCES test_batch_prefetch.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_link_libraries(test_batch_prefetch PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_batch_prefetch PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_batch_prefetch COMMAND test_batch_prefetch)

# ------------------------------------------------------------------------------
# P3-B 批内 TAA 前半流水单测（test_taa_pipeline，方案 §6.2 + handoff R2 §3.1）：
#   ① 流水开（env 缺省）两跑 vs 关（MYLIB_TAA_PIPELINE=0）两跑 losses/learning_rates/
#      final_loss 逐位 memcmp 一致（C1；选型 A=清洗段池化流水位级中性）；
#   ② sample 缺省路径与 two_pass 路径（loss 白名单既有键 denom_scope="batch"）都过位级门；
#   ③ nb==1（batch_size=1 零拷贝路径）ON vs OFF 零变化；
#   ④ env 故障回退键 MYLIB_TAA_PIPELINE 精确匹配 {"0","off","OFF"} 门控
#      taa_pipeline_allowed()（on/未知值不干预）；
#   ⑤ 池面降级：池任务内（in_pool_task）→ false；进程启动池未初始化 → false；
#   ⑥ e2e（CPU device，YOLOv8N 5 样本 bs=2 尾批 1 epoch）ON/OFF 全位级门。
#  线程面：runtime::thread_pool 单例 + taa_pipeline_allowed()（dag_trainer.h）。
#  补接线口径同 test_batch_prefetch（库内 GPU 专属 TU 引 GLEW 符号）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_taa_pipeline
    SOURCES test_taa_pipeline.cpp
    DEPENDS ai_neural_network debug_test parser
)
target_link_libraries(test_taa_pipeline PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_taa_pipeline PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_taa_pipeline COMMAND test_taa_pipeline)

# ==============================================================================
# V3 T1：v3 IR 与注册表契约测试（只追加，不改动上方既有 target）
# 纯 CPU 语义，链 ai_neural_network_v3（新独立库）+ debug_test，
# 无 GPU TU ⇒ 不需要 WHOLE_ARCHIVE opengl/dx12 补链。
# ==============================================================================
mylib_add_executable(
    NAME test_ir_model
    SOURCES v3/test_ir_model.cpp
    DEPENDS ai_neural_network_v3 debug_test
)
add_test(NAME test_ir_model COMMAND test_ir_model)

mylib_add_executable(
    NAME test_ir_hash
    SOURCES v3/test_ir_hash.cpp
    DEPENDS ai_neural_network_v3 debug_test
)
add_test(NAME test_ir_hash COMMAND test_ir_hash)

mylib_add_executable(
    NAME test_ir_validate
    SOURCES v3/test_ir_validate.cpp
    DEPENDS ai_neural_network_v3 debug_test
)
add_test(NAME test_ir_validate COMMAND test_ir_validate)

mylib_add_executable(
    NAME test_ir_registry
    SOURCES v3/test_ir_registry.cpp
    DEPENDS ai_neural_network_v3 debug_test
)
add_test(NAME test_ir_registry COMMAND test_ir_registry)

# ==============================================================================
# V3 T2：编译管线 + ExecPlan + 参考解释器测试（只追加，不改动上方既有 target）
# 配方（检查点决策 23）：链 ai_neural_network_v3 + ai_neural_network + debug_test；
# ai_neural_network 含 GPU TU（compute_context_vram）⇒ 按 test_parallel_inference
# 配方补 WHOLE_ARCHIVE opengl/dx12 符号面。
# ==============================================================================
mylib_add_executable(
    NAME test_compile_passes
    SOURCES v3/test_compile_passes.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_compile_passes PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_compile_passes PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_compile_passes COMMAND test_compile_passes)
set_tests_properties(test_compile_passes PROPERTIES TIMEOUT 300)

mylib_add_executable(
    NAME test_plan_repro
    SOURCES v3/test_plan_repro.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_plan_repro PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_plan_repro PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# 跨进程 plan_hash 取证：用例以本 exe 自身派生子进程（--emit-plan-hash）
target_compile_definitions(test_plan_repro PRIVATE
    SELF_EXE="$<TARGET_FILE:test_plan_repro>"
)
add_test(NAME test_plan_repro COMMAND test_plan_repro)
set_tests_properties(test_plan_repro PROPERTIES TIMEOUT 300)

mylib_add_executable(
    NAME test_interpreter_vs_v1
    SOURCES v3/test_interpreter_vs_v1.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_interpreter_vs_v1 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_interpreter_vs_v1 PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# office 配对资产（config + onnx）路径定位（只读；res/ 被 .gitignore 忽略）
target_compile_definitions(test_interpreter_vs_v1 PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_interpreter_vs_v1 COMMAND test_interpreter_vs_v1)
# @640 单帧 CPU ≈2.6s，双臂三档 + 权重装载 ⇒ 设足 TIMEOUT；
# 资产缺失返回 77 ⇒ CTest 记 Skipped（同 asset_skip.h 口径）
set_tests_properties(test_interpreter_vs_v1 PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77)

# ==============================================================================
# V3 T3：前端测试（JSON→IR / ONNX→IR 规则化展开）（只追加，不改动上方既有 target）
# 配方沿用 T2：v3 前端库 + v3 库 + ai_neural_network（含 GPU TU）⇒ 补
# WHOLE_ARCHIVE opengl/dx12 符号面；SOURCE_DIR 供宽路径资产定位与源码写盘断言。
# ==============================================================================
mylib_add_executable(
    NAME test_frontend_json
    SOURCES v3/test_frontend_json.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_frontend_json PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_frontend_json PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_definitions(test_frontend_json PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_frontend_json COMMAND test_frontend_json)
set_tests_properties(test_frontend_json PROPERTIES
    TIMEOUT 300
    SKIP_RETURN_CODE 77
)

mylib_add_executable(
    NAME test_frontend_onnx_parity
    SOURCES v3/test_frontend_onnx_parity.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_frontend_onnx_parity PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_frontend_onnx_parity PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# 官方 ONNX + 手写 JSON + 老融合 ONNX 三资产（只读；res/ 被 .gitignore 忽略）
target_compile_definitions(test_frontend_onnx_parity PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_frontend_onnx_parity COMMAND test_frontend_onnx_parity)
# 识别 + 两臂权重装载 + 导出→导入逐位对拍：官方 262 节点 ONNX，给足 TIMEOUT
set_tests_properties(test_frontend_onnx_parity PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)

mylib_add_executable(
    NAME test_frontend_onnx_failures
    SOURCES v3/test_frontend_onnx_failures.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_frontend_onnx_failures PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_frontend_onnx_failures PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_definitions(test_frontend_onnx_failures PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_frontend_onnx_failures COMMAND test_frontend_onnx_failures)
set_tests_properties(test_frontend_onnx_failures PROPERTIES TIMEOUT 300)

# ==============================================================================
# V3 T4：并行执行器测试（只追加，不改动上方既有 target）
# 配方沿用 T2/T3：执行器库 + v3 库 + ai_neural_network（含 GPU TU）⇒ 补
# WHOLE_ARCHIVE opengl/dx12 符号面；parity 需 office 资产与 SOURCE_DIR。
# ==============================================================================
mylib_add_executable(
    NAME test_executor_parity
    SOURCES v3/test_executor_parity.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_executor_parity PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_executor_parity PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_definitions(test_executor_parity PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_executor_parity COMMAND test_executor_parity)
# 7 档配置 × 4 帧 @96 + 解释器参照：设足 TIMEOUT；资产缺失 ⇒ 77
set_tests_properties(test_executor_parity PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)

mylib_add_executable(
    NAME test_executor_stress
    SOURCES v3/test_executor_stress.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_executor_stress PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_executor_stress PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_executor_stress COMMAND test_executor_stress)
# 两批 64 节点 × 3 帧（每节点 4ms 工作量）+ 解释器参照
set_tests_properties(test_executor_stress PROPERTIES TIMEOUT 600)

mylib_add_executable(
    NAME test_executor_delivery_stats
    SOURCES v3/test_executor_delivery_stats.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_executor_delivery_stats PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_executor_delivery_stats PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_executor_delivery_stats COMMAND test_executor_delivery_stats)
set_tests_properties(test_executor_delivery_stats PROPERTIES TIMEOUT 300)

# ------------------------------------------------------------------------------
# Vulkan 后端补链（T3 用户并行改动的最小补链，与 tests/rhi/CMakeLists.txt 同款口径）
# ------------------------------------------------------------------------------
# 背景：include/rhi/force_register_all.h 在 MYLIB_RHI_HAS_VULKAN 下新增
# `vulkan::register_backend()` 引用，顶层 CMakeLists 已全局定义该宏。凡触达
# backend_registry::instance()/force_register_all 且已链 rhi 后端库的目标，会由
# mylib_rhi_opengl / mylib_rhi_dx12 的注册 TU 引入 `rhi::vulkan::register_backend`
# 符号 ⇒ 未补链 mylib_rhi_vulkan 的目标 LNK2001。tests/rhi 已按 `if(TARGET
# mylib_rhi_vulkan)` 补链；本目录同款补链，**只对实际链了 rhi 后端库的目标生效**
# （保持纯追加、可重复执行：每个 CONFIGURE 只跑一次本段，不会重复追加）。
if(TARGET mylib_rhi_vulkan)
    get_property(_ai_nn_local_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_ai_nn_t IN LISTS _ai_nn_local_targets)
        get_target_property(_ai_nn_libs ${_ai_nn_t} LINK_LIBRARIES)
        if(_ai_nn_libs AND _ai_nn_libs MATCHES "mylib_rhi")
            target_link_libraries(${_ai_nn_t} PRIVATE mylib_rhi_vulkan)
        endif()
    endforeach()
endif()

# ==============================================================================
# V3 T5：多任务 head spec / v3 matcher / ONNX round-trip（只追加，不改既有 target）
# 配方沿用 T2/T3：v3 前端库 + v3 库 + ai_neural_network（含 GPU TU）⇒ 补
# WHOLE_ARCHIVE opengl/dx12 符号面；matcher 需 SOURCE_DIR 定位 office 资产。
# ==============================================================================
mylib_add_executable(
    NAME test_multitask_head_spec
    SOURCES v3/test_multitask_head_spec.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_multitask_head_spec PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_multitask_head_spec PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_multitask_head_spec PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_multitask_head_spec COMMAND test_multitask_head_spec)
set_tests_properties(test_multitask_head_spec PROPERTIES TIMEOUT 300)

mylib_add_executable(
    NAME test_frontend_onnx_matcher
    SOURCES v3/test_frontend_onnx_matcher.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_frontend_onnx_matcher PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_frontend_onnx_matcher PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_frontend_onnx_matcher PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_frontend_onnx_matcher PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_frontend_onnx_matcher COMMAND test_frontend_onnx_matcher)
set_tests_properties(test_frontend_onnx_matcher PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)

mylib_add_executable(
    NAME test_onnx_roundtrip
    SOURCES v3/test_onnx_roundtrip.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_onnx_roundtrip PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_onnx_roundtrip PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_onnx_roundtrip PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_onnx_roundtrip COMMAND test_onnx_roundtrip)
set_tests_properties(test_onnx_roundtrip PROPERTIES TIMEOUT 300)

# ==============================================================================
# V3 T6：后处理注册化 + 无状态七步管线（只追加，不改既有 target）
# 配方沿用 T2/T3/T5：v3 processors 库 + v3 库 + ai_neural_network（含 GPU TU）⇒
# 补 WHOLE_ARCHIVE opengl/dx12 符号面 + if(TARGET mylib_rhi_vulkan) 补链。
# ==============================================================================
mylib_add_executable(
    NAME test_postprocess_decode
    SOURCES v3/test_postprocess_decode.cpp
    DEPENDS ai_neural_network_v3_processors ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_postprocess_decode PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_postprocess_decode PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_postprocess_decode PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_postprocess_decode COMMAND test_postprocess_decode)
set_tests_properties(test_postprocess_decode PROPERTIES TIMEOUT 300)

mylib_add_executable(
    NAME test_postprocess_safety
    SOURCES v3/test_postprocess_safety.cpp
    DEPENDS ai_neural_network_v3_processors ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_postprocess_safety PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_postprocess_safety PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_postprocess_safety PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_postprocess_safety COMMAND test_postprocess_safety)
set_tests_properties(test_postprocess_safety PROPERTIES TIMEOUT 300)

mylib_add_executable(
    NAME test_postprocess_veto
    SOURCES v3/test_postprocess_veto.cpp
    DEPENDS ai_neural_network_v3_processors ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_postprocess_veto PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_postprocess_veto PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_postprocess_veto PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_postprocess_veto COMMAND test_postprocess_veto)
set_tests_properties(test_postprocess_veto PROPERTIES TIMEOUT 300)

# ==============================================================================
# V3 T6 第二阶段：时序状态处理器（per-stream 状态 / 生命周期 / 并发契约）—— 只追加
# 配方照抄上面 T6 第一阶段三个块：v3 processors 库 + v3 库 + ai_neural_network ⇒
# 补 WHOLE_ARCHIVE opengl/dx12 符号面 + if(TARGET mylib_rhi_vulkan) 补链。
# ==============================================================================
mylib_add_executable(
    NAME test_postprocess_temporal
    SOURCES v3/test_postprocess_temporal.cpp
    DEPENDS ai_neural_network_v3_processors ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_postprocess_temporal PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_postprocess_temporal PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_postprocess_temporal PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_postprocess_temporal COMMAND test_postprocess_temporal)
set_tests_properties(test_postprocess_temporal PROPERTIES TIMEOUT 300)# ==============================================================================
# V3 T7：训练计划 + 多输出损失编排 + CPU 收敛用例（末尾纯追加）
# 配方照抄既有 v3 块：v3 train 库 + v3 库 + ai_neural_network ⇒ 补 WHOLE_ARCHIVE
# opengl/dx12 符号面 + if(TARGET mylib_rhi_vulkan) 补链 + add_test + TIMEOUT。
# ==============================================================================
mylib_add_executable(
    NAME test_train_plan
    SOURCES v3/test_train_plan.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_train_plan PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_train_plan PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_train_plan PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_train_plan COMMAND test_train_plan)
set_tests_properties(test_train_plan PROPERTIES TIMEOUT 300)
# ==============================================================================
# V3 T8：数据层用例（解析/schema 校验 + 点级几何 + mask + 合成生成器）—— 末尾纯追加
# 配方照抄既有 v3 块：数据层库 + v3 库 + ai_neural_network ⇒ 补 WHOLE_ARCHIVE
# opengl/dx12 符号面 + if(TARGET mylib_rhi_vulkan) 补链 + add_test + TIMEOUT。
# ==============================================================================
mylib_add_executable(
    NAME test_data_parse
    SOURCES v3/test_data_parse.cpp
    DEPENDS ai_neural_network_v3_data ai_neural_network_v3_train ai_neural_network_v3
            ai_neural_network debug_test
)
target_link_libraries(test_data_parse PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_data_parse PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_data_parse PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_data_parse COMMAND test_data_parse)
set_tests_properties(test_data_parse PROPERTIES TIMEOUT 300)

mylib_add_executable(
    NAME test_data_geometry
    SOURCES v3/test_data_geometry.cpp
    DEPENDS ai_neural_network_v3_data ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_data_geometry PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_data_geometry PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_data_geometry PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_data_geometry COMMAND test_data_geometry)
set_tests_properties(test_data_geometry PROPERTIES TIMEOUT 300)
# ==============================================================================
# V3 T9 前置 D：CBS 三源权重合成用例（合成公式 / 载权打通 / 与三连的 memcmp+ULP /
# 默认关闭不改 plan 形态）—— 末尾纯追加，配方照抄既有 v3 块。
# ==============================================================================
mylib_add_executable(
    NAME test_fusion_weights
    SOURCES v3/test_fusion_weights.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_fusion_weights PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_fusion_weights PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_fusion_weights PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_fusion_weights COMMAND test_fusion_weights)
set_tests_properties(test_fusion_weights PROPERTIES TIMEOUT 300)

# ==============================================================================
# V3 T9 前置：目标适配器（全局 slot 三元组 → 本类 j=0 压缩）—— 末尾纯追加，
# 配方照抄既有 v3 块。
# ==============================================================================
mylib_add_executable(
    NAME test_target_adapter
    SOURCES v3/test_target_adapter.cpp
    DEPENDS ai_neural_network_v3_data ai_neural_network_v3_train ai_neural_network debug_test
)
add_test(NAME test_target_adapter COMMAND test_target_adapter)
set_tests_properties(test_target_adapter PROPERTIES TIMEOUT 300)

# ==============================================================================
# V3 T9 主轮：算子对拍框架（parity）——注册算子全覆盖 + 位级门 + 统一报告。
# 末尾纯追加，配方照抄既有 v3 测试块（DEPENDS + WHOLE_ARCHIVE opengl + WIN32 dx12
# + if(TARGET mylib_rhi_vulkan) 补链 + add_test + TIMEOUT）。
# ==============================================================================
mylib_add_executable(
    NAME test_op_parity_operators
    SOURCES v3/test_op_parity_operators.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_op_parity_operators PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_op_parity_operators PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_op_parity_operators PRIVATE mylib_rhi_vulkan)
endif()
# office 资产（inline_intraop 诊断档只读；缺失时该档自行跳过）
target_compile_definitions(test_op_parity_operators PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_op_parity_operators COMMAND test_op_parity_operators)
# 13 算子 × 5 执行配置 + conv 块数扫描（8 预算）+ office@160 诊断档
set_tests_properties(test_op_parity_operators PROPERTIES TIMEOUT 900)

mylib_add_executable(
    NAME test_op_parity_fusion
    SOURCES v3/test_op_parity_fusion.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_op_parity_fusion PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_op_parity_fusion PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_op_parity_fusion PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_op_parity_fusion PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_op_parity_fusion COMMAND test_op_parity_fusion)
# 合成 CBS 三档 + ONNX eps roundtrip + office 37→23 端到端（解释器/执行器各一次）
set_tests_properties(test_op_parity_fusion PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)

# ==============================================================================
# V3 T12 收口前置：多任务模型 → 单 ONNX + 外部可解析（复合算子自定义域 + 标注协议）
# 末尾纯追加，配方照抄既有 v3 块（DEPENDS + WHOLE_ARCHIVE opengl + WIN32 dx12
# + if(TARGET mylib_rhi_vulkan) 补链 + SOURCE_DIR + add_test + TIMEOUT + SKIP 77）。
# ==============================================================================
mylib_add_executable(
    NAME test_onnx_export_multitask
    SOURCES v3/test_onnx_export_multitask.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3_processors ai_neural_network_v3 ai_neural_network parser debug_test
)
target_link_libraries(test_onnx_export_multitask PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_onnx_export_multitask PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_onnx_export_multitask PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_onnx_export_multitask PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME test_onnx_export_multitask COMMAND test_onnx_export_multitask)
set_tests_properties(test_onnx_export_multitask PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)

# ==============================================================================
# T10.0 探针（只加探针代码与数据，不改生产代码）—— 末尾纯追加。
#
# 独立探针可执行文件：不进 ctest（v3/probe/CMakeLists.txt 内无 add_test）、
# 不进默认构建（目标属性 EXCLUDE_FROM_ALL，无 option、不改 CMakeCache）。
# 定向构建/运行：
#   cmake --build build --config Release --target t10_gpu_probe
#   build\bin\Release\...\t10_gpu_probe.exe
# ==============================================================================
add_subdirectory(v3/probe)

# ==============================================================================
# D1-v3：V3 无人值守验收（从 demo 迁出的测试职能）—— 末尾纯追加，不改上方既有 target。
#
# 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 D1（D1-v3 节）。
# 用户 2026-11-21 裁定：demo 回归「真 demo」（相机 + 实时显示 + 3 帧在途），原来塞在 demo
# 里的测试职能（显式 --entry/--threads/--out、逐节点 CPU 参考对拍、T5 nc=4 合成多任务
# IR + 七步后处理 + 时序计数）迁到本目标；与探针同一口径：
#   - **不进 ctest**（无 add_test），**不进默认构建**（EXCLUDE_FROM_ALL，无新增 -D/option）；
#   - 定向构建/运行：
#       cmake --build build --config Release --target test_v3_acceptance
#       build\tests\Release\neural_network\test_v3_acceptance.exe --entry onnx --threads 4
#       build\tests\Release\neural_network\test_v3_acceptance.exe --entry json
#       build\tests\Release\neural_network\test_v3_acceptance.exe --multitask --frames 3
#       build\tests\Release\neural_network\test_v3_acceptance.exe --device dx12 [--fp16]
#   - 链接配方照抄 v3/probe 的 t10_3_gpu_exec 块（DEPENDS + WHOLE_ARCHIVE opengl +
#     WIN32 dx12 + if(TARGET mylib_rhi_vulkan) + SOURCE_DIR + MSVC /bigobj）。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_acceptance
    SOURCES v3/test_v3_acceptance.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3_frontend
            ai_neural_network_v3_processors ai_neural_network_v3 ai_neural_network
            debug_test
)
set_target_properties(test_v3_acceptance PROPERTIES EXCLUDE_FROM_ALL TRUE)

target_link_libraries(test_v3_acceptance PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_acceptance PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_acceptance PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_v3_acceptance PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(test_v3_acceptance PRIVATE /bigobj)
endif()

# ==============================================================================
# T10.4：backward GPU 路由覆盖用例（历史孤儿源文件补 target）—— 末尾纯追加。
#
# `tests/ai/neural_network/test_gpu_backward_routing.cpp` 自 7e43ca32（2026-09-08）
# 起就在仓内，但从未登记过 target（`git log -S test_gpu_backward_routing -- '*CMakeLists.txt'`
# 零提交：既无 mylib_add_executable 也无 add_test）⇒ 长期是「无 target 的孤儿源」。
# T10.4 复核其依赖仍在（dag_trainer 的 backward 路由、`GpuOperator::run_gpu_backward`
# /`gpu_enabled`/`set_compute_device`、`supports_gpu`、各算子构造签名），故按有效用例
# 补 target（配方照抄邻近 test_gpu_backward_tensor：DEPENDS + WHOLE_ARCHIVE opengl +
# WIN32 dx12 + /bigobj + add_test），不新增任何 option/缓存变量。
# ==============================================================================
mylib_add_executable(
    NAME test_gpu_backward_routing
    SOURCES test_gpu_backward_routing.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_backward_routing PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_backward_routing PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_backward_routing PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_backward_routing COMMAND test_gpu_backward_routing)

# ==============================================================================
# V3 T10.4 第 2 部分：每算子 GPU 对拍 + fp16 双轨 + 回退三条遗留 + dense 反向长期回归
# （末尾纯追加；配方照邻近 test_op_parity_operators / t10_3_gpu_exec：
#  DEPENDS + WHOLE_ARCHIVE opengl + WIN32 dx12 + if(TARGET mylib_rhi_vulkan) +
#  SOURCE_DIR + /bigobj + add_test + SKIP_RETURN_CODE 77。）
#
# 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §1 G2 / §6 T10.4；
# 口径：docs/开发手册/ai/neural_network/v3/gpu_backend.md §4.2 / §4.4 / §5 / §6 / §9。
# 无 DX12 机器：进程内打印 `[SKIP] 无可用 GPU 上下文: <last_error>` 后 return 77
#（ctest SKIP_RETURN_CODE 77；与 T10.0 探针 / test_device_caps 同约定）。
# ==============================================================================
mylib_add_executable(
    NAME test_gpu_parity_ops
    SOURCES v3/test_gpu_parity_ops.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_gpu_parity_ops PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_parity_ops PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_gpu_parity_ops PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_gpu_parity_ops PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
target_compile_options(test_gpu_parity_ops PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_parity_ops COMMAND test_gpu_parity_ops)
# 13 键 × {fp32, fp16-A(, fp16-B)} 算子级 GPU 对拍 + 13 键执行器回退逐字节（~数十秒）
set_tests_properties(test_gpu_parity_ops PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)

# ------------------------------------------------------------------------------
# fp16 双轨：A 轨 fp16_legacy_fp32=true / B 轨 native override=1（显式钉轨），
# 断言两轨数值不恒等 + fp16_native_keys=={conv2d,dense} + unsupported⊇{conv_bn_silu}。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_parity_fp16
    SOURCES v3/test_gpu_parity_fp16.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_gpu_parity_fp16 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_parity_fp16 PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_gpu_parity_fp16 PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_gpu_parity_fp16 PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
target_compile_options(test_gpu_parity_fp16 PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_parity_fp16 COMMAND test_gpu_parity_fp16)
set_tests_properties(test_gpu_parity_fp16 PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)

# ------------------------------------------------------------------------------
# T10.3 三条未实测遗留：①混合计划真实回退节点逐字节 ②异常/失败降级计数实测
# ③DXC 不可用（override=0）走 legacy fp32 轨。office ONNX 资产缺失时该子档 SKIP。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_parity_fallback
    SOURCES v3/test_gpu_parity_fallback.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3_frontend
            ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_gpu_parity_fallback PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_parity_fallback PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_gpu_parity_fallback PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_gpu_parity_fallback PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
target_compile_options(test_gpu_parity_fallback PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_parity_fallback COMMAND test_gpu_parity_fallback)
# office ONNX 单帧 fp16（640 输入，37 节点）+ 混合计划 + DXC 模拟：宽 TIMEOUT
set_tests_properties(test_gpu_parity_fallback PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)

# ------------------------------------------------------------------------------
# T7-fusion-evidence（阻塞1）：DX12 GPU 整网 fused(23) vs unfused(37) 数值对拍。
# 断言口径：max_abs<=1e-3 健全性界 + 类别 argmax 模式一致（硬断言）+ 融合执行器
# vs 融合解释器位级；无 DX12 设备 ⇒ 77（SKIP，同 test_gpu_parity_fallback）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_net_fusion_parity
    SOURCES v3/test_gpu_net_fusion_parity.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3_frontend
            ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_gpu_net_fusion_parity PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_net_fusion_parity PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_gpu_net_fusion_parity PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_gpu_net_fusion_parity PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
target_compile_options(test_gpu_net_fusion_parity PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_net_fusion_parity COMMAND test_gpu_net_fusion_parity)
set_tests_properties(test_gpu_net_fusion_parity PROPERTIES
    TIMEOUT 900
    SKIP_RETURN_CODE 77
)


# ------------------------------------------------------------------------------
# DX12 dense 反向长期回归：连续 64 次反向（同一权重/输入序列），逐次 max_abs≤1e-4
# 且无单调漂移（首末误差差≤1e-5）；覆盖 fp32。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_gpu_dense_backward_dx12
    SOURCES v3/test_gpu_dense_backward_dx12.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_dense_backward_dx12 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_dense_backward_dx12 PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_gpu_dense_backward_dx12 PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_gpu_dense_backward_dx12 PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
target_compile_options(test_gpu_dense_backward_dx12 PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_dense_backward_dx12 COMMAND test_gpu_dense_backward_dx12)
set_tests_properties(test_gpu_dense_backward_dx12 PROPERTIES
    TIMEOUT 600
    SKIP_RETURN_CODE 77
)

# ==============================================================================
# V3 T2：性能调试层硬门（只追加，不改动上方既有 target）
# 配方沿用 T4 执行器用例：执行器库 + v3 库 + ai_neural_network（含 GPU TU）⇒ 补
# WHOLE_ARCHIVE opengl/dx12 符号面（缺它 LNK2001），并按本目录既有习惯补
# Vulkan（若目标存在）。
# 开关是编译期宏 MYLIB_V3_PROFILE（缺省 `_DEBUG ? 1 : 0`：Debug 构型开、Release
# 构型关；定义点在 include/mylib/debug_profile.h，profile_switch.h 只剩兼容 include）：
# **本 target 不加任何 COMPILE_DEFS**，因此本用例按构型走缺省分支 —— Release 缺省关
# （位级门 + 输出指纹），Debug 缺省开（逐算子行 / 并发度 / CSV-JSON 交叉校验）；
# 用例内 `#if MYLIB_V3_PROFILE` 两态分支兜底，两种缺省构型下都能编译并通过。
# 把该宏显式改成 0/1 重建可强制切换。
# nlohmann_json 由执行器库 PUBLIC 传递（mylib_ai_neural_network_v3_executor 已链）。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_profile_layer
    SOURCES v3/test_v3_profile_layer.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_profile_layer PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_profile_layer PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_profile_layer PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_profile_layer COMMAND test_v3_profile_layer)
# 2 帧 @96×16ch（conv 32×88×88×144）+ 调试层：几秒级；留足余量
set_tests_properties(test_v3_profile_layer PROPERTIES TIMEOUT 600)

# ==============================================================================
# V3 T7：真实 pose 端到端 / 原生 pose A 案 / 台账回归 / 作物 kp 正负实证
# —— 末尾纯追加 target，不改上方既有 target。
#
# 资产：examples/.../yolov8n-pose-关键点-框选/*.onnx、yolov8n-office/*.onnx、
#       yolov8n-office-old/*_config.json、build/t14_pose_evidence/input_letterbox_C_real.npy
#       （缺失 ⇒ 用例打印 [SKIP] 并 return 77；CMake 登记 SKIP_RETURN_CODE 77）。
# 运行：
#   cmake --build build --config Release --target test_pose_e2e
#   ctest --test-dir build -C Release -R "^test_pose_e2e$" --output-on-failure
# ==============================================================================
mylib_add_executable(
    NAME test_pose_e2e
    SOURCES v3/test_pose_e2e.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3_frontend
            ai_neural_network_v3_processors ai_neural_network_v3 ai_neural_network
            debug_test
)
target_link_libraries(test_pose_e2e PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_pose_e2e PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_pose_e2e PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_pose_e2e PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(test_pose_e2e PRIVATE /bigobj)
endif()
add_test(NAME test_pose_e2e COMMAND test_pose_e2e)
set_tests_properties(test_pose_e2e PROPERTIES
    TIMEOUT 1800
    SKIP_RETURN_CODE 77
)

# ==============================================================================
# V3 T11：CPU 侧单算子微基准热点（方案 2026-11-21-v3-executor-perf-profiling.md
# 第 6 节 T11，用户裁定 I：不做整网 A/B）
#
# 为什么不做整网 A/B：old/t7_cpu_ab/REPORT.md 的 12 个 run（每 run 173 到 304 s）
# 6 个对比值中位 1.042、区间 [0.829, 1.182] 横跨 1.0，窗口 CPU 占用 26% 到 77%，
# 结论只能写「无结论」。本目标改为单算子反复取样（秒级、同进程内完成）。
#
# 覆盖 office@640 的 37 个节点真实形状；两臂：direct（算子本体，调试层无插桩点）
# 与 session（经 v3 执行器跑单节点计划，调试层只在这里有插桩点）。
# 调试层是编译期宏（定义点在 include/mylib/debug_profile.h）⇒ 开态/关态是两次
# 构建、两个 exe；同一 exe 连跑 3 次取散度验证复现性。
#
# 本目标不设 SKIP_RETURN_CODE：不依赖 res/ 下的外部资产（形状与权重都在源码内），
# 缺资产不是它的失败模式。注册进 CTest 只为「能跑通 + 无崩溃」的自检，
# 读数判据在 docs/开发手册/ai/neural_network/v3/executor.md 第 10.4 节。
# ==============================================================================
mylib_add_executable(
    NAME bench_cpu_operator_microbench
    SOURCES bench_cpu_operator_microbench.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network debug_test
)
target_link_libraries(bench_cpu_operator_microbench PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
# 补接线（同 bench_inference_v1v2 / test_v3_profile_layer）：算子 forward 经
# compute_context 触达 GPU 符号面；WHOLE_ARCHIVE opengl 的 ensure_backends_registered
# 引本构建全部后端 register_backend，WIN32 需 dx12 才能解析。
if(WIN32)
    target_link_libraries(bench_cpu_operator_microbench PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(bench_cpu_operator_microbench PRIVATE mylib_rhi_vulkan)
endif()
# 13 轮 x 37 节点 x 2 臂 + 各 3 次预热：本机十几秒级（c2f 是唯一的百毫秒级算子），
# 留足余量给慢机与开态构建（开态每次取样多两条 steady_clock 与采样本体）。
add_test(NAME bench_cpu_operator_microbench COMMAND bench_cpu_operator_microbench)
set_tests_properties(bench_cpu_operator_microbench PROPERTIES TIMEOUT 900)

# ==============================================================================
# V3 T1：训练执行体 TrainSession（driver/pool 两层前向 + plan 反向序）—— 末尾纯追加
# 配方照抄 test_train_plan：v3 train 库（TrainSession 在 AI_NN_V3_TRAIN_SOURCES）+
# v3 库 + ai_neural_network ⇒ 补 WHOLE_ARCHIVE opengl/dx12 符号面 +
# if(TARGET mylib_rhi_vulkan) 补链 + add_test + TIMEOUT。
# ==============================================================================
mylib_add_executable(
    NAME test_train_session
    SOURCES v3/test_train_session.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_train_session PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_train_session PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_train_session PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_train_session COMMAND test_train_session)
set_tests_properties(test_train_session PROPERTIES TIMEOUT 300)
# ==============================================================================
# V3 T2：v1 语义桥（Yolov8Loss + CQGLW-TAA + batch 分母两遍协议）—— 末尾纯追加
# 配方照抄 test_train_plan/test_train_session 块：v3 train 库 + v3 库 +
# ai_neural_network（v1 损失注册表）⇒ 补 WHOLE_ARCHIVE opengl/dx12 符号面 +
# if(TARGET mylib_rhi_vulkan) 补链 + add_test + TIMEOUT；真实 det 图用例需要
# SOURCE_DIR 定位 examples/model/res 下的数据集。
# ==============================================================================
mylib_add_executable(
    NAME test_train_loss_bridge
    SOURCES v3/test_train_loss_bridge.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_compile_definitions(test_train_loss_bridge PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_train_loss_bridge PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_train_loss_bridge PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_train_loss_bridge PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_train_loss_bridge COMMAND test_train_loss_bridge)
# 真实 det 标注资产缺失统一跳过语义（见 ../asset_skip.h）：main 返回 77 ⇒ CTest 记
# Skipped（既非 Passed 也非 Failed）；资产就位时返回 0，全部用例断言照常执行。
set_tests_properties(test_train_loss_bridge PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

# ==============================================================================
# V3 T3：生产训练器（配置→IR→train 计划→TrainSession+LossBridge 编排；epoch/batch/
# LR/验证/检查点）—— 末尾纯追加。配方照抄 test_train_loss_bridge 块：v3 train 库 +
# v3 库 + ai_neural_network（v1 损失/优化器/调度器/DataLoader）⇒ 补 WHOLE_ARCHIVE
# opengl/dx12 符号面 + if(TARGET mylib_rhi_vulkan) 补链 + add_test + TIMEOUT +
# SKIP_RETURN_CODE 77（真实 det 数据集资产缺失时统一跳过语义）。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_trainer
    SOURCES v3/test_v3_trainer.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_compile_definitions(test_v3_trainer PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_v3_trainer PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_trainer PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_trainer PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_trainer COMMAND test_v3_trainer)
set_tests_properties(test_v3_trainer PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)

# ==============================================================================
# V3 T5-B：训练产物的 ONNX-only 出口（Trainer::save_onnx）——末尾纯追加。
# 配方照抄 test_v3_trainer 块，并补 ai_neural_network_v3_frontend（ONNX 导入/导出 +
# 权重回填）；产物落系统临时目录，不入库。
# ==============================================================================
mylib_add_executable(
    NAME test_trainer_onnx_export
    SOURCES v3/test_trainer_onnx_export.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3_frontend ai_neural_network_v3
            ai_neural_network debug_test
)
target_link_libraries(test_trainer_onnx_export PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_trainer_onnx_export PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_trainer_onnx_export PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_trainer_onnx_export COMMAND test_trainer_onnx_export)
set_tests_properties(test_trainer_onnx_export PROPERTIES TIMEOUT 300)
# ==============================================================================
# T6：训练路径调试层（train profile）—— 两个同源 target（宏值随统一入口）
#
# 方案 docs/compose/plans/2026-12-12-v3执行器train变体生产化.md §6 T6（C7）；
# 开关口径见 docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md §6 T2。
#
# ① test_v3_train_profile（镜像开态）：把 v3/train 的全部 7 个 TU 与本用例一起
#    编译（不链接 ai_neural_network_v3_train，否则同名符号重复），其余依赖与
#    test_trainer_onnx_export 同形。原目标级 COMPILE_DEFS MYLIB_V3_PROFILE=1 已按
#    T2 移除（C3：调试开关禁止目标级私带，ODR 混态清零）——开态改由统一 cmake
#    入口提供：cmake -S . -B build -DMYLIB_DEBUG_LAYER=ON 配置后，全局
#    -DMYLIB_V3_PROFILE=1 同时作用于本 target 与其链接的生产库（同值无分叉）；
#    入口关闭时本 target 走构型缺省（Debug 开 / Release 关，同样与生产库同值）。
#    用例内 #if MYLIB_V3_PROFILE 两态分支保证两种取值下都编得过、跑得绿，
#    并验证产物 schema 自洽、阶段/节点行数与计划/步数一致、开态与关态位级相同。
# ② test_v3_train_profile_off（生产库对照）：只编译本用例并链接生产 train 库，
#    与 ① 的差异只剩「7 个 TU 内联编译 vs 链接生产库」，宏值两者恒同；
#    打印的输出指纹 [v3-train-profile][gate] outputs fnv1a64=... 必须相同
#    （关态位级由入口关闭 + Release 构型回归，开态位级由入口开启配置回归）。
#
# 定向：
#   cmake --build build --config Release --target test_v3_train_profile test_v3_train_profile_off
#   ctest --test-dir build -C Release -R "^test_v3_train_profile" --output-on-failure
# ==============================================================================
mylib_add_executable(
    NAME test_v3_train_profile
    SOURCES v3/test_v3_train_profile.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/loss/loss.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/train_plan.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/train_runner.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/run/train_session.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/loss_bridge.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/trainer.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/train_profile.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_train_profile PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_train_profile PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_train_profile PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_train_profile COMMAND test_v3_train_profile)
set_tests_properties(test_v3_train_profile PROPERTIES TIMEOUT 300)

mylib_add_executable(
    NAME test_v3_train_profile_off
    SOURCES v3/test_v3_train_profile.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_train_profile_off PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_train_profile_off PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_train_profile_off PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_train_profile_off COMMAND test_v3_train_profile_off)
set_tests_properties(test_v3_train_profile_off PROPERTIES TIMEOUT 300)

# ==============================================================================
# T6 基线 bench：v1 CPU / v1 DX12 / v3 CPU 三臂 + X4（driver/pool）+ X6（det 拷贝）
# + D 项（v3 训练体自产 ONNX-only 模型）。协议与运行方式见源文件头。
#
# 无参运行只打印协议与提示（不进训练）⇒ 作为 CTest 登记项是秒级；真正的测量必须
# 显式带 mode（测量耗时以十分钟计，不进常规回归）：
#   build\tests\Release\neural_network\bench_train_baseline.exe v3cpu 3
# ==============================================================================
mylib_add_executable(
    NAME bench_train_baseline
    SOURCES v3/bench_train_baseline.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3_frontend ai_neural_network_v3
            ai_neural_network
)
target_link_libraries(bench_train_baseline PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(bench_train_baseline PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(bench_train_baseline PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME bench_train_baseline COMMAND bench_train_baseline)
set_tests_properties(bench_train_baseline PROPERTIES TIMEOUT 60)

# ==============================================================================
# V3 T8 一期：训练执行体的计算设备路由（DX12）—— 末尾纯追加
# 配方照抄 test_train_session 块：v3 train 库 + v3 库 + ai_neural_network ⇒ 补
# WHOLE_ARCHIVE opengl/dx12 符号面 + if(TARGET mylib_rhi_vulkan) 补链 + add_test + TIMEOUT。
# 用例在无 DX12 设备时跳过设备相关两例（打印 skip 行），CPU 缺省用例恒跑。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_train_gpu
    SOURCES v3/test_v3_train_gpu.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_train_gpu PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_train_gpu PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_train_gpu PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_train_gpu COMMAND test_v3_train_gpu)
set_tests_properties(test_v3_train_gpu PROPERTIES TIMEOUT 600)


# ==============================================================================
# V3 A1 批维栈化（2026-12-13）：支持集 × n 的参数化对拍 + 批化/逐样本 A/B +
# 回退计数 + R1 门改登记 + batch_size 3/8。末尾纯追加，配方照 test_v3_train_gpu 块。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_train_batch
    SOURCES v3/test_v3_train_batch.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_train_batch PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_train_batch PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_train_batch PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_train_batch COMMAND test_v3_train_batch)
set_tests_properties(test_v3_train_batch PROPERTIES TIMEOUT 600)

# ==============================================================================
# V3 T2 落盘（save-artifacts，2026-12-18）：产物清单断言（class_name.txt +
# <name>.onnx + _best/_final + validation/ + visualization/，无 _config.json）+
# 曲线数值与训练读数抽样一致 + 主产物导出失败确定性 V3TR1027。
# 末尾纯追加（本任务 C1 预授权的登记行），配方照 test_trainer_onnx_export 块：
# 补 ai_neural_network_v3_frontend（导出选项/报告）与 ai_neural_network_v3_processors
# （Artifacts 的 det 解码经 run/processors）。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_save_artifacts
    SOURCES v3/test_v3_save_artifacts.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3_frontend ai_neural_network_v3
            ai_neural_network_v3_processors ai_neural_network debug_test
)
target_link_libraries(test_v3_save_artifacts PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_save_artifacts PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_save_artifacts PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_save_artifacts COMMAND test_v3_save_artifacts)
set_tests_properties(test_v3_save_artifacts PROPERTIES TIMEOUT 300)

# ==============================================================================
# V3 T3 批处理打通（gpu-batch-enable，2026-12-18）：批化 vs 逐样本的 loss/梯度对拍
# （CPU 紧容差 + DX12 跨设备 5e-2 容差 + DX12 批化 vs CPU 批化紧容差），并断言
# 批节拍读数（forward_calls=1）与 RHI 批化落 CPU 的非静默记账（fwd/bwd_batch_cpu）。
# 末尾纯追加（本任务 C1 预授权的登记行），配方照 test_v3_train_gpu 块（同用 DX12
# 设备就绪跳过口径：无 DX12 时设备两例跳过，CPU 例恒跑）。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_batch_parity
    SOURCES v3/test_v3_batch_parity.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_batch_parity PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_batch_parity PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_batch_parity PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_batch_parity COMMAND test_v3_batch_parity)
set_tests_properties(test_v3_batch_parity PROPERTIES TIMEOUT 600)

# ==============================================================================
# V3 T4 批次预览（batch-preview，2026-12-18）：开关/降频语义（BatchPreviewGate
# 关态零触发、every=3 取模触发）+ 整训关态触发计数恒 0 + 开态降频计数
# == ceil(总批数/3) + MYLIB_V3_TRAIN_BATCH=0 逐样本逃生路径同口径。
# 末尾纯追加（本任务 C1 预授权的登记行），配方照 test_v3_trainer 块。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_batch_preview
    SOURCES v3/test_v3_batch_preview.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_batch_preview PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_batch_preview PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_batch_preview PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_v3_batch_preview PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_v3_batch_preview COMMAND test_v3_batch_preview)
set_tests_properties(test_v3_batch_preview PROPERTIES TIMEOUT 600)

# ==============================================================================
# V3 T5 训练提速（perf-optimize，2026-12-19）：
#   test_v3_train_cmd_epilogue —— 批尾合并读回 / 节点级命令批两项会话层优化的
#   开关开/关同源对拍（loss 与全参数梯度逐位一致 + 计数可证）。配置照 test_v3_train_gpu。
#   登记行末尾纯追加（C1 预授权），不改既有行。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_train_cmd_epilogue
    SOURCES v3/test_v3_train_cmd_epilogue.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_train_cmd_epilogue PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_train_cmd_epilogue PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_train_cmd_epilogue PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_train_cmd_epilogue COMMAND test_v3_train_cmd_epilogue)
set_tests_properties(test_v3_train_cmd_epilogue PROPERTIES TIMEOUT 600)

# ==============================================================================
# V3 T5 训练提速 bench（zhizhiworkroom 固定协议；无参只打印协议 ⇒ 秒级 CTest 登记项）
#   build\tests\Release\neural_network\bench_train_perf.exe --arms batch,persample --epochs 5
# 真实测量不入常规定时回归（TIMEOUT 仅保护无参登记项）。
# ==============================================================================
mylib_add_executable(
    NAME bench_train_perf
    SOURCES v3/bench_train_perf.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network
)
target_link_libraries(bench_train_perf PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(bench_train_perf PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(bench_train_perf PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME bench_train_perf COMMAND bench_train_perf)
set_tests_properties(bench_train_perf PROPERTIES TIMEOUT 60)

# ==============================================================================
# V3 T6 验证指标表（validation-metrics，2026-12-20）：合成用例钉住 P/R/mAP50/
# mAP50-95 的 101 点插值、IoU 0.5:0.05:0.95、最大 F1、低 conf 与空集确定性。
# 末尾纯追加，配方照 test_v3_save_artifacts 块：DEPENDS train 库 + v3 库 +
# ai_neural_network + debug_test + WHOLE_ARCHIVE opengl/dx12 + vfulkan if target。
# ==============================================================================
mylib_add_executable(
    NAME test_validation_metrics
    SOURCES v3/test_validation_metrics.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_validation_metrics PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_validation_metrics PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_validation_metrics PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_validation_metrics COMMAND test_validation_metrics)
set_tests_properties(test_validation_metrics PROPERTIES TIMEOUT 300)

# ==============================================================================
# V3 T13：训练 fp16 路线 A（存储 fp16 + 计算 fp32）——末尾纯追加。
#   精度 scope 嵌套 / CPU autocast no-op 逐位一致 / DX12 路线 A 钉住 + 对拍 /
#   GradScaler 增长与丢步。DX12 不可用的用例打印 skip 行（不依赖外部数据集）。
# 配方照 test_v3_train_gpu 块：WHOLE_ARCHIVE opengl/dx12 + vulkan if target。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_train_fp16
    SOURCES v3/test_v3_train_fp16.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network debug_test
)
target_link_libraries(test_v3_train_fp16 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_train_fp16 PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_train_fp16 PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_v3_train_fp16 COMMAND test_v3_train_fp16)
set_tests_properties(test_v3_train_fp16 PROPERTIES TIMEOUT 600)

# ==============================================================================
# T1：YOLOv8 pose 预设配置测试（yolov8_pose_presets.h）—— 末尾纯追加
# 两条 pose 预设过 ConfigParser::parse_json/validate；标准条对齐上游 yolov8-pose.yaml
# 层表，魔改条对齐 python 真源（kpt_shape=[3,3]/flip_idx=[0,1,2]/pose_head 通道）；
# MODEL_PRESETS 注册两条。无外部资产，不设 SKIP_RETURN_CODE。
# ==============================================================================
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_pose_config
        SOURCES test_pose_config.cpp
        DEPENDS ai_neural_network debug_test
    )
    target_link_libraries(test_pose_config PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
    )
    if(WIN32)
        target_link_libraries(test_pose_config PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
        )
    endif()
    target_link_libraries(test_pose_config PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_pose_config PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/examples/model
    )
    target_compile_definitions(test_pose_config PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_test(NAME test_pose_config COMMAND test_pose_config)
endif()

# ==============================================================================
# T2：pose 训练链（D8 探针 / kpt 任务入口 / kpt 损失梯度 / 辣椒苗真实数据 e2e /
# TrainRunner pose plan / pose_decode CPU↔GPU 对拍 / GPU 反向失败回退）
# 末尾纯追加，配方照 test_v3_train_gpu 块；SOURCE_DIR 供真实数据路径。依赖 parser 以
# 在 e2e 加载数据后跑 dswy_validator 全量校验。资产缺失时非资产用例照跑，全部通过则
# 返回 77 由 CTest 记为 SKIP（SKIP_RETURN_CODE 77）。
# ==============================================================================
mylib_add_executable(
    NAME test_v3_pose_train
    SOURCES v3/test_v3_pose_train.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network parser debug_test
)
target_link_libraries(test_v3_pose_train PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_v3_pose_train PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_v3_pose_train PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_v3_pose_train PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_v3_pose_train COMMAND test_v3_pose_train)
set_tests_properties(test_v3_pose_train PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)

# ==============================================================================
# T2：pose_head 复合算子 CPU 训练态反向数值梯度对拍（独立于 v3 图）
# ==============================================================================
mylib_add_executable(
    NAME test_pose_head_train
    SOURCES operators/test_pose_head_train.cpp
    DEPENDS ai_neural_network debug_test
)
target_link_libraries(test_pose_head_train PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_pose_head_train PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_pose_head_train PRIVATE mylib_rhi_vulkan)
endif()
add_test(NAME test_pose_head_train COMMAND test_pose_head_train)
set_tests_properties(test_pose_head_train PROPERTIES TIMEOUT 300)

# ==============================================================================
# T4：examples/model 联动纯逻辑（v1 pose 拒绝判定 / 调色板取色 / 关键点绘制资格 /
# V3FrameOutcome 关键点对齐 / class 条目槽位 -> pose head spec / 真实 pose 资产槽位元数据）。
# 直接编译 examples/model 的四个 helper TU（与 model 目标同一份实现，不双写逻辑）；
# 真实 pose 资产 class_name.txt 缺失时对应用例打印 [SKIP]，main 返回 77（SKIP_RETURN_CODE）。
# ==============================================================================
mylib_add_executable(
    NAME test_model_linkage
    SOURCES test_model_linkage.cpp
        ${CMAKE_SOURCE_DIR}/examples/model/pose_model_detect.cpp
        ${CMAKE_SOURCE_DIR}/examples/model/run/outcome_data.cpp
        ${CMAKE_SOURCE_DIR}/examples/model/run/visual_style.cpp
        ${CMAKE_SOURCE_DIR}/examples/model/run/pose_spec_from_entries.cpp
    DEPENDS ai_neural_network ai_neural_network_v3 parser debug_test
)
target_include_directories(test_model_linkage PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/examples/model
)
target_link_libraries(test_model_linkage PRIVATE nlohmann_json::nlohmann_json)
target_compile_definitions(test_model_linkage PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# 补接线（同 test_yolov8_config）：库内 GPU 专属 TU（compute_context_vram）引 GLEW 符号
target_link_libraries(test_model_linkage PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_model_linkage PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
add_test(NAME test_model_linkage COMMAND test_model_linkage)
set_tests_properties(test_model_linkage PROPERTIES SKIP_RETURN_CODE 77)

# ==============================================================================
# T2 修复轮（T4 质量轮必修 2）：pose_head 标准域导出 + det+kpt 双输出回读 +
# 数值对拍 + 训练 1 轮快照导出（_best / 主产物 / _final）+ 导出件 v3 前端回读前向。
# 真实 pose 资产与辣椒苗数据集缺失时对应用例 SKIP，main 返回 77（SKIP_RETURN_CODE）。
# 末尾纯追加，配方照 test_v3_pose_train 块并补 ai_neural_network_v3_frontend。
# 定向：
#   cmake --build build --config Release --target test_pose_head_export
#   ctest --test-dir build -C Release -R "^test_pose_head_export$" --output-on-failure
# ==============================================================================
mylib_add_executable(
    NAME test_pose_head_export
    SOURCES v3/test_pose_head_export.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3_frontend ai_neural_network_v3
            ai_neural_network parser debug_test
)
target_link_libraries(test_pose_head_export PRIVATE nlohmann_json::nlohmann_json)
target_link_libraries(test_pose_head_export PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_pose_head_export PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(test_pose_head_export PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(test_pose_head_export PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_pose_head_export COMMAND test_pose_head_export)
set_tests_properties(test_pose_head_export PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)

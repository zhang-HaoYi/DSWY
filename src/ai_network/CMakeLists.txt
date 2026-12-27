# ai_network 模块构建配置
# AI 神经网络编译库（分离实现）
# 
# 包含：
# - 损失函数（MSE、交叉熵、Huber 等）
# - 优化器（SGD、Adam、AdamW）
# - 网络层（全连接层）
# - 网络模型（ANN）
# - 训练可视化（OpenCV增强）
# - 高级图表（混淆矩阵、ROC、PR曲线）

add_library(dswy_ai_network STATIC
    core/loss.cpp
    core/optimizer.cpp
    core/bitmap_manager.cpp    # 位图管理器
    core/scheduler.cpp         # AI调度器
    core/dag_scheduler.cpp     # DAG执行引擎
    # layers/layer.cpp 已删除，统一使用 dense_layer
    layers/dense_layer.cpp
    layers/conv_layer.cpp      # 卷积层（从header-only拆分）
    layers/norm_layer.cpp      # 归一化层（从header-only拆分）
    layers/detect_head.cpp     # 检测头（从header-only拆分）
    models/ann_network.cpp
    api/model_io.cpp           # model_exporter 方法实现（从header-only拆分）
    api/streaming_dataset.cpp  # 流式数据集（按需加载+LRU缓存）
    api/full_trainer.cpp       # full_trainer 方法实现（从header-only拆分）
    Compatible/yolov8/yolov8_onnx_io.cpp  # YOLOv8 标准 ONNX 导出/加载（复用 parser/onnx）
    # ===================== 推理框架（黑盒加载即用） =====================
    inference/inference_result.cpp
    inference/device_selector.cpp
    inference/model_registry.cpp
    inference/inference_builder.cpp
    inference/adapters/yolo_adapter.cpp
    inference/adapters/onnx_adapter.cpp   # 标准 ONNX 通用加载适配器
)

add_library(mylib_ai_network ALIAS dswy_ai_network)
target_include_directories(dswy_ai_network
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(dswy_ai_network
    PUBLIC dswy_message dswy_rhi dswy_parser
)

# 查找 nlohmann_json
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(dswy_ai_network PUBLIC nlohmann_json::nlohmann_json)
else()
    message(STATUS "nlohmann_json 未找到，AI 网络模块可能无法正常工作")
endif()

# 查找 GLFW（GPU 后端依赖）
find_package(glfw3 QUIET)
if(glfw3_FOUND)
    target_link_libraries(dswy_ai_network PUBLIC glfw)
    target_compile_definitions(dswy_ai_network PUBLIC USE_GLFW)
endif()

# 查找 GLEW（GPU 后端核心依赖）
# 注意：必须与 ai_network_gpu 模块的条件一致
find_package(GLEW QUIET)
find_package(OpenGL QUIET)
if(GLEW_FOUND AND OpenGL_FOUND)
    target_compile_definitions(dswy_ai_network PUBLIC MYLIB_GPU_BACKEND_AVAILABLE)
    message(STATUS "AI 网络模块: GPU 后端可用 (GLEW + OpenGL)")
else()
    message(STATUS "AI 网络模块: GPU 后端不可用，仅使用 CPU 计算")
endif()

# 查找 OpenCV（训练可视化依赖）
find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(dswy_ai_network PUBLIC ${OpenCV_LIBS})
    target_compile_definitions(dswy_ai_network PUBLIC USE_OPENCV)
    message(STATUS "OpenCV found: ${OpenCV_VERSION} - 训练可视化已启用")
else()
    message(STATUS "OpenCV 未找到 - 训练可视化将使用降级模式（CSV输出）")
endif()

# 平台编译选项
mylib_set_platform_compile_options(dswy_ai_network)

# AVX2 SIMD 加速（仅 Release 模式生效，Debug 下开启可能妨碍断点调试）
# PUBLIC: 传播到所有链接 dswy_ai_network 的目标（含测试），确保 __AVX__ 宏一致
if(MYLIB_ENABLE_AVX)
    if(MSVC)
        # MSVC: /arch:AVX2 定义 __AVX__ 和 __AVX2__ 宏
        target_compile_options(dswy_ai_network PUBLIC $<$<CONFIG:Release>:/arch:AVX2>)
        target_compile_definitions(dswy_ai_network PUBLIC $<$<CONFIG:Release>:MYLIB_HAS_AVX>)
        message(STATUS "AI 网络模块: AVX2 加速已启用 (MSVC Release 模式)")
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(dswy_ai_network PUBLIC -mavx2 -mfma)
        target_compile_definitions(dswy_ai_network PUBLIC MYLIB_HAS_AVX)
        message(STATUS "AI 网络模块: AVX2+FMA 加速已启用 (GCC)")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(dswy_ai_network PUBLIC -mavx2 -mfma)
        target_compile_definitions(dswy_ai_network PUBLIC MYLIB_HAS_AVX)
        message(STATUS "AI 网络模块: AVX2+FMA 加速已启用 (Clang)")
    endif()
else()
    message(STATUS "AI 网络模块: AVX2 加速未启用，使用标量 + 缓存分块 GEMM")
endif()

# 设置编译选项
set_target_properties(dswy_ai_network PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

# 添加中文注释：导出宏定义
target_compile_definitions(dswy_ai_network
    PRIVATE MYLIB_EXPORTS
)

# Debug 下 full_trainer.cpp 等大翻译单元触发 COFF 节数限制，启用 /bigobj
if(MSVC)
    target_compile_options(dswy_ai_network PRIVATE /bigobj)
endif()
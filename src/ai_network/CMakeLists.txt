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

add_library(mylib_ai_network STATIC
    core/loss.cpp
    core/optimizer.cpp
    # layers/layer.cpp 已删除，统一使用 dense_layer
    layers/dense_layer.cpp
    layers/conv_layer.cpp      # 卷积层（从header-only拆分）
    layers/norm_layer.cpp      # 归一化层（从header-only拆分）
    models/ann_network.cpp
)

target_include_directories(mylib_ai_network
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_ai_network
    PUBLIC mylib_message mylib_rhi
)

# 查找 nlohmann_json
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_network PUBLIC nlohmann_json::nlohmann_json)
else()
    message(STATUS "nlohmann_json 未找到，AI 网络模块可能无法正常工作")
endif()

# 查找 GLFW（GPU 后端依赖）
find_package(glfw3 QUIET)
if(glfw3_FOUND)
    target_link_libraries(mylib_ai_network PUBLIC glfw)
    target_compile_definitions(mylib_ai_network PUBLIC USE_GLFW)
endif()

# 查找 GLEW（GPU 后端核心依赖）
# 注意：必须与 ai_network_gpu 模块的条件一致
find_package(GLEW QUIET)
find_package(OpenGL QUIET)
if(GLEW_FOUND AND OpenGL_FOUND)
    target_compile_definitions(mylib_ai_network PUBLIC MYLIB_GPU_BACKEND_AVAILABLE)
    message(STATUS "AI 网络模块: GPU 后端可用 (GLEW + OpenGL)")
else()
    message(STATUS "AI 网络模块: GPU 后端不可用，仅使用 CPU 计算")
endif()

# 查找 OpenCV（训练可视化依赖）
find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(mylib_ai_network PUBLIC ${OpenCV_LIBS})
    target_compile_definitions(mylib_ai_network PUBLIC USE_OPENCV)
    message(STATUS "OpenCV found: ${OpenCV_VERSION} - 训练可视化已启用")
else()
    message(STATUS "OpenCV 未找到 - 训练可视化将使用降级模式（CSV输出）")
endif()

# 设置编译选项
set_target_properties(mylib_ai_network PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

# 添加中文注释：导出宏定义
target_compile_definitions(mylib_ai_network
    PRIVATE MYLIB_EXPORTS
)
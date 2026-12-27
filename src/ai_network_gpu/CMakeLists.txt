# ai_network_gpu 模块构建配置
# AI 神经网络 GPU 计算后端（分离实现）
# 
# 功能：
# - GPU 加速矩阵运算
# - GPU 加速激活函数
# - GPU 加速卷积运算
# - 性能基准测试

# 查找 RHI 后端
find_package(OpenGL QUIET)
find_package(GLEW QUIET)

if(NOT OpenGL_FOUND OR NOT GLEW_FOUND)
    message(STATUS "AI GPU 后端: OpenGL/GLEW 未找到，跳过编译")
    return()
endif()

# 查找 GLFW
find_package(glfw3 QUIET)

add_library(dswy_ai_network_gpu STATIC
    gpu_backend.cpp
)
add_library(mylib_ai_network_gpu ALIAS dswy_ai_network_gpu)

target_include_directories(dswy_ai_network_gpu
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(dswy_ai_network_gpu
    PUBLIC dswy_message dswy_rhi dswy_ai_network
    PRIVATE OpenGL::GL GLEW::GLEW
)

# GLFW 依赖
if(glfw3_FOUND)
    target_link_libraries(dswy_ai_network_gpu PUBLIC glfw)
    target_compile_definitions(dswy_ai_network_gpu PUBLIC USE_GLFW)
endif()

# DirectX12 后端（Windows 专用）
if(WIN32)
    find_package(directx-headers QUIET)
    if(directx-headers_FOUND)
        target_link_libraries(dswy_ai_network_gpu PRIVATE Microsoft::DirectX-Headers)
    endif()
endif()

# 设置编译选项
set_target_properties(dswy_ai_network_gpu PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_compile_definitions(dswy_ai_network_gpu
    PRIVATE MYLIB_EXPORTS
    PUBLIC AI_GPU_ENABLED
)
# OpenGL 后端模块构建配置
# 提供 OpenGL 渲染后端实现
# 跨平台支持

# 查找 OpenGL
find_package(OpenGL QUIET)
if(NOT OpenGL_FOUND)
    message(STATUS "OpenGL 未找到，跳过 OpenGL 后端")
    return()
endif()

# 查找 GLEW（必需）- vcpkg 使用小写名称
find_package(GLEW QUIET)
if(NOT GLEW_FOUND)
    message(STATUS "GLEW 未找到，跳过 OpenGL 后端")
    return()
endif()

# 查找 GLFW（OpenGL 后端依赖）
find_package(glfw3 QUIET)

# OpenGL 后端库
add_library(dswy_rhi_opengl STATIC
    gl_backend_register.cpp
)
add_library(mylib_rhi_opengl ALIAS dswy_rhi_opengl)

target_include_directories(dswy_rhi_opengl
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
        $<INSTALL_INTERFACE:include>
)

# 依赖 RHI 核心接口
target_link_libraries(dswy_rhi_opengl
    PUBLIC dswy_rhi
    PRIVATE dswy_message
)

# OpenGL 库链接
target_link_libraries(dswy_rhi_opengl
    PUBLIC 
        OpenGL::GL
        GLEW::GLEW
)

# GLFW 依赖（如果可用）
if(glfw3_FOUND)
    target_link_libraries(dswy_rhi_opengl PUBLIC glfw)
    target_compile_definitions(dswy_rhi_opengl PRIVATE USE_GLFW)
endif()

# 编译定义
target_compile_definitions(dswy_rhi_opengl
    PRIVATE
        MYLIB_EXPORTS
)

# 设置属性
set_target_properties(dswy_rhi_opengl PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
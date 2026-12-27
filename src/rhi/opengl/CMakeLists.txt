# ==============================================================================
# OpenGL 后端模块构建配置（DSWY 三段结构）
# 提供 OpenGL 渲染后端注册实现（src/rhi/opengl）
# 跨平台支持
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

# 查找 OpenGL
find_package(OpenGL QUIET)
if(NOT OpenGL_FOUND)
    message(STATUS "OpenGL 未找到，跳过 OpenGL 后端")
    return()
endif()

# 查找 GLEW（必需）
find_package(GLEW QUIET)
if(NOT GLEW_FOUND)
    message(STATUS "GLEW 未找到，跳过 OpenGL 后端")
    return()
endif()

# 查找 GLFW（OpenGL 后端依赖）
find_package(glfw3 QUIET)

set(DSWY_RHI_OPENGL_SOURCES
    gl_backend_register.cpp
)

set(DSWY_RHI_OPENGL_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

set(DSWY_RHI_OPENGL_PRIVATE_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)

dswy_add_library(
    NAME rhi_opengl
    SOURCES ${DSWY_RHI_OPENGL_SOURCES}
    DEPENDS rhi message
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 MYLIB_* 回写）
# ------------------------------------------------------------------------------
set(MYLIB_RHI_OPENGL_SOURCES "${DSWY_RHI_OPENGL_SOURCES}")
set(MYLIB_RHI_OPENGL_PUBLIC_INCLUDE_DIRS "${DSWY_RHI_OPENGL_PUBLIC_INCLUDE_DIRS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
set(_DSWY_RHI_OPENGL_REAL_TARGET dswy_rhi_opengl)

target_include_directories(${_DSWY_RHI_OPENGL_REAL_TARGET}
    PUBLIC ${DSWY_RHI_OPENGL_PUBLIC_INCLUDE_DIRS}
)

target_compile_definitions(${_DSWY_RHI_OPENGL_REAL_TARGET}
    PRIVATE ${DSWY_RHI_OPENGL_PRIVATE_COMPILE_DEFS}
)

# OpenGL 库链接
target_link_libraries(${_DSWY_RHI_OPENGL_REAL_TARGET}
    PUBLIC OpenGL::GL GLEW::GLEW
)

# GLFW 依赖（如果可用）
if(glfw3_FOUND)
    target_link_libraries(${_DSWY_RHI_OPENGL_REAL_TARGET} PUBLIC glfw)
    target_compile_definitions(${_DSWY_RHI_OPENGL_REAL_TARGET} PRIVATE USE_GLFW)
endif()

set_target_properties(${_DSWY_RHI_OPENGL_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

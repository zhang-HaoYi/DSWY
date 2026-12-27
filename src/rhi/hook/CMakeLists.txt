# ==============================================================================
# rhi::hook 子库构建配置（DSWY 三段结构）
# 源目录：src/rhi/hook；头文件：include/rhi/hook
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_RHI_HOOK_SOURCES
    rhi_hook.cpp
    rhi_hook_dx12.cpp
    rhi_hook_gl.cpp
)

set(DSWY_RHI_HOOK_HEADERS
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/rhi_hook.h
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/rhi_hook_config.h
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/rhi_hook_types.h
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/dx12_present_hook.h
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/gl_present_hook.h
)

dswy_add_library(
    NAME rhi_hook
    TYPE STATIC
    SOURCES ${DSWY_RHI_HOOK_SOURCES}
    HEADERS ${DSWY_RHI_HOOK_HEADERS}
    DEPENDS rhi runtime runtime_memory runtime_registry
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 MYLIB_* 回写）
# ------------------------------------------------------------------------------
set(MYLIB_RHI_HOOK_SOURCES "${DSWY_RHI_HOOK_SOURCES}")
set(MYLIB_RHI_HOOK_HEADERS "${DSWY_RHI_HOOK_HEADERS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 依赖纪律：只依赖 rhi（backend_type / context / device / swapchain / backend_registry）
# 与 runtime 三库（线程池 + MemoryToken/BufferPool + registry），依赖保持单向。
# 开关 DSWY_RHI_HOOK_ENABLE 由 debug_config.hpp 派生（与 DSWY_RHI_DEBUG_ENABLE 同源），
# 关闭态整头为空，平台实现 TU 也整段 #if 掉（零符号、零成本）。

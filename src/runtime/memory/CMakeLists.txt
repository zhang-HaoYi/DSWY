# ==============================================================================
# 内存子模块 CMake 配置
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_MEMORY_SOURCES
    memory_allocator.cpp
    memory_token.cpp
    buffer_pool.cpp
    arena.cpp
)

mylib_add_library(
    NAME runtime_memory
    SOURCES ${DSWY_MEMORY_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory_allocator.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory_token.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/buffer_pool.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/arena.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/typed_pool.hpp
    DEPENDS id message debug
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（其他模块仍可引用 MYLIB_MEMORY_SOURCES / mylib_runtime_memory）
# ------------------------------------------------------------------------------
set(MYLIB_MEMORY_SOURCES "${DSWY_MEMORY_SOURCES}")
add_library(dswy_runtime_memory ALIAS mylib_runtime_memory)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------


# ==============================================================================
# Runtime 模块 CMake 配置
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

# Runtime 统一入口 + 线程池
set(DSWY_RUNTIME_SOURCES
    runtime.cpp
    thread_pool.cpp
    periodic_timer.cpp          # T5 反哺：周期定时采样（§4.3 定时/周期采样抽象 → runtime）
)

# 内存子模块
add_subdirectory(memory)

# 设备能力检测子模块
add_subdirectory(device)

# 通用注册表子模块
add_subdirectory(registry)

mylib_add_library(
    NAME runtime
    SOURCES ${DSWY_RUNTIME_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/runtime.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/runtime_config.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/thread_pool.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/periodic_timer.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/task_token.hpp
    DEPENDS runtime_memory runtime_device runtime_registry message
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（其他模块仍可引用 MYLIB_RUNTIME_SOURCES / mylib_runtime）
# ------------------------------------------------------------------------------
set(MYLIB_RUNTIME_SOURCES "${DSWY_RUNTIME_SOURCES}")
add_library(dswy_runtime ALIAS mylib_runtime)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------


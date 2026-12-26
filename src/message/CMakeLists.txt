# ==============================================================================
# message 模块构建配置
# 日志输出模块（基础模块，无依赖）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_MESSAGE_SOURCES
    console.cpp
    format_engine.cpp
    notification.cpp
    print.cpp
    core/message_tree.cpp
    core/message_bus.cpp
)

mylib_add_library(
    NAME message
    SOURCES ${DSWY_MESSAGE_SOURCES}
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 mylib_message 目标名与 MYLIB_MESSAGE_SOURCES）
# ------------------------------------------------------------------------------
set(MYLIB_MESSAGE_SOURCES "${DSWY_MESSAGE_SOURCES}")
add_library(dswy_message ALIAS mylib_message)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
add_subdirectory(node)

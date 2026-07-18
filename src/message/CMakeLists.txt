# ==============================================================================
# message 模块构建配置
# 日志输出模块（基础模块，无依赖）
# ==============================================================================

mylib_add_library(
    NAME message
    SOURCES
        console.cpp
        format_engine.cpp
        notification.cpp
        print.cpp
        core/message_tree.cpp
        core/message_bus.cpp
)

add_subdirectory(node)

# ==============================================================================
# AI 工具执行器模块
# 包含工具发现、虚拟环境管理、脚本执行
#
# 依赖：python（uv/venv/shell，含 communication）、file、parser（json）、message
# ==============================================================================

set(AI_TOOL_SOURCES
    tool_list.cpp
    tool_executor.cpp
    venv.cpp
)

mylib_add_library(
    NAME ai_tool
    TYPE STATIC
    DEPENDS python file parser message
    SOURCES ${AI_TOOL_SOURCES}
)

# 复制整个 res 目录到输出目录
add_custom_command(TARGET mylib_ai_tool POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res"
        "$<TARGET_FILE_DIR:mylib_ai_tool>/res"
    COMMENT "复制 AI 工具模块 内置工具 到输出目录res"
)

# ==============================================================================
# AI 工具模块测试
# 覆盖：工具发现、虚拟环境初始化、脚本执行
#
# 编译方式：
#   cmake --build build --target test_ai_tool
#   cmake --build build --target test_ai_tool --target test_ai_tool_init
#
# 可执行程序输出至 build/tests/<构建类型>/ai/tool/
# ==============================================================================

# 统一输出至 build/tests/<构建类型>/ai/tool
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/ai/tool")

# 测试：工具模块初始化（init_tool_list + venv + 依赖检查）
mylib_add_executable(
    NAME test_ai_tool_init
    SOURCES test_ai_tool_init.cpp
    DEPENDS ai_tool debug_test
)
add_test(NAME test_ai_tool_init COMMAND test_ai_tool_init)

# 测试：工具执行（ToolExecutor::execute）
mylib_add_executable(
    NAME test_ai_tool
    SOURCES test_ai_tool.cpp
    DEPENDS ai_tool debug_test
)
add_test(NAME test_ai_tool COMMAND test_ai_tool)

# 复制测试工具 res/tools/test_tool 到测试输出目录
add_custom_command(TARGET test_ai_tool POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/src/AI/tool/res/tools/test_tool"
        "$<TARGET_FILE_DIR:test_ai_tool>/res/tools/test_tool"
    COMMENT "复制 test_tool 到测试输出目录"
)
add_custom_command(TARGET test_ai_tool_init POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/src/AI/tool/res/tools/test_tool"
        "$<TARGET_FILE_DIR:test_ai_tool_init>/res/tools/test_tool"
    COMMENT "复制 test_tool 到测试输出目录（init）"
)

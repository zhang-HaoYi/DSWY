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

# exe 格式测试工具 fixture（编译产物即入口，重命名为 main.exe 后放入 res/tools/test_tool_exe）
add_executable(test_tool_exe_fixture test_tool_exe_fixture.cpp)
set_target_properties(test_tool_exe_fixture PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/exe_fixture"
)

# 各格式 fixture 复制（bat / ps1 / conflict / exe）
function(_ai_tool_copy_fixture target fixture)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_SOURCE_DIR}/src/AI/tool/res/tools/${fixture}"
            "$<TARGET_FILE_DIR:${target}>/res/tools/${fixture}"
        COMMENT "复制 ${fixture} 到测试输出目录（${target}）"
    )
endfunction()

foreach(_t test_ai_tool test_ai_tool_init)
    _ai_tool_copy_fixture(${_t} test_tool)
    _ai_tool_copy_fixture(${_t} test_tool_bat)
    _ai_tool_copy_fixture(${_t} test_tool_ps1)
    _ai_tool_copy_fixture(${_t} test_tool_conflict)
endforeach()

# exe fixture：构建后把 main.exe 复制进两个测试 exe 的 res/tools/test_tool_exe/
add_custom_command(TARGET test_tool_exe_fixture POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:test_ai_tool>/res/tools/test_tool_exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:test_tool_exe_fixture>"
        "$<TARGET_FILE_DIR:test_ai_tool>/res/tools/test_tool_exe/main.exe"
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:test_ai_tool_init>/res/tools/test_tool_exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:test_tool_exe_fixture>"
        "$<TARGET_FILE_DIR:test_ai_tool_init>/res/tools/test_tool_exe/main.exe"
    COMMENT "复制 exe fixture(main.exe) 到测试输出目录"
)
add_dependencies(test_ai_tool test_tool_exe_fixture)
add_dependencies(test_ai_tool_init test_tool_exe_fixture)

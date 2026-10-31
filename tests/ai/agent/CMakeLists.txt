# ==============================================================================
# AI 智能体模块测试（AI::agent）
# 覆盖：上下文渲染确定性、双协议脏输出矩阵、自流转轮转引擎（FakeClient 注入，
#       无网络无本地 LLM）、json_value ↔ nlohmann 桥接点唯一性
#
# 编译方式：
#   cmake --build build --config Release --target test_ai_agent
#   cmake --build build --config Release --target test_ai_agent_bridge
#
# 可执行程序输出至 build/tests/<构建类型>/ai/agent
# 注：不加入 test_ai 聚合目标（沿用 test_ai_tool 先例：聚合里全是 GPU/网络重活）
# ==============================================================================

# 统一输出至 build/tests/<构建类型>/ai/agent
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/ai/agent")

# 测试：智能体主体（context_builder + output_parser + agent_loop，FakeClient 注入）
mylib_add_executable(
    NAME test_ai_agent
    SOURCES
        test_ai_agent_main.cpp
        test_ai_agent_context.cpp
        test_ai_agent_parser.cpp
        test_ai_agent_loop.cpp
    DEPENDS ai_agent debug_test
)
add_test(NAME test_ai_agent COMMAND test_ai_agent)

# 测试：桥接点唯一性（json_value 只允许出现在 src/AI/agent/tool_bridge.cpp；
# 源码根目录经 add_test 显式传参，不依赖测试进程 CWD）
mylib_add_executable(
    NAME test_ai_agent_bridge
    SOURCES test_ai_agent_bridge.cpp
    DEPENDS debug_test
)
add_test(NAME test_ai_agent_bridge COMMAND test_ai_agent_bridge ${CMAKE_SOURCE_DIR})

# ------------------------------------------------------------------------------
# fixture 复制：只复制 bat 格式脚本工具（agent 构造期 init_tool_list 扫描 exe 旁
# res/tools；bat 非 py：不建 venv、不装依赖，扫描开销为每构造两次 cmd 子进程）。
# py 格式 fixture（test_tool 等）的 venv/pip 路径由 test_ai_tool / test_ai_tool_init
# 回归覆盖，本目录不复制，避免 agent 用例被 pip/网络拖慢或拖挂。
# ------------------------------------------------------------------------------
add_custom_command(TARGET test_ai_agent POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/src/AI/tool/res/tools/test_tool_bat"
        "$<TARGET_FILE_DIR:test_ai_agent>/res/tools/test_tool_bat"
    COMMENT "复制 test_tool_bat fixture 到 agent 测试输出目录"
)

# OpenCV DLL：agent 静态库条件链接 mylib_CV（默认感知适配器），运行期需要
# opencv_*.dll 在 exe 旁（复制口径与 examples/智能体陪伴 demo 一致；
# 用例全部注入 fake 感知适配器，不实际抓屏，DLL 只为满足进程加载）
find_package(OpenCV QUIET)
if(OpenCV_FOUND AND WIN32)
    get_filename_component(_agent_test_opencv_root "${OpenCV_DIR}/../.." ABSOLUTE)
    set(_agent_test_opencv_bin "${_agent_test_opencv_root}/bin")
    if(EXISTS "${_agent_test_opencv_bin}")
        file(GLOB _agent_test_opencv_dlls "${_agent_test_opencv_bin}/opencv_*.dll")
        foreach(_dll ${_agent_test_opencv_dlls})
            add_custom_command(TARGET test_ai_agent POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_dll}" "$<TARGET_FILE_DIR:test_ai_agent>"
                COMMENT "复制 OpenCV 运行时 DLL 到 agent 测试输出目录"
            )
        endforeach()
    endif()
endif()

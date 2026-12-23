# ==============================================================================
# AI agent 分支单元测试
# 一个源文件一个目标并注册 CTest，聚合目标 test_ai_agent
# 输出至 build/tests/<构建类型>/ai/agent
# ==============================================================================

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/ai/agent")

set(AI_AGENT_TEST_TARGETS
    test_ai_agent_config
    test_ai_agent_capability
    test_ai_agent_registry
    test_ai_agent_context
    test_ai_agent_intent
    test_ai_agent_log
)

foreach(_target ${AI_AGENT_TEST_TARGETS})
    mylib_add_simple_test(${_target} ai_agent debug_test)
endforeach()

add_custom_target(test_ai_agent DEPENDS ${AI_AGENT_TEST_TARGETS})

# 配置测试加载内置样张 JSON（CTest 工作目录为本二进制目录）
add_custom_command(TARGET test_ai_agent_config POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/res/AI/agent"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/res/AI/agent/default_agent.json"
        "${CMAKE_CURRENT_BINARY_DIR}/res/AI/agent/default_agent.json"
    COMMENT "复制内置 default_agent.json 到 agent 测试工作目录"
)

# ==============================================================================
# 消息系统测试
# 可执行程序统一输出至 build/tests/<构建类型>/message
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/message
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/message")

mylib_add_simple_test(test_message      message)
mylib_add_simple_test(test_message_fmt  message)

# message 进阶测试（依赖 message_node 时启用）
if(TARGET mylib_message_node)
    mylib_add_simple_test(test_message_node message_node)

    mylib_add_executable(
        NAME test_message_bus
        SOURCES test_message_bus.cpp
        DEPENDS message_node
    )
    add_test(NAME test_message_bus COMMAND test_message_bus)
endif()

mylib_add_executable(
    NAME test_message_comprehensive
    SOURCES test_message_comprehensive.cpp
    DEPENDS message
)
target_compile_options(test_message_comprehensive PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
if(TARGET mylib_message_node)
    target_link_libraries(test_message_comprehensive PRIVATE mylib_message_node)
    target_compile_definitions(test_message_comprehensive PRIVATE MYLIB_NODE_ENABLED)
endif()
add_test(NAME test_message_comprehensive COMMAND test_message_comprehensive)

# ------------------------------------------------------------------------------
# T5 反哺增量：§4.4 分片/重组 + 类型化载荷双轨 + 周期定时器单测
# （方案 C1 允许 tests/** 最小增量；不改动上面任何既有目标）
# ------------------------------------------------------------------------------
if(TARGET mylib_message_node)
    mylib_add_executable(
        NAME test_message_fragment
        SOURCES test_message_fragment.cpp
        DEPENDS message_node
    )
    target_link_libraries(test_message_fragment PRIVATE mylib_runtime)
    target_compile_definitions(test_message_fragment PRIVATE MYLIB_NODE_ENABLED)
    add_test(NAME test_message_fragment COMMAND test_message_fragment)

    # T10 set_multicast_interface 行为钉子单测（debug::test 框架）
    mylib_add_executable(
        NAME test_udp_mcast_transport
        SOURCES test_udp_mcast_transport.cpp
        DEPENDS message_node debug_test network
    )
    target_link_libraries(test_udp_mcast_transport PRIVATE mylib_runtime)
    target_compile_definitions(test_udp_mcast_transport PRIVATE MYLIB_NODE_ENABLED)
    add_test(NAME test_udp_mcast_transport COMMAND test_udp_mcast_transport)
endif()

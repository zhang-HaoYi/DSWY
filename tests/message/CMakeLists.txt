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

    # T1 发送链加固：并发 publish 的 seq 原子安全、SO_SNDTIMEO、shutdown 与发送竞态
    mylib_add_executable(
        NAME test_udp_mcast_concurrency
        SOURCES test_udp_mcast_concurrency.cpp
        DEPENDS message_node debug_test network
    )
    target_link_libraries(test_udp_mcast_concurrency PRIVATE mylib_runtime)
    target_compile_definitions(test_udp_mcast_concurrency PRIVATE MYLIB_NODE_ENABLED)
    add_test(NAME test_udp_mcast_concurrency COMMAND test_udp_mcast_concurrency)
endif()

# T2B：Robot Control image_msg codec=0/1 载荷序列化往返单测（示例侧头，仅依赖 message/debug_test）
mylib_add_executable(
    NAME test_robot_image_codec
    SOURCES test_robot_image_codec.cpp
    DEPENDS message debug_test
)
target_include_directories(test_robot_image_codec PRIVATE
    "${CMAKE_SOURCE_DIR}/examples/Robot Control/src"
)
add_test(NAME test_robot_image_codec COMMAND test_robot_image_codec)

# T5：仿 ROS 动态节点绑定、节点发现、format mismatch 弹窗与 codec=0/1 解码单测
mylib_add_executable(
    NAME test_robot_dynamic_binding
    SOURCES test_robot_dynamic_binding.cpp "${CMAKE_SOURCE_DIR}/src/UI/rhi/stb_impl.cpp"
    DEPENDS message_node debug_test network
)
target_include_directories(test_robot_dynamic_binding PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/examples/Robot Control/src"
)
target_link_libraries(test_robot_dynamic_binding PRIVATE mylib_runtime)
target_compile_definitions(test_robot_dynamic_binding PRIVATE MYLIB_NODE_ENABLED SDL_MAIN_HANDLED)
add_test(NAME test_robot_dynamic_binding COMMAND test_robot_dynamic_binding)

# T2B：Python 侧双路 RGB 择一与来自 node_main.py 的分发/配对逻辑单测（unittest）
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME test_robot_dual_rgb
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_robot_dual_rgb.py")
endif()

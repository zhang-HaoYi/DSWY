# ==============================================================================
# 消息系统测试
# 可执行程序统一输出至 build/tests/<构建类型>/message
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# 聚合目标 test_message（STANDARDS §4.6）覆盖本目录全部测试产物；
# 源 test_message.cpp 的目标命名为 test_message_basic，避免占用聚合目标名。
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（CTest 环境变量键保持 MYLIB_* 回退兼容）
# ------------------------------------------------------------------------------
# 本目录 CTest 未设置环境变量；运行期诊断键由 debug 统合层统一声明为
# DSWY_* 规范名，并保留 MYLIB_* 旧键回退（见 include/debug/debug_config.hpp）。

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/message")

set(_DSWY_MESSAGE_ALL_TEST_TARGETS)

dswy_add_executable(
    NAME test_message_basic
    SOURCES test_message.cpp
    DEPENDS message
)
add_test(NAME test_message_basic COMMAND test_message_basic)
list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_message_basic)

dswy_add_simple_test(test_message_fmt  message)
list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_message_fmt)

# message 进阶测试（依赖 message_node 时启用；DSWY_NODE_ENABLED 由统合层
# 依据 TARGET dswy_message_node 派生）
if(DSWY_NODE_ENABLED)
    dswy_add_simple_test(test_message_node message_node)
    list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_message_node)

    dswy_add_executable(
        NAME test_message_bus
        SOURCES test_message_bus.cpp
        DEPENDS message_node
    )
    add_test(NAME test_message_bus COMMAND test_message_bus)
    list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_message_bus)
endif()

dswy_add_executable(
    NAME test_message_comprehensive
    SOURCES test_message_comprehensive.cpp
    DEPENDS message
)
target_compile_options(test_message_comprehensive PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
if(DSWY_NODE_ENABLED)
    target_link_libraries(test_message_comprehensive PRIVATE dswy_message_node)
    target_compile_definitions(test_message_comprehensive PRIVATE DSWY_NODE_ENABLED)
endif()
add_test(NAME test_message_comprehensive COMMAND test_message_comprehensive)
# 按设计含 LOG_TEST_DURATION_SEC(60) + STRESS_TEST_DURATION_SEC(300) 长时用例，单独放宽超时
set_tests_properties(test_message_comprehensive PROPERTIES TIMEOUT 480 LABELS long)
list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_message_comprehensive)

# ------------------------------------------------------------------------------
# T5 反哺增量：§4.4 分片/重组 + 类型化载荷双轨 + 周期定时器单测
# （方案 C1 允许 tests/** 最小增量；不改动上面任何既有目标）
# ------------------------------------------------------------------------------
if(DSWY_NODE_ENABLED)
    dswy_add_executable(
        NAME test_message_fragment
        SOURCES test_message_fragment.cpp
        DEPENDS message_node
    )
    target_link_libraries(test_message_fragment PRIVATE dswy_runtime)
    target_compile_definitions(test_message_fragment PRIVATE DSWY_NODE_ENABLED)
    add_test(NAME test_message_fragment COMMAND test_message_fragment)
    list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_message_fragment)

    # T10 set_multicast_interface 行为钉子单测（debug::test 框架）
    dswy_add_executable(
        NAME test_udp_mcast_transport
        SOURCES test_udp_mcast_transport.cpp
        DEPENDS message_node debug_test network
    )
    target_link_libraries(test_udp_mcast_transport PRIVATE dswy_runtime)
    target_compile_definitions(test_udp_mcast_transport PRIVATE DSWY_NODE_ENABLED)
    add_test(NAME test_udp_mcast_transport COMMAND test_udp_mcast_transport)
    list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_udp_mcast_transport)

    # T1 发送链加固：并发 publish 的 seq 原子安全、SO_SNDTIMEO、shutdown 与发送竞态
    dswy_add_executable(
        NAME test_udp_mcast_concurrency
        SOURCES test_udp_mcast_concurrency.cpp
        DEPENDS message_node debug_test network
    )
    target_link_libraries(test_udp_mcast_concurrency PRIVATE dswy_runtime)
    target_compile_definitions(test_udp_mcast_concurrency PRIVATE DSWY_NODE_ENABLED)
    add_test(NAME test_udp_mcast_concurrency COMMAND test_udp_mcast_concurrency)
    list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_udp_mcast_concurrency)
endif()

# T2B：Robot Control image_msg codec=0/1 载荷序列化往返单测（示例侧头，仅依赖 message/debug_test）
dswy_add_executable(
    NAME test_robot_image_codec
    SOURCES test_robot_image_codec.cpp
    DEPENDS message debug_test
)
target_include_directories(test_robot_image_codec PRIVATE
    "${CMAKE_SOURCE_DIR}/examples/Robot Control/src"
)
add_test(NAME test_robot_image_codec COMMAND test_robot_image_codec)
list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_robot_image_codec)

# T5：仿 ROS 动态节点绑定、节点发现、format mismatch 弹窗与 codec=0/1 解码单测
dswy_add_executable(
    NAME test_robot_dynamic_binding
    SOURCES test_robot_dynamic_binding.cpp "${CMAKE_SOURCE_DIR}/src/UI/rhi/stb_impl.cpp"
    DEPENDS message_node debug_test network
)
target_include_directories(test_robot_dynamic_binding PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/examples/Robot Control/src"
)
target_link_libraries(test_robot_dynamic_binding PRIVATE dswy_runtime)
target_compile_definitions(test_robot_dynamic_binding PRIVATE DSWY_NODE_ENABLED SDL_MAIN_HANDLED)
add_test(NAME test_robot_dynamic_binding COMMAND test_robot_dynamic_binding)
list(APPEND _DSWY_MESSAGE_ALL_TEST_TARGETS test_robot_dynamic_binding)

# T2B：Python 侧双路 RGB 择一与来自 node_main.py 的分发/配对逻辑单测（unittest）
# Python 用例仅经 CTest 注册，无构建产物，不列入聚合目标的 DEPENDS。
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME test_robot_dual_rgb
             COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_robot_dual_rgb.py")
endif()

# test_message 聚合目标（STANDARDS §4.6）：message 模块总编译目标
list(LENGTH _DSWY_MESSAGE_ALL_TEST_TARGETS _DSWY_MESSAGE_ALL_TEST_TARGETS_LEN)
if(_DSWY_MESSAGE_ALL_TEST_TARGETS_LEN EQUAL 0)
    message(WARNING "tests/message: _DSWY_MESSAGE_ALL_TEST_TARGETS 为空，聚合目标 test_message 未创建")
else()
    add_custom_target(test_message DEPENDS ${_DSWY_MESSAGE_ALL_TEST_TARGETS})
    message(STATUS "tests/message: 聚合目标 test_message 覆盖 ${_DSWY_MESSAGE_ALL_TEST_TARGETS_LEN} 个测试目标")
endif()
unset(_DSWY_MESSAGE_ALL_TEST_TARGETS_LEN)

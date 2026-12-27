# ==============================================================================
# network 模块测试（STANDARDS §4.3/§4.5/§4.6）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# 输出 build/tests/<Release|Debug>/network/<目标名>.exe；
# test_network 为模块级总编译目标，聚合 tests/network 下全部产物。
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_NETWORK_TEST_OUTPUT_DIR "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/network")
set(DSWY_NETWORK_TEST_TARGETS "")

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 MYLIB_* 旧入口逐位不变）
# ------------------------------------------------------------------------------
set(MYLIB_NETWORK_TEST_OUTPUT_DIR "${DSWY_NETWORK_TEST_OUTPUT_DIR}")
set(MYLIB_NETWORK_TEST_TARGETS "")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${DSWY_NETWORK_TEST_OUTPUT_DIR}")

# 网络基础与压力测试（原 test_network 单测，改名以让位聚合目标 test_network）
mylib_add_simple_test(test_network_entry network)
list(APPEND DSWY_NETWORK_TEST_TARGETS test_network_entry)
list(APPEND MYLIB_NETWORK_TEST_TARGETS test_network_entry)

# HTTP API 与集成测试
mylib_add_simple_test(test_network_api network)
list(APPEND DSWY_NETWORK_TEST_TARGETS test_network_api)
list(APPEND MYLIB_NETWORK_TEST_TARGETS test_network_api)

# HTTP 服务器流式响应回归
mylib_add_executable(
    NAME test_http_server_stream
    SOURCES test_http_server_stream.cpp
    DEPENDS network debug_test message
)
add_test(NAME test_http_server_stream COMMAND test_http_server_stream)
list(APPEND DSWY_NETWORK_TEST_TARGETS test_http_server_stream)
list(APPEND MYLIB_NETWORK_TEST_TARGETS test_http_server_stream)

# SSL 逐帧日志门控测试：get/set、懒求值、两态输出（debug::test 框架）
mylib_add_executable(
    NAME test_ssl_frame_log
    SOURCES test_ssl_frame_log.cpp
    DEPENDS network debug_test message
)
add_test(NAME test_ssl_frame_log COMMAND test_ssl_frame_log)
list(APPEND DSWY_NETWORK_TEST_TARGETS test_ssl_frame_log)
list(APPEND MYLIB_NETWORK_TEST_TARGETS test_ssl_frame_log)

# 网络层超时分离回归
mylib_add_executable(
    NAME test_network_timeout_split
    SOURCES test_network_timeout_split.cpp
    DEPENDS network debug_test message
)
add_test(NAME test_network_timeout_split COMMAND test_network_timeout_split)
list(APPEND DSWY_NETWORK_TEST_TARGETS test_network_timeout_split)
list(APPEND MYLIB_NETWORK_TEST_TARGETS test_network_timeout_split)

# test_network 聚合目标（STANDARDS §4.6）：network 模块总编译目标
add_custom_target(test_network DEPENDS ${DSWY_NETWORK_TEST_TARGETS})
message(STATUS "[DSWY][network] 聚合目标 test_network 覆盖 ${DSWY_NETWORK_TEST_TARGETS} 共 5 个测试目标")


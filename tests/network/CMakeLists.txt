# ==============================================================================
# 网络库测试
# 可执行程序统一输出至 build/tests/<构建类型>/network
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/network
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/network")

mylib_add_simple_test(test_network        network)
mylib_add_simple_test(test_network_api    network)
mylib_add_executable(
    NAME test_http_server_stream
    SOURCES test_http_server_stream.cpp
    DEPENDS network debug_test message
)
add_test(NAME test_http_server_stream COMMAND test_http_server_stream)
mylib_add_simple_test(test_ssl_connect    network)

# SSL 逐帧日志门控测试：get/set、懒求值、两态输出（debug::test 框架）
mylib_add_executable(
    NAME test_ssl_frame_log
    SOURCES test_ssl_frame_log.cpp
    DEPENDS network debug_test message
)
add_test(NAME test_ssl_frame_log COMMAND test_ssl_frame_log)

# T10 网络层超时分离反哺回归
mylib_add_executable(
    NAME test_network_timeout_split
    SOURCES test_network_timeout_split.cpp
    DEPENDS network debug_test message
)
add_test(NAME test_network_timeout_split COMMAND test_network_timeout_split)

# httplib 对照测试（仅当依赖可用时编译）
if(httplib_FOUND)
    mylib_add_executable(
        NAME test_httplib_direct
        SOURCES test_httplib_direct.cpp
        EXTERNAL_DEPS httplib
    )
    target_compile_options(test_httplib_direct PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W3>)
    add_test(NAME test_httplib_direct COMMAND test_httplib_direct)
endif()

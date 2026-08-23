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
mylib_add_simple_test(test_ssl_connect    network)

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

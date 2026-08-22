# ==============================================================================
# 网络库测试
# 可执行程序统一输出至 tests/release/network
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 tests/release/network
# ------------------------------------------------------------------------------
foreach(_cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_SOURCE_DIR}/tests/release/network")
endforeach()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tests/release/network")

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

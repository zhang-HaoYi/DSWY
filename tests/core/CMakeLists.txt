# ==============================================================================
# 基础模块测试（config/argparse/id/file 等轻量模块）
# 可执行程序统一输出至 tests/release/core
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 tests/release/core
# ------------------------------------------------------------------------------
foreach(_cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_SOURCE_DIR}/tests/release/core")
endforeach()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tests/release/core")

mylib_add_simple_test(test_config       config)
mylib_add_simple_test(test_argparse     argparse debug_test)
mylib_add_simple_test(test_id           id)
mylib_add_simple_test(test_file         file debug_test)

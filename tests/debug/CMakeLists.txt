# ==============================================================================
# debug 分支测试（T1：debug 层测试层级补齐）
# 可执行程序统一输出至 build/tests/<构建类型>/debug
#
# 目录层级镜像 include/debug 与 src/debug（STANDARDS §4.3）；框架样例
# test_debug_test_sample 自 tests/misc/ 迁入。聚合目标 test_debug（STANDARDS §4.6）
# 覆盖本目录全部测试目标，供 debug 层改动后的回归构建：
#   cmake --build build --target test_debug
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/debug
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/debug")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 测试目标（每个 test_*.cpp 一个目标并注册 CTest，STANDARDS §4.5）
# 框架自身样例：断言 / 夹具 / 异常 / 死亡测试（迁移自 tests/misc/）
mylib_add_simple_test(test_debug_test_sample debug_test)

# debug 核心设施行为测试：断言钩子 / 调用栈捕获 / 符号解析
mylib_add_simple_test(test_assert debug_test)
mylib_add_simple_test(test_stacktrace debug_test)
mylib_add_simple_test(test_symbol debug_test)
mylib_add_simple_test(test_env_primitives debug_test)
mylib_add_simple_test(test_crash_context debug_test)

# T4 两层同开不变量：三宏相等 + 分配点/发生点栈证据 + profile 产出（rhi 与 NN 双侧）
mylib_add_simple_test(test_joint_debug_layer rhi debug_test ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network)

# T6 ASAN 自拉起管道：指令解析与报告检测两态可执行，ProcessPipe 自拉起仅开态运行
mylib_add_simple_test(test_asan_pipeline debug_test)
if(TARGET dswy_debug_test_asan)
    add_test(NAME test_asan_pipeline_injected
             COMMAND test_asan_pipeline --debug_filter=asan_pipeline.injected_fault_detection)
    set_tests_properties(test_asan_pipeline_injected PROPERTIES
        ENVIRONMENT "DSWY_ASAN_PIPELINE_TEST_LIVE=1")
endif()

# ------------------------------------------------------------------------------
# test_debug 聚合目标（STANDARDS §4.6）
# ------------------------------------------------------------------------------
# 新增测试目标必须同步追加到 _DEBUG_ALL_TEST_TARGETS，否则聚合目标漏构建该测试。
set(_DEBUG_ALL_TEST_TARGETS
    test_debug_test_sample
    test_assert
    test_stacktrace
    test_symbol
    test_env_primitives
    test_crash_context
    test_joint_debug_layer
    test_asan_pipeline
)
list(LENGTH _DEBUG_ALL_TEST_TARGETS _DEBUG_ALL_TEST_TARGETS_LEN)
if(_DEBUG_ALL_TEST_TARGETS_LEN EQUAL 0)
    message(WARNING "tests/debug: _DEBUG_ALL_TEST_TARGETS 为空，聚合目标 test_debug 未创建")
else()
    add_custom_target(test_debug DEPENDS ${_DEBUG_ALL_TEST_TARGETS})
    message(STATUS "tests/debug: 聚合目标 test_debug 覆盖 ${_DEBUG_ALL_TEST_TARGETS_LEN} 个测试目标")
endif()
unset(_DEBUG_ALL_TEST_TARGETS_LEN)

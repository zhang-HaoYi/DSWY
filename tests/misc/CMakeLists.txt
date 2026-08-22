# ==============================================================================
# 独立测试（无特殊模块依赖）
# 可执行程序统一输出至 tests/release/misc
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 tests/release/misc
# ------------------------------------------------------------------------------
foreach(_cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_SOURCE_DIR}/tests/release/misc")
endforeach()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tests/release/misc")

# 框架自身示例测试
mylib_add_executable(
    NAME test_debug_test_sample
    SOURCES test_debug_test_sample.cpp
    DEPENDS debug_test
)
add_test(NAME test_debug_test_sample COMMAND test_debug_test_sample)

# 测试报告生成器测试
mylib_add_executable(
    NAME test_report_generator
    SOURCES test_report_generator.cpp
    DEPENDS debug_test
)
add_test(NAME test_report_generator COMMAND test_report_generator)

# 无特殊依赖的独立测试
mylib_add_executable(NAME test_simple SOURCES test_simple.cpp)
add_test(NAME test_simple COMMAND test_simple)

mylib_add_executable(NAME test_concept_api SOURCES test_concept_api.cpp)
add_test(NAME test_concept_api COMMAND test_concept_api)

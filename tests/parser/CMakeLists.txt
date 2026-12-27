# ==============================================================================
# parser 模块测试（STANDARDS §4.3/§4.5/§4.6）
# 可执行程序统一输出至 build/tests/<构建类型>/parser
# 聚合目标 test_parser 覆盖本目录全部测试目标；原 parser 单测改名 test_parser_entry。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_PARSER_TEST_OUTPUT_DIR "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/parser")
set(DSWY_PARSER_TEST_TARGETS
    test_parser_entry
    test_json_parser
    test_onnx
    test_yaml_parser
    test_model_json_parser
    test_dswy
    test_dswy_chili_dataset
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区
# ------------------------------------------------------------------------------
set(MYLIB_PARSER_TEST_TARGETS "${DSWY_PARSER_TEST_TARGETS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${DSWY_PARSER_TEST_OUTPUT_DIR}")

mylib_add_simple_test(test_parser_entry   parser debug_test)
mylib_add_simple_test(test_json_parser    parser debug_test)
mylib_add_simple_test(test_onnx           parser debug_test)
target_compile_definitions(test_onnx PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
mylib_add_simple_test(test_yaml_parser    parser debug_test)
mylib_add_simple_test(test_model_json_parser parser debug_test)
mylib_add_simple_test(test_dswy           parser debug_test)
# T2：辣椒苗 DSWY 入库数据集协议校验回归（V5-V8 + 保护类/槽位口径）
mylib_add_simple_test(test_dswy_chili_dataset parser debug_test)
target_compile_definitions(test_dswy_chili_dataset PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
set_tests_properties(test_dswy_chili_dataset PROPERTIES SKIP_RETURN_CODE 77)
if(nlohmann_json_FOUND)
    target_link_libraries(test_model_json_parser PRIVATE nlohmann_json::nlohmann_json)
endif()
if(DSWY_PARSER_ENABLE_JS)
    target_link_libraries(test_parser_entry PRIVATE qjs)
    target_link_directories(test_parser_entry PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
    target_link_libraries(test_json_parser PRIVATE qjs)
    target_link_directories(test_json_parser PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
endif()

# JS 引擎测试（条件编译，由 DSWY_PARSER_JS_ENABLED 统一调控）
if(DSWY_PARSER_ENABLE_JS)
    mylib_add_executable(
        NAME test_js_engine
        SOURCES test_js_engine.cpp
        DEPENDS parser debug_test
    )
    target_link_directories(test_js_engine PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
    target_link_libraries(test_js_engine PRIVATE qjs)
    add_test(NAME test_js_engine COMMAND test_js_engine)
    list(APPEND DSWY_PARSER_TEST_TARGETS test_js_engine)
endif()

# test_parser 聚合目标（STANDARDS §4.6）
add_custom_target(test_parser DEPENDS ${DSWY_PARSER_TEST_TARGETS})
message(STATUS "tests/parser: 聚合目标 test_parser 覆盖 ${DSWY_PARSER_TEST_TARGETS}")

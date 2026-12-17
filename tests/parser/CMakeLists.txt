# ==============================================================================
# 解析器测试
# 可执行程序统一输出至 build/tests/<构建类型>/
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/parser
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/parser")

mylib_add_simple_test(test_parser       parser debug_test)
mylib_add_simple_test(test_json_parser  parser debug_test)
mylib_add_simple_test(test_onnx         parser debug_test)
target_compile_definitions(test_onnx PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
mylib_add_simple_test(test_yaml_parser  parser debug_test)
mylib_add_simple_test(test_model_json_parser parser debug_test)
mylib_add_simple_test(test_dswy             parser debug_test)
if(nlohmann_json_FOUND)
    target_link_libraries(test_model_json_parser PRIVATE nlohmann_json::nlohmann_json)
endif()
if(MYLIB_PARSER_ENABLE_JS)
    target_link_libraries(test_parser PRIVATE qjs)
    target_link_directories(test_parser PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
    target_link_libraries(test_json_parser PRIVATE qjs)
    target_link_directories(test_json_parser PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
endif()

# JS 引擎测试（条件编译）
if(MYLIB_PARSER_ENABLE_JS)
    mylib_add_executable(
        NAME test_js_engine
        SOURCES test_js_engine.cpp
        DEPENDS parser debug_test
    )
    target_link_directories(test_js_engine PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
    target_link_libraries(test_js_engine PRIVATE qjs)
    add_test(NAME test_js_engine COMMAND test_js_engine)
endif()

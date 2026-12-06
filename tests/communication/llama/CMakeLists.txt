# ==============================================================================
# communication/llama 测试（T2 反哺：子进程生命周期 + HTTP 接口，自包含夹具）
# 输出至 build/tests/<构建类型>/communication/llama/（STANDARDS §4.5 新约定）
# ==============================================================================

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/communication/llama")

mylib_add_simple_test(test_llama communication_llama debug_test)
mylib_add_simple_test(test_llama_stream_transport communication_llama debug_test)

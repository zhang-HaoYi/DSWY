# ==============================================================================
# 运行时/线程池/内存池测试
# 可执行程序统一输出至 build/tests/<构建类型>/
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/runtime
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/runtime")

# 线程 / 线程池测试
mylib_add_simple_test(test_thread       runtime)
mylib_add_simple_test(test_thread_pool  runtime)
mylib_add_simple_test(test_thread_pool_lightweight runtime debug_test)

# 内存池测试
mylib_add_simple_test(test_memory_token    runtime_memory runtime debug_test)
mylib_add_simple_test(test_memory_allocator runtime_memory runtime debug_test)
mylib_add_simple_test(test_buffer_pool     runtime_memory runtime debug_test)
mylib_add_simple_test(test_arena           runtime_memory runtime debug_test)
mylib_add_simple_test(test_typed_pool      runtime_memory runtime debug_test)

# Runtime 统一入口测试
mylib_add_simple_test(test_runtime         runtime debug_test)

# Runtime 集成测试（Runtime + Memory + Thread 协同工作）
mylib_add_executable(
    NAME test_runtime_integration
    SOURCES test_runtime_integration.cpp
    DEPENDS runtime debug_test
)
add_test(NAME test_runtime_integration COMMAND test_runtime_integration)

# 设备能力检测测试
mylib_add_simple_test(test_device runtime runtime_device debug_test)

# 通用注册表测试
mylib_add_simple_test(test_registry runtime_registry debug_test)

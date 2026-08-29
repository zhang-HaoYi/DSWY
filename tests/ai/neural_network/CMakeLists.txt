# ==============================================================================
# Neural Network 核心接口测试
# 覆盖：OperatorBase、LossBase、Network、Config 等接口定义
#
# 编译方式：
#   cmake --build build --target test_neural_network_core
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/neural_network
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/neural_network")

# ------------------------------------------------------------------------------
# 核心接口测试（纯接口定义，无外部依赖）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_neural_network_core
    SOURCES test_core_interfaces.cpp
    DEPENDS debug_test
)
add_test(NAME test_neural_network_core COMMAND test_neural_network_core)

# ==============================================================================
# Neural Network 核心接口测试
# 覆盖：OperatorBase、LossBase、Network、Config 等接口定义 + 配置解析器 + 版本路由
#
# 编译方式：
#   cmake --build build --target test_neural_network_core
#   cmake --build build --target test_operator_registry
#   cmake --build build --target test_loss_registry
#   cmake --build build --target test_config_parser
#   cmake --build build --target test_version_router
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

# ------------------------------------------------------------------------------
# 算子注册表测试（OperatorRegistry 基于 runtime::TypeRegistry）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_operator_registry
    SOURCES test_operator_registry.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_operator_registry COMMAND test_operator_registry)

# ------------------------------------------------------------------------------
# 损失函数注册表测试（LossRegistry 基于 runtime::TypeRegistry）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_loss_registry
    SOURCES test_loss_registry.cpp
    DEPENDS AI debug_test
)
add_test(NAME test_loss_registry COMMAND test_loss_registry)

# ------------------------------------------------------------------------------
# 配置解析器测试（需要 nlohmann/json + config_parser.cpp）
# 编译 config_parser.cpp 源码并链接 nlohmann_json
# ------------------------------------------------------------------------------
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_config_parser
        SOURCES
            test_config_parser.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/config/config_parser.cpp
        DEPENDS debug_test
    )
    target_link_libraries(test_config_parser PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_config_parser PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME test_config_parser COMMAND test_config_parser)
endif()

# ------------------------------------------------------------------------------
# 版本路由器测试（VersionRouter + V1Handler + V2Handler）
# 需要 nlohmann/json 解析模型版本 + AI 库中的版本路由实现
# ------------------------------------------------------------------------------
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    mylib_add_executable(
        NAME test_version_router
        SOURCES
            test_version_router.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/versioning/version_router.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/versioning/v1_handler.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/versioning/v2_handler.cpp
        DEPENDS debug_test
    )
    target_link_libraries(test_version_router PRIVATE nlohmann_json::nlohmann_json)
    target_include_directories(test_version_router PRIVATE ${CMAKE_SOURCE_DIR}/include)
    add_test(NAME test_version_router COMMAND test_version_router)
endif()

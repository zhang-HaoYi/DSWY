# ==============================================================================
# AI 模块构建配置
# 包含 LLM 客户端（混和模式：头文件 + 源码）和神经网络模块（注册表等编译单元）
# ==============================================================================

set(AI_CLIENT_SOURCES
    client/llm_http_client.cpp
    client/llm_sse_parser.cpp
    client/llm_cache.cpp
    client/client_pool.cpp
    client/factory.cpp
    client/openai_backend.cpp
    client/anthropic_backend.cpp
    client/ollama_backend.cpp
    client/mimo_backend.cpp
    client/lmstudio_backend.cpp
)

# Neural Network 运行时模块
set(AI_NN_RUNTIME_SOURCES
    neural_network/runtime/runtime_scheduler.cpp
    neural_network/runtime/dag_node.cpp
)

# Neural Network 版本路由模块
set(NN_VERSIONING_SOURCES
    neural_network/versioning/version_router.cpp
    neural_network/versioning/v1_handler.cpp
    neural_network/versioning/v2_handler.cpp
)

# Neural network 模块源文件（注册表、构建器、基础网络实现）
set(AI_NEURAL_NETWORK_SOURCES
    neural_network/registry/loss_registry.cpp
    neural_network/registry/operator_registry.cpp
    neural_network/operators/conv2d_operator.cpp
    neural_network/operators/dense_operator.cpp
    neural_network/operators/activation_operator.cpp
    neural_network/config/config_parser.cpp
    neural_network/basic/basic_network.cpp
    neural_network/builder/network_builder.cpp
)

mylib_add_library(
    NAME AI
    TYPE STATIC
    DEPENDS message config file network runtime
    SOURCES ${AI_CLIENT_SOURCES} ${AI_NEURAL_NETWORK_SOURCES} ${AI_NN_RUNTIME_SOURCES} ${NN_VERSIONING_SOURCES}
)

# LLM 客户端所需的外部依赖
find_package(nlohmann_json QUIET REQUIRED)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_AI PUBLIC nlohmann_json::nlohmann_json)
endif()

find_package(httplib QUIET REQUIRED)
if(httplib_FOUND)
    target_link_libraries(mylib_AI PUBLIC httplib::httplib)
endif()

find_package(OpenSSL QUIET REQUIRED)
if(OpenSSL_FOUND)
    target_compile_definitions(mylib_AI PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(mylib_AI PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    mylib_log_status("AI模块: OpenSSL已找到，HTTPS支持已启用")
else()
    message(FATAL_ERROR "AI模块: OpenSSL未找到！llm_http_client 强制要求 HTTPS (CPPHTTPLIB_OPENSSL_SUPPORT)")
endif()

# ==============================================================================
# AI 模块构建配置
# 包含 LLM 客户端和神经网络两个独立子模块
# ==============================================================================

# ── 神经网络子模块 ──
add_subdirectory(neural_network)

# ── LLM 客户端 ──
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

mylib_add_library(
    NAME ai_client
    TYPE STATIC
    DEPENDS message config file network runtime
    SOURCES ${AI_CLIENT_SOURCES}
)

# LLM 客户端所需的外部依赖
find_package(nlohmann_json QUIET REQUIRED)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_client PUBLIC nlohmann_json::nlohmann_json)
endif()

find_package(httplib QUIET REQUIRED)
if(httplib_FOUND)
    target_link_libraries(mylib_ai_client PUBLIC httplib::httplib)
endif()

find_package(OpenSSL QUIET REQUIRED)
if(OpenSSL_FOUND)
    target_compile_definitions(mylib_ai_client PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(mylib_ai_client PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    mylib_log_status("AI客户端模块: OpenSSL已找到，HTTPS支持已启用")
else()
    message(FATAL_ERROR "AI客户端模块: OpenSSL未找到！llm_http_client 强制要求 HTTPS (CPPHTTPLIB_OPENSSL_SUPPORT)")
endif()

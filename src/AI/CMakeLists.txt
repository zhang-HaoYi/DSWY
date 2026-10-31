# ==============================================================================
# AI 模块构建配置
# 包含 LLM 客户端、神经网络、工具执行器、智能体四个子模块
# ==============================================================================

# ── 神经网络子模块 ──
add_subdirectory(neural_network)

# ── 工具执行器子模块 ──
add_subdirectory(tool)

# ── 智能体子模块（需在 ai_client / ai_tool 之后）──
add_subdirectory(agent)

# ── LLM 客户端 ──
set(AI_CLIENT_SOURCES
    client/llm_http_client.cpp
    client/llm_sse_parser.cpp
    client/llm_cache.cpp
    client/client_pool.cpp
    client/factory.cpp
    client/openai_backend.cpp
    client/anthropic_backend.cpp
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

# httplib 和 OpenSSL 已移除 — HTTP 传输改用项目 network 库 (mylib_network)
# network 模块已在 DEPENDS 中声明，自动链接

# ==============================================================================
# AI 模块构建配置
# AI 功能模块（依赖 message, config, file, network）
# 包含 LLM 客户端和神经网络模块
# ==============================================================================

mylib_add_library(
    NAME AI
    TYPE INTERFACE
    DEPENDS message config file network
)

# 外部依赖
if(MYLIB_DEP_NLOHMANN_JSON_FOUND)
    target_link_libraries(mylib_AI INTERFACE nlohmann_json::nlohmann_json)
endif()

if(MYLIB_DEP_HTTPLIB_FOUND)
    target_link_libraries(mylib_AI INTERFACE httplib::httplib)
endif()

if(MYLIB_DEP_OPENSSL_FOUND)
    target_compile_definitions(mylib_AI INTERFACE CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(mylib_AI INTERFACE OpenSSL::SSL OpenSSL::Crypto)
    mylib_log_status("AI模块: OpenSSL已找到，HTTPS支持已启用")
endif()

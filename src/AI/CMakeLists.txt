﻿# AI 模块构建配置
# AI 功能模块（依赖 message, config, file, network）
# 包含 LLM 客户端和神经网络模块

add_library(mylib_AI INTERFACE)

target_include_directories(mylib_AI INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_AI INTERFACE 
    mylib_message 
    mylib_config 
    mylib_file 
    mylib_network
)

find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_AI INTERFACE nlohmann_json::nlohmann_json)
endif()

find_package(httplib QUIET)
if(httplib_FOUND)
    target_link_libraries(mylib_AI INTERFACE httplib::httplib)
endif()

find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
    target_compile_definitions(mylib_AI INTERFACE CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(mylib_AI INTERFACE OpenSSL::SSL OpenSSL::Crypto)
    message(STATUS "AI模块: OpenSSL已找到，HTTPS支持已启用")
endif()

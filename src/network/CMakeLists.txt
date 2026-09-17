# ==============================================================================
# network 模块构建配置
# 网络通信模块（依赖 message, runtime）
# ==============================================================================

mylib_add_library(
    NAME network
    SOURCES
        types.cpp
        platform.cpp
        socket.cpp
        tcp_client.cpp
        tcp_server.cpp
        udp_socket.cpp
        network.cpp
        network_error.cpp
        core/http_types.cpp
        core/url_parser.cpp
        core/http_request.cpp
        core/http_response.cpp
        core/http_parser.cpp
        core/multipart.cpp
        core/redirect_handler.cpp
        core/auth_handler.cpp
        core/http_exception.cpp
        core/http_connection.cpp
        core/http_sse_stream.cpp
        core/ssl_context.cpp
        core/multicast_discovery.cpp
        api/http_client.cpp
        api/http_server.cpp
    DEPENDS message runtime communication
)

# multicast_discovery 需要 nlohmann_json
find_package(nlohmann_json 3.11.2 QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_network PRIVATE nlohmann_json::nlohmann_json)
endif()

# OpenSSL 支持（HTTPS）
find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
    target_link_libraries(mylib_network PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(mylib_network PUBLIC MYLIB_SSL_ENABLED)
    message(STATUS "[Network] OpenSSL support enabled: ${OpenSSL_VERSION}")
else()
    message(STATUS "[Network] OpenSSL not found, HTTPS support disabled")
endif()

target_compile_definitions(mylib_network PUBLIC MYLIB_STATIC)

# Windows 平台特定库
if(WIN32)
    target_link_libraries(mylib_network PUBLIC ws2_32)
endif()

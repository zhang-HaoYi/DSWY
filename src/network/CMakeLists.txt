# ==============================================================================
# network 模块构建配置
# 网络通信模块（依赖 message, thread）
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
        api/http_client.cpp
        api/http_server.cpp
    DEPENDS message thread
)

target_compile_definitions(mylib_network PUBLIC MYLIB_STATIC)

# Windows 平台特定库
if(WIN32)
    target_link_libraries(mylib_network PUBLIC ws2_32)
endif()

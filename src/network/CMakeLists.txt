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
    DEPENDS message thread
)

# Windows 平台特定库
if(WIN32)
    target_link_libraries(mylib_network PUBLIC ws2_32)
endif()

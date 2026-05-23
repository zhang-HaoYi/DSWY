# network 模块构建配置
# 网络通信模块（依赖 message, thread）

set(NETWORK_SOURCES
    types.cpp
    platform.cpp
    socket.cpp
    tcp_client.cpp
    tcp_server.cpp
    udp_socket.cpp
    network.cpp
    network_error.cpp
)

add_library(mylib_network ${NETWORK_SOURCES})

target_include_directories(mylib_network PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_compile_definitions(mylib_network PRIVATE MYLIB_EXPORTS)

target_link_libraries(mylib_network PUBLIC mylib_message mylib_thread)

if(WIN32)
    target_link_libraries(mylib_network PUBLIC ws2_32)
endif()

set_target_properties(mylib_network PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

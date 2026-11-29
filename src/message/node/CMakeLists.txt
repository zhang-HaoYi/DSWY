# ==============================================================================
# message::node 子模块构建配置
# 跨进程/线程节点通信，仿 ROS 架构
# ==============================================================================

find_package(nlohmann_json 3.11.2 QUIET)

# httplib 变为可选兜底
find_package(httplib QUIET)

if(nlohmann_json_FOUND)
    add_library(mylib_message_node STATIC
        transport.cpp
        http_transport.cpp
        queue_transport.cpp
        node_handle.cpp
        node_master.cpp
        # T5 反哺（§4.3「分片/重组传输层 → message」）：
        #   fragment_codec.cpp   — §4.4 分片头/分片/重组/统计（纯逻辑，可单测）
        #   udp_mcast_transport.cpp — 组播载荷收发（承载 §4.4 UDP 分片）
        fragment_codec.cpp
        udp_mcast_transport.cpp
    )

    target_include_directories(mylib_message_node PUBLIC
        ${CMAKE_SOURCE_DIR}/include
    )

    target_link_libraries(mylib_message_node PUBLIC
        mylib_message
        mylib_network
        nlohmann_json::nlohmann_json
    )

    target_compile_definitions(mylib_message_node PUBLIC
        MYLIB_NODE_ENABLED
    )

    if(MSVC)
        target_compile_options(mylib_message_node PRIVATE /W4)
        target_compile_definitions(mylib_message_node PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mylib_message_node PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    # httplib 兜底（可选）
    if(httplib_FOUND)
        target_link_libraries(mylib_message_node PRIVATE httplib::httplib)
        target_compile_definitions(mylib_message_node PRIVATE MYLIB_HAS_HTTPLIB)
        message(STATUS "[message::node] nlohmann_json + network found, httplib fallback enabled")
    else()
        message(STATUS "[message::node] nlohmann_json + network found, httplib not available")
    endif()
else()
    message(STATUS "[message::node] nlohmann_json not found, skipping")
endif()

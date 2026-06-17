# ==============================================================================
# message::node 子模块构建配置
# 跨进程/线程节点通信，仿 ROS 架构
# ==============================================================================

find_package(httplib QUIET)
find_package(nlohmann_json 3.11.2 QUIET)

if(httplib_FOUND AND nlohmann_json_FOUND)
    add_library(mylib_message_node STATIC
        transport.cpp
        http_transport.cpp
        node_handle.cpp
        node_master.cpp
    )

    target_include_directories(mylib_message_node PUBLIC
        ${CMAKE_SOURCE_DIR}/include
    )

    target_link_libraries(mylib_message_node PUBLIC
        mylib_message
        httplib::httplib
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

    message(STATUS "[message::node] httplib + nlohmann_json found, building")
else()
    message(STATUS "[message::node] httplib or nlohmann_json not found, skipping")
endif()

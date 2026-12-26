# ==============================================================================
# message::node 子模块构建配置
# 跨进程/线程节点通信，仿 ROS 架构
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

# httplib 变为可选兜底
find_package(nlohmann_json 3.11.2 QUIET)
find_package(httplib QUIET)

set(DSWY_MESSAGE_NODE_SOURCES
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

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 mylib_message_node 目标名与 MYLIB_* 条件别名）
# ------------------------------------------------------------------------------
set(MYLIB_MESSAGE_NODE_SOURCES "${DSWY_MESSAGE_NODE_SOURCES}")

if(nlohmann_json_FOUND)
    add_library(mylib_message_node STATIC ${DSWY_MESSAGE_NODE_SOURCES})

    # cmake/DSWYDebugConfig.cmake 在 include 时按 TARGET mylib_message_node 派生
    # DSWY_NODE_ENABLED，目标创建前必为 OFF；此处按实际条件重设规范名并回写旧别名。
    set(DSWY_NODE_ENABLED ON)
    set(MYLIB_NODE_ENABLED "${DSWY_NODE_ENABLED}")
    if(httplib_FOUND)
        set(DSWY_HAS_HTTPLIB ON)
    else()
        set(DSWY_HAS_HTTPLIB OFF)
    endif()
    set(MYLIB_HAS_HTTPLIB "${DSWY_HAS_HTTPLIB}")

    add_library(dswy_message_node ALIAS mylib_message_node)

    # 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部 _target_link_libraries
    # 不接受 ALIAS 名；此处解析真实目标名，正文仍以 dswy_* 表达。
    get_target_property(_DSWY_MESSAGE_NODE_REAL_TARGET dswy_message_node ALIASED_TARGET)
    get_target_property(_DSWY_MESSAGE_REAL_TARGET dswy_message ALIASED_TARGET)
endif()

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
if(nlohmann_json_FOUND)
    target_include_directories(${_DSWY_MESSAGE_NODE_REAL_TARGET} PUBLIC
        ${CMAKE_SOURCE_DIR}/include
    )

    target_link_libraries(${_DSWY_MESSAGE_NODE_REAL_TARGET} PUBLIC
        ${_DSWY_MESSAGE_REAL_TARGET}
        mylib_network
        nlohmann_json::nlohmann_json
    )

    target_compile_definitions(${_DSWY_MESSAGE_NODE_REAL_TARGET} PUBLIC
        DSWY_NODE_ENABLED
    )

    if(MSVC)
        target_compile_options(${_DSWY_MESSAGE_NODE_REAL_TARGET} PRIVATE /W4)
        target_compile_definitions(${_DSWY_MESSAGE_NODE_REAL_TARGET} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${_DSWY_MESSAGE_NODE_REAL_TARGET} PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    # httplib 兜底（可选）
    if(DSWY_HAS_HTTPLIB)
        target_link_libraries(${_DSWY_MESSAGE_NODE_REAL_TARGET} PRIVATE httplib::httplib)
        target_compile_definitions(${_DSWY_MESSAGE_NODE_REAL_TARGET} PRIVATE DSWY_HAS_HTTPLIB)
        message(STATUS "[message::node] nlohmann_json + network found, httplib fallback enabled")
    else()
        message(STATUS "[message::node] nlohmann_json + network found, httplib not available")
    endif()
else()
    set(DSWY_NODE_ENABLED OFF)
    set(MYLIB_NODE_ENABLED "${DSWY_NODE_ENABLED}")
    message(STATUS "[message::node] nlohmann_json not found, skipping")
endif()

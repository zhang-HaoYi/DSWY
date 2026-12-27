# ==============================================================================
# network 模块构建配置（DSWY 三段结构）
# 网络通信模块（依赖 message, runtime, communication）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_NETWORK_SOURCES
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
)

set(DSWY_NETWORK_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 导出宏兼容集合：DSWY_EXPORTS / MYLIB_EXPORTS 仅 PRIVATE 下发，
# DSWY_STATIC / MYLIB_STATIC 按原口径 PUBLIC 下发，保证旧脚本逐位不变。
set(DSWY_NETWORK_PRIVATE_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)
set(DSWY_NETWORK_PUBLIC_COMPILE_DEFS DSWY_STATIC MYLIB_STATIC)

# 条件与诊断开关：由依赖探测结果派生，正文只使用 DSWY_* 规范名
find_package(nlohmann_json 3.11.2 QUIET)
if(nlohmann_json_FOUND)
    set(DSWY_NETWORK_HAS_NLOHMANN_JSON ON)
else()
    set(DSWY_NETWORK_HAS_NLOHMANN_JSON OFF)
endif()

# SSL 条件统一走 DSWYDebugConfig 规范条件变量 DSWY_SSL_ENABLED（OpenSSL 找到即 ON）
find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
    set(DSWY_SSL_ENABLED ON)
else()
    set(DSWY_SSL_ENABLED OFF)
endif()

dswy_add_library(
    NAME network
    SOURCES ${DSWY_NETWORK_SOURCES}
    DEPENDS message runtime communication
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 mylib_network 目标名与 MYLIB_* 旧入口）
# ------------------------------------------------------------------------------

set(MYLIB_NETWORK_HAS_NLOHMANN_JSON "${DSWY_NETWORK_HAS_NLOHMANN_JSON}")
set(MYLIB_NETWORK_SSL_ENABLED "${DSWY_SSL_ENABLED}")
set(MYLIB_NETWORK_PRIVATE_COMPILE_DEFS "${DSWY_NETWORK_PRIVATE_COMPILE_DEFS}")
set(MYLIB_NETWORK_PUBLIC_COMPILE_DEFS "${DSWY_NETWORK_PUBLIC_COMPILE_DEFS}")
set(MYLIB_SSL_ENABLED "${DSWY_SSL_ENABLED}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部
# _target_link_libraries 不接受 ALIAS 名；此处直接使用真实目标名 dswy_network。
set(_DSWY_NETWORK_REAL_TARGET dswy_network)

target_include_directories(${_DSWY_NETWORK_REAL_TARGET}
    PUBLIC ${DSWY_NETWORK_PUBLIC_INCLUDE_DIRS}
)

target_compile_definitions(${_DSWY_NETWORK_REAL_TARGET}
    PRIVATE ${DSWY_NETWORK_PRIVATE_COMPILE_DEFS}
    PUBLIC ${DSWY_NETWORK_PUBLIC_COMPILE_DEFS}
)

if(DSWY_NETWORK_HAS_NLOHMANN_JSON)
    target_link_libraries(${_DSWY_NETWORK_REAL_TARGET}
        PRIVATE nlohmann_json::nlohmann_json)
endif()

if(DSWY_SSL_ENABLED)
    target_link_libraries(${_DSWY_NETWORK_REAL_TARGET}
        PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    # 存在性语义：DSWY_SSL_ENABLED 与 MYLIB_SSL_ENABLED 均为宏开关，
    # 旧入口 MYLIB_SSL_ENABLED 逐位不变。
    target_compile_definitions(${_DSWY_NETWORK_REAL_TARGET}
        PUBLIC DSWY_SSL_ENABLED=1 MYLIB_SSL_ENABLED)
    message(STATUS "[DSWY][network] OpenSSL support enabled: ${OpenSSL_VERSION}")
else()
    message(STATUS "[DSWY][network] OpenSSL not found, HTTPS support disabled")
endif()

if(WIN32)
    target_link_libraries(${_DSWY_NETWORK_REAL_TARGET} PUBLIC ws2_32)
endif()

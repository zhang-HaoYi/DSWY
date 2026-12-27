# ==============================================================================
# communication/llama 子模块构建配置
# llama-server 子进程生命周期（argv 化启动 / health 就绪轮询 / 优雅停机 + 强制兜底）
# 与 HTTP 接口薄封装（health / props / completion / get / post 扩展点）。
# 目标名 dswy_communication_llama（真实目标 dswy_communication_llama），只依赖 communication
# （comm::ProcessPipe），不链接任何 UI / 示例目标（C8）。
# 传输层抽象可注入：默认传输为内置最小 HTTP/1.1 客户端（detail/socket_transport），
# 不依赖 httplib / network 模块，外部 HTTP 库缺失时本目标同样可构建、测试可跑。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

mylib_add_library(
    NAME communication_llama
    SOURCES
        llama_api.cpp
        llama_server.cpp
        detail/http_codec.cpp
        detail/json_field.cpp
        detail/server_process.cpp
        detail/socket_transport.cpp
        detail/stream_codec.cpp
        stream_socket_transport.cpp
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/communication/llama/llama_error.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/llama_types.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/llama_transport.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/llama_stream_transport.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/llama_api.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/llama_server.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/detail/http_codec.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/detail/stream_codec.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/detail/json_field.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/llama/detail/server_process.hpp
    DEPENDS
        communication
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 dswy_communication_llama 目标名）
# ------------------------------------------------------------------------------
set(_DSWY_COMMUNICATION_LLAMA_REAL_TARGET dswy_communication_llama)

# ------------------------------------------------------------------------------
# 正文要求合规区
# ------------------------------------------------------------------------------

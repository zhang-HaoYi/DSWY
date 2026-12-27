# ==============================================================================
# communication/git 子模块构建配置
# git 通讯封装（本阶段只做 clone/pull 子集）：argv 化执行（comm::ProcessPipe，
# 不拼 shell 字符串）、GitError 统一错误类型、detail 分层（path_text 路径编码 /
# transport 执行器与 argv 构造）。目标名 dswy_communication_git（真实目标 dswy_communication_git），
# 只依赖 communication/message，不链接任何 UI 或示例目标。
# 克隆目标目录由调用方传入（上层按 %TEMP%/lingshu/<git名称> 约定拼路径），模块不硬编码。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

mylib_add_library(
    NAME communication_git
    SOURCES
        git_config.cpp
        git_client.cpp
        detail/transport.cpp
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/communication/git/git_error.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/git/git_types.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/git/git_config.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/git/git_client.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/git/detail/path_text.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/git/detail/transport.hpp
    DEPENDS
        communication
        message
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 dswy_communication_git 目标名）
# ------------------------------------------------------------------------------
set(_DSWY_COMMUNICATION_GIT_REAL_TARGET dswy_communication_git)

# ------------------------------------------------------------------------------
# 正文要求合规区
# ------------------------------------------------------------------------------

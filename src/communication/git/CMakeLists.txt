# communication/git 子模块构建配置
# git 通讯封装（本阶段只做 clone/pull 子集）：argv 化执行（comm::ProcessPipe，
# 不拼 shell 字符串）、GitError 统一错误类型、detail 分层（path_text 路径编码 /
# transport 执行器与 argv 构造）。目标名 mylib_communication_git（全库 mylib_ 前缀），
# 只依赖 communication/message，不链接任何 UI 或示例目标。
# 克隆目标目录由调用方传入（上层按 %TEMP%/lingshu/<git名称> 约定拼路径），模块不硬编码。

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

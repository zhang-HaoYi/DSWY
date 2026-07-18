# Docker IPC 子模块构建配置
# 提供 Docker 命令透传与常用命令封装，跨平台 API 一致，Linux 完整实现，Windows 空桩。

# 查找 JSON 依赖
find_package(nlohmann_json QUIET)

if(nlohmann_json_FOUND)
    mylib_add_library(
        NAME docker
        SOURCES
            docker_ipc.cpp
            detail/docker_transport.cpp
            detail/docker_command_builder.cpp
        DEPENDS communication message
        EXTERNAL_DEPS nlohmann_json
    )

    set(MYLIB_DOCKER_AVAILABLE TRUE PARENT_SCOPE)
else()
    message(STATUS "docker: 未找到 nlohmann_json，创建空目标保持构建兼容")

    mylib_add_library(
        NAME docker
        TYPE INTERFACE
        DEPENDS communication message
    )

    set(MYLIB_DOCKER_AVAILABLE FALSE PARENT_SCOPE)
endif()

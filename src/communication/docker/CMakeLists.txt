# ==============================================================================
# Docker IPC 子模块构建配置
# 提供 Docker 命令透传与常用命令封装，跨平台 API 一致，Linux 完整实现，Windows 空桩。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

find_package(nlohmann_json QUIET)

if(nlohmann_json_FOUND)
    set(DSWY_DOCKER_AVAILABLE TRUE)
    mylib_add_library(
        NAME docker
        SOURCES
            docker_ipc.cpp
            detail/docker_transport.cpp
            detail/docker_command_builder.cpp
        DEPENDS communication message
        EXTERNAL_DEPS nlohmann_json
    )
else()
    set(DSWY_DOCKER_AVAILABLE FALSE)
    message(STATUS "docker: 未找到 nlohmann_json，创建空目标保持构建兼容")
    mylib_add_library(
        NAME docker
        TYPE INTERFACE
        DEPENDS communication message
    )
endif()

# ------------------------------------------------------------------------------
# 变量别名向后兼容区
# ------------------------------------------------------------------------------
set(MYLIB_DOCKER_AVAILABLE "${DSWY_DOCKER_AVAILABLE}" PARENT_SCOPE)
set(_DSWY_DOCKER_REAL_TARGET dswy_docker)

# ------------------------------------------------------------------------------
# 正文要求合规区
# ------------------------------------------------------------------------------

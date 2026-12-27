# ==============================================================================
# communication 核心模块构建配置
# 进程通信核心功能（依赖 message）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_COMMUNICATION_CORE_COMPILE_DEFS MYLIB_EXPORTS DSWY_EXPORTS)

set(DSWY_COMMUNICATION_CORE_SOURCES
    communication.cpp
    process_pipe.cpp
    shell.cpp
    ../shared_detail.cpp
)

set(DSWY_COMMUNICATION_CORE_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

add_library(dswy_communication ${DSWY_COMMUNICATION_CORE_SOURCES})

add_library(mylib_communication ALIAS dswy_communication)
# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 dswy_communication 目标名与 MYLIB_EXPORTS 导出条件）
# ------------------------------------------------------------------------------
set(_DSWY_COMMUNICATION_REAL_TARGET dswy_communication)

# ------------------------------------------------------------------------------
set(MYLIB_COMMUNICATION_CORE_COMPILE_DEFS "${DSWY_COMMUNICATION_CORE_COMPILE_DEFS}")

# 正文要求合规区（仅使用 dswy_* 目标名与 DSWY_* 变量）
# ------------------------------------------------------------------------------
target_include_directories(${_DSWY_COMMUNICATION_REAL_TARGET}
    PUBLIC ${DSWY_COMMUNICATION_CORE_PUBLIC_INCLUDE_DIRS}
)

target_compile_definitions(${_DSWY_COMMUNICATION_REAL_TARGET} PRIVATE ${DSWY_COMMUNICATION_CORE_COMPILE_DEFS})

target_link_libraries(${_DSWY_COMMUNICATION_REAL_TARGET} PUBLIC dswy_message)

# communication_module.hpp 包含 docker/docker_ipc.hpp，后者间接引用 nlohmann/json，
# 需要将 nlohmann_json 的 include 路径传递给所有 communication 模块的消费者
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(${_DSWY_COMMUNICATION_REAL_TARGET} PUBLIC nlohmann_json::nlohmann_json)
endif()

set_target_properties(${_DSWY_COMMUNICATION_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

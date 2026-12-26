# ==============================================================================
# registry 子模块 CMake 配置
# 主体为 header-only（inline 实现）；registry.cpp 仅作为编译库翻译单元占位，
# 以满足项目 mylib 静态库链接约定（INTERFACE 库与平台链接辅助不兼容）。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_REGISTRY_SOURCES
    registry.cpp
)

mylib_add_library(
    NAME runtime_registry
    SOURCES ${DSWY_REGISTRY_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/registry/registry.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/registry/type_registry.hpp
    DEPENDS id message debug
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（其他模块仍可引用 MYLIB_REGISTRY_SOURCES / mylib_runtime_registry）
# ------------------------------------------------------------------------------
set(MYLIB_REGISTRY_SOURCES "${DSWY_REGISTRY_SOURCES}")
add_library(dswy_runtime_registry ALIAS mylib_runtime_registry)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------

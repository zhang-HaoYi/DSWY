# ==============================================================================
# config 模块构建配置
# 配置管理模块（依赖 message, nlohmann_json）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

find_package(nlohmann_json QUIET)

set(DSWY_CONFIG_SOURCES
    config.cpp
)

set(DSWY_CONFIG_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# include/config.hpp 以 DSWY_API 为规范导出宏，消费 DSWY_EXPORTS（规范）/
# MYLIB_EXPORTS（兼容）；两者一并登记，旧脚本与未迁移模块逐位不变。
set(DSWY_CONFIG_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)

add_library(dswy_config ${DSWY_CONFIG_SOURCES})

add_library(mylib_config ALIAS dswy_config)
# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 mylib_config 别名与 MYLIB_CONFIG_* 回写别名）
# ------------------------------------------------------------------------------

# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部 _target_link_libraries
# 不接受 ALIAS 名；此处解析真实目标名，正文仍以 dswy_* 表达。
set(_DSWY_CONFIG_REAL_TARGET dswy_config)

set(MYLIB_CONFIG_SOURCES "${DSWY_CONFIG_SOURCES}")
set(MYLIB_CONFIG_PUBLIC_INCLUDE_DIRS "${DSWY_CONFIG_PUBLIC_INCLUDE_DIRS}")
set(MYLIB_CONFIG_COMPILE_DEFS "${DSWY_CONFIG_COMPILE_DEFS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
target_compile_features(${_DSWY_CONFIG_REAL_TARGET} PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(${_DSWY_CONFIG_REAL_TARGET} PUBLIC /EHsc)
endif()

target_include_directories(${_DSWY_CONFIG_REAL_TARGET}
    PUBLIC ${DSWY_CONFIG_PUBLIC_INCLUDE_DIRS}
)

target_link_libraries(${_DSWY_CONFIG_REAL_TARGET}
    PUBLIC dswy_message
)

if(nlohmann_json_FOUND)
    target_link_libraries(${_DSWY_CONFIG_REAL_TARGET}
        PUBLIC nlohmann_json::nlohmann_json
    )
endif()

target_compile_definitions(${_DSWY_CONFIG_REAL_TARGET}
    PRIVATE ${DSWY_CONFIG_COMPILE_DEFS}
)

set_target_properties(${_DSWY_CONFIG_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

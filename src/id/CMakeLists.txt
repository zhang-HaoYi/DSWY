# ==============================================================================
# id 模块构建配置
# ID 生成模块（依赖 message）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_ID_SOURCES
    uid.cpp
    window_id.cpp
)

# include/config.hpp 以 DSWY_API 为规范导出宏，消费 DSWY_EXPORTS（规范）/
# MYLIB_EXPORTS（兼容）；两者一并登记，旧脚本与未迁移模块逐位不变。
set(DSWY_ID_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)

add_library(dswy_id ${DSWY_ID_SOURCES})

add_library(mylib_id ALIAS dswy_id)
# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 dswy_id 目标名与 MYLIB_ID_* 回写别名）
# ------------------------------------------------------------------------------
set(MYLIB_ID_SOURCES "${DSWY_ID_SOURCES}")
set(MYLIB_ID_COMPILE_DEFS "${DSWY_ID_COMPILE_DEFS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部实现不接受
# ALIAS 名；此处由 dswy_id 解析真实目标名后再设置属性与链接。
set(_DSWY_ID_REAL_TARGET dswy_id)

target_include_directories(${_DSWY_ID_REAL_TARGET}
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# 依赖 message 模块（目标名 dswy_message，PUBLIC 传递头路径与链接依赖）
target_link_libraries(${_DSWY_ID_REAL_TARGET} PUBLIC dswy_message)

# 设置导出宏：DSWY_EXPORTS 为规范名，MYLIB_EXPORTS 兼容保留
target_compile_definitions(${_DSWY_ID_REAL_TARGET} PRIVATE ${DSWY_ID_COMPILE_DEFS})

# 设置符号可见性
set_target_properties(${_DSWY_ID_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

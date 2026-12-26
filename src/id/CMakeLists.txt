# ==============================================================================
# id 模块构建配置
# ID 生成模块（依赖 message）
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

# 导出宏兼容集合：include/config.hpp 现阶段消费 MYLIB_EXPORTS / MYLIB_STATIC，
# 规范侧由 DSWY_ID_COMPILE_DEFS 统一登记，后续 config.hpp 接入 DSWY_EXPORTS
# 时仅改本处声明，不改正文。
set(DSWY_ID_COMPILE_DEFS MYLIB_EXPORTS DSWY_EXPORTS)

add_library(mylib_id
    uid.cpp
    window_id.cpp
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（其他模块仍可引用 mylib_id 与 MYLIB_ID_*）
# ------------------------------------------------------------------------------
add_library(dswy_id ALIAS mylib_id)
set(MYLIB_ID_COMPILE_DEFS "${DSWY_ID_COMPILE_DEFS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部实现不接受
# ALIAS 名；此处由 dswy_id 解析真实目标名后再设置属性与链接。
get_target_property(_DSWY_ID_REAL_TARGET dswy_id ALIASED_TARGET)

target_include_directories(${_DSWY_ID_REAL_TARGET}
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# 依赖 message 模块（mylib_message 为历史目标名，按迁移边界保持原名）
target_link_libraries(${_DSWY_ID_REAL_TARGET} PUBLIC mylib_message)

# 设置导出宏（兼容 MYLIB_EXPORTS，同时登记 DSWY_EXPORTS 供后续 config.hpp 迁移）
target_compile_definitions(${_DSWY_ID_REAL_TARGET} PRIVATE ${DSWY_ID_COMPILE_DEFS})

# 设置符号可见性
set_target_properties(${_DSWY_ID_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

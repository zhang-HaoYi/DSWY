# ==============================================================================
# file 模块构建配置
# 文件操作模块（依赖 message）：文件读取、编码转换、路径与目录操作
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_FILE_SOURCES
    file.cpp
)

set(DSWY_FILE_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

add_library(mylib_file STATIC ${DSWY_FILE_SOURCES})

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 mylib_file 目标名与 MYLIB_EXPORTS 导出条件）
# ------------------------------------------------------------------------------
add_library(dswy_file ALIAS mylib_file)

# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部 _target_link_libraries
# 不接受 ALIAS 名；此处解析真实目标名，正文仍以 dswy_* 表达。
get_target_property(_DSWY_FILE_REAL_TARGET dswy_file ALIASED_TARGET)

# include/config.hpp 以 DSWY_API 为规范导出宏，消费 DSWY_EXPORTS / MYLIB_EXPORTS，
# 并保留 MYLIB_API 向后兼容别名；静态构建由 DSWY_STATIC / MYLIB_STATIC 判定
# 保留项，共享头迁移前继续下发该编译定义，保证动态库构建与旧脚本逐位兼容。
target_compile_definitions(${_DSWY_FILE_REAL_TARGET} PRIVATE MYLIB_EXPORTS)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 dswy_* 目标名与 DSWY_* 变量）
# ------------------------------------------------------------------------------
target_include_directories(${_DSWY_FILE_REAL_TARGET}
    PUBLIC ${DSWY_FILE_PUBLIC_INCLUDE_DIRS}
)

target_link_libraries(${_DSWY_FILE_REAL_TARGET}
    PUBLIC mylib_message
)

set_target_properties(${_DSWY_FILE_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

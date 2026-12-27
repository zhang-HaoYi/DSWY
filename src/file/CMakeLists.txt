# ==============================================================================
# file 模块构建配置
# 文件操作模块（依赖 message）：文件读取、编码转换、路径与目录操作
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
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

# include/config.hpp 以 DSWY_API 为规范导出宏，消费 DSWY_EXPORTS / MYLIB_EXPORTS，
# 并保留 MYLIB_API 向后兼容别名；静态构建由 DSWY_STATIC / MYLIB_STATIC 判定。
# 导出编译定义以 DSWY_EXPORTS 为主名，同时登记 MYLIB_EXPORTS 兼容旧脚本与未迁移模块。
set(DSWY_FILE_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)

add_library(dswy_file STATIC ${DSWY_FILE_SOURCES})

add_library(mylib_file ALIAS dswy_file)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 mylib_file 别名与 MYLIB_* 回写别名）
# ------------------------------------------------------------------------------

# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部 _target_link_libraries
# 不接受 ALIAS 名；此处解析真实目标名，正文仍以 dswy_* 表达。
set(_DSWY_FILE_REAL_TARGET dswy_file)

set(MYLIB_FILE_SOURCES "${DSWY_FILE_SOURCES}")
set(MYLIB_FILE_PUBLIC_INCLUDE_DIRS "${DSWY_FILE_PUBLIC_INCLUDE_DIRS}")
set(MYLIB_FILE_COMPILE_DEFS "${DSWY_FILE_COMPILE_DEFS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 dswy_* 目标名与 DSWY_* 变量）
# ------------------------------------------------------------------------------
target_include_directories(${_DSWY_FILE_REAL_TARGET}
    PUBLIC ${DSWY_FILE_PUBLIC_INCLUDE_DIRS}
)

target_compile_definitions(${_DSWY_FILE_REAL_TARGET}
    PRIVATE ${DSWY_FILE_COMPILE_DEFS}
)

target_link_libraries(${_DSWY_FILE_REAL_TARGET}
    PUBLIC dswy_message
)

set_target_properties(${_DSWY_FILE_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

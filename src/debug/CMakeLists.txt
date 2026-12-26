# ==============================================================================
# debug 模块构建配置
# 调试工具模块：断言钩子、栈回溯、符号解析
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

if(WIN32)
    set(PLATFORM_SOURCES
        stacktrace_win.cpp
        symbol_win.cpp
        crash_context_win.cpp
    )
else()
    set(PLATFORM_SOURCES
        stacktrace_posix.cpp
        symbol_posix.cpp
        crash_context_posix.cpp
    )
endif()

mylib_add_library(
    NAME debug
    SOURCES
        assert.cpp
        stacktrace.cpp
        symbol.cpp
        crash_context.cpp
        ${PLATFORM_SOURCES}
    DEPENDS
        message
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（其他模块仍可引用 mylib_debug）
# ------------------------------------------------------------------------------
add_library(dswy_debug ALIAS mylib_debug)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 dswy_* 目标名与 DSWY_* 变量）
# ------------------------------------------------------------------------------
# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部 _target_link_libraries
# 不接受 ALIAS 名；此处由 dswy_debug 解析真实目标名后再链接，正文仍以 dswy_* 表达。
get_target_property(_DSWY_DEBUG_REAL_TARGET dswy_debug ALIASED_TARGET)

# Windows 需要 dbghelp 库（MSVC / MinGW 均可用）
if(WIN32)
    target_link_libraries(${_DSWY_DEBUG_REAL_TARGET} PRIVATE dbghelp)
endif()

# POSIX 需要 dl 库
if(UNIX)
    target_link_libraries(${_DSWY_DEBUG_REAL_TARGET} PRIVATE ${CMAKE_DL_LIBS})
endif()

# ==============================================================================
# debug::test 单元测试框架（可选组件）
# 选项 DSWY_BUILD_TESTING 与历史入口 DEBUG_BUILD_TESTING 双向同步，
# 定义点见 cmake/DSWYDebugConfig.cmake；默认 OFF，或由 DSWY_BUILD_TESTS 打开。
# ==============================================================================
if(DSWY_BUILD_TESTING OR DSWY_BUILD_TESTS)
    add_subdirectory(test)
endif()
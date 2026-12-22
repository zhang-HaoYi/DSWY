# ==============================================================================
# debug 模块构建配置
# 调试工具模块：断言钩子、栈回溯、符号解析
# ==============================================================================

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

# Windows 需要 dbghelp 库（MSVC / MinGW 均可用）
if(WIN32)
    target_link_libraries(mylib_debug PRIVATE dbghelp)
endif()

# POSIX 需要 dl 库
if(UNIX)
    target_link_libraries(mylib_debug PRIVATE ${CMAKE_DL_LIBS})
endif()

# ==============================================================================
# debug::test 单元测试框架（可选组件）
# 选项 DEBUG_BUILD_TESTING 的定义点已上移 cmake/Variables.cmake（T2 统一登记），
# 本处只保留消费：默认 OFF，或由 MYLIB_BUILD_TESTS 打开。
# ==============================================================================
if(DEBUG_BUILD_TESTING OR MYLIB_BUILD_TESTS)
    add_subdirectory(test)
endif()

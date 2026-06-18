# ==============================================================================
# debug 模块构建配置
# 调试工具模块：断言钩子、栈回溯、符号解析
# ==============================================================================

if(WIN32)
    set(PLATFORM_SOURCES
        stacktrace_win.cpp
        symbol_win.cpp
    )
else()
    set(PLATFORM_SOURCES
        stacktrace_posix.cpp
        symbol_posix.cpp
    )
endif()

mylib_add_library(
    NAME debug
    SOURCES
        assert.cpp
        stacktrace.cpp
        symbol.cpp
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

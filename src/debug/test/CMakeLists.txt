# ==============================================================================
# debug::test 单元测试框架构建配置
# 依赖 debug 模块的 stacktrace / symbol / assert 设施
# ==============================================================================

mylib_add_library(
    NAME debug_test
    SOURCES
        test_registry.cpp
        test_runner.cpp
        test_macros.cpp
    DEPENDS
        debug
)

# Windows 需要 dbghelp 库（继承自 debug 模块）
if(WIN32)
    target_link_libraries(mylib_debug_test PRIVATE dbghelp)
endif()

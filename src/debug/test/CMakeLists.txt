# ==============================================================================
# debug::test 单元测试框架构建配置
# 依赖 debug 模块的 stacktrace / symbol / assert 设施
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

mylib_add_library(
    NAME debug_test
    SOURCES
        test_registry.cpp
        test_runner.cpp
        test_macros.cpp
    DEPENDS
        debug
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 mylib_debug_test / mylib_debug_test_asan 目标名）
# ------------------------------------------------------------------------------
add_library(dswy_debug_test ALIAS mylib_debug_test)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 dswy_* 目标名与 DSWY_* 变量）
# ------------------------------------------------------------------------------
# 由 dswy_debug_test 解析真实目标名，规避根 CMakeLists 的 _target_link_libraries ALIAS 限制
get_target_property(_DSWY_DEBUG_TEST_REAL_TARGET dswy_debug_test ALIASED_TARGET)
if(WIN32)
    target_link_libraries(${_DSWY_DEBUG_TEST_REAL_TARGET} PRIVATE dbghelp)
endif()

# ==============================================================================
# ASAN 自拉起管道独立目标（T6 / C10 用户裁定）
# ==============================================================================
# 仅 DSWY_ENABLE_ASAN 启用态构建本目标，关闭态链接集与现状一致；
# comm 依赖只挂在本独立目标上，dswy_debug 核心与 dswy_debug_test 不新增 comm 依赖。
if(DSWY_ENABLE_ASAN)
    mylib_add_library(
        NAME debug_test_asan
        SOURCES
            asan/asan_pipeline.cpp
        DEPENDS
            debug_test
            communication
    )
    add_library(dswy_debug_test_asan ALIAS mylib_debug_test_asan)
endif()
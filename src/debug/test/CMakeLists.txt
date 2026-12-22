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

# ==============================================================================
# ASAN 自拉起管道独立目标（T6 / C10 用户裁定）
# ==============================================================================
# debug::test 框架目标名经本文件核实为 mylib_debug_test，故 ASAN 功能目标名
# 为 mylib_debug_test_asan（后缀挂在框架目标名上）。因为拉起自身要复用库的
# ipc 通讯分支 communication/comm（comm::ProcessPipe），故 comm 依赖只挂在本
# 独立目标上：mylib_debug 核心与 mylib_debug_test 均不新增 comm 依赖；
# 仅 MYLIB_ENABLE_ASAN=ON 时构建本目标，关闭态链接集与现状一致。
if(MYLIB_ENABLE_ASAN)
    mylib_add_library(
        NAME debug_test_asan
        SOURCES
            asan/asan_pipeline.cpp
        DEPENDS
            debug_test
            communication
    )
endif()

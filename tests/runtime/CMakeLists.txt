# ==============================================================================
# 运行时/线程池/内存池测试
# 可执行程序统一输出至 build/tests/<构建类型>/
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（诊断环境变量键 MYLIB_* 旧名由统合层与 env.hpp 回退兼容）
# ------------------------------------------------------------------------------

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/runtime
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/runtime")

# 线程 / 线程池测试
mylib_add_simple_test(test_thread       runtime)
mylib_add_simple_test(test_thread_pool  runtime)
mylib_add_simple_test(test_thread_pool_lightweight runtime debug_test)

# 线程池计算位图 / 主核心上限 / 亲和性绑定 / 退化路径（T2）
mylib_add_simple_test(test_thread_pool_affinity runtime runtime_device debug_test)

# 线程池位图分层定向投递（T3）：16 核/SMT 兄弟序列、忙池 1e6 提交、边提交边关、
# enable_affinity=false 共享队列路径、in_pool_task 嵌套回退
mylib_add_simple_test(test_thread_pool_dispatch runtime runtime_device debug_test)

# 内存池测试
mylib_add_simple_test(test_memory_token    runtime_memory runtime debug_test)
mylib_add_simple_test(test_memory_allocator runtime_memory runtime debug_test)
mylib_add_simple_test(test_buffer_pool     runtime_memory runtime debug_test)
mylib_add_simple_test(test_arena           runtime_memory runtime debug_test)
mylib_add_simple_test(test_typed_pool      runtime_memory runtime debug_test)

# Runtime 统一入口测试（目标名避让 STANDARDS §4.6 的模块聚合目标 test_runtime）
mylib_add_executable(
    NAME test_runtime_entry
    SOURCES test_runtime.cpp
    DEPENDS runtime debug_test
)
add_test(NAME test_runtime_entry COMMAND test_runtime_entry)

# Runtime 集成测试（Runtime + Memory + Thread 协同工作）
mylib_add_executable(
    NAME test_runtime_integration
    SOURCES test_runtime_integration.cpp
    DEPENDS runtime debug_test
)
add_test(NAME test_runtime_integration COMMAND test_runtime_integration)

# 设备能力检测测试
mylib_add_simple_test(test_device runtime runtime_device debug_test)

# 设备显存/内存探测反哺测试（nvidia-smi 后端 + GlobalMemoryStatusEx）
mylib_add_simple_test(test_device_probe runtime runtime_device debug_test)

# 公共 GPU/显存探测能力桩测试（DXGI 主腿 + nvidia-smi 条件腿注入缝）
mylib_add_simple_test(test_gpu_discovery runtime runtime_device debug_test)

# DXGI 进程内枚举后端单测（过滤/字段填充纯函数缝 + 真机冒烟取证）
mylib_add_simple_test(test_dxgi_gpu_probe runtime runtime_device debug_test)
if(MSVC)
    # 异常注入用例需要完整 C++ 栈展开语义，消除 C4530
    target_compile_options(test_dxgi_gpu_probe PRIVATE /EHsc)
endif()

# 受限上下文 additive 诊断单测（子进程被拒/输出被拦/DXGI 异常，probe_failed 语义不变）
mylib_add_simple_test(test_gpu_discovery_diagnostics runtime runtime_device debug_test)
if(MSVC)
    target_compile_options(test_gpu_discovery_diagnostics PRIVATE /EHsc)
endif()

# CPU 拓扑查询测试（runtime/device/cpu_topology + Linux physical_cores 纯函数）
mylib_add_simple_test(test_cpu_topology runtime runtime_device debug_test)
mylib_add_simple_test(test_hwinfo_snapshot runtime runtime_hwinfo debug_test)

# 通用注册表测试
mylib_add_simple_test(test_registry runtime_registry debug_test)

# T1 取证加固：periodic_timer 回调异常计入 errors 并打可读日志，定时线程不死
mylib_add_simple_test(test_periodic_timer_exception runtime debug_test)

# ------------------------------------------------------------------------------
# 线程池基准（T0 基线 / T4 对比）
# 有意不注册 add_test：基准默认不进 ctest 测试集，避免拖慢常规回归。
# 手动运行（Release）：
#   cmake --build build --config Release --target bench_thread_pool
#   build/tests/Release/runtime/bench_thread_pool.exe
# 口径：
#   默认（不设环境变量）        → 每任务日志关闭 = T4 对比的「新默认口径」
#   DSWY_THREAD_POOL_LOG=1     → 恢复每任务日志（旧键 MYLIB_THREAD_POOL_LOG 兼容）（写入日志文件，非控制台；MES::_log
#                                 默认仅落盘，控制台需 set_log_enable(true)，且受 MES
#                                 异步队列上限影响可能丢弃） = 「改造前等价口径」（仅参考）
#                                 日志文件目录：build/tests/Release/runtime/log
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME bench_thread_pool
    SOURCES bench_thread_pool.cpp
    DEPENDS runtime runtime_device
)

# ------------------------------------------------------------------------------
# test_runtime 聚合目标（STANDARDS §4.6）
# ------------------------------------------------------------------------------
# 覆盖本目录全部 test_* 目标（不含 bench_thread_pool 基准）；
# 新增测试目标必须同步追加到 _DSWY_RUNTIME_ALL_TEST_TARGETS，否则聚合目标漏构建。
set(_DSWY_RUNTIME_ALL_TEST_TARGETS
    test_thread
    test_thread_pool
    test_thread_pool_lightweight
    test_thread_pool_affinity
    test_thread_pool_dispatch
    test_memory_token
    test_memory_allocator
    test_buffer_pool
    test_arena
    test_typed_pool
    test_runtime_entry
    test_runtime_integration
    test_device
    test_device_probe
    test_gpu_discovery
    test_dxgi_gpu_probe
    test_gpu_discovery_diagnostics
    test_cpu_topology
    test_hwinfo_snapshot
    test_registry
    test_periodic_timer_exception
)
list(LENGTH _DSWY_RUNTIME_ALL_TEST_TARGETS _DSWY_RUNTIME_ALL_TEST_TARGETS_LEN)
if(_DSWY_RUNTIME_ALL_TEST_TARGETS_LEN EQUAL 0)
    message(WARNING "tests/runtime: _DSWY_RUNTIME_ALL_TEST_TARGETS 为空，聚合目标 test_runtime 未创建")
else()
    add_custom_target(test_runtime DEPENDS ${_DSWY_RUNTIME_ALL_TEST_TARGETS})
    message(STATUS "tests/runtime: 聚合目标 test_runtime 覆盖 ${_DSWY_RUNTIME_ALL_TEST_TARGETS_LEN} 个测试目标")
endif()
unset(_DSWY_RUNTIME_ALL_TEST_TARGETS_LEN)
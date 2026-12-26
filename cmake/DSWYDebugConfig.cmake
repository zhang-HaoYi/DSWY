# ==============================================================================
# DSWY 调试与条件变量 CMake 统合入口
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# 供 debug / runtime / id / file / message 五个模块的 CMakeLists 共同 include。
# 依赖根 CMakeLists 已 include(cmake/Variables.cmake)；声明区只读派生，
# 别名区为双向兼容同步 MYLIB_* 与 DEBUG_BUILD_TESTING，不改写任何既有
# MYLIB_* 选项定义；IDEMPOTENT（include_guard DIRECTORY，按目录作用域执行）。
# ==============================================================================

include_guard(DIRECTORY)

# ==============================================================================
# CMake 变量声明区（DSWY_* 规范名，与现行 MYLIB_* 同名同值）
# ==============================================================================

# 先留存显式 -DDSWY_BUILD_TESTING 传参，供别名区与 DEBUG_BUILD_TESTING 双向同步
if(DEFINED DSWY_BUILD_TESTING)
    set(_DSWY_EXPLICIT_BUILD_TESTING "${DSWY_BUILD_TESTING}")
endif()

set(DSWY_ENABLE_ASAN "${MYLIB_ENABLE_ASAN}")
set(DSWY_ASAN_ACTIVE 0)
if(MYLIB_ENABLE_ASAN OR DEFINED MYLIB_ASAN_ACTIVE)
    set(DSWY_ASAN_ACTIVE 1)
endif()
set(DSWY_BUILD_TESTS "${MYLIB_BUILD_TESTS}")
if(NOT DEFINED DSWY_BUILD_TESTING)
    set(DSWY_BUILD_TESTING "${DEBUG_BUILD_TESTING}")
endif()
set(DSWY_DEBUG_LAYER "${MYLIB_DEBUG_LAYER}")
set(DSWY_V3_PROFILE 0)
if(MYLIB_DEBUG_LAYER)
    set(DSWY_V3_PROFILE 1)
endif()
set(DSWY_DEBUG_PROFILE "${DSWY_V3_PROFILE}")
set(DSWY_PERF_FENCE_STATS "${MYLIB_PERF_FENCE_STATS}")
set(DSWY_V3_E2E_PROFILE "${MYLIB_V3_E2E_PROFILE}")

if(TARGET mylib_message_node)
    set(DSWY_NODE_ENABLED ON)
else()
    set(DSWY_NODE_ENABLED OFF)
endif()
if(httplib_FOUND)
    set(DSWY_HAS_HTTPLIB ON)
else()
    set(DSWY_HAS_HTTPLIB OFF)
endif()

# 运行期诊断环境变量键名（供 CTest 与各模块统一引用）
set(DSWY_DEBUG_LOG_LEVEL "DSWY_DEBUG_LOG_LEVEL")
set(DSWY_ASAN_TEST_INJECT_REPORT "DSWY_ASAN_TEST_INJECT_REPORT")
set(DSWY_ASAN_PIPELINE_TEST_LIVE "DSWY_ASAN_PIPELINE_TEST_LIVE")
set(DSWY_DEBUG_ENV_TRUTH_PROBE "DSWY_DEBUG_ENV_TRUTH_PROBE")
set(DSWY_DEBUG_ENV_RAW_PROBE "DSWY_DEBUG_ENV_RAW_PROBE")
set(DSWY_THREAD_POOL_LOG "DSWY_THREAD_POOL_LOG")
set(DSWY_POOL_FORCE_TOPOLOGY "DSWY_POOL_FORCE_TOPOLOGY")
set(DSWY_POOL_FORCE_BIND_FAIL "DSWY_POOL_FORCE_BIND_FAIL")
set(DSWY_BENCH_PROBE "DSWY_BENCH_PROBE")
set(DSWY_T4_DUMP_INVENTORY "DSWY_T4_DUMP_INVENTORY")
set(DSWY_BENCH_GIT_HEAD "DSWY_BENCH_GIT_HEAD")

# ==============================================================================
# 变量别名向后兼容区（保留 MYLIB_* 与 DEBUG_BUILD_TESTING 双向同步）
# ==============================================================================

set(MYLIB_ENABLE_ASAN "${DSWY_ENABLE_ASAN}")
if(DSWY_ASAN_ACTIVE)
    set(MYLIB_ASAN_ACTIVE 1)
endif()
set(MYLIB_BUILD_TESTS "${DSWY_BUILD_TESTS}")
set(MYLIB_DEBUG_LAYER "${DSWY_DEBUG_LAYER}")
set(MYLIB_V3_PROFILE "${DSWY_V3_PROFILE}")
set(MYLIB_DEBUG_PROFILE "${DSWY_DEBUG_PROFILE}")
set(MYLIB_PERF_FENCE_STATS "${DSWY_PERF_FENCE_STATS}")
set(MYLIB_V3_E2E_PROFILE "${DSWY_V3_E2E_PROFILE}")
set(MYLIB_NODE_ENABLED "${DSWY_NODE_ENABLED}")
set(MYLIB_HAS_HTTPLIB "${DSWY_HAS_HTTPLIB}")

# DEBUG_BUILD_TESTING 是历史 option 入口：显式 -DDSWY_BUILD_TESTING 时回写缓存，
# 反之 -DDEBUG_BUILD_TESTING 已由声明区派生到 DSWY_BUILD_TESTING，两入口严格同值。
if(DEFINED _DSWY_EXPLICIT_BUILD_TESTING)
    if(NOT "${_DSWY_EXPLICIT_BUILD_TESTING}" STREQUAL "${DEBUG_BUILD_TESTING}")
        set(DEBUG_BUILD_TESTING "${_DSWY_EXPLICIT_BUILD_TESTING}" CACHE BOOL "Build the debug::test framework" FORCE)
    endif()
    unset(_DSWY_EXPLICIT_BUILD_TESTING)
endif()
set(MYLIB_BUILD_TESTING "${DSWY_BUILD_TESTING}")

set(MYLIB_DEBUG_LOG_LEVEL "MYLIB_DEBUG_LOG_LEVEL")
set(MYLIB_ASAN_TEST_INJECT_REPORT "MYLIB_ASAN_TEST_INJECT_REPORT")
set(MYLIB_ASAN_PIPELINE_TEST_LIVE "MYLIB_ASAN_PIPELINE_TEST_LIVE")
set(MYLIB_DEBUG_ENV_TRUTH_PROBE "MYLIB_DEBUG_ENV_TRUTH_PROBE")
set(MYLIB_DEBUG_ENV_RAW_PROBE "MYLIB_DEBUG_ENV_RAW_PROBE")
set(MYLIB_THREAD_POOL_LOG "MYLIB_THREAD_POOL_LOG")
set(MYLIB_POOL_FORCE_TOPOLOGY "MYLIB_POOL_FORCE_TOPOLOGY")
set(MYLIB_POOL_FORCE_BIND_FAIL "MYLIB_POOL_FORCE_BIND_FAIL")
set(MYLIB_BENCH_PROBE "MYLIB_BENCH_PROBE")
set(MYLIB_T4_DUMP_INVENTORY "MYLIB_T4_DUMP_INVENTORY")
set(MYLIB_BENCH_GIT_HEAD "MYLIB_BENCH_GIT_HEAD")

# ==============================================================================
# 正文要求合规区（仅使用 DSWY_* 规范名）
# ==============================================================================

set(DSWY_DEBUG_CONFIG_LOADED TRUE)
if(DSWY_DEBUG_LAYER)
    set(DSWY_DEBUG_LAYER_ACTIVE TRUE)
else()
    set(DSWY_DEBUG_LAYER_ACTIVE FALSE)
endif()
if(DSWY_ENABLE_ASAN)
    set(DSWY_ASAN_PIPELINE_ACTIVE TRUE)
else()
    set(DSWY_ASAN_PIPELINE_ACTIVE FALSE)
endif()
message(STATUS "[DSWY] debug config: ASAN=${DSWY_ENABLE_ASAN} BUILD_TESTING=${DSWY_BUILD_TESTING} DEBUG_LAYER=${DSWY_DEBUG_LAYER}")

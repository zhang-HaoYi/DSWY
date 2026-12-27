#pragma once

/// @file debug_config.hpp
/// @brief DSWY 调试与条件变量的规范声明与向后兼容层
///
/// 三段结构：头文件声明区 -> 变量别名向后兼容区 -> 正文要求合规区。
/// 本头仅含预处理器逻辑与宏，不包含任何头、类型或函数，可被任意模块直接引入。
/// 编译期开关使用 0/1 取值，存在性宏（-DXXX 无值）统一定义为 1；
/// 环境变量名以字符串字面量登记，运行期读取经 dswy::debug::env_on /
/// env_canonical 优先取 DSWY_ 键并自动回退 MYLIB_ 键，保证旧脚本逐位兼容。

// ==============================================================================
// 头文件声明区（DSWY_* 规范名；默认值与现行 MYLIB_* 完全一致）
// ==============================================================================

// 构建与诊断开关（CMake 选项 / 全局编译定义，0 = 关，1 = 开）
#ifndef DSWY_ENABLE_ASAN
#  ifdef MYLIB_ENABLE_ASAN
#    define DSWY_ENABLE_ASAN MYLIB_ENABLE_ASAN
#  else
#    define DSWY_ENABLE_ASAN 0
#  endif
#endif

// ASAN 传导宏为存在性语义：仅启用态定义，关闭态保持未定义以兼容 #ifdef 消费点
#ifndef DSWY_ASAN_ACTIVE
#  if defined(MYLIB_ASAN_ACTIVE)
#    define DSWY_ASAN_ACTIVE 1
#  endif
#endif

#ifndef DSWY_BUILD_TESTS
#  ifdef MYLIB_BUILD_TESTS
#    define DSWY_BUILD_TESTS MYLIB_BUILD_TESTS
#  else
#    define DSWY_BUILD_TESTS 0
#  endif
#endif

#ifndef DSWY_BUILD_TESTING
#  ifdef DEBUG_BUILD_TESTING
#    define DSWY_BUILD_TESTING DEBUG_BUILD_TESTING
#  else
#    define DSWY_BUILD_TESTING 0
#  endif
#endif

#ifndef DSWY_DEBUG_LAYER
#  ifdef MYLIB_DEBUG_LAYER
#    define DSWY_DEBUG_LAYER MYLIB_DEBUG_LAYER
#  else
#    define DSWY_DEBUG_LAYER 0
#  endif
#endif

// 强制旋钮（存在性语义）：0 = 强制关，1 = 强制开，未定义 = 跟构型 _DEBUG ? 1 : 0
// 外部 MYLIB_DEBUG_PROFILE_FORCE 优先，保证手改旋钮的旧入口逐位不变
#ifndef DSWY_DEBUG_PROFILE_FORCE
#  ifdef MYLIB_DEBUG_PROFILE_FORCE
#    define DSWY_DEBUG_PROFILE_FORCE MYLIB_DEBUG_PROFILE_FORCE
#  endif
#endif

// 联合调试层主开关：缺省 _DEBUG ? 1 : 0；外部 MYLIB_V3_PROFILE 优先，
// 其余情况由 DSWY_DEBUG_PROFILE_FORCE 决定。外部覆盖优先级最高
#ifndef DSWY_V3_PROFILE
#  if defined(MYLIB_V3_PROFILE)
#    define DSWY_V3_PROFILE MYLIB_V3_PROFILE
#  elif defined(DSWY_DEBUG_PROFILE_FORCE)
#    define DSWY_V3_PROFILE DSWY_DEBUG_PROFILE_FORCE
#  elif defined(_DEBUG)
#    define DSWY_V3_PROFILE 1
#  else
#    define DSWY_V3_PROFILE 0
#  endif
#endif

// 严格派生，不提供独立覆盖口（与旧中立主开关同口径）
#ifndef DSWY_DEBUG_PROFILE
#  define DSWY_DEBUG_PROFILE DSWY_V3_PROFILE
#endif

// 调试/性能旁路开关缺省登记（cmake/Variables.cmake 登记值）
#ifndef DSWY_PERF_FENCE_STATS
#  ifdef MYLIB_PERF_FENCE_STATS
#    define DSWY_PERF_FENCE_STATS MYLIB_PERF_FENCE_STATS
#  else
#    define DSWY_PERF_FENCE_STATS 1
#  endif
#endif

#ifndef DSWY_V3_E2E_PROFILE
#  ifdef MYLIB_V3_E2E_PROFILE
#    define DSWY_V3_E2E_PROFILE MYLIB_V3_E2E_PROFILE
#  else
#    define DSWY_V3_E2E_PROFILE 0
#  endif
#endif

// 存在性语义的特性宏：外部旧名已定义时映射为规范名 1
#if defined(MYLIB_NODE_ENABLED) && !defined(DSWY_NODE_ENABLED)
#  define DSWY_NODE_ENABLED 1
#endif
#if defined(MYLIB_HAS_HTTPLIB) && !defined(DSWY_HAS_HTTPLIB)
#  define DSWY_HAS_HTTPLIB 1
#endif
#if defined(MYLIB_DEVICE_X86) && !defined(DSWY_DEVICE_X86)
#  define DSWY_DEVICE_X86 MYLIB_DEVICE_X86
#endif
#if defined(MYLIB_DEVICE_ARM) && !defined(DSWY_DEVICE_ARM)
#  define DSWY_DEVICE_ARM MYLIB_DEVICE_ARM
#endif
#if !defined(DSWY_DEVICE_X86) && !defined(MYLIB_DEVICE_X86)
#  if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#    define DSWY_DEVICE_X86 1
#  endif
#endif
#if !defined(DSWY_DEVICE_ARM) && !defined(MYLIB_DEVICE_ARM)
#  if defined(__aarch64__) || defined(_M_ARM64) || defined(__arm__) || defined(_M_ARM) || defined(__ARM_NEON) || defined(__ARM_NEON__)
#    define DSWY_DEVICE_ARM 1
#  endif
#endif

// 环境变量名（规范键；运行期读取自动回退旧键）
#ifndef DSWY_DEBUG_LOG_LEVEL
#  ifdef MYLIB_DEBUG_LOG_LEVEL
#    define DSWY_DEBUG_LOG_LEVEL MYLIB_DEBUG_LOG_LEVEL
#  else
#    define DSWY_DEBUG_LOG_LEVEL "DSWY_DEBUG_LOG_LEVEL"
#  endif
#endif
#ifndef DSWY_ASAN_TEST_INJECT_REPORT
#  ifdef MYLIB_ASAN_TEST_INJECT_REPORT
#    define DSWY_ASAN_TEST_INJECT_REPORT MYLIB_ASAN_TEST_INJECT_REPORT
#  else
#    define DSWY_ASAN_TEST_INJECT_REPORT "DSWY_ASAN_TEST_INJECT_REPORT"
#  endif
#endif
#ifndef DSWY_ASAN_PIPELINE_TEST_LIVE
#  ifdef MYLIB_ASAN_PIPELINE_TEST_LIVE
#    define DSWY_ASAN_PIPELINE_TEST_LIVE MYLIB_ASAN_PIPELINE_TEST_LIVE
#  else
#    define DSWY_ASAN_PIPELINE_TEST_LIVE "DSWY_ASAN_PIPELINE_TEST_LIVE"
#  endif
#endif
#ifndef DSWY_DEBUG_ENV_TRUTH_PROBE
#  ifdef MYLIB_DEBUG_ENV_TRUTH_PROBE
#    define DSWY_DEBUG_ENV_TRUTH_PROBE MYLIB_DEBUG_ENV_TRUTH_PROBE
#  else
#    define DSWY_DEBUG_ENV_TRUTH_PROBE "DSWY_DEBUG_ENV_TRUTH_PROBE"
#  endif
#endif
#ifndef DSWY_DEBUG_ENV_RAW_PROBE
#  ifdef MYLIB_DEBUG_ENV_RAW_PROBE
#    define DSWY_DEBUG_ENV_RAW_PROBE MYLIB_DEBUG_ENV_RAW_PROBE
#  else
#    define DSWY_DEBUG_ENV_RAW_PROBE "DSWY_DEBUG_ENV_RAW_PROBE"
#  endif
#endif
#ifndef DSWY_THREAD_POOL_LOG
#  ifdef MYLIB_THREAD_POOL_LOG
#    define DSWY_THREAD_POOL_LOG MYLIB_THREAD_POOL_LOG
#  else
#    define DSWY_THREAD_POOL_LOG "DSWY_THREAD_POOL_LOG"
#  endif
#endif
#ifndef DSWY_POOL_FORCE_TOPOLOGY
#  ifdef MYLIB_POOL_FORCE_TOPOLOGY
#    define DSWY_POOL_FORCE_TOPOLOGY MYLIB_POOL_FORCE_TOPOLOGY
#  else
#    define DSWY_POOL_FORCE_TOPOLOGY "DSWY_POOL_FORCE_TOPOLOGY"
#  endif
#endif
#ifndef DSWY_POOL_FORCE_BIND_FAIL
#  ifdef MYLIB_POOL_FORCE_BIND_FAIL
#    define DSWY_POOL_FORCE_BIND_FAIL MYLIB_POOL_FORCE_BIND_FAIL
#  else
#    define DSWY_POOL_FORCE_BIND_FAIL "DSWY_POOL_FORCE_BIND_FAIL"
#  endif
#endif
#ifndef DSWY_BENCH_PROBE
#  ifdef MYLIB_BENCH_PROBE
#    define DSWY_BENCH_PROBE MYLIB_BENCH_PROBE
#  else
#    define DSWY_BENCH_PROBE "DSWY_BENCH_PROBE"
#  endif
#endif
#ifndef DSWY_T4_DUMP_INVENTORY
#  ifdef MYLIB_T4_DUMP_INVENTORY
#    define DSWY_T4_DUMP_INVENTORY MYLIB_T4_DUMP_INVENTORY
#  else
#    define DSWY_T4_DUMP_INVENTORY "DSWY_T4_DUMP_INVENTORY"
#  endif
#endif
#ifndef DSWY_BENCH_GIT_HEAD
#  ifdef MYLIB_BENCH_GIT_HEAD
#    define DSWY_BENCH_GIT_HEAD MYLIB_BENCH_GIT_HEAD
#  else
#    define DSWY_BENCH_GIT_HEAD "DSWY_BENCH_GIT_HEAD"
#  endif
#endif
// 通信/管道诊断环境键（收尾统合登记：读取点见各模块 CMake 说明）
#ifndef DSWY_PIPE_TRACE
#  define DSWY_PIPE_TRACE "DSWY_PIPE_TRACE"
#endif
#ifndef DSWY_ADB_PATH
#  define DSWY_ADB_PATH "DSWY_ADB_PATH"
#endif
#ifndef DSWY_GIT_PATH
#  define DSWY_GIT_PATH "DSWY_GIT_PATH"
#endif
#ifndef DSWY_FFMPEG_PATH
#  define DSWY_FFMPEG_PATH "DSWY_FFMPEG_PATH"
#endif
#ifndef DSWY_WHISPER_WORKER_EXE
#  define DSWY_WHISPER_WORKER_EXE "DSWY_WHISPER_WORKER_EXE"
#endif
#ifndef DSWY_WHISPER_RUNTIME_PATH
#  define DSWY_WHISPER_RUNTIME_PATH "DSWY_WHISPER_RUNTIME_PATH"
#endif
#ifndef DSWY_ADB_FAKE
#  define DSWY_ADB_FAKE "DSWY_ADB_FAKE"
#endif
#ifndef DSWY_ADB_TEST_DEVICE
#  define DSWY_ADB_TEST_DEVICE "DSWY_ADB_TEST_DEVICE"
#endif
#ifndef DSWY_ADB_TEST_REAL_DEVICE
#  define DSWY_ADB_TEST_REAL_DEVICE "DSWY_ADB_TEST_REAL_DEVICE"
#endif
#ifndef DSWY_ADB_FAKE_STATE
#  define DSWY_ADB_FAKE_STATE "DSWY_ADB_FAKE_STATE"
#endif
#ifndef DSWY_ADB_FAKE_DEVICES
#  define DSWY_ADB_FAKE_DEVICES "DSWY_ADB_FAKE_DEVICES"
#endif
#ifndef DSWY_ADB_FAKE_CONNECT_FAIL
#  define DSWY_ADB_FAKE_CONNECT_FAIL "DSWY_ADB_FAKE_CONNECT_FAIL"
#endif
#ifndef DSWY_ADB_FAKE_INSTALL_FAIL
#  define DSWY_ADB_FAKE_INSTALL_FAIL "DSWY_ADB_FAKE_INSTALL_FAIL"
#endif
#ifndef DSWY_ADB_FAKE_PULL_FAIL
#  define DSWY_ADB_FAKE_PULL_FAIL "DSWY_ADB_FAKE_PULL_FAIL"
#endif
#ifndef DSWY_ADB_FAKE_PULL_WRITE
#  define DSWY_ADB_FAKE_PULL_WRITE "DSWY_ADB_FAKE_PULL_WRITE"
#endif
#ifndef DSWY_ADB_FAKE_PUSH_FAIL
#  define DSWY_ADB_FAKE_PUSH_FAIL "DSWY_ADB_FAKE_PUSH_FAIL"
#endif
#ifndef DSWY_ADB_FAKE_SHELL_PID
#  define DSWY_ADB_FAKE_SHELL_PID "DSWY_ADB_FAKE_SHELL_PID"
#endif
#ifndef DSWY_ADB_FAKE_STATE_FAIL
#  define DSWY_ADB_FAKE_STATE_FAIL "DSWY_ADB_FAKE_STATE_FAIL"
#endif
#ifndef DSWY_ADB_FAKE_DEVICES_FAIL
#  define DSWY_ADB_FAKE_DEVICES_FAIL "DSWY_ADB_FAKE_DEVICES_FAIL"
#endif
#ifndef DSWY_ADB_FAKE_ARGV_DUMP
#  define DSWY_ADB_FAKE_ARGV_DUMP "DSWY_ADB_FAKE_ARGV_DUMP"
#endif
#ifndef DSWY_ADB_FAKE_CONNECT_MARKER
#  define DSWY_ADB_FAKE_CONNECT_MARKER "DSWY_ADB_FAKE_CONNECT_MARKER"
#endif

// ==============================================================================
// 变量别名向后兼容区（旧名 MYLIB_* / DEBUG_BUILD_TESTING 双向兼容）
// ==============================================================================

#ifndef MYLIB_ENABLE_ASAN
#  define MYLIB_ENABLE_ASAN DSWY_ENABLE_ASAN
#endif
#ifndef MYLIB_BUILD_TESTS
#  define MYLIB_BUILD_TESTS DSWY_BUILD_TESTS
#endif
#ifndef DEBUG_BUILD_TESTING
#  define DEBUG_BUILD_TESTING DSWY_BUILD_TESTING
#endif
#ifndef MYLIB_DEBUG_LAYER
#  define MYLIB_DEBUG_LAYER DSWY_DEBUG_LAYER
#endif
#ifndef MYLIB_DEBUG_PROFILE_FORCE
#  if defined(DSWY_DEBUG_PROFILE_FORCE)
#    define MYLIB_DEBUG_PROFILE_FORCE DSWY_DEBUG_PROFILE_FORCE
#  endif
#endif
#ifndef MYLIB_V3_PROFILE
#  define MYLIB_V3_PROFILE DSWY_V3_PROFILE
#endif
#ifndef MYLIB_DEBUG_PROFILE
#  define MYLIB_DEBUG_PROFILE DSWY_DEBUG_PROFILE
#endif
#ifndef MYLIB_PERF_FENCE_STATS
#  define MYLIB_PERF_FENCE_STATS DSWY_PERF_FENCE_STATS
#endif
#ifndef MYLIB_V3_E2E_PROFILE
#  define MYLIB_V3_E2E_PROFILE DSWY_V3_E2E_PROFILE
#endif

// 存在性宏只在新名启用态派生旧名，避免关闭态把 #ifdef 消费点翻为真
#if defined(DSWY_ASAN_ACTIVE) && DSWY_ASAN_ACTIVE && !defined(MYLIB_ASAN_ACTIVE)
#  define MYLIB_ASAN_ACTIVE 1
#endif
#if defined(DSWY_NODE_ENABLED) && DSWY_NODE_ENABLED && !defined(MYLIB_NODE_ENABLED)
#  define MYLIB_NODE_ENABLED 1
#endif
#if defined(DSWY_HAS_HTTPLIB) && DSWY_HAS_HTTPLIB && !defined(MYLIB_HAS_HTTPLIB)
#  define MYLIB_HAS_HTTPLIB 1
#endif
#if defined(DSWY_DEVICE_X86) && DSWY_DEVICE_X86 && !defined(MYLIB_DEVICE_X86)
#  define MYLIB_DEVICE_X86 1
#endif
#if defined(DSWY_DEVICE_ARM) && DSWY_DEVICE_ARM && !defined(MYLIB_DEVICE_ARM)
#  define MYLIB_DEVICE_ARM 1
#endif

// 环境变量旧键登记：供未迁移模块继续以字符串常量引用
#ifndef MYLIB_DEBUG_LOG_LEVEL
#  define MYLIB_DEBUG_LOG_LEVEL "MYLIB_DEBUG_LOG_LEVEL"
#endif
#ifndef MYLIB_ASAN_TEST_INJECT_REPORT
#  define MYLIB_ASAN_TEST_INJECT_REPORT "MYLIB_ASAN_TEST_INJECT_REPORT"
#endif
#ifndef MYLIB_ASAN_PIPELINE_TEST_LIVE
#  define MYLIB_ASAN_PIPELINE_TEST_LIVE "MYLIB_ASAN_PIPELINE_TEST_LIVE"
#endif
#ifndef MYLIB_DEBUG_ENV_TRUTH_PROBE
#  define MYLIB_DEBUG_ENV_TRUTH_PROBE "MYLIB_DEBUG_ENV_TRUTH_PROBE"
#endif
#ifndef MYLIB_DEBUG_ENV_RAW_PROBE
#  define MYLIB_DEBUG_ENV_RAW_PROBE "MYLIB_DEBUG_ENV_RAW_PROBE"
#endif
#ifndef MYLIB_THREAD_POOL_LOG
#  define MYLIB_THREAD_POOL_LOG "MYLIB_THREAD_POOL_LOG"
#endif
#ifndef MYLIB_POOL_FORCE_TOPOLOGY
#  define MYLIB_POOL_FORCE_TOPOLOGY "MYLIB_POOL_FORCE_TOPOLOGY"
#endif
#ifndef MYLIB_POOL_FORCE_BIND_FAIL
#  define MYLIB_POOL_FORCE_BIND_FAIL "MYLIB_POOL_FORCE_BIND_FAIL"
#endif
#ifndef MYLIB_BENCH_PROBE
#  define MYLIB_BENCH_PROBE "MYLIB_BENCH_PROBE"
#endif
#ifndef MYLIB_T4_DUMP_INVENTORY
#  define MYLIB_T4_DUMP_INVENTORY "MYLIB_T4_DUMP_INVENTORY"
#endif
#ifndef MYLIB_BENCH_GIT_HEAD
#  define MYLIB_BENCH_GIT_HEAD "MYLIB_BENCH_GIT_HEAD"
#endif
#ifndef MYLIB_PIPE_TRACE
#  define MYLIB_PIPE_TRACE "MYLIB_PIPE_TRACE"
#endif
#ifndef MYLIB_ADB_PATH
#  define MYLIB_ADB_PATH "MYLIB_ADB_PATH"
#endif
#ifndef MYLIB_GIT_PATH
#  define MYLIB_GIT_PATH "MYLIB_GIT_PATH"
#endif
#ifndef MYLIB_FFMPEG_PATH
#  define MYLIB_FFMPEG_PATH "MYLIB_FFMPEG_PATH"
#endif
#ifndef MYLIB_WHISPER_WORKER_EXE
#  define MYLIB_WHISPER_WORKER_EXE "WHISPER_WORKER_EXE"
#endif
#ifndef MYLIB_WHISPER_RUNTIME_PATH
#  define MYLIB_WHISPER_RUNTIME_PATH "WHISPER_RUNTIME_PATH"
#endif
#ifndef MYLIB_ADB_FAKE
#  define MYLIB_ADB_FAKE "MYLIB_ADB_FAKE"
#endif
#ifndef MYLIB_ADB_TEST_DEVICE
#  define MYLIB_ADB_TEST_DEVICE "MYLIB_ADB_TEST_DEVICE"
#endif
#ifndef MYLIB_ADB_TEST_REAL_DEVICE
#  define MYLIB_ADB_TEST_REAL_DEVICE "MYLIB_ADB_TEST_REAL_DEVICE"
#endif
#ifndef MYLIB_ADB_FAKE_STATE
#  define MYLIB_ADB_FAKE_STATE "MYLIB_ADB_FAKE_STATE"
#endif
#ifndef MYLIB_ADB_FAKE_DEVICES
#  define MYLIB_ADB_FAKE_DEVICES "MYLIB_ADB_FAKE_DEVICES"
#endif
#ifndef MYLIB_ADB_FAKE_CONNECT_FAIL
#  define MYLIB_ADB_FAKE_CONNECT_FAIL "MYLIB_ADB_FAKE_CONNECT_FAIL"
#endif
#ifndef MYLIB_ADB_FAKE_INSTALL_FAIL
#  define MYLIB_ADB_FAKE_INSTALL_FAIL "MYLIB_ADB_FAKE_INSTALL_FAIL"
#endif
#ifndef MYLIB_ADB_FAKE_PULL_FAIL
#  define MYLIB_ADB_FAKE_PULL_FAIL "MYLIB_ADB_FAKE_PULL_FAIL"
#endif
#ifndef MYLIB_ADB_FAKE_PULL_WRITE
#  define MYLIB_ADB_FAKE_PULL_WRITE "MYLIB_ADB_FAKE_PULL_WRITE"
#endif
#ifndef MYLIB_ADB_FAKE_PUSH_FAIL
#  define MYLIB_ADB_FAKE_PUSH_FAIL "MYLIB_ADB_FAKE_PUSH_FAIL"
#endif
#ifndef MYLIB_ADB_FAKE_SHELL_PID
#  define MYLIB_ADB_FAKE_SHELL_PID "MYLIB_ADB_FAKE_SHELL_PID"
#endif
#ifndef MYLIB_ADB_FAKE_STATE_FAIL
#  define MYLIB_ADB_FAKE_STATE_FAIL "MYLIB_ADB_FAKE_STATE_FAIL"
#endif
#ifndef MYLIB_ADB_FAKE_DEVICES_FAIL
#  define MYLIB_ADB_FAKE_DEVICES_FAIL "MYLIB_ADB_FAKE_DEVICES_FAIL"
#endif
#ifndef MYLIB_ADB_FAKE_ARGV_DUMP
#  define MYLIB_ADB_FAKE_ARGV_DUMP "MYLIB_ADB_FAKE_ARGV_DUMP"
#endif
#ifndef MYLIB_ADB_FAKE_CONNECT_MARKER
#  define MYLIB_ADB_FAKE_CONNECT_MARKER "MYLIB_ADB_FAKE_CONNECT_MARKER"
#endif

// 旧名单独覆盖保护：外部手写 MYLIB_DEBUG_PROFILE 时必须与规范名同值
#if defined(MYLIB_DEBUG_PROFILE) && MYLIB_DEBUG_PROFILE != DSWY_DEBUG_PROFILE
#  error "MYLIB_DEBUG_PROFILE 禁止单独覆盖，必须与 DSWY_DEBUG_PROFILE 同值"
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

#define DSWY_DEBUG_CONFIG_LOADED 1

#if defined(DSWY_DEBUG_PROFILE_FORCE) && DSWY_DEBUG_PROFILE_FORCE != 0 && DSWY_DEBUG_PROFILE_FORCE != 1
#  error "DSWY_DEBUG_PROFILE_FORCE 只允许 0（强制关）或 1（强制开）；不定义表示跟构型"
#endif

#if DSWY_V3_PROFILE != 0 && DSWY_V3_PROFILE != 1
#  error "DSWY_V3_PROFILE 只允许 0（关闭）或 1（开启）"
#endif

#if DSWY_DEBUG_PROFILE != DSWY_V3_PROFILE
#  error "DSWY_DEBUG_PROFILE 必须由 DSWY_V3_PROFILE 派生，禁止单独覆盖"
#endif

#if DSWY_V3_E2E_PROFILE != 0 && DSWY_V3_E2E_PROFILE != 1
#  error "DSWY_V3_E2E_PROFILE 只允许 0（关闭）或 1（开启）"
#endif

#if DSWY_ENABLE_ASAN != 0 && DSWY_ENABLE_ASAN != 1
#  error "DSWY_ENABLE_ASAN 只允许 0（关闭）或 1（开启）"
#endif

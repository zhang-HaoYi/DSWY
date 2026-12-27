#pragma once

/**
 * @file network_compat.hpp
 * @brief network 模块 DSWY_* 规范宏与 MYLIB_* 向后兼容层
 *
 * 三段结构：头文件声明区 -> 变量别名向后兼容区 -> 正文要求合规区。
 * 声明区只定义 DSWY_* 规范名；兼容区回写 MYLIB_* 旧名，保证旧脚本逐位不变；
 * 正文仅使用 DSWY_* 规范名。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名；缺省语义与现行 MYLIB_* 逐位一致）
// ==============================================================================

#include "../config.hpp"
#include "../debug/debug_config.hpp"

// OpenSSL 条件开关为存在性语义：仅启用态定义，关闭态保持未定义以兼容 #ifdef 消费点
#if defined(MYLIB_SSL_ENABLED) && !defined(DSWY_SSL_ENABLED)
#  define DSWY_SSL_ENABLED 1
#endif

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

#if defined(DSWY_SSL_ENABLED) && !defined(MYLIB_SSL_ENABLED)
#  define MYLIB_SSL_ENABLED 1
#endif

// MYLIB_PLATFORM_* / MYLIB_STATIC / MYLIB_EXPORTS 由 include/config.hpp 统一回写，
// DSWY_* 调试与条件变量由 include/debug/debug_config.hpp 统一调控。

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

#define DSWY_NETWORK_COMPAT_LOADED 1

#pragma once

// config.hpp - DSWY 根配置头：DSWY_API 导出宏与平台/字长宏的唯一定义源头
//
// 三段结构：头文件声明区 -> 变量别名向后兼容区 -> 正文要求合规区。
// 规范名为 DSWY_*；MYLIB_* 旧名在别名区映射，语义逐位不变。

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================

// 平台与字长宏（平台宏可能已由 CMake 平台配置注入编译定义，故先判重）
#ifdef _WIN32
#  ifndef DSWY_PLATFORM_WINDOWS
#    define DSWY_PLATFORM_WINDOWS
#  endif
#  define DSWY_PATH_SEPARATOR '\\'
#elif defined(__linux__)
#  ifndef DSWY_PLATFORM_LINUX
#    define DSWY_PLATFORM_LINUX
#  endif
#  define DSWY_PATH_SEPARATOR '/'
#elif defined(__APPLE__)
#  ifndef DSWY_PLATFORM_MACOS
#    define DSWY_PLATFORM_MACOS
#  endif
#  define DSWY_PATH_SEPARATOR '/'
#endif

#if (defined(__linux__) || defined(__APPLE__) || defined(__unix__)) && !defined(DSWY_PLATFORM_UNIX)
#  define DSWY_PLATFORM_UNIX
#endif

#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__)
#  define DSWY_64BIT
#else
#  define DSWY_32BIT
#endif

#ifndef DSWY_CONFIG_LOADED
#  define DSWY_CONFIG_LOADED 1
#endif

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名与旧输入宏映射到 DSWY_* 规范名）
// ==============================================================================

// 旧构建输入宏：MYLIB_STATIC / MYLIB_EXPORTS 映射到 DSWY_* 同名开关
#if defined(MYLIB_STATIC) && !defined(DSWY_STATIC)
#  define DSWY_STATIC 1
#endif
#if defined(MYLIB_EXPORTS) && !defined(DSWY_EXPORTS)
#  define DSWY_EXPORTS 1
#endif

// 旧输出宏：MYLIB_API 等映射到 DSWY_* 规范名（展开时求值，与 DSWY_* 同值）
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

#ifdef _WIN32
#  ifndef MYLIB_PLATFORM_WINDOWS
#    define MYLIB_PLATFORM_WINDOWS DSWY_PLATFORM_WINDOWS
#  endif
#elif defined(__linux__)
#  ifndef MYLIB_PLATFORM_LINUX
#    define MYLIB_PLATFORM_LINUX DSWY_PLATFORM_LINUX
#  endif
#elif defined(__APPLE__)
#  ifndef MYLIB_PLATFORM_MACOS
#    define MYLIB_PLATFORM_MACOS DSWY_PLATFORM_MACOS
#  endif
#endif

#if defined(DSWY_PLATFORM_UNIX) && !defined(MYLIB_PLATFORM_UNIX)
#  define MYLIB_PLATFORM_UNIX DSWY_PLATFORM_UNIX
#endif

#ifndef MYLIB_PATH_SEPARATOR
#  define MYLIB_PATH_SEPARATOR DSWY_PATH_SEPARATOR
#endif

#if defined(DSWY_64BIT) && !defined(MYLIB_64BIT)
#  define MYLIB_64BIT DSWY_64BIT
#endif
#if defined(DSWY_32BIT) && !defined(MYLIB_32BIT)
#  define MYLIB_32BIT DSWY_32BIT
#endif

#ifndef MYLIB_CONFIG_LOADED
#  define MYLIB_CONFIG_LOADED DSWY_CONFIG_LOADED
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

// 导出宏：静态构建优先，其余按 _WIN32 / GCC-Clang 分别决定导出或导入
#if defined(DSWY_STATIC)
#  define DSWY_API
#else
#  if defined(_WIN32)
#    if defined(DSWY_EXPORTS)
#      define DSWY_API __declspec(dllexport)
#    else
#      define DSWY_API __declspec(dllimport)
#    endif
#  elif defined(__GNUC__) || defined(__clang__)
#    if defined(DSWY_EXPORTS)
#      define DSWY_API __attribute__((visibility("default")))
#    else
#      define DSWY_API
#    endif
#  else
#    define DSWY_API
#  endif
#endif

#if DSWY_CONFIG_LOADED != 1
#  error "DSWY_CONFIG_LOADED 必须为 1"
#endif

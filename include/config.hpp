#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；缺省语义与现行 MYLIB_* 逐位一致）
// ==============================================================================

// 导出宏：静态构建优先，其余按 _WIN32 / GCC-Clang 分别决定导出或导入
#if defined(DSWY_STATIC) || defined(MYLIB_STATIC)
#  define DSWY_API
#else
#  if defined(_WIN32)
#    if defined(DSWY_EXPORTS) || defined(MYLIB_EXPORTS)
#      define DSWY_API __declspec(dllexport)
#    else
#      define DSWY_API __declspec(dllimport)
#    endif
#  elif defined(__GNUC__) || defined(__clang__)
#    if defined(DSWY_EXPORTS) || defined(MYLIB_EXPORTS)
#      define DSWY_API __attribute__((visibility("default")))
#    else
#      define DSWY_API
#    endif
#  else
#    define DSWY_API
#  endif
#endif

// 平台与字长宏
#ifdef _WIN32
#  define DSWY_PLATFORM_WINDOWS
#  define DSWY_PATH_SEPARATOR '\\'
#elif defined(__linux__)
#  define DSWY_PLATFORM_LINUX
#  define DSWY_PATH_SEPARATOR '/'
#elif defined(__APPLE__)
#  define DSWY_PLATFORM_MACOS
#  define DSWY_PATH_SEPARATOR '/'
#endif

#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__)
#  define DSWY_64BIT
#else
#  define DSWY_32BIT
#endif

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，未迁移模块逐位不变）
// ==============================================================================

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

#ifndef MYLIB_PATH_SEPARATOR
#  define MYLIB_PATH_SEPARATOR DSWY_PATH_SEPARATOR
#endif

#if defined(DSWY_64BIT) && !defined(MYLIB_64BIT)
#  define MYLIB_64BIT DSWY_64BIT
#endif
#if defined(DSWY_32BIT) && !defined(MYLIB_32BIT)
#  define MYLIB_32BIT DSWY_32BIT
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

#define DSWY_CONFIG_LOADED 1

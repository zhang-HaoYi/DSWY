#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名；数值与 cmake/Variables.cmake 的 1.14.35 一致）
// ==============================================================================

namespace dswy {}

#ifndef DSWY_VERSION_MAJOR
#  ifdef MYLIB_VERSION_MAJOR
#    define DSWY_VERSION_MAJOR MYLIB_VERSION_MAJOR
#  else
#    define DSWY_VERSION_MAJOR 1
#  endif
#endif

#ifndef DSWY_VERSION_MINOR
#  ifdef MYLIB_VERSION_MINOR
#    define DSWY_VERSION_MINOR MYLIB_VERSION_MINOR
#  else
#    define DSWY_VERSION_MINOR 14
#  endif
#endif

#ifndef DSWY_VERSION_PATCH
#  ifdef MYLIB_VERSION_PATCH
#    define DSWY_VERSION_PATCH MYLIB_VERSION_PATCH
#  else
#    define DSWY_VERSION_PATCH 35
#  endif
#endif

#ifndef DSWY_VERSION_STRING
#  ifdef MYLIB_VERSION_STRING
#    define DSWY_VERSION_STRING MYLIB_VERSION_STRING
#  else
#    define DSWY_VERSION_STRING "1.14.35"
#  endif
#endif

#ifndef DSWY_VERSION
#  ifdef MYLIB_VERSION
#    define DSWY_VERSION MYLIB_VERSION
#  else
#    define DSWY_VERSION ((DSWY_VERSION_MAJOR << 16) | (DSWY_VERSION_MINOR << 8) | DSWY_VERSION_PATCH)
#  endif
#endif

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_*，namespace mylib 转发到 dswy）
// ==============================================================================

#ifndef MYLIB_VERSION_MAJOR
#  define MYLIB_VERSION_MAJOR DSWY_VERSION_MAJOR
#endif
#ifndef MYLIB_VERSION_MINOR
#  define MYLIB_VERSION_MINOR DSWY_VERSION_MINOR
#endif
#ifndef MYLIB_VERSION_PATCH
#  define MYLIB_VERSION_PATCH DSWY_VERSION_PATCH
#endif
#ifndef MYLIB_VERSION_STRING
#  define MYLIB_VERSION_STRING DSWY_VERSION_STRING
#endif
#ifndef MYLIB_VERSION
#  define MYLIB_VERSION DSWY_VERSION
#endif

namespace mylib {
using dswy::version_major;
using dswy::version_minor;
using dswy::version_patch;
using dswy::version_string;
using dswy::version;
}

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================

namespace dswy {
constexpr int version_major = DSWY_VERSION_MAJOR;
constexpr int version_minor = DSWY_VERSION_MINOR;
constexpr int version_patch = DSWY_VERSION_PATCH;
constexpr const char* version_string = DSWY_VERSION_STRING;
constexpr int version = DSWY_VERSION;
}

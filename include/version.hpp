#pragma once

// version.hpp - DSWY 版本号根头
//
// 三段结构：头文件声明区 -> 变量别名向后兼容区 -> 正文要求合规区。
// 规范名为 DSWY_VERSION* 宏与 dswy::version* 常量；MYLIB_VERSION* 旧宏与
// mylib::version* 旧名在别名区映射，数值与 cmake/Variables.cmake 一致。

// ==============================================================================
// 头文件声明区（DSWY_* 规范名；数值与 cmake/Variables.cmake 的 1.14.35 一致）
// ==============================================================================

#ifndef DSWY_VERSION_MAJOR
#  define DSWY_VERSION_MAJOR 1
#endif

#ifndef DSWY_VERSION_MINOR
#  define DSWY_VERSION_MINOR 14
#endif

#ifndef DSWY_VERSION_PATCH
#  define DSWY_VERSION_PATCH 35
#endif

#ifndef DSWY_VERSION_STRING
#  define DSWY_VERSION_STRING "1.14.35"
#endif

#ifndef DSWY_VERSION
#  define DSWY_VERSION ((DSWY_VERSION_MAJOR << 16) | (DSWY_VERSION_MINOR << 8) | DSWY_VERSION_PATCH)
#endif

namespace dswy {
constexpr int version_major = DSWY_VERSION_MAJOR;
constexpr int version_minor = DSWY_VERSION_MINOR;
constexpr int version_patch = DSWY_VERSION_PATCH;
constexpr const char* version_string = DSWY_VERSION_STRING;
constexpr int version = DSWY_VERSION;
}  // namespace dswy

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧宏映射到 DSWY_*，namespace mylib 转发到 dswy）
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
}  // namespace mylib

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================

namespace dswy {
static_assert(version == ((version_major << 16) | (version_minor << 8) | version_patch),
              "DSWY_VERSION 与三段版本号不一致");
static_assert(version_major >= 0 && version_minor >= 0 && version_patch >= 0,
              "版本号分量不得为负");
}  // namespace dswy

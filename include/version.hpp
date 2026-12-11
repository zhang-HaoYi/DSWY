#pragma once

#define MYLIB_VERSION_MAJOR 1
#define MYLIB_VERSION_MINOR 14
#define MYLIB_VERSION_PATCH 35

#define MYLIB_VERSION_STRING "1.14.35"
#define MYLIB_VERSION ((MYLIB_VERSION_MAJOR << 16) | (MYLIB_VERSION_MINOR << 8) | MYLIB_VERSION_PATCH)

namespace mylib {
constexpr int version_major = MYLIB_VERSION_MAJOR;
constexpr int version_minor = MYLIB_VERSION_MINOR;
constexpr int version_patch = MYLIB_VERSION_PATCH;
constexpr const char* version_string = MYLIB_VERSION_STRING;
}

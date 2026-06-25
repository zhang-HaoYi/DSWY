#pragma once

#ifdef MYLIB_STATIC
  #define MYLIB_API
#else
  #ifdef _WIN32
    #ifdef MYLIB_EXPORTS
      #define MYLIB_API __declspec(dllexport)
    #else
      #define MYLIB_API __declspec(dllimport)
    #endif
  #elif defined(__GNUC__) || defined(__clang__)
    #ifdef MYLIB_EXPORTS
      #define MYLIB_API __attribute__((visibility("default")))
    #else
      #define MYLIB_API
    #endif
  #else
    #define MYLIB_API
  #endif
#endif

#ifdef _WIN32
  #ifndef MYLIB_PLATFORM_WINDOWS
  #define MYLIB_PLATFORM_WINDOWS
  #endif
  #define MYLIB_PATH_SEPARATOR '\\'
#elif defined(__linux__)
  #ifndef MYLIB_PLATFORM_LINUX
  #define MYLIB_PLATFORM_LINUX
  #endif
  #define MYLIB_PATH_SEPARATOR '/'
#elif defined(__APPLE__)
  #ifndef MYLIB_PLATFORM_MACOS
  #define MYLIB_PLATFORM_MACOS
  #endif
  #define MYLIB_PATH_SEPARATOR '/'
#endif

#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__)
  #define MYLIB_64BIT
#else
  #define MYLIB_32BIT
#endif

#pragma once

#include "../config.hpp"

namespace debug {

/// 断言处理器签名
/// @param expression 断言表达式字符串
/// @param file       源文件名
/// @param line       行号
/// @param message    详细消息
/// @return true 继续执行, false 中断
using assert_callback = bool(const char* expression,
                              const char* file,
                              int         line,
                              const char* message);

/// 安装自定义断言处理器
/// @param handler 处理器函数指针（nullptr 卸载当前处理器）
/// @return 被替换的旧处理器，用于链式调用
DSWY_API assert_callback* set_assert_handler(assert_callback* handler);

/// 安装默认断言处理器
/// 行为：打印调用栈到 stderr，然后继续执行
DSWY_API void install_default_assert_handler();

/// 手动触发断言检查
/// 无论在什么模式下都会调用已注册的处理器
/// @param expression 断言表达式
/// @param file       源文件名（通常 __FILE__）
/// @param line       行号（通常 __LINE__）
/// @param message    可选的描述消息
DSWY_API void debug_assertion_failed(const char* expression,
                                     const char* file,
                                     int         line,
                                     const char* message = nullptr);

/// 断言的便捷宏
#ifndef NDEBUG
#define DEBUG_ASSERT(expr, msg) \
    do { \
        if (!(expr)) { \
            ::debug::debug_assertion_failed(#expr, __FILE__, __LINE__, msg); \
        } \
    } while (false)
#else
#define DEBUG_ASSERT(expr, msg) ((void)0)
#endif

} // namespace debug

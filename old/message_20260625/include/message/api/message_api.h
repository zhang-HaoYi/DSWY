#pragma once

/**
 * @file message_api.h
 * @brief 对外 API 层：print 模板重载与便捷宏
 *
 * 提供基于 {} 的格式化 print 重载，支持任意数量和类型的参数。
 * 内置占位符（{EXE_PATH} 等）在基础 print() 中已自动展开。
 *
 * 用法示例：
 *   print(MES::_inf, "程序路径: {EXE_PATH}, 系统: {SYSTEM_TYPE}");
 *   print(MES::_dbg, "计算和: a+b={}, c+d={}", 10+20, 3.14*2);
 *   LOG_INFO("版本: {TIMESTAMP}, PID: {PID}");
 */

#include "../fmt/message_fmt.h"
#include "../print.hpp"

// ==================== 多参数模板重载（内置占位符 + {} 替换） ====================

/**
 * @brief 格式化输出（支持 {} 占位符和内置占位符）— std::string 格式串版本
 *
 * 两阶段处理：
 *   1. 替换内置占位符：{EXE_PATH}, {SYSTEM_TYPE}, {DATE}, {TIME}, {TIMESTAMP}, {PID}, {TID}
 *   2. 按顺序替换 {} 为实际参数值
 *
 * @param type     日志级别（MES::_inf / _log / _war / _err）
 * @param fmt_str  格式字符串，包含 {} 或内置占位符
 * @param args     要替换 {} 的参数（支持任意可流式输出的类型）
 * @return 输出行号
 */
template<typename... Args,
         typename = std::enable_if_t<(sizeof...(Args) > 0)>>
unsigned int print(MES::print_type type, const std::string& fmt_str, const Args&... args) {
    std::string result = MES::fmt::format_with_placeholders(fmt_str, args...);
    return ::print(type, std::move(result), false);
}

/**
 * @brief 格式化输出 — const char* 格式串版本（便捷重载）
 */
template<typename... Args,
         typename = std::enable_if_t<(sizeof...(Args) > 0)>>
unsigned int print(MES::print_type type, const char* fmt_str, const Args&... args) {
    std::string result = MES::fmt::format_with_placeholders(std::string(fmt_str), args...);
    return ::print(type, std::move(result), false);
}

// ==================== 便捷宏 ====================

/**
 * @brief 信息日志宏
 * @example LOG_INFO("值: {}", 42);
 * @example LOG_INFO("{EXE_PATH}/config.json");
 */
#ifndef LOG_INFO
#define LOG_INFO(...) ::print(MES::_inf, __VA_ARGS__)
#endif

/**
 * @brief 调试日志宏（需 set_log_enable(true) 才会输出）
 * @example LOG_LOG("变量 x = {}", x);
 */
#ifndef LOG_LOG
#define LOG_LOG(...) ::print(MES::_log, __VA_ARGS__)
#endif

/**
 * @brief 警告日志宏
 * @example LOG_WARN("阈值超过: {}", threshold);
 */
#ifndef LOG_WARN
#define LOG_WARN(...) ::print(MES::_war, __VA_ARGS__)
#endif

/**
 * @brief 错误日志宏
 * @example LOG_ERROR("文件不存在: {EXE_PATH}/data.txt");
 */
#ifndef LOG_ERROR
#define LOG_ERROR(...) ::print(MES::_err, __VA_ARGS__)
#endif

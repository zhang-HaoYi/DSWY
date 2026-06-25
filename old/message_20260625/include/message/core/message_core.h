#pragma once

/**
 * @file message_core.h
 * @brief 核心层聚合头文件
 *
 * 统一引入消息模块的核心基础设施：
 *   - ANSI 转义码定义
 *   - 控制台管理（单例模式）
 *   - 日志归档配置
 *   - 日志级别、格式化输出、异步日志文件管理
 *
 * 适用于只需要核心功能、不需要 {} 格式化的场景。
 */

#include "../ansi.hpp"
#include "../console.hpp"
#include "../log_archive_config.hpp"
#include "../print.hpp"

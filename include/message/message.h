#pragma once

/**
 * @file message.h
 * @brief 消息模块兼容转发头文件
 *
 * 作为消息模块的统一入口，包含所有子层头文件：
 *   - 核心层（core）：级别定义、控制台管理、基础输出
 *   - 格式化层（fmt）：{} 占位符引擎、内置占位符注册
 *   - API 层（api）：print 模板重载、便捷宏
 *
 * 旧代码可安全使用 #include "message/message.h"，所有原有符号保持可见。
 */

#include "core/message_core.h"
#include "fmt/message_fmt.h"
#include "api/message_api.h"

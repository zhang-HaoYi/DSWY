/**
 * @file help_text.h
 * @brief --help 静态帮助文本（方案 0.1 #9，前端本地输出，无业务逻辑）
 */

#pragma once

namespace lingshu {

/// 打印静态帮助文本到 std::cout（argv 表驱动，覆盖 9 种模式、互斥规则、退出码约定）
void print_help();

} // namespace lingshu

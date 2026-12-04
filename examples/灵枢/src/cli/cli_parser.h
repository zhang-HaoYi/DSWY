/**
 * @file cli_parser.h
 * @brief 命令矩阵解析：按方案 0.1 的 9 种启动模式与互斥规则解析 UTF-8 argv
 */

#pragma once

#include <string>
#include <vector>

#include "cli/cli_options.h"

namespace lingshu {

/// 解析 UTF-8 参数表（argv[1..]）→ 命令矩阵结果
/// 参数类错误一律 ok=false、exit_code=2；--help 命中时 mode=RunMode::help
CliParseResult parse_cli(const std::vector<std::string>& args);

} // namespace lingshu

/**
 * @file role_server.h
 * @brief 后端常驻角色接缝（方案 0.1 #2，T4 填充实现）
 */

#pragma once

#include "cli/cli_options.h"

namespace lingshu {

/// 以后端常驻角色运行：T4 在此填充本地 HTTP 三端点、lingshu.ctl、config 与业务路由
/// opts.port 为 --port 原值（0 表示未给，由 T4 按 ctl > config > 默认 8765 取值）
int run_server(const CliOptions& opts);

} // namespace lingshu

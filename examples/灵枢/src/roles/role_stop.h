/**
 * @file role_stop.h
 * @brief 前端本地停机角色接缝（--stop，用户裁定追加；偏差台账：原方案 §3
 *        「不加 --stop」被推翻）
 */

#pragma once

#include "cli/cli_options.h"

namespace lingshu {

/// 执行 --stop：读 exe 旁 lingshu.ctl 取 port/token -> 探活 /health ->
/// POST /admin/shutdown（Bearer token）-> 打印停机结果退出 0；
/// 探活失败（无 ctl / 后端未起）打印明确提示退出 3。不拉起后端。
int run_stop(const CliOptions& opts);

} // namespace lingshu

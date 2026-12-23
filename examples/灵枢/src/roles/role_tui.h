/**
 * @file role_tui.h
 * @brief 终端 TUI 角色接缝（--TUI/--tui，T3）
 *
 * 与 run_launcher 同构的后端就绪链（端口三档 -> 探活 -> 拉起 -> 就绪），
 * 就绪后进入全屏终端 TUI 主循环（examples/灵枢/src/ui/lingshu_tui.h）。
 * 本角色不受 LINGSHU_BUILD_UI 管辖（约束 C1）。
 */

#pragma once

#include "cli/cli_options.h"

namespace lingshu {

/// 以终端 TUI 角色运行：读 ctl/config 端口探活，未就绪则重入自身 --server 并等就绪，
/// 就绪后进入 TUI 主循环；拉起或就绪失败打印原因并退 3。
int run_tui(const CliOptions& opts);

} // namespace lingshu

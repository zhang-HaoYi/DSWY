/**
 * @file role_launcher.h
 * @brief 前端启动器角色接缝（方案 0.1 #1，T7 填充实现）
 */

#pragma once

#include "cli/cli_options.h"

namespace lingshu {

/// 以无参前端启动器角色运行：读 ctl/config 端口探活，未就绪则重入自身 --server，
/// 就绪后 LINGSHU_BUILD_UI=ON 进入 UI 占位接口、OFF 打印后端地址并退出 0。
int run_launcher(const CliOptions& opts);

} // namespace lingshu

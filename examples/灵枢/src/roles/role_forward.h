/**
 * @file role_forward.h
 * @brief 业务命令转发角色接缝（方案 0.1 #3-#8，T7 填充实现）
 */

#pragma once

#include "cli/cli_options.h"

namespace lingshu {

/// 执行业务命令（#3-#8）：T7 在此填充「读 lingshu.ctl 取 port/token ->
/// POST /api/command {cmd,args} -> 打印 data 或 error -> 按方案 0.1 退出码退出」
/// opts.mode 为解析好的命令模式，opts.operands 为该命令的操作数
int run_business_command(const CliOptions& opts);

/// 执行 --task 任务查询：单次 GET /api/task，解析后展示运行中模型与任务列表即退。
/// 不轮询、不拉起后端；后端不可达或协议错退 3，业务码透传（约束 C1/C2）。
int run_task_query(const CliOptions& opts);

} // namespace lingshu

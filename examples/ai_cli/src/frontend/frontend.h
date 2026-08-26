/**
 * @file frontend.h
 * @brief ai-cli 前端（客户端）：只读 + 只发
 *
 * 职责边界：
 *   - 只向后端发送信息（探测存活、拉起后端、提交训练配置、退出时关闭后端）
 *   - 只读取后端数据并展示（轮询 GET /api/train_models、/api/sysinfo 与 /api/logs）
 *   - 不执行任何系统命令采集（性能监控已转移至服务端）
 *
 * 拆分依据（从 main.cpp 上移）：前端/后端区分逻辑交由 main.cpp，其余客户端交互
 * 收敛于此。
 */

#pragma once

#include <cstdint>

namespace app {

/// 前端主入口：探测/拉起后端 → 终端 UI 菜单交互；退出时按 persist 决定是否关闭后端
int run_frontend(uint16_t port, bool persist);

}  // namespace app
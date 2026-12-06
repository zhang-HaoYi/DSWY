/**
 * @file role_run.h
 * @brief 本地运行会话角色（--run <模型名>，T7）
 *
 * 职责（方案 §4 关键决策 + §6 T7）：
 *   - 闸门判定与 llama-server 拉起都在**本进程内**用库接口完成
 *     （resource_gate + comm::llama::LlamaServer），不反向调后端
 *     /api/command 或 /api/resource/*（C1）；
 *   - 拉起后登记 run_registry（带真实 llama-server PID），供 /api/resource/release
 *     定位并强制终止会话；
 *   - 交互循环在前端进程内**直连 llama 监听端口**，用 T1 流式 transport 读 SSE
 *     逐 token 打印（后端同步 handler 无法中转 SSE 长流）；
 *   - 退出（exit / EOF / Ctrl+C / 异常路径）统一收尾：停 llama-server →
 *     清注册表 → 释放闸门记账。
 *
 * 端口纪律（C6）：绝不占用、探测、杀 8765 上的用户自有实例。
 * 输出纪律（C4）：所有打印只用 std::cout/std::cerr，绝不走 MES。
 * 退出码（C3）：0 正常退出；1 业务失败；2 参数非法；3 探测/拉起/就绪失败。
 */

#pragma once

#include "cli/cli_options.h"

namespace lingshu {

/// 以 --run 运行会话角色运行；返回进程退出码（0/1/2/3）
int run_session(const CliOptions& opts);

}  // namespace lingshu

/**
 * @file role_run.h
 * @brief 本地运行会话角色（--run <模型名>，T7 建立，T6 改为后端 v1 API 客户端）
 *
 * 职责（方案 4 关键决策「所有权」+ 6 T6）：
 *   - 探活/复用灵枢后端（lingshu.ctl 优先，缺失则重入自身 --server 拉起），
 *     与后端只经 POST /lingshu/v1/chat/completions 会话端点通信（C1）；
 *   - 不再在本进程拉起 llama-server、不再登记 run_registry、不再走资源闸门、
 *     不再安装外部调控钩子：这些全归常驻后端（所有权裁定），llama 进程由后端
 *     持有，--run 只是 v1 API 客户端；
 *   - 交互循环在前端进程内读 SSE 逐 token 打印（roles/run_chat.cpp），对话历史
 *     由前端 vector 滑窗维护并逐轮携带（C12，cil_max_history 语义不变）；
 *   - 退出（exit / EOF / Ctrl+C / 异常路径）统一收尾：只停本会话亲自拉起的
 *     后端（复用的实例不动），停机只走 /admin/shutdown，绝不按端口扫杀进程。
 *
 * 端口纪律（C6）：绝不占用、探测、杀 8765 上的用户自有实例。
 * 输出纪律（C4）：所有打印只用 std::cout/std::cerr，绝不走 MES。
 * 退出码（C3）：0 正常退出；1 业务失败；2 参数非法；3 后端拉起/就绪失败。
 */

#pragma once

#include "cli/cli_options.h"

namespace lingshu {

/// 以 --run 运行会话角色运行；返回进程退出码（0/1/2/3）
int run_session(const CliOptions& opts);

}  // namespace lingshu

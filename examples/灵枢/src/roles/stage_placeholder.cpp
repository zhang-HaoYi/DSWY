/**
 * @file stage_placeholder.cpp
 * @brief 阶段占位实现：打印一行占位说明并返回占位退出码
 *
 * 占位语义（T3 骨架轮口径）：
 *   无参         -> 占位退出 0
 *   --server     -> 占位退出 0
 *   #3-#8 业务命令 -> 占位退出 3（后端未就绪，业务失败统一按 3 起步）
 *
 * 本文件是退出路径，只用 std::cout，不走 MES（方案 0.3：退出路径不走 MES，
 * 规避 0xC0000409）。
 */

#include "roles/stage_placeholder.h"

#include <iostream>

namespace lingshu {

int run_stage_placeholder(StageKind kind, const std::string& detail) {
    switch (kind) {
        case StageKind::launcher:
            std::cout << "[阶段占位] 无参启动 = 前端启动器：探活、拉起后端与 UI 分支"
                         "尚未实现（T7 实现），本轮直接退出 0。"
                      << std::endl;
            return 0;
        case StageKind::server:
            std::cout << "[阶段占位] --server = 后端常驻：本地 HTTP 三端点、lingshu.ctl"
                         "与 config 尚未实现（T4 实现），本轮直接退出 0。"
                      << std::endl;
            return 0;
        case StageKind::business:
            std::cout << "[阶段占位] " << (detail.empty() ? "业务命令" : detail)
                      << " = 业务命令转发：读 ctl 取 port/token 并 POST /api/command"
                         "尚未实现（T7 实现），后端未就绪，退出 3。"
                      << std::endl;
            return 3;
    }
    std::cout << "[阶段占位] 未知角色类别，退出 3。" << std::endl;
    return 3;
}

} // namespace lingshu

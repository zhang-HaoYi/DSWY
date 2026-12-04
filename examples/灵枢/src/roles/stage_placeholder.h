/**
 * @file stage_placeholder.h
 * @brief 阶段占位的唯一出口（T3 骨架轮）
 *
 * 无参、--server、6 个业务命令本轮全部经角色接缝落到本函数：
 * 打印一行明确的阶段占位说明并返回占位退出码。T4 填充 server 角色、
 * T7 填充前端启动器与业务命令转发后，本函数只被占位路径引用，可整体移除。
 */

#pragma once

#include <string>

namespace lingshu {

/// 占位的角色类别：决定占位文案与占位退出码
enum class StageKind {
    launcher,  ///< 无参前端启动器：占位退出 0
    server,    ///< --server 后端常驻：占位退出 0
    business,  ///< #3-#8 业务命令：占位退出 3（后端尚未就绪）
};

/// 阶段占位统一出口：打印一行「阶段占位（T4/T7 实现）」并返回占位退出码
/// detail 仅 business 使用，传对应命令行开关（如 --list）
int run_stage_placeholder(StageKind kind, const std::string& detail = std::string());

} // namespace lingshu

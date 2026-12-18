#pragma once

/**
 * @file command_parser.h
 * @brief 链式命令接口：单一解析器供 argv 与 TUI 双通道复用
 *
 * 命令集（方案 C5 原文）：
 * - --help / -h：全量帮助（每命令参数、位置参数含义、示例）
 * - --train <模型名称或模型配置路径> <数据集名称或数据集路径> <次数> ......（超参选项）
 * - --run / --infer：执行推理（可选输入源 --video / --camera / --screenshot-window
 *   三选一；--screenshot-scheme 选六 scheme 之一）
 * - --list-models：列出 res/models 下模型
 * - --list-datasets：列出 res/datasets 下数据集
 * - --config <路径>：加载 JSON 配置，可链式接 --train / --run 按超参执行
 * 不设 --quit / --status / --entry / --threads / --out / --multitask（方案 §3）。
 *
 * 通道语义（方案 §4 用户裁定）：
 * - console（argv）：一次性执行后返回退出码（成功 0、参数错误 2），
 *   文本直写控制台（TUI 未激活，C4 例外）；
 * - ui（TUI 主菜单「命令行」项）：执行后回菜单，一切提示与报错经 LOG 进
 *   UI 日志窗呈现，不破坏画布；--run 因 cv 窗口需主线程，与菜单路径同款直跑。
 */

#include "cli/command_writer.h"

namespace app {

/// 解析并执行命令（argv[0] 为程序名，其后为参数），返回进程退出码
/// 成功 0、参数/配置错误 2；channel 指定输出通道（缺省 argv 控制台通道）
int run_command(int argc, char** argv,
                CommandChannel channel = CommandChannel::console);

}  // namespace app

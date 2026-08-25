/**
 * @file training_ipc.h
 * @brief ai-cli 训练子进程（tools/xxx.exe）生命周期管理与 IPC 回调装配
 *
 * 职责拆分（从 main.cpp 上移）：
 *   - 定位 tools 目录下训练工具的可执行文件
 *   - 经 message（ProcessPipe）拉起工具进程
 *   - 装配输出/退出回调（输出交给 training_parser 的 handle_train_output）
 *   - 提交/退出时维护 g_training 状态与临时配置文件
 */

#pragma once

#include <string>

#include "src/common/common.h"

namespace app {

/// 定位 tools 目录下训练工具的可执行文件路径（<exe_dir>/tools/train_models(.exe)）
std::filesystem::path get_training_tool_path();

/// 以 tools/ 为工作目录拉起训练工具，并装配输出/退出回调
/// 返回 true 表示成功启动；false 表示已有任务运行或工具缺失/启动失败
bool start_training_task(const json& config);

}  // namespace app
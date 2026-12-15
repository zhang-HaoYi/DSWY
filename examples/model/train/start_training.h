#pragma once

/**
 * @file start_training.h
 * @brief 训练入口声明（校验 + 确认菜单 + 进全屏日志窗执行训练主体）
 */

#include "app_config.h"

namespace app {

/// 开始训练：参数校验 -> 确认菜单 -> 全屏日志窗内执行训练主体
void start_training(TrainAppConfig& app_cfg);

/// 命令行通道直达训练主体（薄转发，跳过确认菜单；日志窗呈现由调用方按通道决定）
/// 与 start_training 共用同一份 training_body 单源实现，参数校验由调用方完成
void run_training_body(TrainAppConfig& app_cfg);

}  // namespace app

#pragma once

/**
 * @file train_menu.h
 * @brief 训练子菜单（顶层「训练」进入）与训练配置菜单声明
 */

#include "app_config.h"

namespace app {

/// 训练子菜单：开始训练 / 配置参数 / 新建项目 / 返回（对应原 train 主菜单）
void run_train_menu(TrainAppConfig& app_cfg);
/// 训练参数配置菜单（18 项 + 返回，与原 yolov8_demo 逐项一致）
void train_config_menu(TrainAppConfig& app_cfg);

}  // namespace app

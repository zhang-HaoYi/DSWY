#pragma once

/**
 * @file run_menu.h
 * @brief 推理子菜单（顶层「推理」进入）与推理配置菜单声明
 */

#include "app_config.h"

namespace app {

/// 推理子菜单：开始推理 / 配置参数 / 返回（对应原 run 主菜单）
void run_run_menu(RunAppConfig& app_cfg);
/// 推理参数配置菜单（9 项 + 返回，与原 yolov8_demo 逐项一致）
void run_config_menu(RunAppConfig& app_cfg);

}  // namespace app

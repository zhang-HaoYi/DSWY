#pragma once

/**
 * @file start_inference.h
 * @brief 开始推理入口声明（按引擎分发，单一路由）
 */

#include "app_config.h"

namespace app {

/// 开始推理：V1/V2 -> run_inference，V3 -> run_v3_demo
void start_inference(RunAppConfig& app_cfg);

}  // namespace app

#pragma once

/**
 * @file inference_v1v2.h
 * @brief V1/V2 推理路径声明
 */

#include "app_config.h"

namespace app {

/// V1/V2 相机采集推理循环（含退出观测面，C12 要求完整保留）
void run_inference(RunAppConfig& app_cfg);

}  // namespace app

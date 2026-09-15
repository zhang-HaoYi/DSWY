#pragma once

/**
 * @file interpolation_config.h
 * @brief 帧插值配置参数
 *
 * 独立定义，不依赖 gpu_backend.h。
 */

namespace CV::interpolation {

struct config {
    bool use_bidirectional = true;
    float pyr_scale = 0.5f;
    int levels = 2;
    int winsize = 15;
    int iterations = 2;
    int poly_n = 5;
    double poly_sigma = 1.1;
};

} // namespace CV::interpolation

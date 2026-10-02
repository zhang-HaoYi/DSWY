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
    // GPU 块匹配光流粗到细金字塔总层数（含原图）：
    // 层 0 = 原图（分辨率最高），层 L-1 = 最粗层；
    // 顶层做全搜索块匹配，其余各层以"上层光流 ×2 上采样"为初值，
    // 在初值邻域 ±search_radius 内局部细化取 SAD 最小；
    // 1 = 纯全搜索（R1~R3 行为）；上限 4，GPU impl 内部还会按
    // "每层至少 32×32"自动收缩层数（默认 2：结果贴近纯全搜索且已有收益）
    int pyramid_levels = 2;
    // 遮挡感知混合（R10）：DX12 且设备支持 TypedUAVLoadAdditionalFormats 时
    // 生效，否则自动回退固定权重混合
    bool occlusion_aware = true;
};

} // namespace CV::interpolation

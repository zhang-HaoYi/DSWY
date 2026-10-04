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
    // 光流亚像素抛物线拟合（R11）：full-search 与 refine 求得整数最优偏移后，
    // 取 x/y 轴 ±1 邻域 SAD 拟合抛物线顶点得 [-0.5, 0.5] 亚像素修正；
    // 关闭时跳过拟合（省 4 次块 SAD），流场退回整数量化（R10 及之前行为）
    bool flow_subpixel = true;
    // GPU 块匹配块边长（R1，像素，偶数）：full-search 与 refine 的 SAD 窗口
    // 边长（R1 前硬编码 8）；GPU impl 内 clamp 到 [4,16] 且为偶数，非法回退 8
    int block_size = 8;
    // refine 静态像素跳过（R1）：初值光流 L1 范数 < 0.25（该层亚像素级静止）
    // 的像素直接输出初值，跳过 ±search_radius 邻域穷举与亚像素拟合
    //（仅 GPU refine 着色器，DX12/GL 通用）
    bool refine_static_skip = true;
    // 低分辨率反向流（R1）：仅 DX12 合并插帧 multi_level（levels>=2）路径生效
    // ——反向流只在金字塔最粗层做 full-search，跳过反向逐层 upsample+refine 批，
    // 顶层流一次上采样到整图供 median/一致性/warp 反向分支使用；GL 路径与
    // 单算 DX12 路径不生效（保持原行为）；levels==1 或 false 完全走原路径
    bool low_res_backward = true;
};

} // namespace CV::interpolation

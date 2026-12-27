#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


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
    // 空洞填充（R3）：warp 采样越界时输出 alpha 软有效性标记（n∈0..4 邻域内数
    // → alpha=n*255/4），blend 读 alpha 做有效性加权归一混合，消除出界区拉伸
    // 伪影（"空洞"）；false 时 blend 不读 alpha，输出与旧行为逐位一致
    //（warp 的 alpha 标记恒开启，不受本开关影响——下游开关关闭时自会忽略）
    bool hole_filling = true;
    // 边缘感知软切换（R3）：仅遮挡 blend（occlusion_aware=true）生效——两补偿
    // 帧色差大（跨物体运动边缘/遮挡边界）时权重向 vis 更高侧的胜者偏移，平滑
    // 区维持归一混合，避免跨边缘交叉混色；false 时完全现行行为
    bool edge_aware_blend = true;
};

} // namespace CV::interpolation

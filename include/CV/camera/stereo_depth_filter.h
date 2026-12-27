// stereo_depth_filter.h
// 双目视差域后处理：无效哨兵统一定义与归一化。
//
// 为什么需要本头（既有缺陷）：
// CPU 路径 stereo_depth_cpu 的视差直接来自 cv::StereoSGBM::compute，SGBM 对
// 无效像素的约定是 minDisparity - 1（默认 min_disparity = 0 即 -1），经
// convertTo(CV_32F, 1/16) 之后仍是 -1.0f；GPU 路径用的是
// include/CV/gpu/shaders/stereo_depth_shader.h 的 k_disp_invalid = -1000.0。
// 两条路径口径不一致的后果：
//   - 视差模式下消费方按手册判据 > -999.f 过滤时，CPU 的 -1.0 被当成合法视差
//     -1 px，是真正的错判（米制模式无害：disparity_to_meters 的 d <= 0 判据吃掉它）；
//   - 后续任何在视差域做加权统计的后处理（导向滤波等）都会把 -1.0 当作合法视差
//     参与均值，把整片无效区污染成 -1 附近的伪值。
//
// 口径裁定：统一走「CPU 对齐 GPU」，即把 SGBM 的 minDisparity - 1 及以下写成
// kDisparityInvalid。反向做法（让 GPU 用 -1）会让 -1 x 16 = -16 与合法负视差的
// 定点值撞车，并动摇 EMA 历史槽的无效标记语义，故不取。
//
// 本轮（T1）只放哨兵相关；滤波实现（DisparityFilter）在后续任务里追加到本头。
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


#include <opencv2/core.hpp>

namespace CV {

// ==============================================================================
// 无效哨兵
// ==============================================================================

/// 视差域无效哨兵：CPU SGBM 与 GPU 着色器统一口径。
///
/// GPU 侧对应 include/CV/gpu/shaders/stereo_depth_shader.h 的 k_disp_invalid
/// （同为 -1000.0）。有效判据是 > -999.f，见
/// docs/开发手册/cv/camera/stereo_camera.md 的 3.3 输出格式约定。
inline constexpr float kDisparityInvalid = -1000.0f;

/// 把 SGBM 的无效像素（minDisparity - 1 及以下）统一写成 kDisparityInvalid。
///
/// 就地修改，要求 disparity 为 CV_32FC1。min_disparity 可配负值，故判据用
/// <= min_disparity - 1 而不是 <= 0：当 min_disparity = -8 时合法负视差可以低到
/// -8.0，而 SGBM 的无效标记是 -9，按 <= 0 判会把 -8 到 -1 之间的合法视差全部
/// 误判成无效。
///
/// 幂等：对已归一化的 Mat 再调用一次不改变任何像素（哨兵本身 -1000.0 远低于
/// 任何 min_disparity - 1，重复写入同值）。
///
/// 为什么 inline 放头文件：纯小函数、无隐藏状态、无设备依赖，放在头里便于
/// 无设备单测（tests/cv/test_cv_stereo_depth.cpp）与后续滤波实现复用，不必为
/// 一次遍历额外拉一个 TU。
///
/// @param disparity     CV_32FC1 视差图，就地修改；非该类型直接返回（不抛异常，
///                      调用方已在上游做过类型分支）
/// @param min_disparity SGBM 的最小视差（可负），决定无效判据的下界
inline void normalize_disparity_sentinel(cv::Mat& disparity, int min_disparity) {
    if (disparity.empty() || disparity.type() != CV_32FC1) return;

    // SGBM 的无效标记是 minDisparity - 1，比它更小的值同样不可能是合法视差
    const float invalid_upper = static_cast<float>(min_disparity - 1);

    for (int y = 0; y < disparity.rows; ++y) {
        float* row = disparity.ptr<float>(y);
        for (int x = 0; x < disparity.cols; ++x) {
            if (row[x] <= invalid_upper) row[x] = kDisparityInvalid;
        }
    }
}

} // namespace CV

#pragma once

/**
 * @file layout.h
 * @brief 终端布局分区工具
 *
 * 提供比例钳制与矩形二分两个纯函数：把一个矩形按比例切成两块，中间留出
 * 1 列（左右分栏）或 1 行（上下分栏）分隔条。左导航右内容、上标题下内容
 * 一类的分栏布局都可用它重算 bounds，无状态、无副作用，可直接单测。
 *
 * 反哺来源：examples/灵枢 T4 自写的分栏纯函数（比例钳制 + 矩形二分），
 * 按 STANDARDS 第 8 章泛化进库，项目侧改为调用本模块。
 */

#include "types.h"

namespace ui {
namespace terminal {

/// 分栏比例下限 / 上限：与 split_panel 的比例钳制口径一致（0.1 - 0.9）
inline constexpr float kSplitRatioMin = 0.1f;
inline constexpr float kSplitRatioMax = 0.9f;

/**
 * @brief 分栏轴向
 *
 * 用方位而不是线条方向命名：split_axis 的取值直接说明分成哪两块，
 * 避免与既有 direction 枚举（描述分割条形状）混淆。
 */
enum class split_axis {
    left_right,   ///< 左右分栏，中间留 1 列分隔条
    top_bottom    ///< 上下分栏，中间留 1 行分隔条
};

/**
 * @brief 矩形二分结果
 *
 * first_ 为比例侧、second_ 为余下侧，两者之间隔着 1 列（行）分隔条，
 * 分隔条本身不属于任何一侧。
 */
struct SplitBounds {
    rect first_{};
    rect second_{};
};

/**
 * @brief 分栏比例钳制（纯函数）
 * @param ratio 原始比例
 * @param min_ratio 下限，默认 kSplitRatioMin
 * @param max_ratio 上限，默认 kSplitRatioMax
 * @return 落在 [min_ratio, max_ratio] 内的比例
 */
inline float clamp_split_ratio(float ratio, float min_ratio = kSplitRatioMin,
                               float max_ratio = kSplitRatioMax) {
    if (ratio < min_ratio) return min_ratio;
    if (ratio > max_ratio) return max_ratio;
    return ratio;
}

/**
 * @brief 矩形按比例二分（纯函数）
 *
 * 分界 = (int)(长边 * 钳制后的比例)，再钳到 [1, 长边 - 2]，保证两侧各至少
 * 1 列（行）且分隔条正好 1 列（行）。长边不足 3 或另一维不为正时，
 * 两侧都给原点处的零尺寸矩形（调用方判空跳过）。
 * @param area 待分矩形
 * @param ratio 比例侧占比（越界先经 clamp_split_ratio 钳制）
 * @param axis 分栏轴向，默认左右
 * @return 两块矩形（含 1 列 / 行分隔条间隙）
 */
inline SplitBounds split_bounds(const rect& area, float ratio,
                                split_axis axis = split_axis::left_right) {
    SplitBounds bounds;
    const float clamped = clamp_split_ratio(ratio);

    if (axis == split_axis::left_right) {
        if (area.width < 3 || area.height <= 0) {
            bounds.first_ = rect{area.x, area.y, 0, 0};
            bounds.second_ = rect{area.x, area.y, 0, 0};
            return bounds;
        }
        int split = static_cast<int>(static_cast<float>(area.width) * clamped);
        if (split < 1) split = 1;
        if (split > area.width - 2) split = area.width - 2;
        bounds.first_ = rect{area.x, area.y, split, area.height};
        bounds.second_ =
            rect{area.x + split + 1, area.y, area.width - split - 1, area.height};
        return bounds;
    }

    if (area.height < 3 || area.width <= 0) {
        bounds.first_ = rect{area.x, area.y, 0, 0};
        bounds.second_ = rect{area.x, area.y, 0, 0};
        return bounds;
    }
    int split = static_cast<int>(static_cast<float>(area.height) * clamped);
    if (split < 1) split = 1;
    if (split > area.height - 2) split = area.height - 2;
    bounds.first_ = rect{area.x, area.y, area.width, split};
    bounds.second_ =
        rect{area.x, area.y + split + 1, area.width, area.height - split - 1};
    return bounds;
}

} // namespace terminal
} // namespace ui

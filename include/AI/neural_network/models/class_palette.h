// class_palette.h - 按类别条目数派生确定性调色板
//
// 功能：
// - make_class_palette(count)：按类别条目数派生 count 个 RGB 颜色
// - class_color_at(class_id, count)：取单个类别的颜色
// - 同一 count 恒返回同序同色；不同 count 的结果长度随 count 变化；
//   前 10 色沿用 CV/plot 的 10 色高区分度基表（RGB 通道序），第 11 色起按索引
//   以固定黄金角步进生成并去重（与 count 无关的稳定后缀）
// - 实现位于 src/AI/neural_network/models/class_palette.cpp
//
// 语义约束（T3/C5）：
// - 颜色不写入 class_name.txt、也不从文件回读；纯函数，只依赖类 id 与条目数
// - 绘制方派生一次调色板后按 class_id 取色；OpenCV 的 cv::Scalar 为 BGR 序，
//   调用方需自行转换 cv::Scalar(c.b, c.g, c.r)

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace AI::neural_network {

// 类别颜色（RGB 通道序，0..255）
struct ClassColor {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
};

inline bool operator==(const ClassColor& lhs, const ClassColor& rhs) {
    return lhs.r == rhs.r && lhs.g == rhs.g && lhs.b == rhs.b;
}

inline bool operator!=(const ClassColor& lhs, const ClassColor& rhs) {
    return !(lhs == rhs);
}

// 基表前 10 色（RGB；与 src/CV/plot/plot.cpp 的 10 色 BGR 基表同色值）
inline constexpr std::size_t kClassPaletteBaseCount = 10;
inline constexpr ClassColor kClassPaletteBase[kClassPaletteBaseCount] = {
    {60, 80, 220},    // 蓝（主色）
    {220, 60, 60},    // 红
    {60, 180, 80},    // 绿
    {255, 150, 0},    // 橙
    {180, 60, 160},   // 紫
    {60, 200, 200},   // 青
    {120, 90, 60},    // 褐
    {220, 100, 140},  // 粉
    {0, 220, 220},    // 黄
    {110, 130, 150},  // 灰蓝
};

// 按条目数派生调色板：count == 0 返回空表；结果长度恒等于 count 且颜色两两不同
// （第 11 色起单色最多尝试 4096 次，极端大 count 下可能无法保证两两不同）
std::vector<ClassColor> make_class_palette(std::size_t count);

// 取单个类别颜色
// - class_id < count：等价于 make_class_palette(count)[class_id]
// - class_id >= count（越界兜底）：按 class_id 索引派生，与调色板前缀稳定一致
// 频繁取色请先调用一次 make_class_palette 后按索引访问，避免重复派生
ClassColor class_color_at(std::size_t class_id, std::size_t count);

}  // namespace AI::neural_network

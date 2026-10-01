// test_batch_visualizer.cpp - 逐格渲染 / 拼图偏移确定性测试（快测，不训练）
//
// 背景：多图 val 拼接图肉眼出现「红框 x 错位」，怀疑 compose_grid 的 offset 漏了。
// 本测试用合成数据直接钉住「样本 1 的框必须落在画布右半区」：
//   - render_inference_cells 返回逐样本原尺寸（64×64）格子；
//   - draw_inference_preview（= render_inference_cells + compose_grid）在
//     canvas=128、2 样本时把样本 1 平移到 x>=64 的右半区，
//     左半区对应坐标处不得出现样本 1 的红/绿框像素。
// 若该测试通过，则「拼图坐标错位」嫌疑基本可排除，问题转向解码/绘制本身。
//
// 几何（compose_grid：2 样本 → cols=2 rows=1，cell_w=128/2=64，cell_h=128/1=128）：
//   格子 64×64 → 拉伸到 64×128；x 尺度不变，y 尺度 ×2。
//   样本0（左半区）：GT(0.25..0.75) → 框 x16..48 / y32..96；pred(0.3..0.7) → x19..44 / y38..88
//   样本1（右半区）：GT(0.1..0.5)   → 框 x6..32  / y12..64；pred(0.15..0.45) → x9..28 / y18..56

#include "debug/test.hpp"
#include "AI/neural_network/data/batch_visualizer.h"

#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace AI::neural_network;

namespace {

constexpr int kImgSize = 64;
constexpr int kCanvasSize = 128;

// 合成 CHW float [0,1] 图像（纯灰底，保证红/绿框像素可分辨）
std::vector<float> make_chw(float gray) {
    std::vector<float> chw(3 * kImgSize * kImgSize, gray);
    return chw;
}

// 在 (cx,cy) 半径 r 的窗口内是否存在「红色」像素（BGR：B/G 低、R 高）
bool window_has_red(const cv::Mat& img, int cx, int cy, int r) {
    for (int y = cy - r; y <= cy + r; ++y) {
        for (int x = cx - r; x <= cx + r; ++x) {
            if (x < 0 || y < 0 || x >= img.cols || y >= img.rows) continue;
            const cv::Vec3b& p = img.at<cv::Vec3b>(y, x);
            if (p[0] < 100 && p[1] < 100 && p[2] > 180) return true;
        }
    }
    return false;
}

// 在 (cx,cy) 半径 r 的窗口内是否存在「绿色」像素（BGR：R/B 低、G 高）
bool window_has_green(const cv::Mat& img, int cx, int cy, int r) {
    for (int y = cy - r; y <= cy + r; ++y) {
        for (int x = cx - r; x <= cx + r; ++x) {
            if (x < 0 || y < 0 || x >= img.cols || y >= img.rows) continue;
            const cv::Vec3b& p = img.at<cv::Vec3b>(y, x);
            if (p[0] < 100 && p[2] < 100 && p[1] > 180) return true;
        }
    }
    return false;
}

} // namespace

// ==============================================================================
// 1) render_inference_cells：返回 2 张原尺寸 64×64，且框画在各自格子上
// ==============================================================================
DEBUG_TEST(BatchVisualizer, render_inference_cells_two_original_cells) {
    std::vector<std::vector<float>> inputs = { make_chw(0.10f), make_chw(0.10f) };
    // target 格式：[cls, l, t, r, b]（画布系归一化）
    std::vector<std::vector<float>> targets = {
        { 0.0f, 0.25f, 0.25f, 0.75f, 0.75f },
        { 0.0f, 0.10f, 0.10f, 0.50f, 0.50f },
    };
    // detections 格式：{l, t, r, b, class_id, confidence}
    std::vector<std::vector<std::array<float, 6>>> dets = {
        { { 0.30f, 0.30f, 0.70f, 0.70f, 0.0f, 0.90f } },
        { { 0.15f, 0.15f, 0.45f, 0.45f, 0.0f, 0.80f } },
    };

    auto cells = data::render_inference_cells(inputs, targets, dets, kImgSize);
    DEBUG_EXPECT_EQ(cells.size(), static_cast<size_t>(2));
    if (cells.size() != 2) return;

    DEBUG_EXPECT_EQ(cells[0].rows, kImgSize);
    DEBUG_EXPECT_EQ(cells[0].cols, kImgSize);
    DEBUG_EXPECT_EQ(cells[1].rows, kImgSize);
    DEBUG_EXPECT_EQ(cells[1].cols, kImgSize);

    // 样本1 的 GT/pred 框必须在自己的格子上（原尺寸下坐标即归一化×64）
    DEBUG_EXPECT_TRUE(window_has_red(cells[1], 9, 9, 2));    // pred 左上 (0.15*64=9)
    DEBUG_EXPECT_TRUE(window_has_green(cells[1], 6, 6, 2));  // GT   左上 (0.10*64=6)
    // 样本0 的框起点在 16/19，(9,9) 附近不应有样本1 之外的红像素
    DEBUG_EXPECT_FALSE(window_has_red(cells[0], 9, 9, 2));
    DEBUG_EXPECT_FALSE(window_has_green(cells[0], 6, 6, 2));
}

// ==============================================================================
// 2) draw_inference_preview：样本 1 的红/绿框必须落在画布右半区（offset 生效）
// ==============================================================================
DEBUG_TEST(BatchVisualizer, grid_offset_puts_sample1_in_right_half) {
    std::vector<std::vector<float>> inputs = { make_chw(0.10f), make_chw(0.10f) };
    std::vector<std::vector<float>> targets = {
        { 0.0f, 0.25f, 0.25f, 0.75f, 0.75f },
        { 0.0f, 0.10f, 0.10f, 0.50f, 0.50f },
    };
    std::vector<std::vector<std::array<float, 6>>> dets = {
        { { 0.30f, 0.30f, 0.70f, 0.70f, 0.0f, 0.90f } },
        { { 0.15f, 0.15f, 0.45f, 0.45f, 0.0f, 0.80f } },
    };

    auto canvas = data::draw_inference_preview(inputs, targets, dets,
                                               kImgSize, kCanvasSize);
    DEBUG_ASSERT_FALSE(canvas.empty());
    DEBUG_EXPECT_EQ(canvas.rows, kCanvasSize);
    DEBUG_EXPECT_EQ(canvas.cols, kCanvasSize);

    // 样本1 预期落点（右半区，x 偏移 +64，y 尺度 ×2）：
    //   pred 框左上 (9,18) → 画布 (73,18)：必须有红
    //   GT   框左上 (6,12) → 画布 (70,12)：必须有绿
    DEBUG_EXPECT_TRUE(window_has_red(canvas, 64 + 9, 18, 3));
    DEBUG_EXPECT_TRUE(window_has_green(canvas, 64 + 6, 12, 3));

    // 左半区同坐标处（样本0 在这些坐标上没有框）：不得有红/绿
    DEBUG_EXPECT_FALSE(window_has_red(canvas, 9, 18, 3));
    DEBUG_EXPECT_FALSE(window_has_green(canvas, 6, 12, 3));

    // 反向锚点：样本0 自己的 pred 框在左半区 (19,38)，右半区同坐标处不应是样本0 的框
    DEBUG_EXPECT_TRUE(window_has_red(canvas, 19, 38, 3));
    DEBUG_EXPECT_FALSE(window_has_red(canvas, 64 + 19, 38, 3));
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

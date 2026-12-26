// test_batch_visualizer.cpp - 逐格渲染 / 拼图偏移 / 按类着色 / 关键点绘制测试（快测，不训练）
//
// 背景 1（T4 前）：多图 val 拼接图肉眼出现「红框 x 错位」，用合成数据钉住
//   「样本 1 的框必须落在画布右半区」的拼图偏移确定性。
// 背景 2（T4B 人工验收）：预览仍不画关键点、框固定绿/红。本文件同轮更新为
//   按类别调色板取色断言，并新增：
//   - 多类别 GT/预测框颜色与调色板一致（不再固定绿/红）；
//   - GT 关键点按所属类别色画在预期画布坐标；
//   - 关键点门禁（valid/visibility/slot/坐标越界/负 class_id 不画）；
//   - 旧签名（无类别数、无关键点）仍可调用且仅颜色变化；
//   - 拼图 offset 的右半区落点断言保留（颜色换为新口径）。
//
// 几何（compose_grid：2 样本 → cols=2 rows=1，cell_w=128/2=64，cell_h=128/1=128）：
//   格子 64×64 → 拉伸到 64×128；x 尺度不变，y 尺度 ×2。
//   样本0（左半区）：GT(0.25..0.75) → 框 x16..48 / y32..96；pred(0.3..0.7) → x19..44 / y38..88
//   样本1（右半区）：GT(0.1..0.5)   → 框 x6..32  / y12..64；pred(0.15..0.45) → x9..28 / y18..56

#include "debug/test.hpp"
#include "AI/neural_network/data/batch_visualizer.h"
#include "AI/neural_network/models/class_palette.h"

#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace AI::neural_network;

namespace {

constexpr int kImgSize = 64;
constexpr int kCanvasSize = 128;

// 合成 CHW float [0,1] 图像（纯灰底，保证框/点像素可分辨）
std::vector<float> make_chw(float gray) {
    std::vector<float> chw(3 * kImgSize * kImgSize, gray);
    return chw;
}

cv::Vec3b to_bgr(const ClassColor& c) {
    return cv::Vec3b(c.b, c.g, c.r);
}

bool pixel_is(const cv::Mat& img, int x, int y, const cv::Vec3b& want) {
    if (x < 0 || y < 0 || x >= img.cols || y >= img.rows) return false;
    const cv::Vec3b& p = img.at<cv::Vec3b>(y, x);
    return p[0] == want[0] && p[1] == want[1] && p[2] == want[2];
}

// 在 (cx,cy) 半径 r 的窗口内是否存在目标颜色像素
bool window_has_color(const cv::Mat& img, int cx, int cy, int r, const cv::Vec3b& want) {
    for (int y = cy - r; y <= cy + r; ++y) {
        for (int x = cx - r; x <= cx + r; ++x) {
            if (pixel_is(img, x, y, want)) return true;
        }
    }
    return false;
}

// 背景像素断言：中心点必须是合成灰底原色（无框/无点/无文字覆盖）
bool pixel_is_gray(const cv::Mat& img, int x, int y, int gray) {
    return pixel_is(img, x, y, cv::Vec3b(static_cast<unsigned char>(gray),
                                         static_cast<unsigned char>(gray),
                                         static_cast<unsigned char>(gray)));
}

ClassColor kp_color(int id, std::size_t count) {
    return class_color_at(static_cast<std::size_t>(id), count);
}

} // namespace

// ==============================================================================
// 1) render_inference_cells：返回 2 张原尺寸 64×64，GT/预测各按类别颜色画在格子上
// ==============================================================================
DEBUG_TEST(BatchVisualizer, render_inference_cells_two_original_cells) {
    std::vector<std::vector<float>> inputs = { make_chw(0.10f), make_chw(0.10f) };
    // target 格式：[cls, l, t, r, b]（画布系归一化）；样本0 类0、样本1 类1
    std::vector<std::vector<float>> targets = {
        { 0.0f, 0.25f, 0.25f, 0.75f, 0.75f },
        { 1.0f, 0.10f, 0.10f, 0.50f, 0.50f },
    };
    // detections 格式：{l, t, r, b, class_id, confidence}；与 GT 类相反以验预测按类着色
    std::vector<std::vector<std::array<float, 6>>> dets = {
        { { 0.30f, 0.30f, 0.70f, 0.70f, 1.0f, 0.90f } },
        { { 0.15f, 0.15f, 0.45f, 0.45f, 0.0f, 0.80f } },
    };
    const std::size_t count = 2;
    const ClassColor c0 = kp_color(0, count);
    const ClassColor c1 = kp_color(1, count);

    auto cells = data::render_inference_cells(inputs, targets, dets, kImgSize);
    DEBUG_EXPECT_EQ(cells.size(), static_cast<size_t>(2));
    if (cells.size() != 2) return;

    DEBUG_EXPECT_EQ(cells[0].rows, kImgSize);
    DEBUG_EXPECT_EQ(cells[0].cols, kImgSize);
    DEBUG_EXPECT_EQ(cells[1].rows, kImgSize);
    DEBUG_EXPECT_EQ(cells[1].cols, kImgSize);

    // 样本0：GT(左上 16,16) 类0 色；pred(左上 19,19) 类1 色
    DEBUG_EXPECT_TRUE(window_has_color(cells[0], 16, 16, 2, to_bgr(c0)));
    DEBUG_EXPECT_TRUE(window_has_color(cells[0], 19, 19, 2, to_bgr(c1)));
    // 样本1：GT(左上 6,6) 类1 色；pred(左上 9,9) 类0 色
    DEBUG_EXPECT_TRUE(window_has_color(cells[1], 6, 6, 2, to_bgr(c1)));
    DEBUG_EXPECT_TRUE(window_has_color(cells[1], 9, 9, 2, to_bgr(c0)));
    // 样本0 的框起点在 16/19，(6,6)/(9,9) 附近不应出现样本1 之外的颜色
    DEBUG_EXPECT_FALSE(window_has_color(cells[0], 6, 6, 1, to_bgr(c1)));
    DEBUG_EXPECT_FALSE(window_has_color(cells[0], 9, 9, 1, to_bgr(c0)));
    // 新口径不再固定绿（RGB 0,255,0 → BGR 0,255,0）/ 固定红（RGB 255,0,0 → BGR 0,0,255）
    DEBUG_EXPECT_TRUE((c0 != ClassColor{0, 255, 0}));
    DEBUG_EXPECT_TRUE((c1 != ClassColor{255, 0, 0}));
}

// ==============================================================================
// 2) draw_inference_preview：样本 1 的框必须落在画布右半区（offset 生效），颜色按类
// ==============================================================================
DEBUG_TEST(BatchVisualizer, grid_offset_puts_sample1_in_right_half) {
    std::vector<std::vector<float>> inputs = { make_chw(0.10f), make_chw(0.10f) };
    std::vector<std::vector<float>> targets = {
        { 0.0f, 0.25f, 0.25f, 0.75f, 0.75f },
        { 1.0f, 0.10f, 0.10f, 0.50f, 0.50f },
    };
    std::vector<std::vector<std::array<float, 6>>> dets = {
        { { 0.30f, 0.30f, 0.70f, 0.70f, 1.0f, 0.90f } },
        { { 0.15f, 0.15f, 0.45f, 0.45f, 0.0f, 0.80f } },
    };
    const std::size_t count = 2;
    const cv::Vec3b bgr0 = to_bgr(kp_color(0, count));
    const cv::Vec3b bgr1 = to_bgr(kp_color(1, count));

    auto canvas = data::draw_inference_preview(inputs, targets, dets,
                                               kImgSize, kCanvasSize);
    DEBUG_ASSERT_FALSE(canvas.empty());
    DEBUG_EXPECT_EQ(canvas.rows, kCanvasSize);
    DEBUG_EXPECT_EQ(canvas.cols, kCanvasSize);

    // 样本1 预期落点（右半区，x 偏移 +64，y 尺度 ×2）：
    //   pred 框左上 (9,18) → 画布 (73,18)：类0 色（预测类0）
    //   GT   框左上 (6,12) → 画布 (70,12)：类1 色（GT 类1）
    DEBUG_EXPECT_TRUE(window_has_color(canvas, 64 + 9, 18, 3, bgr0));
    DEBUG_EXPECT_TRUE(window_has_color(canvas, 64 + 6, 12, 3, bgr1));

    // 左半区同坐标处（样本0 在这些坐标上没有框）：不得出现样本1 的颜色
    DEBUG_EXPECT_FALSE(window_has_color(canvas, 9, 18, 3, bgr0));
    DEBUG_EXPECT_FALSE(window_has_color(canvas, 6, 12, 3, bgr1));

    // 反向锚点：样本0 自己的 pred 框在左半区 (19,38)，右半区同坐标处不应有类1 预测色
    DEBUG_EXPECT_TRUE(window_has_color(canvas, 19, 38, 3, bgr1));
    DEBUG_EXPECT_FALSE(window_has_color(canvas, 64 + 19, 38, 3, bgr1));
}

// ==============================================================================
// 3) 训练批预览：GT 框按类别调色板着色（>=2 类不同色），且绘制确定性
// ==============================================================================
DEBUG_TEST(BatchVisualizer, gt_boxes_follow_class_palette_multicolor) {
    std::vector<std::vector<float>> inputs = { make_chw(0.10f), make_chw(0.10f) };
    std::vector<std::vector<float>> targets = {
        { 0.0f, 0.20f, 0.20f, 0.80f, 0.80f },
        { 2.0f, 0.20f, 0.20f, 0.80f, 0.80f },
    };
    const int num_classes = 3;
    const std::vector<std::vector<data::PreviewKeypoint>> no_kpts;

    auto canvas = data::draw_batch_preview(inputs, targets, kImgSize, num_classes,
                                           no_kpts, kCanvasSize);
    DEBUG_ASSERT_FALSE(canvas.empty());
    DEBUG_EXPECT_EQ(canvas.rows, kCanvasSize);
    DEBUG_EXPECT_EQ(canvas.cols, kCanvasSize);
    // 2 样本 → cols=2 rows=1，cell 64x128：样本0 左上 (13,26)，样本1 (64+13,26)
    const cv::Vec3b bgr0 = to_bgr(kp_color(0, num_classes));
    const cv::Vec3b bgr2 = to_bgr(kp_color(2, num_classes));
    DEBUG_EXPECT_TRUE(bgr0 != bgr2);
    DEBUG_EXPECT_TRUE(window_has_color(canvas, 13, 26, 3, bgr0));
    DEBUG_EXPECT_TRUE(window_has_color(canvas, 64 + 13, 26, 3, bgr2));

    // 确定性：同输入两次绘制逐像素相同
    auto canvas2 = data::draw_batch_preview(inputs, targets, kImgSize, num_classes,
                                            no_kpts, kCanvasSize);
    DEBUG_ASSERT_FALSE(canvas2.empty());
    DEBUG_EXPECT_TRUE(cv::norm(canvas, canvas2, cv::NORM_INF) == 0.0);
}

// ==============================================================================
// 4) 旧签名兼容（v1 冻结调用方）：无类别数/无关键点仍可绘制，颜色改为按类派生
// ==============================================================================
DEBUG_TEST(BatchVisualizer, legacy_signature_derives_class_colors) {
    std::vector<std::vector<float>> inputs = { make_chw(0.10f), make_chw(0.10f) };
    std::vector<std::vector<float>> targets = {
        { 0.0f, 0.20f, 0.20f, 0.80f, 0.80f },
        { 1.0f, 0.20f, 0.20f, 0.80f, 0.80f },
    };
    // 旧签名（第 4 参为 canvas_size，类别数按 targets 最大 class_id + 1 推导 = 2）
    auto canvas = data::draw_batch_preview(inputs, targets, kImgSize, kCanvasSize);
    DEBUG_ASSERT_FALSE(canvas.empty());
    const cv::Vec3b bgr0 = to_bgr(kp_color(0, 2));
    const cv::Vec3b bgr1 = to_bgr(kp_color(1, 2));
    DEBUG_EXPECT_TRUE(window_has_color(canvas, 13, 26, 3, bgr0));
    DEBUG_EXPECT_TRUE(window_has_color(canvas, 64 + 13, 26, 3, bgr1));

    // 旧推理签名：GT 类0 + 预测类1，框各自按类着色
    std::vector<std::vector<std::array<float, 6>>> dets = {
        { { 0.30f, 0.30f, 0.70f, 0.70f, 1.0f, 0.90f } },
        {},
    };
    auto cells = data::render_inference_cells(inputs, targets, dets, kImgSize);
    DEBUG_ASSERT_EQ(cells.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_TRUE(window_has_color(cells[0], 13, 13, 2, bgr0));
    DEBUG_EXPECT_TRUE(window_has_color(cells[0], 19, 19, 2, bgr1));
}

// ==============================================================================
// 5) GT 关键点：按所属类别色画在预期画布坐标（valid 且可见才画）
// ==============================================================================
DEBUG_TEST(BatchVisualizer, keypoints_drawn_with_class_color) {
    std::vector<std::vector<float>> inputs = { make_chw(0.10f) };
    std::vector<std::vector<float>> targets = {
        { 0.0f, 0.05f, 0.05f, 0.45f, 0.45f, 1.0f, 0.55f, 0.55f, 0.95f, 0.95f },
    };
    data::PreviewKeypoint p0;
    p0.class_id = 0;
    p0.slot = 0;
    p0.x = 0.25f;
    p0.y = 0.25f;
    p0.visibility = 2.0f;
    p0.valid = true;
    data::PreviewKeypoint p1;
    p1.class_id = 1;
    p1.slot = 1;
    p1.x = 0.75f;
    p1.y = 0.75f;
    p1.visibility = 1.0f;
    p1.valid = true;
    std::vector<std::vector<data::PreviewKeypoint>> kpts = { { p0, p1 } };
    std::vector<std::vector<std::array<float, 6>>> no_dets = { {} };

    const int num_classes = 2;
    auto cells = data::render_inference_cells(inputs, targets, no_dets, kImgSize,
                                              num_classes, kpts);
    DEBUG_ASSERT_EQ(cells.size(), static_cast<size_t>(1));
    // p0 at (0.25*64, 0.25*64) = (16,16)，类0 色；p1 at (48,48)，类1 色
    DEBUG_EXPECT_TRUE(pixel_is(cells[0], 16, 16, to_bgr(kp_color(0, num_classes))));
    DEBUG_EXPECT_TRUE(pixel_is(cells[0], 48, 48, to_bgr(kp_color(1, num_classes))));

    // 旧调用（不传关键点，纯 det）：同图同坐标只剩灰底（无关键点），GT 框颜色仍按类
    auto cells_no_kpt = data::render_inference_cells(inputs, targets, no_dets, kImgSize);
    DEBUG_ASSERT_EQ(cells_no_kpt.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_TRUE(pixel_is_gray(cells_no_kpt[0], 16, 16, 25));
    DEBUG_EXPECT_TRUE(pixel_is_gray(cells_no_kpt[0], 48, 48, 25));
    DEBUG_EXPECT_TRUE(window_has_color(cells_no_kpt[0], 3, 3, 1, to_bgr(kp_color(0, 2))));
}

// ==============================================================================
// 6) 关键点门禁：无效点/不可见/无槽位/越界/负类 id 不画，可见点照画
// ==============================================================================
DEBUG_TEST(BatchVisualizer, keypoint_gates_skip_invalid) {
    // 灰底 0.2 → 51；GT 框 0.05..0.95（边在 3/60），测试点避开框线
    std::vector<std::vector<float>> inputs = { make_chw(0.2f) };
    std::vector<std::vector<float>> targets = {
        { 0.0f, 0.05f, 0.05f, 0.95f, 0.95f },
    };
    std::vector<data::PreviewKeypoint> kps;

    auto add = [&kps](int cls, int slot, float x, float y, float vis, bool valid) {
        data::PreviewKeypoint p;
        p.class_id = cls;
        p.slot = slot;
        p.x = x;
        p.y = y;
        p.visibility = vis;
        p.valid = valid;
        kps.push_back(p);
    };
    add(0, 0, 0.50f, 0.50f, 2.0f, true);    // 有效：应画 → (32,32)
    add(0, 0, 0.20f, 0.20f, 2.0f, false);   // valid=false：不画 → (13,13)
    add(0, 0, 0.30f, 0.30f, 0.0f, true);    // visibility=0：不画 → (19,19)
    add(0, -1, 0.40f, 0.60f, 2.0f, true);   // 无槽位：不画 → (26,38)
    add(0, 0, 1.20f, 0.50f, 2.0f, true);    // x 越界：不画
    add(-1, 0, 0.60f, 0.60f, 2.0f, true);   // 负 class_id：不画 → (38,38)
    add(0, 0, 0.70f, 0.70f, 1.0f, true);    // v=1 遮挡仍可见：应画 → (45,45)
    add(0, 0, 0.10f, 0.10f, 2.0f, true);    // 有效：应画 → (6,6)

    std::vector<std::vector<data::PreviewKeypoint>> kpt_batch = { kps };
    // 1 样本、canvas=img_size：拼图即原尺寸 64x64 格子
    auto canvas = data::draw_batch_preview(inputs, targets, kImgSize, 1, kpt_batch, kImgSize);
    DEBUG_ASSERT_FALSE(canvas.empty());
    const cv::Vec3b color = to_bgr(kp_color(0, 1));
    DEBUG_EXPECT_TRUE(pixel_is(canvas, 32, 32, color));
    DEBUG_EXPECT_TRUE(pixel_is(canvas, 45, 45, color));
    DEBUG_EXPECT_TRUE(window_has_color(canvas, 6, 6, 1, color));
    // 被门禁拦下的点位置保持灰底（半径 1 窗口内无类色）
    DEBUG_EXPECT_TRUE(pixel_is_gray(canvas, 13, 13, 51));
    DEBUG_EXPECT_TRUE(pixel_is_gray(canvas, 19, 19, 51));
    DEBUG_EXPECT_TRUE(pixel_is_gray(canvas, 26, 38, 51));
    DEBUG_EXPECT_TRUE(pixel_is_gray(canvas, 38, 38, 51));
}

// ==============================================================================
// 7) 越界 class_id 兜底：颜色仍按 class_color_at 派生且不崩、不丢框
// ==============================================================================
DEBUG_TEST(BatchVisualizer, out_of_range_class_id_still_uses_palette_fallback) {
    std::vector<std::vector<float>> inputs = { make_chw(0.10f) };
    std::vector<std::vector<float>> targets = {
        { 5.0f, 0.20f, 0.20f, 0.80f, 0.80f },
    };
    // num_classes=2 但框 class_id=5：class_color_at(5, 2) 越界兜底取色
    std::vector<std::vector<std::array<float, 6>>> no_dets = { {} };
    auto img = data::render_inference_cells(inputs, targets, no_dets, kImgSize, 2, {});
    DEBUG_ASSERT_EQ(img.size(), static_cast<size_t>(1));
    const ClassColor fallback = class_color_at(5, 2);
    DEBUG_EXPECT_TRUE(window_has_color(img[0], 13, 13, 2, to_bgr(fallback)));
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

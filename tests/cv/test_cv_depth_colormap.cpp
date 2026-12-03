// test_cv_depth_colormap.cpp
// 深度伪彩渲染（CV::depth_to_colormap / CV::depth_range_percentile）的单元测试。
//
// 本文件钉住的是一个真机缺陷：双目改为米制输出（Z = fx * B / d = 60 / d）后，深度图
// 在真机上全蓝、看不出任何深度结构。根因是全图 min/max 线性归一化被单个噪声像素
// 拉爆——一个视差 0.1 的像素深度就是 600 m，max 变 600 后 scale 约 0.42，真实场景
// 2 m 的像素算出 (2 - 0.625) * 0.42 约 0.58 取整为 0，整幅图落到 JET(0) 深蓝。
//
// 因此本测试的核心用例是 synthetic_scene_with_outlier：构造一张模拟真实场景的深度图
// （近处 0.6 m 到远处 8 m 的渐变 + 少量 600 m 噪声像素），断言修复后近处/远处的伪彩
// 颜色明显不同，而不是全蓝。该用例会把各区域的 BGR 实测值打印出来作为证据。
//
// 用例清单：
//   normal_scene_distinct_colors      正常深度图（远近结构明显）-> 输出非全同色
//   synthetic_scene_with_outlier      含 600 m 离群值 -> 百分位裁剪后主体仍在合理范围
//   all_invalid_returns_error         全无效（全 0）-> empty_input
//   empty_mat_returns_error           空 Mat -> empty_input
//   wrong_type_returns_error          类型不符（CV_8UC1）-> invalid_param
//   invert_near_warm_far_cool         色表反转：近处更暖（B 更小、R 更大）
//   invalid_pixels_render_black       无效像素渲染为纯黑 (0,0,0)
//   max_range_clamps_upper            固定钳制：max_range=10 时超出部分钳到上界
//   all_beyond_max_range_falls_back   全场景超 max_range -> 回退百分位原区间并成功（T11）
//   all_below_min_range_falls_back    全场景低于 min_range -> 回退百分位原区间并成功（T11）
//   max_range_still_applies_when_overlapping  回归：区间有交集时钳制仍正常生效（T11）
//   constant_depth_still_rejected     全帧同一深度 -> 仍拒绝，回退逻辑不误放行（T11）
//   beyond_max_range_still_renders    全场景超量程时能出图且无效像素仍纯黑（T11）
//   percentile_boundary_exact_count   分位计数恰落桶边界 -> 钉住 >= 语义（T11）
//   range_percentile_matches_render   depth_range_percentile 与渲染实际区间一致
//   nan_and_inf_are_invalid           NaN / inf 不参与统计
//   percentile_histogram_perf         百分位直方图法的单帧耗时（打印读数，不做硬断言）
#include "CV/camera/depth_colormap.h"
#include "debug/test.hpp"
#include "message/print.hpp"
#include <opencv2/opencv.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

namespace {

// 双目米制换算：Z = fx * B / d（fx = 1000 px、B = 0.06 m 时即 60 / d）。
// 测试里用它把"视差"翻译成"米"，让合成数据贴近真机的数值分布。
float metric_depth(float disparity) {
    return disparity > 0.0f ? 60.0f / disparity : 0.0f;
}

// 取单像素的 BGR（cv::Vec3b 下标 0/1/2 = B/G/R）
cv::Vec3b pixel_at(const cv::Mat& image, int x, int y) {
    return image.at<cv::Vec3b>(y, x);
}

// 在给定区域内求各通道均值，用于比较"近处比远处更暖"这类整体趋势，
// 避免被单个像素的量化抖动误导。
cv::Vec3d mean_bgr(const cv::Mat& image, const cv::Rect& region) {
    const cv::Mat roi = image(region);
    const cv::Scalar m = cv::mean(roi);
    return cv::Vec3d(m[0], m[1], m[2]);
}

// 统计整幅图的唯一颜色数：全同色说明归一化塌了（历史缺陷的表现）
int unique_color_count(const cv::Mat& image) {
    std::vector<cv::Vec3b> pixels;
    pixels.reserve(static_cast<std::size_t>(image.total()));
    for (int y = 0; y < image.rows; ++y) {
        const cv::Vec3b* row = image.ptr<cv::Vec3b>(y);
        for (int x = 0; x < image.cols; ++x) {
            pixels.push_back(row[x]);
        }
    }
    std::sort(pixels.begin(), pixels.end(), [](const cv::Vec3b& a, const cv::Vec3b& b) {
        if (a[0] != b[0]) return a[0] < b[0];
        if (a[1] != b[1]) return a[1] < b[1];
        return a[2] < b[2];
    });
    return static_cast<int>(std::unique(pixels.begin(), pixels.end()) - pixels.begin());
}

// 合成一张模拟真实场景的深度图（CV_32FC1 米）：
//   - 上半部：近处 0.6 m（贴脸的桌面/墙面）
//   - 中间：0.6 -> 8 m 的线性渐变（地面向远处延伸）
//   - 下半部：远处 8 m
//   - 另外撒 outlier_count 个 600 m 噪声像素（对应视差 0.1 的歧义匹配）
cv::Mat make_synthetic_scene(int width, int height, int outlier_count) {
    cv::Mat depth(height, width, CV_32FC1);
    const int gradient_top = height / 4;      // 渐变起点行
    const int gradient_bottom = height * 3 / 4; // 渐变终点行
    for (int y = 0; y < height; ++y) {
        float* row = depth.ptr<float>(y);
        float value = 0.0f;
        if (y < gradient_top) {
            value = 0.6f;  // 近处
        } else if (y >= gradient_bottom) {
            value = 8.0f;  // 远处
        } else {
            const float t = static_cast<float>(y - gradient_top) /
                            static_cast<float>(gradient_bottom - gradient_top);
            value = 0.6f + t * (8.0f - 0.6f);  // 0.6 -> 8.0 线性
        }
        for (int x = 0; x < width; ++x) {
            row[x] = value;
        }
    }
    // 撒离群值：均匀分散在图上，模拟视差趋零导致的 600 m 野点
    for (int i = 0; i < outlier_count; ++i) {
        const int x = (i * 7919) % width;   // 质数步长，避免与图宽成简单倍数
        const int y = (i * 104729) % height;
        depth.at<float>(y, x) = 600.0f;
    }
    return depth;
}

// 错误码比较辅助：cv_error 没有 operator<<，而 debug::test 的断言失败信息要把它
// 流式打印出来，直接 DEBUG_EXPECT_EQ(result.error(), ...) 会编译不过（C2679）。
// 与 tests/cv/test_cv_plot.cpp 的既有先例一致，统一转成 int 再比。
int error_code_of(CV::cv_error e) { return static_cast<int>(e); }

} // namespace

// ==================== 正常场景：输出必须有层次 ====================

DEBUG_TEST(depth_colormap, normal_scene_distinct_colors) {
    // 320x240、无离群值：0.6 m -> 8 m 的纯渐变
    const cv::Mat depth = make_synthetic_scene(320, 240, 0);
    CV::DepthColormapParams params;
    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color, params);

    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(color.cols, 320);
    DEBUG_EXPECT_EQ(color.rows, 240);
    DEBUG_EXPECT_EQ(color.type(), CV_8UC3);

    // 有深度结构的图不该只有一种颜色
    const int colors = unique_color_count(color);
    DEBUG_EXPECT_GT(colors, 100);

    // 近处（0.6 m）与远处（8 m）必须是明显不同的颜色
    const cv::Vec3b near_pixel = pixel_at(color, 160, 10);   // 上半部 0.6 m
    const cv::Vec3b far_pixel = pixel_at(color, 160, 230);   // 下半部 8 m
    DEBUG_EXPECT_GT(std::abs(static_cast<int>(near_pixel[0]) - static_cast<int>(far_pixel[0])) +
                        std::abs(static_cast<int>(near_pixel[1]) - static_cast<int>(far_pixel[1])) +
                        std::abs(static_cast<int>(near_pixel[2]) - static_cast<int>(far_pixel[2])),
                    100);

    // 实际渲染区间应贴合输入量程
    DEBUG_EXPECT_GE(result.value().lo_, 0.55);
    DEBUG_EXPECT_LE(result.value().lo_, 0.75);
    DEBUG_EXPECT_GE(result.value().hi_, 7.9);
    DEBUG_EXPECT_LE(result.value().hi_, 8.1);
}

// ==================== 核心用例：离群值不能拉爆量程 ====================

DEBUG_TEST(depth_colormap, synthetic_scene_with_outlier) {
    // 640x480 模拟场景：0.6 m 近处 + 0.6->8 m 渐变 + 8 m 远处，
    // 再撒 60 个 600 m 野点（占比 60 / 307200 约 0.02%，远小于 1% 的下分位裁剪量，
    // 但足以把全图 min/max 归一化彻底拉爆——这正是真机全蓝的成因）
    const cv::Mat depth = make_synthetic_scene(640, 480, 60);

    // ---- 修复前的行为复现：全图 min/max 线性归一化 ----
    // 这段代码刻意保留，作为对照证据：它算出的 scale 极小，主体像素全被压到 0。
    double raw_min = 0.0;
    double raw_max = 0.0;
    cv::minMaxLoc(depth, &raw_min, &raw_max, nullptr, nullptr, depth > 0);
    const double raw_scale = 255.0 / (raw_max - raw_min);
    // 2 m 的像素在修复前的映射结果（取整后即 JET 索引）
    const double raw_t = (2.0 - raw_min) * raw_scale;
    const int raw_index = static_cast<int>(raw_t);

    // ---- 修复后 ----
    CV::DepthColormapParams params;
    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color, params);
    DEBUG_ASSERT_TRUE(result.ok());

    const double lo = result.value().lo_;
    const double hi = result.value().hi_;

    // 核心断言 1：600 m 野点被百分位裁剪掉，量程回到真实场景附近
    DEBUG_EXPECT_LT(hi, 10.0);       // 修复前是 600
    DEBUG_EXPECT_GE(hi, 7.9);        // 但不能裁到把 8 m 的真实远处也削掉
    DEBUG_EXPECT_GE(lo, 0.5);
    DEBUG_EXPECT_LE(lo, 0.8);

    // 核心断言 2：近处与远处的伪彩颜色明显不同（不是全蓝）
    const cv::Vec3d near_mean = mean_bgr(color, cv::Rect(0, 0, 640, 100));      // 0.6 m
    const cv::Vec3d far_mean = mean_bgr(color, cv::Rect(0, 380, 640, 100));     // 8 m
    const double color_distance = std::abs(near_mean[0] - far_mean[0]) +
                                  std::abs(near_mean[1] - far_mean[1]) +
                                  std::abs(near_mean[2] - far_mean[2]);
    DEBUG_EXPECT_GT(color_distance, 150.0);

    // 核心断言 3：整幅图颜色数足够多（有层次），而非塌成一种颜色
    DEBUG_EXPECT_GT(unique_color_count(color), 100);

    // ---- 证据打印：修复前 vs 修复后 ----
    // 修复前把 2 m 的像素映射到 JET 索引 raw_index（真机上该值为 0，即深蓝）
    cv::Mat raw_view;
    {
        cv::Mat raw_u8;
        depth.convertTo(raw_u8, CV_8UC1, raw_scale, -raw_min * raw_scale);
        raw_u8.setTo(0, depth <= 0);
        cv::applyColorMap(raw_u8, raw_view, cv::COLORMAP_JET);
    }
    const cv::Vec3d raw_near = mean_bgr(raw_view, cv::Rect(0, 0, 640, 100));
    const cv::Vec3d raw_far = mean_bgr(raw_view, cv::Rect(0, 380, 640, 100));

    print(MES::_inf, "<DEPTH_COLORMAP> 合成场景 640x480：0.6m 近处 + 0.6..8m 渐变 + 8m 远处 + 60 个 600m 野点");
    print(MES::_inf, "<DEPTH_COLORMAP> 修复前(全图 min/max)：min={:.3f} max={:.3f} scale={:.6f}，2m 像素 -> JET 索引 {}",
          raw_min, raw_max, raw_scale, raw_index);
    print(MES::_inf, "<DEPTH_COLORMAP> 修复前 近处均值 BGR=({:.0f},{:.0f},{:.0f}) 远处均值 BGR=({:.0f},{:.0f},{:.0f})",
          raw_near[0], raw_near[1], raw_near[2], raw_far[0], raw_far[1], raw_far[2]);
    print(MES::_inf, "<DEPTH_COLORMAP> 修复后(1%/99% 百分位)：lo={:.3f}m hi={:.3f}m", lo, hi);
    print(MES::_inf, "<DEPTH_COLORMAP> 修复后 近处均值 BGR=({:.0f},{:.0f},{:.0f}) 远处均值 BGR=({:.0f},{:.0f},{:.0f}) 色差={:.1f}",
          near_mean[0], near_mean[1], near_mean[2], far_mean[0], far_mean[1], far_mean[2],
          color_distance);
}

// ==================== 失败路径 ====================

DEBUG_TEST(depth_colormap, all_invalid_returns_error) {
    // 全 0：米制无效哨兵，等价于"整帧没有深度"（早期帧常态）
    const cv::Mat depth = cv::Mat::zeros(120, 160, CV_32FC1);
    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color);
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(error_code_of(result.error()), error_code_of(CV::cv_error::empty_input));

    // 视差模式的无效哨兵 -1000.0f 同样不算有效像素
    cv::Mat disparity_sentinel(120, 160, CV_32FC1, cv::Scalar(-1000.0f));
    const auto sentinel_result = CV::depth_to_colormap(disparity_sentinel, color);
    DEBUG_EXPECT_FALSE(sentinel_result.ok());
    DEBUG_EXPECT_EQ(error_code_of(sentinel_result.error()), error_code_of(CV::cv_error::empty_input));
}

DEBUG_TEST(depth_colormap, empty_mat_returns_error) {
    const cv::Mat empty;
    cv::Mat color;
    const auto result = CV::depth_to_colormap(empty, color);
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(error_code_of(result.error()), error_code_of(CV::cv_error::empty_input));
    DEBUG_EXPECT_TRUE(color.empty());  // 失败时不得留下半成品
}

DEBUG_TEST(depth_colormap, wrong_type_returns_error) {
    // 8 位单通道是灰度图的常见形态，但深度必须是 CV_32FC1
    const cv::Mat gray = cv::Mat::ones(120, 160, CV_8UC1) * 100;
    cv::Mat color;
    const auto result = CV::depth_to_colormap(gray, color);
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(error_code_of(result.error()), error_code_of(CV::cv_error::invalid_param));

    // 三通道 BGR 同样拒绝
    const cv::Mat bgr = cv::Mat::ones(120, 160, CV_8UC3);
    const auto bgr_result = CV::depth_to_colormap(bgr, color);
    DEBUG_EXPECT_FALSE(bgr_result.ok());
    DEBUG_EXPECT_EQ(error_code_of(bgr_result.error()), error_code_of(CV::cv_error::invalid_param));
}

// ==================== 色表方向：近处暖、远处冷 ====================

DEBUG_TEST(depth_colormap, invert_near_warm_far_cool) {
    // 两像素：左边 0.6 m（近），右边 8 m（远）
    cv::Mat depth(1, 2, CV_32FC1);
    depth.at<float>(0, 0) = 0.6f;
    depth.at<float>(0, 1) = 8.0f;

    CV::DepthColormapParams params;
    params.invert_ = true;  // 近处暖色（深度图惯例）
    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color, params);
    DEBUG_ASSERT_TRUE(result.ok());

    const cv::Vec3b near_pixel = pixel_at(color, 0, 0);
    const cv::Vec3b far_pixel = pixel_at(color, 1, 0);

    // JET 冷色端（蓝）：B 大、R 小；暖色端（红）：B 小、R 大
    // 近处更暖 => B 更小、R 更大
    DEBUG_EXPECT_LT(static_cast<int>(near_pixel[0]), static_cast<int>(far_pixel[0]));
    DEBUG_EXPECT_GT(static_cast<int>(near_pixel[2]), static_cast<int>(far_pixel[2]));

    // 反向验证：invert_ = false 时方向翻转（视差图用这个设置）
    CV::DepthColormapParams direct;
    direct.invert_ = false;
    cv::Mat direct_color;
    const auto direct_result = CV::depth_to_colormap(depth, direct_color, direct);
    DEBUG_ASSERT_TRUE(direct_result.ok());
    const cv::Vec3b direct_near = pixel_at(direct_color, 0, 0);
    const cv::Vec3b direct_far = pixel_at(direct_color, 1, 0);
    // 关闭反转后，值小的一端变冷色（B 更大）
    DEBUG_EXPECT_GT(static_cast<int>(direct_near[0]), static_cast<int>(direct_far[0]));
    DEBUG_EXPECT_LT(static_cast<int>(direct_near[2]), static_cast<int>(direct_far[2]));
}

// ==================== 无效像素置黑 ====================

DEBUG_TEST(depth_colormap, invalid_pixels_render_black) {
    // 3x1：0.6 m / 0（无效）/ 8 m
    cv::Mat depth(1, 3, CV_32FC1);
    depth.at<float>(0, 0) = 0.6f;
    depth.at<float>(0, 1) = 0.0f;   // 米制无效哨兵
    depth.at<float>(0, 2) = 8.0f;

    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color);
    DEBUG_ASSERT_TRUE(result.ok());

    // 无效像素必须是纯黑，而不是 JET(0) 的深蓝（B 约 128）
    const cv::Vec3b invalid_pixel = pixel_at(color, 1, 0);
    DEBUG_EXPECT_EQ(static_cast<int>(invalid_pixel[0]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(invalid_pixel[1]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(invalid_pixel[2]), 0);

    // 有效像素不能被误置黑（否则整个判据就没意义了）
    const cv::Vec3b valid_pixel = pixel_at(color, 0, 0);
    DEBUG_EXPECT_GT(static_cast<int>(valid_pixel[0]) + static_cast<int>(valid_pixel[1]) +
                        static_cast<int>(valid_pixel[2]),
                    0);
}

// ==================== 固定量程钳制 ====================

DEBUG_TEST(depth_colormap, max_range_clamps_upper) {
    // 0.5 m 到 100 m 的渐变，max_range = 10 应把上界钳到 10
    cv::Mat depth(1, 100, CV_32FC1);
    for (int x = 0; x < 100; ++x) {
        depth.at<float>(0, x) = 0.5f + static_cast<float>(x) * (100.0f - 0.5f) / 99.0f;
    }

    CV::DepthColormapParams params;
    params.max_range_ = 10.0f;
    params.low_percentile_ = 0.0;   // 不裁下界，便于核对 lo
    params.high_percentile_ = 1.0;  // 不裁上界，让固定钳制单独起作用
    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color, params);
    DEBUG_ASSERT_TRUE(result.ok());

    // 上界被钳到 10（未钳制时应是 100）
    DEBUG_EXPECT_LE(result.value().hi_, 10.001);
    DEBUG_EXPECT_GE(result.value().hi_, 9.999);
    DEBUG_EXPECT_LE(result.value().lo_, 0.501);

    // 超过 10 m 的部分全部钳到上界，颜色应与彼此完全一致（与具体深度无关）。
    // 取 50 号与 99 号像素：两者深度分别约 50.75 m 与 100 m，都远超钳制上界 10 m，
    // 归一化后都钳到 t = 1，因此必须是同一个颜色。
    const cv::Vec3b at_far_a = pixel_at(color, 50, 0);   // 约 50.75 m，被钳制
    const cv::Vec3b at_far_b = pixel_at(color, 99, 0);   // 100 m，被钳制
    DEBUG_EXPECT_EQ(static_cast<int>(at_far_a[0]), static_cast<int>(at_far_b[0]));
    DEBUG_EXPECT_EQ(static_cast<int>(at_far_a[1]), static_cast<int>(at_far_b[1]));
    DEBUG_EXPECT_EQ(static_cast<int>(at_far_a[2]), static_cast<int>(at_far_b[2]));

    // 且被钳制的颜色必须与"未钳制时的上界色"不同：说明钳制真的改变了映射，
    // 而不是恰好在端点。9 号像素约 9.545 m，落在钳制上界内侧，颜色应与之不同。
    const cv::Vec3b at_inside = pixel_at(color, 9, 0);   // 约 9.545 m，未钳制
    DEBUG_EXPECT_NE(static_cast<int>(at_inside[0]), static_cast<int>(at_far_b[0]));

    // 同时验证 min_range_：下界被抬到 5 m，5 m 以下的像素钳到端点色
    CV::DepthColormapParams lower;
    lower.min_range_ = 5.0f;
    lower.low_percentile_ = 0.0;
    lower.high_percentile_ = 1.0;
    cv::Mat lower_color;
    const auto lower_result = CV::depth_to_colormap(depth, lower_color, lower);
    DEBUG_ASSERT_TRUE(lower_result.ok());
    DEBUG_EXPECT_GE(lower_result.value().lo_, 4.999);
    DEBUG_EXPECT_LE(lower_result.value().lo_, 5.001);
}

// ==================== 固定量程与百分位区间无交集：回退而非失败 ====================
//
// 真机缺陷：室外场景整体在 25~60 m、demo 固定 max_range_ = 20 m 时，钳制把区间压成
// hi(20) < lo(25)，历史实现整帧返回 invalid_param，深度面板永久停在 waiting...。
// 现在改为回退到百分位原区间并成功。

DEBUG_TEST(depth_colormap, all_beyond_max_range_falls_back) {
    // 100 个像素线性铺满 25~60 m：整幅场景都在 max_range_ = 20 之外
    cv::Mat depth(1, 100, CV_32FC1);
    for (int x = 0; x < 100; ++x) {
        depth.at<float>(0, x) = 25.0f + static_cast<float>(x) * (60.0f - 25.0f) / 99.0f;
    }

    // 基准：不带固定量程时的百分位区间
    CV::DepthColormapParams plain;
    const auto plain_result = CV::depth_range_percentile(depth, plain);
    DEBUG_ASSERT_TRUE(plain_result.ok());

    // 带一个与场景完全无交集的 max_range_：必须成功，且区间等于基准
    CV::DepthColormapParams clamped = plain;
    clamped.max_range_ = 20.0f;
    const auto clamped_result = CV::depth_range_percentile(depth, clamped);
    DEBUG_ASSERT_TRUE(clamped_result.ok());

    DEBUG_EXPECT_FLOAT_EQ(clamped_result.value().lo_, plain_result.value().lo_, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(clamped_result.value().hi_, plain_result.value().hi_, 1e-9);
    // 回退后上界仍在真实场景范围内，没有被压到 20
    DEBUG_EXPECT_GT(clamped_result.value().hi_, 50.0);
    DEBUG_EXPECT_LT(clamped_result.value().lo_, 30.0);
}

DEBUG_TEST(depth_colormap, all_below_min_range_falls_back) {
    // 100 个像素铺满 0.1~0.2 m，min_range_ = 0.5 与场景无交集
    cv::Mat depth(1, 100, CV_32FC1);
    for (int x = 0; x < 100; ++x) {
        depth.at<float>(0, x) = 0.1f + static_cast<float>(x) * (0.2f - 0.1f) / 99.0f;
    }

    CV::DepthColormapParams plain;
    const auto plain_result = CV::depth_range_percentile(depth, plain);
    DEBUG_ASSERT_TRUE(plain_result.ok());

    CV::DepthColormapParams clamped = plain;
    clamped.min_range_ = 0.5f;
    const auto clamped_result = CV::depth_range_percentile(depth, clamped);
    DEBUG_ASSERT_TRUE(clamped_result.ok());

    // 回退到百分位原区间，而不是被抬到 0.5
    DEBUG_EXPECT_FLOAT_EQ(clamped_result.value().lo_, plain_result.value().lo_, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(clamped_result.value().hi_, plain_result.value().hi_, 1e-9);
    DEBUG_EXPECT_LT(clamped_result.value().hi_, 0.5);
}

DEBUG_TEST(depth_colormap, max_range_still_applies_when_overlapping) {
    // 回归保护：回退逻辑不得让正常钳制失效。
    // 0.5~100 m 渐变 + 首个像素改成 600 m 野点，百分位不裁剪时量程被撑到 600，
    // max_range_ = 10 应把上界钳到 10（区间有交集，走正常钳制而非回退）
    cv::Mat depth(1, 100, CV_32FC1);
    for (int x = 0; x < 100; ++x) {
        depth.at<float>(0, x) = 0.5f + static_cast<float>(x) * (100.0f - 0.5f) / 99.0f;
    }
    depth.at<float>(0, 0) = 600.0f;  // 野点：把 value_max 撑到 600

    CV::DepthColormapParams params;
    params.max_range_ = 10.0f;
    params.low_percentile_ = 0.0;
    params.high_percentile_ = 1.0;
    const auto result = CV::depth_range_percentile(depth, params);
    DEBUG_ASSERT_TRUE(result.ok());

    // 上界被真的钳到 10（未钳制时是 600）
    DEBUG_EXPECT_LE(result.value().hi_, 10.001);
    DEBUG_EXPECT_GE(result.value().hi_, 9.999);
    // 下界保留百分位结果（x=0 被改成 600 后，最小值是 x=1 的约 1.505），未被钳制或回退影响
    DEBUG_EXPECT_GE(result.value().lo_, 1.504);
    DEBUG_EXPECT_LE(result.value().lo_, 1.506);
}

DEBUG_TEST(depth_colormap, constant_depth_still_rejected) {
    // span == 0（全帧同一深度）：回退逻辑不能把它误放行。
    // 此时 percentile_lo == percentile_hi，回退后仍不满足 hi > lo，必须继续拒绝
    const cv::Mat depth = cv::Mat(60, 80, CV_32FC1, cv::Scalar(1.0f));

    cv::Mat color;
    const auto plain = CV::depth_to_colormap(depth, color);
    DEBUG_EXPECT_FALSE(plain.ok());
    DEBUG_EXPECT_EQ(error_code_of(plain.error()), error_code_of(CV::cv_error::invalid_param));

    // 配上与 1.0 m 无交集的固定量程同样必须失败（钳制不是唯一判据）
    CV::DepthColormapParams params;
    params.max_range_ = 10.0f;
    const auto clamped = CV::depth_to_colormap(depth, color, params);
    DEBUG_EXPECT_FALSE(clamped.ok());
    DEBUG_EXPECT_EQ(error_code_of(clamped.error()), error_code_of(CV::cv_error::invalid_param));
}

DEBUG_TEST(depth_colormap, beyond_max_range_still_renders) {
    // 联动验证：全场景超 max_range_ 时 depth_to_colormap 必须出图而不是失败，
    // 且无效像素仍为纯黑（回退只改区间，不改无效判据）
    cv::Mat depth(1, 100, CV_32FC1);
    for (int x = 0; x < 100; ++x) {
        depth.at<float>(0, x) = 25.0f + static_cast<float>(x) * (60.0f - 25.0f) / 99.0f;
    }
    depth.at<float>(0, 50) = 0.0f;  // 米制无效哨兵

    CV::DepthColormapParams params;
    params.max_range_ = 20.0f;
    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color, params);
    DEBUG_ASSERT_TRUE(result.ok());

    DEBUG_EXPECT_EQ(color.cols, 100);
    DEBUG_EXPECT_EQ(color.rows, 1);
    DEBUG_EXPECT_EQ(color.type(), CV_8UC3);

    // 有层次：整幅图不是单一颜色
    DEBUG_EXPECT_GT(unique_color_count(color), 20);

    // 无效像素仍是纯黑，不是 JET 深蓝
    const cv::Vec3b invalid_pixel = pixel_at(color, 50, 0);
    DEBUG_EXPECT_EQ(static_cast<int>(invalid_pixel[0]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(invalid_pixel[1]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(invalid_pixel[2]), 0);
}

// ==================== 分位计数恰好落在桶边界 ====================
//
// 钉住 depth_colormap.h 的累计比较必须是 >= 而不是 >：
// 构造 low_target 与首个非空桶的累计计数恰好相等的输入，> 会把下界滑到下一桶。

DEBUG_TEST(depth_colormap, percentile_boundary_exact_count) {
    // 100 个有效像素、low_percentile_ = 0.01 => low_target = 1。
    // 像素构成：1 个像素落在首桶（1.0 m），99 个像素全部落在末桶（101.0 m）。
    // span = 100，桶宽 = 100/512；1.0 落桶 0，101.0 落桶 511。
    cv::Mat depth(1, 100, CV_32FC1);
    depth.at<float>(0, 0) = 1.0f;
    for (int x = 1; x < 100; ++x) {
        depth.at<float>(0, x) = 101.0f;
    }

    CV::DepthColormapParams params;  // 默认 1%/99%、512 桶
    const auto result = CV::depth_range_percentile(depth, params);
    DEBUG_ASSERT_TRUE(result.ok());

    // >= 语义：累计到桶 0 时 accumulated(1) == low_target(1) 即命中，lo 取 value_min
    DEBUG_EXPECT_GE(result.value().lo_, 0.999);
    DEBUG_EXPECT_LE(result.value().lo_, 1.001);

    // > 语义会把 low_bin 滑到末桶，lo 变成约 100.8——该断言失败即变异被杀死
    DEBUG_EXPECT_GT(result.value().hi_, result.value().lo_);

    // 下分位为 0 时同样落在 value_min（不裁下界），与上面的边界语义互不干扰
    CV::DepthColormapParams no_low;
    no_low.low_percentile_ = 0.0;
    const auto no_low_result = CV::depth_range_percentile(depth, no_low);
    DEBUG_ASSERT_TRUE(no_low_result.ok());
    DEBUG_EXPECT_GE(no_low_result.value().lo_, 0.999);
    DEBUG_EXPECT_LE(no_low_result.value().lo_, 1.001);
}

// ==================== 区间查询与渲染一致 ====================

DEBUG_TEST(depth_colormap, range_percentile_matches_render) {
    const cv::Mat depth = make_synthetic_scene(320, 240, 30);
    CV::DepthColormapParams params;

    const auto range_result = CV::depth_range_percentile(depth, params);
    DEBUG_ASSERT_TRUE(range_result.ok());

    cv::Mat color;
    const auto render_result = CV::depth_to_colormap(depth, color, params);
    DEBUG_ASSERT_TRUE(render_result.ok());

    // 两次调用必须给出完全相同的区间：OSD 显示的就是伪彩图用的那一套
    DEBUG_EXPECT_FLOAT_EQ(render_result.value().lo_, range_result.value().lo_, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(render_result.value().hi_, range_result.value().hi_, 1e-9);
    DEBUG_EXPECT_GT(range_result.value().hi_, range_result.value().lo_);
}

// ==================== 非有限值 ====================

DEBUG_TEST(depth_colormap, nan_and_inf_are_invalid) {
    // NaN 与 +inf 混进有效值里：若被判有效，量程会被拉成 inf，整幅图塌成单色
    cv::Mat depth(2, 4, CV_32FC1, cv::Scalar(1.0f));
    depth.at<float>(0, 0) = std::numeric_limits<float>::quiet_NaN();
    depth.at<float>(0, 1) = std::numeric_limits<float>::infinity();
    depth.at<float>(0, 2) = 2.0f;

    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color);
    DEBUG_ASSERT_TRUE(result.ok());

    // 量程只由有限有效值决定：1.0 ~ 2.0，inf 没有把它拉到无穷
    DEBUG_EXPECT_TRUE(std::isfinite(result.value().hi_));
    DEBUG_EXPECT_LE(result.value().hi_, 2.001);
    DEBUG_EXPECT_GE(result.value().lo_, 0.999);

    // NaN / inf 两个像素都渲染成纯黑
    const cv::Vec3b nan_pixel = pixel_at(color, 0, 0);
    const cv::Vec3b inf_pixel = pixel_at(color, 1, 0);
    DEBUG_EXPECT_EQ(static_cast<int>(nan_pixel[0] + nan_pixel[1] + nan_pixel[2]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(inf_pixel[0] + inf_pixel[1] + inf_pixel[2]), 0);
}

// ==================== 性能读数（不做硬断言） ====================

DEBUG_TEST(depth_colormap, percentile_histogram_perf) {
    // 双目真机单目分辨率 1280x720 是目标场景；640x480 是常见的小分辨率配置。
    // 两档都测：耗时随像素数线性增长，同时给出便于判断"线性"是否成立。
    const int sizes[2][2] = {{1280, 720}, {640, 480}};
    const char* labels[2] = {"1280x720", "640x480"};
    const int iterations = 20;

    for (int s = 0; s < 2; ++s) {
        const cv::Mat depth = make_synthetic_scene(sizes[s][0], sizes[s][1], 200);
        CV::DepthColormapParams params;

        cv::Mat color;  // 复用同一缓冲区，模拟逐帧调用（走 Mat::create 的零分配路径）

        // 预热一次：JET 查表的静态初始化发生在首次调用，不应计入计时
        DEBUG_ASSERT_TRUE(CV::depth_to_colormap(depth, color, params).ok());

        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < iterations; ++i) {
            const auto r = CV::depth_to_colormap(depth, color, params);
            DEBUG_ASSERT_TRUE(r.ok());
        }
        const auto elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        const double per_frame_ms = elapsed / static_cast<double>(iterations);

        // 仅打印读数：性能依机器与构建类型而异，硬断言会在 Debug 构建下误报
        print(MES::_inf, "<DEPTH_COLORMAP> {} 百分位直方图法单帧 {:.3f} ms（{} 次平均）",
              labels[s], per_frame_ms, iterations);

        // 唯一断言：数值正确性（不塌色），耗时留给人工判读
        DEBUG_EXPECT_GT(unique_color_count(color), 100);
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

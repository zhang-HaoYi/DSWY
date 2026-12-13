// test_cv_stereo_rectify.cpp
// T-C2 极线校正/重映射集成的纯函数测试：不构造 StereoCamera、不开相机、不建 GL 上下文。
//
// 钉住四件事（方案 §9.3 T-C2 质量门）：
//  1. 默认/无畸变 R=I 标定：build_rectify_maps 产出逐像素恒等 map（容差 0），
//     out 的 R1/R2/P1/P2/Q 由 stereoRectify 填好且 rectified=true；
//  2. 含畸变或外参旋转的标定：map 非恒等（真校正生效），且左右 map 尺寸
//     与 image_size 一致、类型 CV_32FC1；
//  3. 尺寸不一致：返回 false、out 保持原样（rectified 不被误置真）；
//  4. 默认 map 作用于合成灰度图后逐像素不变（C-C1 逐像素容差 0），
//     非恒等 map 对已知竖直偏移图能把极线拉平（|y_L-y_R| 判据的纯函数代理）。
//
// 用 debug::test 框架与 DEBUG_TEST / DEBUG_EXPECT_* 宏（STANDARDS §4.4），
// main 只做 init + run_all_tests。本测试只调 StereoCamera::build_rectify_maps
// 静态纯函数与 OpenCV 纯计算，但 StereoCamera 的构造/析构定义落在
// stereo_camera.cpp 中引用 GLEW/RHI 符号，故 CMake 侧参照
// test_cv_stereo_depth_mapping 的链接方式补链（见 tests/cv/CMakeLists.txt）。
#include "CV/camera/stereo_camera.h"
#include "debug/test.hpp"
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>

namespace {

CV::CameraIntrinsics default_intrinsics() {
    CV::CameraIntrinsics intr;
    intr.fx = 1000.0f;
    intr.fy = 1000.0f;
    intr.cx = 640.0f;
    intr.cy = 360.0f;
    intr.width = 1280;
    intr.height = 720;
    return intr;
}

CV::StereoCamera::stereo_calibration default_calibration() {
    return CV::StereoCamera::stereo_calibration{default_intrinsics(), 0.06f};
}

// 扫描 map 与恒等坐标的最大偏差；0 表示逐像素恒等
float max_identity_error(const cv::Mat& map_x, const cv::Mat& map_y) {
    float worst = 0.0f;
    for (int y = 0; y < map_x.rows; ++y) {
        const float* row_x = map_x.ptr<float>(y);
        const float* row_y = map_y.ptr<float>(y);
        for (int x = 0; x < map_x.cols; ++x) {
            worst = std::max(worst, std::abs(row_x[x] - static_cast<float>(x)));
            worst = std::max(worst, std::abs(row_y[x] - static_cast<float>(y)));
        }
    }
    return worst;
}

// 扫描 map 与恒等坐标是否存在任一像素的偏差超过阈值
bool maps_differ(const cv::Mat& map_x, const cv::Mat& map_y, float threshold) {
    return max_identity_error(map_x, map_y) > threshold;
}

} // anonymous namespace

// ==================== 默认退化：恒等 map（C-C1） ====================

DEBUG_TEST(stereo_rectify_maps, default_degenerate_identity) {
    const CV::StereoCamera::stereo_calibration calib = default_calibration();
    cv::Mat lx, ly, rx, ry;
    CV::StereoCamera::stereo_calibration out;

    DEBUG_EXPECT_TRUE(CV::StereoCamera::build_rectify_maps(
        calib, cv::Size(1280, 720), lx, ly, rx, ry, &out));

    // 左右 map 均为 CV_32FC1 且尺寸一致
    DEBUG_EXPECT_TRUE(!lx.empty() && !ly.empty() && !rx.empty() && !ry.empty());
    DEBUG_EXPECT_EQ(lx.type(), CV_32FC1);
    DEBUG_EXPECT_EQ(rx.type(), CV_32FC1);
    DEBUG_EXPECT_EQ(lx.size(), cv::Size(1280, 720));
    DEBUG_EXPECT_EQ(rx.size(), cv::Size(1280, 720));

    // 逐像素恒等：默认标定下 remap 不改灰度（地图坐标误差仅浮点舍入量级
    // 1e-14；像素级逐像素相等的硬证据见下方 identity_map_preserves_pixels）
    DEBUG_EXPECT_FLOAT_EQ(max_identity_error(lx, ly), 0.0f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(max_identity_error(rx, ry), 0.0f, 1e-4f);

    // 校正输出已填：rectified=true、R1/R2 单位阵、P1/P2/Q 非全零
    DEBUG_EXPECT_TRUE(out.valid_rectify());
    const cv::Matx33f eye = cv::Matx33f::eye();
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            DEBUG_EXPECT_FLOAT_EQ(out.R1(r, c), eye(r, c), 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(out.R2(r, c), eye(r, c), 1e-6f);
        }
    }
    // P1 新投影矩阵为 [fx 0 cx 0]，像素坐标不偏移；P2 含 fx*B 水平平移列
    // （符号随 OpenCV 版本约定，4.12 实测为 +fx*B；只断言量值非零）
    DEBUG_EXPECT_FLOAT_EQ(out.P1(0, 0), calib.intrinsics.fx, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(out.P1(0, 2), calib.intrinsics.cx, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(out.P2(0, 2), calib.intrinsics.cx, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(std::abs(out.P2(0, 3)),
                          calib.intrinsics.fx * calib.baseline_m, 1e-3f);
    // Q 被 stereoRectify 填充（至少有一个非零元素）
    bool q_nonzero = false;
    for (int r = 0; r < 4 && !q_nonzero; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (std::abs(out.Q(r, c)) > 1e-12f) { q_nonzero = true; break; }
        }
    }
    DEBUG_EXPECT_TRUE(q_nonzero);
}

// ==================== 畸变/外参：非恒等 map ====================

DEBUG_TEST(stereo_rectify_maps, distortion_yields_non_identity) {
    CV::StereoCamera::stereo_calibration calib = default_calibration();
    calib.left_distortion[0] = 0.15f;   // k1 != 0
    calib.right_distortion[0] = 0.15f;

    cv::Mat lx, ly, rx, ry;
    CV::StereoCamera::stereo_calibration out;
    DEBUG_EXPECT_TRUE(CV::StereoCamera::build_rectify_maps(
        calib, cv::Size(1280, 720), lx, ly, rx, ry, &out));

    DEBUG_EXPECT_TRUE(out.valid_rectify());
    DEBUG_EXPECT_TRUE(maps_differ(lx, ly, 0.5f));
    DEBUG_EXPECT_TRUE(maps_differ(rx, ry, 0.5f));
    DEBUG_EXPECT_EQ(lx.size(), cv::Size(1280, 720));
}

DEBUG_TEST(stereo_rectify_maps, rotation_yields_non_identity) {
    CV::StereoCamera::stereo_calibration calib = default_calibration();
    // 绕 y 轴小角度旋转：右目相对左目有旋转外参
    const float a = 0.02f;
    calib.R = cv::Matx33f(std::cos(a), 0.0f, std::sin(a),
                          0.0f,       1.0f, 0.0f,
                         -std::sin(a), 0.0f, std::cos(a));

    cv::Mat lx, ly, rx, ry;
    CV::StereoCamera::stereo_calibration out;
    DEBUG_EXPECT_TRUE(CV::StereoCamera::build_rectify_maps(
        calib, cv::Size(1280, 720), lx, ly, rx, ry, &out));

    DEBUG_EXPECT_TRUE(out.valid_rectify());
    // R=I 时左右 map 恒等；注入旋转后至少右目 map 必须非恒等（真校正生效）
    DEBUG_EXPECT_TRUE(maps_differ(rx, ry, 0.5f));
}

// ==================== 尺寸一致性 ====================

DEBUG_TEST(stereo_rectify_maps, size_mismatch_rejected) {
    const CV::StereoCamera::stereo_calibration calib = default_calibration();
    cv::Mat lx, ly, rx, ry;
    CV::StereoCamera::stereo_calibration out;

    // 标定内参 1280x720，但灰度缓冲是 640x360：必须拒绝，out 保持未校正
    DEBUG_EXPECT_FALSE(CV::StereoCamera::build_rectify_maps(
        calib, cv::Size(640, 360), lx, ly, rx, ry, &out));
    DEBUG_EXPECT_FALSE(out.rectified);
    DEBUG_EXPECT_FALSE(out.valid_rectify());
    DEBUG_EXPECT_TRUE(lx.empty() && ly.empty() && rx.empty() && ry.empty());

    // 无效标定也不生成 map
    CV::StereoCamera::stereo_calibration invalid;
    DEBUG_EXPECT_FALSE(CV::StereoCamera::build_rectify_maps(
        invalid, cv::Size(1280, 720), lx, ly, rx, ry, &out));
    DEBUG_EXPECT_TRUE(lx.empty());
}

// ==================== 合成图：remap 输出与极线对齐 ====================

DEBUG_TEST(stereo_rectify_maps, identity_map_preserves_pixels) {
    const CV::StereoCamera::stereo_calibration calib = default_calibration();
    cv::Mat lx, ly, rx, ry;
    CV::StereoCamera::stereo_calibration out;
    DEBUG_EXPECT_TRUE(CV::StereoCamera::build_rectify_maps(
        calib, cv::Size(1280, 720), lx, ly, rx, ry, &out));

    // 合成一张带竖向条纹的灰度图，默认 map 逐像素 remap 后必须逐像素相等
    cv::Mat src(720, 1280, CV_8UC1);
    for (int y = 0; y < src.rows; ++y) {
        for (int x = 0; x < src.cols; ++x) {
            src.at<uchar>(y, x) = static_cast<uchar>((x * 3 + y * 7) & 0xFF);
        }
    }
    cv::Mat remapped;
    cv::remap(src, remapped, lx, ly, cv::INTER_LINEAR);
    DEBUG_EXPECT_EQ(remapped.size(), src.size());
    DEBUG_EXPECT_EQ(remapped.type(), src.type());
    int diff_pixels = 0;
    for (int y = 0; y < src.rows; ++y) {
        for (int x = 0; x < src.cols; ++x) {
            if (src.at<uchar>(y, x) != remapped.at<uchar>(y, x)) ++diff_pixels;
        }
    }
    DEBUG_EXPECT_EQ(diff_pixels, 0);
}

DEBUG_TEST(stereo_rectify_maps, rectified_map_aligns_vertical_offset) {
    // 绕 x 轴俯仰小角度旋转：右目相对左目存在竖直方向外参，真实 stereoRectify
    // 应把这条竖直极线差校正掉。用带竖直结构的逐行灰阶渐变图做采样，避免
    // 常量图 remap 后断言空转；并以恒等 map 作反证，确保 map 退化时本例必失败。
    CV::StereoCamera::stereo_calibration calib = default_calibration();
    const float a = 0.06f;
    calib.R = cv::Matx33f(1.0f, 0.0f, 0.0f,
                          0.0f, std::cos(a), -std::sin(a),
                          0.0f, std::sin(a), std::cos(a));

    cv::Mat lx, ly, rx, ry;
    CV::StereoCamera::stereo_calibration out;
    DEBUG_EXPECT_TRUE(CV::StereoCamera::build_rectify_maps(
        calib, cv::Size(1280, 720), lx, ly, rx, ry, &out));
    DEBUG_EXPECT_TRUE(out.valid_rectify());

    // 左图逐行灰阶渐变：行 y 的像素值为 round(y*255/719)，0..255 单调递增。
    cv::Mat left(720, 1280, CV_8UC1);
    for (int y = 0; y < 720; ++y) {
        const uchar v = static_cast<uchar>(std::lround(y * 255.0 / 719.0));
        for (int x = 0; x < 1280; ++x) left.at<uchar>(y, x) = v;
    }

    // 用真实 map 的中心点测出未校正的竖直偏移 dy，再把右图按 dy 平移构造
    // 合成对：右图行 y 取左图行 y+dy（边界夹取）。真实校正后同一 3D 点的
    // 左右像素值应一致；恒等 map 下则应相差 dy*255/719 灰阶以上。
    const int center_x = 640;
    const int center_y = 360;
    const float center_ly = ly.at<float>(center_y, center_x);
    const float center_ry = ry.at<float>(center_y, center_x);
    DEBUG_EXPECT_FLOAT_EQ(center_ly, center_ly, 0.0f); // 非 NaN
    DEBUG_EXPECT_FLOAT_EQ(center_ry, center_ry, 0.0f); // 非 NaN
    const int dy = static_cast<int>(std::lround(center_ly - center_ry));
    DEBUG_EXPECT_GE(dy, 20); // 确认外参确实引入可观测竖直偏移

    cv::Mat right(720, 1280, CV_8UC1);
    for (int y = 0; y < 720; ++y) {
        const int src_y = std::min(y + dy, 719);
        const uchar v = left.at<uchar>(src_y, 0);
        for (int x = 0; x < 1280; ++x) right.at<uchar>(y, x) = v;
    }

    // 真实校正 map 重采样：同一 3D 点左右采样值差应不超过 2 灰阶（量化容差）。
    cv::Mat rect_left, rect_right;
    cv::remap(left, rect_left, lx, ly, cv::INTER_LINEAR);
    cv::remap(right, rect_right, rx, ry, cv::INTER_LINEAR);
    DEBUG_EXPECT_EQ(rect_left.size(), left.size());
    DEBUG_EXPECT_EQ(rect_right.size(), left.size());
    DEBUG_EXPECT_EQ(rect_left.type(), left.type());
    DEBUG_EXPECT_EQ(rect_right.type(), left.type());

    // 纯测试侧恒等 map，绝不能写入生产代码。恒等 map 下同一采样点左右值
    // 应显著不等，这是本用例的自证反例：map 一旦退化为恒等，差值超阈值。
    cv::Mat id_x(720, 1280, CV_32FC1), id_y(720, 1280, CV_32FC1);
    for (int y = 0; y < 720; ++y) {
        for (int x = 0; x < 1280; ++x) {
            id_x.at<float>(y, x) = static_cast<float>(x);
            id_y.at<float>(y, x) = static_cast<float>(y);
        }
    }
    cv::Mat id_left, id_right;
    cv::remap(left, id_left, id_x, id_y, cv::INTER_LINEAR);
    cv::remap(right, id_right, id_x, id_y, cv::INTER_LINEAR);

    const int sample_xs[] = {300, 640, 1000};
    const int sample_ys[] = {100, 200, 360, 500, 600};
    int max_real_diff = 0;
    int min_identity_diff = 255;
    for (int sy : sample_ys) {
        for (int sx : sample_xs) {
            const int real_l = static_cast<int>(rect_left.at<uchar>(sy, sx));
            const int real_r = static_cast<int>(rect_right.at<uchar>(sy, sx));
            const int id_l = static_cast<int>(id_left.at<uchar>(sy, sx));
            const int id_r = static_cast<int>(id_right.at<uchar>(sy, sx));
            max_real_diff = std::max(max_real_diff, std::abs(real_l - real_r));
            min_identity_diff = std::min(min_identity_diff, std::abs(id_l - id_r));
        }
    }

    // 正向断言：真实 map 校正后左右像素匹配。
    DEBUG_EXPECT_LE(max_real_diff, 2);
    // 反证断言：恒等 map 下左右像素显著不等，证明本用例可检出 map 退化。
    DEBUG_EXPECT_GT(min_identity_diff, 20);
}

// ==================== 入口 ====================

int main(int argc, char** argv) {
    const debug::test::runner_config config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

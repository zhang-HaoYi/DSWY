// test_cv_stereo_calibration.cpp
// T-C1 标定数据结构扩展的纯函数测试：不构造 StereoCamera、不开相机、不建 GL 上下文。
//
// 钉住三件事：
//  1. stereo_calibration 新增字段的默认值（零畸变、R=I、T=(baseline,0,0)、
//     校正输出默认非 rectify），以及 default 与「带有效内参+基线」两种口径下
//     valid() / valid_rectify() 的语义；
//  2. disparity_to_meters 既有 6 条断言与 stereo_calibration::valid() 边界用例
//     继续通过（C1 硬约束：公式、valid() 语义、DepthUnit 枚举零改动）；
//  3. 新增字段可独立赋值且不影响 valid() 判定，证明「标定有效」语义未被畸变/
//     外参/rectify 字段意外收紧。
//
// 用 debug::test 框架与 DEBUG_TEST / DEBUG_EXPECT_* 宏（STANDARDS §4.4），
// main 只做 init + run_all_tests。本测试只 include 头文件中的 POD 与纯函数，
// 但 StereoCamera 的构造/析构定义落在 stereo_camera.cpp 中引用 GLEW/RHI 符号，
// 故 CMake 侧参照 test_cv_realsense_camera 的链接方式补链（见 tests/cv/CMakeLists.txt）。
#include "CV/camera/stereo_camera.h"
#include "debug/test.hpp"
#include <opencv2/core.hpp>

namespace {

// 与 StereoCamera::m_calibration 默认值同名同值：fx=fy=1000、cx/cy=640/360、1280x720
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

// 与 StereoCamera::m_calibration 默认聚合初始化一致：合法内参 + 基线 0.06 米
CV::StereoCamera::stereo_calibration default_calibration() {
    return CV::StereoCamera::stereo_calibration{default_intrinsics(), 0.06f};
}

} // anonymous namespace

// ==================== 新增字段默认值 ====================

DEBUG_TEST(stereo_calibration_struct, default_fields) {
    // 默认构造（全零）口径：内参与基线均为 0，新增字段仍各有确定默认值
    CV::StereoCamera::stereo_calibration bare;
    DEBUG_EXPECT_FALSE(bare.intrinsics.valid());
    DEBUG_EXPECT_FLOAT_EQ(bare.baseline_m, 0.0f, 0.0f);

    // 畸变系数左右各 5 个：[k1,k2,p1,p2,k3] 全零 = 无畸变
    for (int i = 0; i < 5; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(bare.left_distortion[i], 0.0f, 0.0f);
        DEBUG_EXPECT_FLOAT_EQ(bare.right_distortion[i], 0.0f, 0.0f);
    }

    // 外参 R=I（逐元素比对单位阵），T=(baseline,0,0)=(0,0,0)（默认基线为 0）
    const cv::Matx33f eye = cv::Matx33f::eye();
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            DEBUG_EXPECT_FLOAT_EQ(bare.R(r, c), eye(r, c), 0.0f);
        }
    }
    DEBUG_EXPECT_FLOAT_EQ(bare.T(0), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(bare.T(1), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(bare.T(2), 0.0f, 0.0f);

    // rectify 输出：R1/R2=I，P1/P2/Q 全零，rectified=false（非 rectify 状态）
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            DEBUG_EXPECT_FLOAT_EQ(bare.R1(r, c), eye(r, c), 0.0f);
            DEBUG_EXPECT_FLOAT_EQ(bare.R2(r, c), eye(r, c), 0.0f);
        }
    }
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            DEBUG_EXPECT_FLOAT_EQ(bare.P1(r, c), 0.0f, 0.0f);
            DEBUG_EXPECT_FLOAT_EQ(bare.P2(r, c), 0.0f, 0.0f);
        }
    }
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            DEBUG_EXPECT_FLOAT_EQ(bare.Q(r, c), 0.0f, 0.0f);
        }
    }
    DEBUG_EXPECT_FALSE(bare.rectified);
    DEBUG_EXPECT_FALSE(bare.valid());
    DEBUG_EXPECT_FALSE(bare.valid_rectify());
}

DEBUG_TEST(stereo_calibration_struct, named_default_calibration_fields) {
    // StereoCamera::m_calibration 的实际默认口径：合法内参 + 基线 0.06 米
    const CV::StereoCamera::stereo_calibration calib = default_calibration();
    DEBUG_EXPECT_TRUE(calib.valid());
    DEBUG_EXPECT_FLOAT_EQ(calib.baseline_m, 0.06f, 0.0f);

    // 零畸变
    for (int i = 0; i < 5; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(calib.left_distortion[i], 0.0f, 0.0f);
        DEBUG_EXPECT_FLOAT_EQ(calib.right_distortion[i], 0.0f, 0.0f);
    }

    // R=I
    const cv::Matx33f eye = cv::Matx33f::eye();
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            DEBUG_EXPECT_FLOAT_EQ(calib.R(r, c), eye(r, c), 0.0f);
        }
    }

    // T=(baseline,0,0)=(0.06,0,0)：默认成员初始化引用同结构的 baseline_m
    DEBUG_EXPECT_FLOAT_EQ(calib.T(0), calib.baseline_m, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(calib.T(1), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(calib.T(2), 0.0f, 0.0f);

    // 默认非 rectify：valid_rectify() 必须 false，但 valid() 必须 true
    DEBUG_EXPECT_FALSE(calib.rectified);
    DEBUG_EXPECT_FALSE(calib.valid_rectify());
}

// ==================== valid() / valid_rectify() 语义 ====================

DEBUG_TEST(stereo_calibration_struct, valid_boundary_unchanged) {
    // 与原 test_cv_realsense_camera.cpp 的 stereo_calibration_valid_boundary 同款边界：
    // 有效口径只由「内参有效 + 正基线」决定，新增字段一律不参与
    CV::StereoCamera::stereo_calibration calib;
    DEBUG_EXPECT_FALSE(calib.valid());                       // 全 0：无效

    calib.intrinsics = default_intrinsics();
    DEBUG_EXPECT_FALSE(calib.valid());                       // 内参齐了但基线仍为 0：无效

    calib.baseline_m = 0.06f;
    DEBUG_EXPECT_TRUE(calib.valid());                        // 内参有效 + 正基线：有效

    calib.baseline_m = -0.06f;
    DEBUG_EXPECT_FALSE(calib.valid());                       // 负基线无物理意义

    calib.baseline_m = 0.06f;
    calib.intrinsics.fx = 0.0f;
    DEBUG_EXPECT_FALSE(calib.valid());                       // 内参无效则整体无效
}

DEBUG_TEST(stereo_calibration_struct, valid_rectify_semantics) {
    CV::StereoCamera::stereo_calibration calib = default_calibration();

    // 默认非 rectify：valid() 真、valid_rectify() 假
    DEBUG_EXPECT_TRUE(calib.valid());
    DEBUG_EXPECT_FALSE(calib.valid_rectify());

    // 仅置 rectified=true 即使没有真实 rectify 输出也判有效——语义即「是否算过校正」
    calib.rectified = true;
    DEBUG_EXPECT_TRUE(calib.valid_rectify());

    // 标定无效时，即使标记了 rectified 也判否：校正依附于有效标定
    calib.intrinsics = CV::CameraIntrinsics{};
    DEBUG_EXPECT_FALSE(calib.valid());
    DEBUG_EXPECT_FALSE(calib.valid_rectify());
}

DEBUG_TEST(stereo_calibration_struct, extra_fields_do_not_affect_valid) {
    // 畸变/外参/rectify 字段任意改动都不得改变 valid() 结论（C1：valid() 语义零改动）
    CV::StereoCamera::stereo_calibration calib = default_calibration();
    calib.left_distortion[0] = 0.15f;
    calib.right_distortion[2] = -0.004f;
    calib.R = cv::Matx33f(0.0f, -1.0f, 0.0f,
                          1.0f,  0.0f, 0.0f,
                          0.0f,  0.0f, 1.0f);
    calib.T = cv::Vec3f(0.06f, 0.01f, -0.02f);
    calib.Q(2, 3) = 1.0f;
    calib.rectified = true;
    DEBUG_EXPECT_TRUE(calib.valid());
    DEBUG_EXPECT_TRUE(calib.valid_rectify());
}

// ==================== 既有 6 条 disparity_to_meters 断言（C1 回归） ====================

DEBUG_TEST(stereo_calibration_struct, disparity_formula_regression) {
    // 与 test_cv_realsense_camera.cpp 的 metric_formula_hand_check 逐条等价：
    // 直接调生产实现 CV::disparity_to_meters，公式/无效判据写错一处本用例必红。
    const float fx = 1000.0f;
    const float baseline_m = 0.06f;
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, 60.0f), 1.0f, 1e-6f);   // 1
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, 120.0f), 0.5f, 1e-6f);  // 2
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, 30.0f), 2.0f, 1e-6f);   // 3
    DEBUG_EXPECT_LT(CV::disparity_to_meters(fx, baseline_m, 240.0f),                       // 4
                    CV::disparity_to_meters(fx, baseline_m, 120.0f));
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, 0.0f), 0.0f, 1e-6f);    // 5
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, -1000.0f), 0.0f, 1e-6f); // 6
}

// ==================== 入口 ====================

int main(int argc, char** argv) {
    const debug::test::runner_config config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

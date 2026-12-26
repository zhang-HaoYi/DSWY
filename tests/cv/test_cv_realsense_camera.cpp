// test_cv_realsense_camera.cpp
// RealSense 深度相机测试：先跑不依赖硬件的纯函数断言，再探测设备。
//
// 执行顺序（由 main 的阶段拆分保证，见文件末尾）：
//  阶段一 realsense_pure    纯函数断言——CameraIntrinsics::valid() 边界、DepthUnit
//                           枚举取值、米制换算 Z = fx * B / d 的定点手算对照
//                           （直调生产实现 CV::disparity_to_meters）、
//                           stereo_calibration::valid() 边界、RealSenseCamera
//                           未初始化时的默认口径。不依赖任何硬件。
//  阶段二 设备探测           经 realsense_enumeration.bounded_with_stage_logs 验证
//                           enumerate_realsense_devices() 有界返回与阶段日志，返回空
//                           即打印提示并软跳过（环境可能无相机，不算失败）。
//  阶段三 realsense_device  依赖硬件的用例：init/start 后校验深度图类型与无效值
//                           口径、depth_scale、内参有效性与对齐开关联动。
//
// 纯函数断言必须先于设备探测执行（方案 C10）：无设备时也要验证核心逻辑，否则
// 本测试在无相机的开发机/CI 上等于空转。因此 main 用两次按阶段过滤的
// run_all_tests 实现"先纯函数、再探测、有设备才跑硬件用例"的顺序。
#include "CV/camera/realsense_camera.h"
#include "CV/camera/stereo_camera.h"   // stereo_calibration 纯函数覆盖（不构造 StereoCamera）
#include "debug/test.hpp"
#include "message/print.hpp"
#include "thread/pool.hpp"
#include <opencv2/opencv.hpp>

#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

// 阶段二枚举用例的结果，供 main 决定是否进入阶段三（避免重复枚举）
std::vector<std::string> g_enum_serials;

// 全 0 内参：CameraIntrinsics 的默认构造结果（valid() 必须为 false）
CV::CameraIntrinsics zero_intrinsics() { return CV::CameraIntrinsics{}; }

// 一份合法内参：字段值取双目默认标定的名义值（fx=fy=1000、1280x720）
CV::CameraIntrinsics valid_intrinsics() {
    CV::CameraIntrinsics intr;
    intr.fx = 1000.0f;
    intr.fy = 1000.0f;
    intr.cx = 640.0f;
    intr.cy = 360.0f;
    intr.width = 1280;
    intr.height = 720;
    return intr;
}

} // anonymous namespace

// ==================== 阶段一：纯函数断言（不依赖硬件） ====================

DEBUG_TEST(realsense_pure, intrinsics_valid_boundary) {
    // 全 0：默认构造值必须判无效
    DEBUG_EXPECT_FALSE(zero_intrinsics().valid());

    // 合法内参：尺寸与焦距均为正
    const CV::CameraIntrinsics intr = valid_intrinsics();
    DEBUG_EXPECT_TRUE(intr.valid());

    // 逐字段边界：尺寸与焦距任一非正即无效
    CV::CameraIntrinsics no_width = intr;
    no_width.width = 0;
    DEBUG_EXPECT_FALSE(no_width.valid());

    CV::CameraIntrinsics no_height = intr;
    no_height.height = 0;
    DEBUG_EXPECT_FALSE(no_height.valid());

    CV::CameraIntrinsics no_fx = intr;
    no_fx.fx = 0.0f;
    DEBUG_EXPECT_FALSE(no_fx.valid());

    CV::CameraIntrinsics no_fy = intr;
    no_fy.fy = 0.0f;
    DEBUG_EXPECT_FALSE(no_fy.valid());

    // 负值同样无效：有效判据是"为正"，不是"非零"
    CV::CameraIntrinsics negative_fx = intr;
    negative_fx.fx = -1000.0f;
    DEBUG_EXPECT_FALSE(negative_fx.valid());

    // 主点不参与有效判据：主点为 0 仍是合法内参（针孔模型不要求主点在图像中心）
    CV::CameraIntrinsics zero_principal = intr;
    zero_principal.cx = 0.0f;
    zero_principal.cy = 0.0f;
    DEBUG_EXPECT_TRUE(zero_principal.valid());
}

DEBUG_TEST(realsense_pure, depth_unit_enum) {
    // 两个单位必须是不同的枚举值：消费方靠它区分像素含义，相等就等于没有单位
    DEBUG_EXPECT_TRUE(CV::DepthUnit::disparity != CV::DepthUnit::meters);

    // 枚举取值顺序固定（disparity=0、meters=1）：历史代码常按整数比较或落盘，
    // 顺序一变就是静默错判，故在此钉死
    DEBUG_EXPECT_EQ(static_cast<int>(CV::DepthUnit::disparity), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(CV::DepthUnit::meters), 1);
}

DEBUG_TEST(realsense_pure, metric_formula_hand_check) {
    // 直接调用生产实现 CV::disparity_to_meters（include/CV/camera/camera_base.h），
    // 不是测试文件内自写的参考实现：StereoCamera::depth_compute_once 的逐像素换算
    // 就调这一个函数，公式或无效判据写错本用例必红。
    //
    // Z = fx * B / d 定点手算：fx = 1000、B = 0.06 时 Z = 60 / d
    const float fx = 1000.0f;
    const float baseline_m = 0.06f;
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, 60.0f), 1.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, 120.0f), 0.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, 30.0f), 2.0f, 1e-6f);

    // 单调性方向不能反：视差越大距离越近
    DEBUG_EXPECT_LT(CV::disparity_to_meters(fx, baseline_m, 240.0f),
                    CV::disparity_to_meters(fx, baseline_m, 120.0f));

    // 无效判据：0 视差与负视差（含 -1000.0f 视差哨兵）一律写 0.0f 米制哨兵
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, 0.0f), 0.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(CV::disparity_to_meters(fx, baseline_m, -1000.0f), 0.0f, 1e-6f);
}

DEBUG_TEST(realsense_pure, stereo_calibration_valid_boundary) {
    // 双目标定结构是 header-only：只构造 POD、不构造 StereoCamera，因此不触达
    // 采集管线与 RHI。米制换算是否发生完全由它的 valid() 决定，必须覆盖边界。
    CV::StereoCamera::stereo_calibration calib;
    DEBUG_EXPECT_FALSE(calib.valid());   // 默认全 0：无效

    calib.intrinsics = valid_intrinsics();
    DEBUG_EXPECT_FALSE(calib.valid());   // 内参齐了但基线仍为 0：无效

    calib.baseline_m = 0.06f;
    DEBUG_EXPECT_TRUE(calib.valid());    // 内参有效 + 正基线：有效

    calib.baseline_m = -0.06f;
    DEBUG_EXPECT_FALSE(calib.valid());   // 负基线无物理意义

    calib.baseline_m = 0.06f;
    calib.intrinsics.fx = 0.0f;
    DEBUG_EXPECT_FALSE(calib.valid());   // 内参无效则整体无效
}

DEBUG_TEST(realsense_pure, uninitialized_defaults) {
    // 构造不得崩溃，也不得依赖 SDK 是否编入（降级构建同样走到这里）
    CV::RealSenseCamera camera;

    // 单位恒为米：本类没有视差路径，构造后即可判定
    DEBUG_EXPECT_TRUE(camera.depth_unit() == CV::DepthUnit::meters);

    // 深度比例：未初始化必须是精确的 0，不是"落在某个区间里"。
    // 两种构建都成立且都可断言：实装 TU 的 impl::depth_scale_ 默认 0.0f（只有
    // init 成功才被 SDK 的 get_depth_scale() 覆盖），SDK 上下文创建失败时
    // m_impl_ 为空、depth_scale() 直接返回 0.0f；降级 TU 恒返回 0.0f。
    // 故这里钉死 == 0：若哪天改成返回 1.0f 之类的"看起来合法"的默认值，
    // 调用方会把原始 Z16 当米用而毫无察觉，本用例必须红。
    DEBUG_EXPECT_FLOAT_EQ(camera.depth_scale(), 0.0f, 0.0f);

    // 未初始化时内参逐字段全 0：valid() 为 false 只是结论，字段值本身是契约
    // （消费方可能直接读 fx/cx 做反投影而不先调 valid()）。实装与降级两种 TU
    // 在未初始化路径上都返回 CameraIntrinsics{}，故可逐字段断言而非只断言 valid()
    const CV::CameraIntrinsics depth_intr = camera.get_depth_intrinsics();
    DEBUG_EXPECT_FLOAT_EQ(depth_intr.fx, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(depth_intr.fy, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(depth_intr.cx, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(depth_intr.cy, 0.0f, 0.0f);
    DEBUG_EXPECT_EQ(depth_intr.width, 0);
    DEBUG_EXPECT_EQ(depth_intr.height, 0);
    DEBUG_EXPECT_FALSE(depth_intr.valid());

    const CV::CameraIntrinsics color_intr = camera.get_color_intrinsics();
    DEBUG_EXPECT_FLOAT_EQ(color_intr.fx, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(color_intr.fy, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(color_intr.cx, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(color_intr.cy, 0.0f, 0.0f);
    DEBUG_EXPECT_EQ(color_intr.width, 0);
    DEBUG_EXPECT_EQ(color_intr.height, 0);
    DEBUG_EXPECT_FALSE(color_intr.valid());

    // 对齐开关默认开。切换只断言"不崩溃"，不断言读回值：降级实装刻意固定返回
    // 默认口径 true 而不跟踪开关，断言具体值会让本用例在两种构建下结论不同
    DEBUG_EXPECT_TRUE(camera.align_to_color());
    camera.set_align_to_color(false);
    camera.set_align_to_color(true);

    // 未初始化时选项透传必须返回 false 而不是崩溃（没有可操作的 SDK 传感器）
    DEBUG_EXPECT_FALSE(camera.set_option("Emitter Enabled", 1.0f));
    float value = 0.0f;
    DEBUG_EXPECT_FALSE(camera.get_option("Emitter Enabled", value));

    // 未初始化时深度图取不到（缓存为空），且输出被清空
    cv::Mat depth;
    DEBUG_EXPECT_FALSE(camera.get_depth_image(depth));
    DEBUG_EXPECT_TRUE(depth.empty());
    cv::Mat ir_left;
    cv::Mat ir_right;
    DEBUG_EXPECT_FALSE(camera.get_left_ir_image(ir_left));
    DEBUG_EXPECT_FALSE(camera.get_right_ir_image(ir_right));
}

// ==================== 阶段二：设备枚举有界性（修复轮新增） ====================

DEBUG_TEST(realsense_enumeration, bounded_with_stage_logs) {
    // 质量轮实测：无设备环境下旧实现卡在 rs2::context/query_devices 无限挂起。
    // 修复后必须：① 有界返回（不显著超过库内 4s 枚举超时）；② 打进入/完成或超时定界行；
    // ③ 超时返回空列表让调用方 failfast。
    std::vector<std::string> logs;
    std::mutex log_mtx;
    auto prev_cb = MES::get_output_callback();
    MES::set_output_callback([&](MES::print_type, const std::string& text) {
        std::lock_guard<std::mutex> lock(log_mtx);
        logs.push_back(text);
    });

    const auto t0 = std::chrono::steady_clock::now();
    g_enum_serials = CV::enumerate_realsense_devices();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    MES::set_output_callback(prev_cb);

    DEBUG_EXPECT_LT(elapsed_ms, 8000);   // 4s 枚举超时 + 余量
    bool saw_enter = false;
    bool saw_done_or_timeout = false;
    {
        std::lock_guard<std::mutex> lock(log_mtx);
        for (const auto& line : logs) {
            if (line.find("[stage] 枚举设备进入") != std::string::npos) saw_enter = true;
            if (line.find("[stage] 枚举设备完成") != std::string::npos ||
                line.find("[ERR] 枚举设备超时") != std::string::npos) {
                saw_done_or_timeout = true;
            }
        }
    }
    DEBUG_EXPECT_TRUE(saw_enter);
    DEBUG_EXPECT_TRUE(saw_done_or_timeout);
}

// ==================== 阶段三：依赖硬件的用例 ====================

DEBUG_TEST(realsense_device, init_and_stream) {
    // 本用例自带一次探测：main 的阶段二已拦过无设备路径，但用 --debug_filter
    // 直接指定本用例时仍可能无设备，此时软跳过而不是误报失败
    const std::vector<std::string> devices = CV::enumerate_realsense_devices();
    if (devices.empty()) {
        print(MES::_inf, "<CV_REALSENSE> 无可用 RealSense 设备，用例软跳过");
        return;
    }

    CV::RealSenseCamera camera;
    DEBUG_ASSERT_TRUE(camera.init(0, 30, false));
    DEBUG_ASSERT_TRUE(camera.start());

    // 深度比例必须在 (0, 1] 内：单位是"米/原始单位"，典型 0.001
    const float scale = camera.depth_scale();
    DEBUG_EXPECT_GT(scale, 0.0f);
    DEBUG_EXPECT_LE(scale, 1.0f);

    // 等首帧深度：采集线程异步产出，最多等 3 秒
    cv::Mat depth;
    bool got_depth = false;
    for (int i = 0; i < 60; ++i) {
        if (camera.get_depth_image(depth) && !depth.empty()) {
            got_depth = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    DEBUG_ASSERT_TRUE(got_depth);

    // 深度图必须是 CV_32FC1 的米制浮点，不能是 Z16 原始整数
    DEBUG_EXPECT_EQ(depth.type(), CV_32FC1);

    // 米制口径：无负值（-1000.0f 视差哨兵不得出现），且至少一个有效像素。
    // 无效像素 0.0f 落在 min 的下界上，故 min >= 0 同时证明"没有视差混入"
    double min_depth = 0.0;
    double max_depth = 0.0;
    cv::minMaxLoc(depth, &min_depth, &max_depth);
    DEBUG_EXPECT_GE(min_depth, 0.0);
    DEBUG_EXPECT_GT(max_depth, 0.0);

    // 两路红外：Y8 单通道
    cv::Mat ir_left;
    cv::Mat ir_right;
    DEBUG_EXPECT_TRUE(camera.get_left_ir_image(ir_left));
    DEBUG_EXPECT_TRUE(camera.get_right_ir_image(ir_right));
    if (!ir_left.empty()) DEBUG_EXPECT_EQ(ir_left.type(), CV_8UC1);
    if (!ir_right.empty()) DEBUG_EXPECT_EQ(ir_right.type(), CV_8UC1);

    // 内参：对齐默认开，此时深度已被重投影到彩色相机，内参口径等于彩色内参
    DEBUG_EXPECT_TRUE(camera.align_to_color());
    const CV::CameraIntrinsics aligned = camera.get_depth_intrinsics();
    DEBUG_EXPECT_TRUE(aligned.valid());
    const CV::CameraIntrinsics color = camera.get_color_intrinsics();
    DEBUG_EXPECT_TRUE(color.valid());
    if (aligned.valid() && color.valid()) {
        DEBUG_EXPECT_FLOAT_EQ(aligned.fx, color.fx, 1e-3f);
        DEBUG_EXPECT_EQ(aligned.width, color.width);
        DEBUG_EXPECT_EQ(aligned.height, color.height);
    }

    // 关闭对齐：深度内参切回深度流原始口径。两路流同为 640x480 时尺寸相同而
    // 焦距与主点不同（重投影到彩色相机坐标系），故不能只断言尺寸变化
    camera.set_align_to_color(false);
    DEBUG_EXPECT_FALSE(camera.align_to_color());
    const CV::CameraIntrinsics raw = camera.get_depth_intrinsics();
    DEBUG_EXPECT_TRUE(raw.valid());
    DEBUG_EXPECT_TRUE(raw.fx != aligned.fx || raw.cx != aligned.cx ||
                      raw.width != aligned.width || raw.height != aligned.height);

    // 再切回开：内参必须回到关闭前的对齐口径，开关状态机自洽
    camera.set_align_to_color(true);
    DEBUG_EXPECT_TRUE(camera.align_to_color());
    const CV::CameraIntrinsics again = camera.get_depth_intrinsics();
    DEBUG_EXPECT_FLOAT_EQ(again.fx, aligned.fx, 1e-3f);
    DEBUG_EXPECT_EQ(again.width, aligned.width);

    camera.stop();
}

// ==================== 入口 ====================

int main(int argc, char** argv) {
    const debug::test::runner_config config = debug::test::init(&argc, argv);

    // 采集线程依赖线程池：设备阶段需要，纯函数阶段用不到但初始化无害
    thread::get_pool().init(4);

    // 用户显式给了 --debug_filter 或 --debug_list_tests：尊重原语义整轮跑一次，
    // 不按阶段拆分（阶段过滤会覆盖用户自己的过滤串）
    if (!config.filter.empty() || config.list_tests) {
        const int rc = debug::test::run_all_tests(config);
        thread::get_pool().shut_down();
        return rc;
    }

    // 阶段一：纯函数断言。必须先于设备探测执行——无设备环境下也要跑完，
    // 否则核心逻辑在无相机的机器上完全没被验证过（C10）
    debug::test::runner_config pure_stage;
    pure_stage.filter = "realsense_pure.*";
    pure_stage.no_stacktrace = config.no_stacktrace;
    const int pure_rc = debug::test::run_all_tests(pure_stage);
    if (pure_rc != 0) {
        print(MES::_err, "<CV_REALSENSE> 纯函数断言失败，跳过设备探测");
        thread::get_pool().shut_down();
        return 1;
    }

    // 阶段二：设备探测 + 枚举有界性断言。无设备时打印提示并退出，不算失败（环境可能无相机）
    debug::test::runner_config enum_stage;
    enum_stage.filter = "realsense_enumeration.*";
    enum_stage.no_stacktrace = config.no_stacktrace;
    const int enum_rc = debug::test::run_all_tests(enum_stage);
    if (enum_rc != 0) {
        print(MES::_err, "<CV_REALSENSE> 枚举有界性用例失败");
        thread::get_pool().shut_down();
        return 1;
    }
    if (g_enum_serials.empty()) {
        print(MES::_inf, "<CV_REALSENSE> 无可用 RealSense 设备，demo 退出");
        thread::get_pool().shut_down();
        return 0;
    }

    // 阶段三：有设备，跑依赖硬件的用例
    debug::test::runner_config device_stage;
    device_stage.filter = "realsense_device.*";
    device_stage.no_stacktrace = config.no_stacktrace;
    const int device_rc = debug::test::run_all_tests(device_stage);
    thread::get_pool().shut_down();
    return device_rc;
}

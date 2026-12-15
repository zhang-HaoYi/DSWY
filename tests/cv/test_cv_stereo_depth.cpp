// test_cv_stereo_depth.cpp
// 双目深度域单元测试（无需设备）。
//
// 本轮（T1）覆盖视差无效哨兵的统一定义与归一化：CPU SGBM 的 minDisparity - 1
// 与 GPU 的 k_disp_invalid 必须收敛到同一个 -1000.0f，否则视差模式下消费方的
// 判据 > -999.f 对 CPU 路径失效。后续任务会在此文件扩充滤波相关用例。

#include "CV/camera/stereo_depth_filter.h"

#include "debug/test.hpp"
#include "message/print.hpp"

#include <opencv2/core.hpp>

#include <cmath>
#include <vector>

// ==============================================================================
// sentinel_unified：哨兵常量口径统一 + 归一化判据正确
// ==============================================================================
DEBUG_TEST(stereo_depth, sentinel_unified) {
    // GPU 着色器的 k_disp_invalid 同为 -1000.0，此处钉住该值防止两侧漂移
    DEBUG_EXPECT_EQ(CV::kDisparityInvalid, -1000.0f);
    DEBUG_EXPECT_TRUE(CV::kDisparityInvalid < -999.0f);  // 手册 3.3 的有效判据下界

    // ---- min_disparity = 0：SGBM 无效标记为 -1，故 -1 及以下全部归一 ----
    {
        // 构造一维 4 像素：-1.0（SGBM 无效）、-5.0（同样无效）、0.0（合法零视差）、20.0（合法）
        cv::Mat disparity(1, 4, CV_32FC1);
        disparity.at<float>(0, 0) = -1.0f;
        disparity.at<float>(0, 1) = -5.0f;
        disparity.at<float>(0, 2) = 0.0f;
        disparity.at<float>(0, 3) = 20.0f;

        CV::normalize_disparity_sentinel(disparity, 0);

        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 0), CV::kDisparityInvalid, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 1), CV::kDisparityInvalid, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 2), 0.0f, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 3), 20.0f, 1e-6f);
    }

    // ---- min_disparity = -8：合法负视差可以低到 -8，无效标记是 -9 ----
    // 按 <= 0 判会把 -8..-1 的合法视差全部误杀，故判据必须是 <= min_disparity - 1
    {
        cv::Mat disparity(1, 4, CV_32FC1);
        disparity.at<float>(0, 0) = -9.0f;   // SGBM 无效标记（minDisparity - 1）
        disparity.at<float>(0, 1) = -20.0f;  // 更低，同样无效
        disparity.at<float>(0, 2) = -8.0f;   // 合法下界，必须保留
        disparity.at<float>(0, 3) = -1.0f;   // 合法负视差，必须保留
        CV::normalize_disparity_sentinel(disparity, -8);

        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 0), CV::kDisparityInvalid, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 1), CV::kDisparityInvalid, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 2), -8.0f, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 3), -1.0f, 1e-6f);
    }

    // ---- 多行图：逐像素处理，不越界、不串行 ----
    {
        cv::Mat disparity(2, 3, CV_32FC1, cv::Scalar(-1.0f));
        disparity.at<float>(1, 2) = 12.0f;  // 唯一的合法像素
        CV::normalize_disparity_sentinel(disparity, 0);

        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(1, 2), 12.0f, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(0, 0), CV::kDisparityInvalid, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(1, 0), CV::kDisparityInvalid, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(disparity.at<float>(1, 1), CV::kDisparityInvalid, 1e-6f);
    }

    // ---- 非 CV_32FC1 与空图：直接返回，不崩、不改 ----
    {
        cv::Mat disparity16(1, 2, CV_16SC1, cv::Scalar(-1));
        CV::normalize_disparity_sentinel(disparity16, 0);  // 不应修改定点图
        DEBUG_EXPECT_EQ(disparity16.at<short>(0, 0), static_cast<short>(-1));

        cv::Mat empty;
        CV::normalize_disparity_sentinel(empty, 0);  // 不应崩
        DEBUG_EXPECT_TRUE(empty.empty());
    }
}

// ==============================================================================
// sentinel_is_idempotent：归一化幂等（对已归一化的 Mat 再调用不改变任何像素）
// ==============================================================================
// 幂等是「每帧都归一」的前提：stereo_depth_cpu 每次输出都要过一次，若函数本身
// 不幂等，重复调用会累积漂移。本轮原计划的 off_is_bytewise_passthrough 用例依赖
// DisparityFilter（T2 才有），故先以本用例占位同一位置。
DEBUG_TEST(stereo_depth, sentinel_is_idempotent) {
    // 混合内容：合法正值、合法负值、SGBM 无效标记、已是哨兵的值
    cv::Mat disparity(4, 5, CV_32FC1);
    for (int y = 0; y < disparity.rows; ++y) {
        float* row = disparity.ptr<float>(y);
        for (int x = 0; x < disparity.cols; ++x) {
            // 用位置编码出确定性内容，覆盖 0、正、负与 -1000 四种区段
            const float v = static_cast<float>((y * disparity.cols + x) * 7 - 13);
            row[x] = v;
        }
    }
    // 人为放入几个关键值
    disparity.at<float>(0, 0) = CV::kDisparityInvalid;  // 已是哨兵
    disparity.at<float>(0, 1) = -1.0f;                  // SGBM 无效标记
    disparity.at<float>(0, 2) = 0.0f;                   // 合法
    disparity.at<float>(0, 3) = 20.0f;                  // 合法
    disparity.at<float>(0, 4) = -5.0f;                  // 无效

    cv::Mat before = disparity.clone();
    CV::normalize_disparity_sentinel(disparity, 0);
    // 第一次归一后应确实发生了变化（否则下面的幂等断言会平凡成立，失去意义）
    DEBUG_EXPECT_GT(cv::norm(disparity, before, cv::NORM_INF), 0.0);

    cv::Mat once = disparity.clone();
    CV::normalize_disparity_sentinel(disparity, 0);
    DEBUG_EXPECT_EQ(cv::norm(disparity, once, cv::NORM_INF), 0.0);

    // 第三次同样不变
    CV::normalize_disparity_sentinel(disparity, 0);
    DEBUG_EXPECT_EQ(cv::norm(disparity, once, cv::NORM_INF), 0.0);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

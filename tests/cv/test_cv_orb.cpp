// test_cv_orb.cpp
// ORB 特征检测/匹配自动化测试：合成图基准、配置透传、复用实例稳定性与错误路径。
// 原交互式摄像头演示已移除（非自动化输入、无断言），改为 debug::test 确定性用例。

#include "CV/algo/orb.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/core.hpp>
#include "debug/test.hpp"

namespace {

cv::Mat make_synthetic() {
    cv::Mat synthetic(480, 640, CV_8UC3);
    cv::randu(synthetic, cv::Scalar(90, 90, 90), cv::Scalar(110, 110, 110));
    cv::rectangle(synthetic, {100, 100, 80, 80}, {255, 255, 255}, -1);
    cv::rectangle(synthetic, {400, 250, 60, 60}, {0, 0, 0}, -1);
    cv::circle(synthetic, {320, 240}, 40, {128, 128, 128}, -1);
    cv::GaussianBlur(synthetic, synthetic, {9, 9}, 3.0);
    return synthetic;
}

} // namespace

DEBUG_TEST(orb, detect_and_compute_default) {
    const cv::Mat synthetic = make_synthetic();
    const auto result = CV::algo::orb_detect_and_compute(synthetic);
    DEBUG_ASSERT_TRUE(result.ok());
    const auto& value = result.value();
    DEBUG_EXPECT_GT(value.detected_count, 0);
    DEBUG_EXPECT_EQ(static_cast<int>(value.key_points.size()), value.detected_count);
    DEBUG_EXPECT_EQ(value.descriptors.rows, value.detected_count);
    DEBUG_EXPECT_EQ(value.descriptors.cols, 32);
    DEBUG_EXPECT_EQ(value.line_segments.size(), static_cast<std::size_t>(0));
    for (const auto& key_point : value.key_points) {
        DEBUG_EXPECT_TRUE(key_point.pt.x >= 0.0f && key_point.pt.x < static_cast<float>(synthetic.cols));
        DEBUG_EXPECT_TRUE(key_point.pt.y >= 0.0f && key_point.pt.y < static_cast<float>(synthetic.rows));
    }
}

DEBUG_TEST(orb, detect_only_matches_detect_and_compute) {
    const cv::Mat synthetic = make_synthetic();
    const auto both = CV::algo::orb_detect_and_compute(synthetic);
    const auto points = CV::algo::orb_detect(synthetic);
    DEBUG_ASSERT_TRUE(both.ok());
    DEBUG_ASSERT_TRUE(points.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(points.value().size()), both.value().detected_count);
}

DEBUG_TEST(orb, clahe_and_lsd_config_enabled) {
    const cv::Mat synthetic = make_synthetic();
    CV::algo::OrbConfig config;
    config.clahe_clip = 2.0f;
    config.enable_lsd = true;
    const auto result = CV::algo::orb_detect_and_compute(synthetic, config);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_GT(result.value().detected_count, 0);
}

DEBUG_TEST(orb, descriptor_self_match) {
    const cv::Mat synthetic = make_synthetic();
    const auto detected = CV::algo::orb_detect_and_compute(synthetic);
    DEBUG_ASSERT_TRUE(detected.ok());
    const cv::Mat& descriptors = detected.value().descriptors;

    const auto bf = CV::algo::orb_match(descriptors, descriptors);
    const auto good = CV::algo::orb_match_good(descriptors, descriptors);
    const auto flann = CV::algo::orb_match_flann(descriptors, descriptors);
    DEBUG_ASSERT_TRUE(bf.ok());
    DEBUG_ASSERT_TRUE(good.ok());
    DEBUG_ASSERT_TRUE(flann.ok());
    DEBUG_EXPECT_GT(bf.value().size(), static_cast<std::size_t>(0));
    DEBUG_EXPECT_GT(good.value().size(), static_cast<std::size_t>(0));
    DEBUG_EXPECT_GT(flann.value().size(), static_cast<std::size_t>(0));
}

DEBUG_TEST(orb, detector_instance_is_stable_across_frames) {
    const cv::Mat synthetic = make_synthetic();
    const auto baseline = CV::algo::orb_detect_and_compute(synthetic);
    DEBUG_ASSERT_TRUE(baseline.ok());
    CV::algo::OrbDetector detector;
    for (int i = 0; i < 3; ++i) {
        const auto result = detector.detect_and_compute(synthetic);
        DEBUG_ASSERT_TRUE(result.ok());
        DEBUG_EXPECT_EQ(result.value().detected_count, baseline.value().detected_count);
    }
}

DEBUG_TEST(orb, empty_input_fails) {
    const auto result = CV::algo::orb_detect_and_compute(cv::Mat());
    DEBUG_EXPECT_FALSE(result.ok());
    const auto points = CV::algo::orb_detect(cv::Mat());
    DEBUG_EXPECT_FALSE(points.ok());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

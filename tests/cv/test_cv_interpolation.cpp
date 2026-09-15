#include "CV/interpolation/frame_interpolation.h"
#include "CV/interpolation/scene_change_detect.h"
#include <opencv2/opencv.hpp>
#include "debug/test.hpp"

DEBUG_TEST(interpolation, scene_change_detect) {
    cv::Mat prev = cv::Mat::zeros(100, 100, CV_8UC3);
    cv::Mat curr = cv::Mat::zeros(100, 100, CV_8UC3);
    bool changed = CV::interpolation::detect_scene_change(prev, curr);
    DEBUG_EXPECT_FALSE(changed);
}

DEBUG_TEST(interpolation, scene_change_different) {
    cv::Mat prev = cv::Mat::zeros(100, 100, CV_8UC3);
    cv::Mat curr = cv::Mat::ones(100, 100, CV_8UC3) * 255;
    bool changed = CV::interpolation::detect_scene_change(prev, curr);
    DEBUG_EXPECT_TRUE(changed);
}

DEBUG_TEST(interpolation, empty_frames) {
    cv::Mat prev, curr, flow;
    auto result = CV::interpolation::compute_optical_flow(prev, curr, flow);
    DEBUG_ASSERT_FALSE(result.ok());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

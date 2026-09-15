#include "CV/algo/felzenszwalb.h"
#include <opencv2/opencv.hpp>
#include "debug/test.hpp"

DEBUG_TEST(algo, felzenszwalb_basic) {
    cv::Mat img = cv::Mat::zeros(64, 64, CV_8UC3);
    cv::circle(img, cv::Point(32, 32), 20, cv::Scalar(255, 128, 0), -1);
    auto result = CV::algo::felzenszwalb(img, 0.8f, 125.0f, 200, false);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().rows, 64);
    DEBUG_EXPECT_EQ(result.value().cols, 64);
}

DEBUG_TEST(algo, empty_input) {
    cv::Mat empty;
    auto result = CV::algo::felzenszwalb(empty);
    DEBUG_ASSERT_FALSE(result.ok());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

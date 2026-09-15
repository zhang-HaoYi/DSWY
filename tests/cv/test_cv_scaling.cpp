#include "CV/scaling/image_scaling.h"
#include "CV/scaling/lanczos.h"
#include "CV/scaling/cas_sharpen.h"
#include <opencv2/opencv.hpp>
#include "debug/test.hpp"

DEBUG_TEST(scaling, basic_scale) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    cv::circle(src, cv::Point(50, 50), 30, cv::Scalar(255, 128, 0), -1);
    auto result = CV::scaling::scale(src, 200, 200);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().cols, 200);
    DEBUG_EXPECT_EQ(result.value().rows, 200);
}

DEBUG_TEST(scaling, empty_input) {
    cv::Mat empty;
    auto result = CV::scaling::scale(empty, 100, 100);
    DEBUG_ASSERT_FALSE(result.ok());
}

DEBUG_TEST(scaling, by_ratio) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    auto result = CV::scaling::scale_by_ratio(src, 2.0f);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().cols, 200);
}

DEBUG_TEST(scaling, lanczos_basic) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    auto result = CV::scaling::lanczos(src, 200, 200);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().cols, 200);
}

DEBUG_TEST(scaling, cas_sharpen_basic) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    auto result = CV::scaling::cas_sharpen(src, 0.5f, 0.3f);
    DEBUG_ASSERT_TRUE(result.ok());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

#include "CV/hash/image_hash.h"
#include "thread/pool.hpp"
#include <opencv2/opencv.hpp>
#include "debug/test.hpp"

using namespace CV::hash;

DEBUG_TEST(hash, algorithms_deterministic) {
    cv::Mat img1 = cv::Mat::zeros(64, 64, CV_8UC3);
    img1(cv::Rect(0, 0, 32, 32)) = cv::Scalar(255, 255, 255);
    hash_value ah1 = average_hash(img1);
    hash_value ah2 = average_hash(img1);
    DEBUG_EXPECT_EQ(ah1, ah2);
}

DEBUG_TEST(hash, different_images) {
    cv::Mat img1 = cv::Mat::zeros(64, 64, CV_8UC3);
    img1(cv::Rect(0, 0, 32, 32)) = cv::Scalar(255, 255, 255);
    cv::Mat img2 = cv::Mat::zeros(64, 64, CV_8UC3);
    img2(cv::Rect(32, 32, 32, 32)) = cv::Scalar(0, 0, 255);
    hash_value ah1 = average_hash(img1);
    hash_value ah2 = average_hash(img2);
    DEBUG_ASSERT_TRUE(ah1 != ah2);
}

DEBUG_TEST(hash, hamming_distance) {
    hash_value zero = 0;
    hash_value full = ~hash_value(0);
    DEBUG_EXPECT_EQ(hamming_distance(zero, zero), 0);
    DEBUG_EXPECT_EQ(hamming_distance(zero, full), 64);
}

DEBUG_TEST(hash, database_crud) {
    HashDatabase db("test_db");
    cv::Mat img1 = cv::Mat::zeros(64, 64, CV_8UC3);
    img1(cv::Rect(0, 0, 32, 32)) = cv::Scalar(255, 0, 0);
    uid::UID uid1 = db.add(img1);
    cv::Mat img2 = cv::Mat::zeros(64, 64, CV_8UC3);
    img2(cv::Rect(32, 32, 32, 32)) = cv::Scalar(0, 255, 0);
    uid::UID uid2 = db.add(img2);
    DEBUG_EXPECT_EQ(db.size(), 2u);
    db.remove(uid1);
    DEBUG_EXPECT_EQ(db.size(), 1u);
}

int main(int argc, char** argv) {
    thread::get_pool().init(4);
    debug::test::init(&argc, argv);
    int result = debug::test::run_all_tests();
    thread::get_pool().shut_down();
    return result;
}

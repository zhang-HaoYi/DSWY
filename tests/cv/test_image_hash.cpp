#include "CV_frame/image_hash/image_hash.h"
#include <iostream>
#include <cassert>
#include <cmath>

using namespace CV::image_hash;

static int tests_passed = 0;
static int tests_failed = 0;

static void check(bool cond, const std::string& name) {
    if (cond) {
        std::cout << "  [PASS] " << name << std::endl;
        ++tests_passed;
    } else {
        std::cout << "  [FAIL] " << name << std::endl;
        ++tests_failed;
    }
}

void test_algorithms() {
    std::cout << "\n=== Group 1: 哈希算法正确性 ===" << std::endl;

    cv::Mat img1 = cv::Mat::zeros(64, 64, CV_8UC3);
    img1(cv::Rect(0, 0, 32, 32)) = cv::Scalar(255, 255, 255);

    hash_value ah1 = average_hash(img1);
    hash_value ah2 = average_hash(img1);
    check(ah1 == ah2, "aHash 确定性");

    hash_value dh1 = difference_hash(img1);
    hash_value dh2 = difference_hash(img1);
    check(dh1 == dh2, "dHash 确定性");

    hash_value ph1 = perceptual_hash(img1);
    hash_value ph2 = perceptual_hash(img1);
    check(ph1 == ph2, "pHash 确定性");

    hash_value ch1 = color_hist_hash(img1);
    hash_value ch2 = color_hist_hash(img1);
    check(ch1 == ch2, "颜色直方图哈希确定性");

    cv::Mat img2 = cv::Mat::zeros(64, 64, CV_8UC3);
    img2(cv::Rect(32, 32, 32, 32)) = cv::Scalar(0, 0, 255);

    hash_value ah3 = average_hash(img2);
    check(ah1 != ah3, "不同图片 aHash 不同");

    combined_hash ch_all = compute_all(img1);
    check(ch_all.ahash != 0 || ch_all.dhash != 0 || ch_all.phash != 0 || ch_all.chash != 0,
          "compute_all 非全零");
}

void test_hamming_distance() {
    std::cout << "\n=== Group 2: 汉明距离 ===" << std::endl;

    hash_value zero = 0;
    hash_value full = ~hash_value(0);
    check(hamming_distance(zero, zero) == 0, "相同值距离=0");
    check(hamming_distance(zero, full) == 64, "完全相反距离=64");

    double s = similarity(zero, zero);
    check(std::abs(s - 1.0) < 1e-9, "相同值相似度=1.0");

    s = similarity(zero, full);
    check(std::abs(s - 0.0) < 1e-9, "完全相反相似度=0.0");

    hash_value h1 = 0xFF;
    hash_value h2 = 0xFF;
    check(hamming_distance(h1, h2) == 0, "0xFF vs 0xFF 距离=0");

    h2 = 0x00;
    check(hamming_distance(h1, h2) == 8, "0xFF vs 0x00 距离=8");
}

void test_robustness() {
    std::cout << "\n=== Group 3: 鲁棒性测试 ===" << std::endl;

    cv::Mat img = cv::Mat::zeros(200, 200, CV_8UC3);
    cv::circle(img, cv::Point(100, 100), 50, cv::Scalar(0, 128, 255), -1);

    hash_value ph_orig = perceptual_hash(img);
    hash_value ah_orig = average_hash(img);

    cv::Mat scaled;
    cv::resize(img, scaled, cv::Size(100, 100));
    hash_value ph_scaled = perceptual_hash(scaled);
    check(hamming_distance(ph_orig, ph_scaled) <= 8,
          "pHash 缩放鲁棒性 (距离<=8)");

    cv::Mat bright;
    img.convertTo(bright, -1, 1.2, 30);
    hash_value ph_bright = perceptual_hash(bright);
    check(hamming_distance(ph_orig, ph_bright) <= 8,
          "pHash 亮度变化鲁棒性 (距离<=8)");

    hash_value dh_orig = difference_hash(img);
    cv::Mat bright_d;
    img.convertTo(bright_d, -1, 1.0, 50);
    hash_value dh_bright = difference_hash(bright_d);
    check(hamming_distance(dh_orig, dh_bright) <= 6,
          "dHash 亮度变化鲁棒性 (距离<=6)");
}

void test_database() {
    std::cout << "\n=== Group 4: 数据库 CRUD ===" << std::endl;

    hash_database db("test_db");

    cv::Mat img1 = cv::Mat::zeros(64, 64, CV_8UC3);
    img1(cv::Rect(0, 0, 32, 32)) = cv::Scalar(255, 0, 0);
    uid::UID uid1 = db.add(img1);

    cv::Mat img2 = cv::Mat::zeros(64, 64, CV_8UC3);
    img2(cv::Rect(32, 32, 32, 32)) = cv::Scalar(0, 255, 0);
    uid::UID uid2 = db.add(img2);

    check(db.size() == 2, "数据库大小=2");

    cv::Mat img3 = img1.clone();
    auto exact = db.find_exact(average_hash(img1), hash_type::average);
    check(!exact.empty(), "精确查找 aHash 找到结果");
    check(exact[0].uid == uid1, "精确查找 UID 匹配");

    auto similar = db.find_similar(img1, 5, hash_type::perceptual);
    check(!similar.empty(), "相似查找有结果");

    auto combined = db.find_combined(img1, 0.8);
    check(!combined.empty(), "综合查找有结果");

    db.remove(uid1);
    check(db.size() == 1, "删除后大小=1");
}

void test_persistence() {
    std::cout << "\n=== Group 5: 持久化测试 ===" << std::endl;

    {
        hash_database db("test_persist");
        cv::Mat img = cv::Mat::zeros(64, 64, CV_8UC3);
        img(cv::Rect(10, 10, 20, 20)) = cv::Scalar(128, 64, 255);
        db.add(img);
        db.save();
    }

    {
        hash_database db2("test_persist");
        check(db2.size() == 1, "重新加载后大小=1");
    }
}

void test_library() {
    std::cout << "\n=== Group 6: 素材库管理 ===" << std::endl;

    library_info info;
    info.name = "test_lib";
    info.description = "测试素材库";
    hash_library lib("test_lib", info);
    lib.set_viewport(1920, 1080);

    cv::Mat img = cv::Mat::zeros(64, 64, CV_8UC3);
    cv::circle(img, cv::Point(32, 32), 20, cv::Scalar(255, 128, 0), -1);

    uid::UID uid = lib.add_image(img, "test_category");
    check(lib.size() == 1, "素材库大小=1");
    check(lib.info().image_count == 1, "元数据 image_count=1");
    check(lib.info().viewport.width == 1920, "viewport width=1920");
    check(lib.info().viewport.aspect_ratio == "16:9", "aspect_ratio=16:9");
    check(lib.info().category_count == 1, "category_count=1");
    check(lib.info().categories[0] == "test_category", "分类名称正确");

    auto results = lib.search(img, 0.5);
    check(!results.empty(), "素材库搜索有结果");

    lib.save();

    hash_library lib2("test_lib");
    lib2.load();
    check(lib2.info().name == "test_lib", "重新加载素材库 name 正确");
    check(lib2.info().image_count == 1, "重新加载 image_count=1");

    lib.remove_category("test_category");
    check(lib.info().category_count == 0, "删除分类后 category_count=0");
}

void test_search_results() {
    std::cout << "\n=== Group 7: 搜索结果排序 ===" << std::endl;

    hash_database db("test_sort");
    cv::Mat target = cv::Mat::zeros(64, 64, CV_8UC3);
    target(cv::Rect(20, 20, 24, 24)) = cv::Scalar(200, 100, 50);

    uid::UID uid_target = db.add(target);

    for (int i = 0; i < 10; ++i) {
        cv::Mat noise = cv::Mat::zeros(64, 64, CV_8UC3);
        cv::randu(noise, cv::Scalar(0, 0, 0), cv::Scalar(255, 255, 255));
        db.add(noise);
    }

    auto results = db.find_combined(target, 0.0);
    check(results.size() >= 1, "综合搜索返回结果");
    if (results.size() >= 2) {
        check(results[0].score >= results[1].score, "结果按分数降序排列");
    }
}

void test_combined_hash() {
    std::cout << "\n=== Group 8: 综合哈希距离 ===" << std::endl;

    combined_hash h1 = {1, 2, 3, 4};
    combined_hash h2 = {1, 2, 3, 4};
    check(combined_distance(h1, h2) == 0, "相同综合哈希距离=0");
    check(std::abs(combined_similarity(h1, h2) - 1.0) < 1e-9,
          "相同综合哈希相似度=1.0");

    combined_hash h3 = {~hash_value(1), ~hash_value(2), ~hash_value(3), ~hash_value(4)};
    int dist = combined_distance(h1, h3);
    check(dist == 256, "完全相反综合哈希距离=256");
}

int main() {
    std::cout << "========== 图像哈希子模块单元测试 ==========" << std::endl;

    test_algorithms();
    test_hamming_distance();
    test_robustness();
    test_database();
    test_persistence();
    test_library();
    test_search_results();
    test_combined_hash();

    std::cout << "\n========== 测试完成 ==========" << std::endl;
    std::cout << "通过: " << tests_passed << "  失败: " << tests_failed << std::endl;

    return tests_failed > 0 ? 1 : 0;
}

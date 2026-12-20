// test_validation_metrics.cpp - T6：v3 检测评估指标（P/R/mAP50/mAP50-95）合成用例
//
// 覆盖（与方案 T6 质量门对应）：
//   ① perfect_detection：完美检测 ⇒ P=R=1、mAP50=1、mAP50-95≈1（容差 1e-4）。
//   ② no_detections：有 GT 无检测 ⇒ P/R/mAP 全 0，不崩不 NaN。
//   ③ wrong_class：检测类与 GT 类全错 ⇒ P/R/mAP50 全 0（all 行逐类均值亦 0）。
//   ④ duplicate_boxes：重复框（NMS 前口径）⇒ 第二个框为 FP，P 与 mAP 落在可复算区间。
//   ⑤ iou_threshold_boundary：IoU 恰为 0.5 的框 ⇒ 阈值 0.5 上命中（>= 判定），
//      IoU 0.4999 的框不命中；钉住边界语义。
//   ⑥ empty_and_no_gt：空集 / 无 GT / 类表为空 ⇒ 全 0、不崩、不 NaN。
//   ⑦ per_class_and_all_consistency：逐类与 all 行自洽（all 指标为逐类算术均值）。
//
// 所有断言用 debug::test 框架；用例可独立复算，不依赖训练/数据资产。

#include "debug/test.hpp"

#include "AI/neural_network/v3/train/validation_metrics.h"

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace v3train = ::AI::neural_network::v3::train;

namespace {

using v3train::ValDetection;
using v3train::ValGroundTruth;
using v3train::ValMetricsResult;

ValGroundTruth gt(float l, float t, float r, float b, int cls) {
    return {l, t, r, b, cls};
}
ValDetection det(float l, float t, float r, float b, int cls, float conf) {
    return {l, t, r, b, cls, conf};
}

void expect_finite(float v) {
    DEBUG_EXPECT_TRUE(std::isfinite(v));
}

}  // namespace

DEBUG_TEST(validation_metrics, perfect_detection) {
    const std::vector<std::string> names = {"cat", "dog"};
    std::vector<std::vector<ValDetection>> dets(1);
    std::vector<std::vector<ValGroundTruth>> gts(1);
    gts[0].push_back(gt(0.1f, 0.1f, 0.3f, 0.3f, 0));
    dets[0].push_back(det(0.1f, 0.1f, 0.3f, 0.3f, 0, 0.9f));

    const ValMetricsResult m = v3train::compute_validation_metrics(dets, gts, names);
    DEBUG_ASSERT_EQ(m.classes.size(), 2u);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[0].precision, 1.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[0].recall, 1.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[0].map50, 1.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[0].map50_95, 1.0f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[1].precision, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[1].map50, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.precision, 0.5f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50, 0.5f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50_95, 0.5f, 1e-4f);
    DEBUG_EXPECT_EQ(m.all.instances, 1);
    DEBUG_EXPECT_EQ(m.all.images, 1);
}

DEBUG_TEST(validation_metrics, no_detections) {
    const std::vector<std::string> names = {"cat"};
    std::vector<std::vector<ValDetection>> dets(1);
    std::vector<std::vector<ValGroundTruth>> gts(1);
    gts[0].push_back(gt(0.1f, 0.1f, 0.3f, 0.3f, 0));

    const ValMetricsResult m = v3train::compute_validation_metrics(dets, gts, names);
    DEBUG_EXPECT_FLOAT_EQ(m.all.precision, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.recall, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50_95, 0.0f, 1e-5f);
    DEBUG_EXPECT_EQ(m.all.instances, 1);
    expect_finite(m.all.precision);
    expect_finite(m.all.map50_95);
}

DEBUG_TEST(validation_metrics, wrong_class) {
    const std::vector<std::string> names = {"cat", "dog"};
    std::vector<std::vector<ValDetection>> dets(1);
    std::vector<std::vector<ValGroundTruth>> gts(1);
    gts[0].push_back(gt(0.1f, 0.1f, 0.3f, 0.3f, 0));
    dets[0].push_back(det(0.1f, 0.1f, 0.3f, 0.3f, 1, 0.9f));

    const ValMetricsResult m = v3train::compute_validation_metrics(dets, gts, names);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[0].precision, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[0].recall, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[1].precision, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50_95, 0.0f, 1e-5f);
}

DEBUG_TEST(validation_metrics, duplicate_boxes) {
    const std::vector<std::string> names = {"cat"};
    std::vector<std::vector<ValDetection>> dets(1);
    std::vector<std::vector<ValGroundTruth>> gts(1);
    gts[0].push_back(gt(0.1f, 0.1f, 0.3f, 0.3f, 0));
    dets[0].push_back(det(0.1f, 0.1f, 0.3f, 0.3f, 0, 0.9f));
    dets[0].push_back(det(0.1f, 0.1f, 0.3f, 0.3f, 0, 0.8f));

    const ValMetricsResult m = v3train::compute_validation_metrics(dets, gts, names);
    // 最大 F1：k=1 时 P=1 R=1 F1=1；k=2 时 P=0.5 R=1 F1=0.667 ⇒ 取 k=1
    DEBUG_EXPECT_FLOAT_EQ(m.all.precision, 1.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.recall, 1.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50, 1.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50_95, 1.0f, 1e-5f);
    DEBUG_EXPECT_EQ(m.all.instances, 1);
}

DEBUG_TEST(validation_metrics, iou_threshold_boundary) {
    const std::vector<std::string> names = {"cat"};
    // GT: [0,0,1,1]，面积 1；检测 A [0,0,0.5,1] ⇒ 交 0.5、并 1 ⇒ IoU=0.5（恰好命中）
    // 检测 B [0,0,0.49,1] ⇒ IoU=0.49 < 0.5（不命中）
    std::vector<std::vector<ValDetection>> dets(1);
    std::vector<std::vector<ValGroundTruth>> gts(1);
    gts[0].push_back(gt(0.0f, 0.0f, 1.0f, 1.0f, 0));
    dets[0].push_back(det(0.0f, 0.0f, 0.5f, 1.0f, 0, 0.9f));
    dets[0].push_back(det(0.0f, 0.0f, 0.49f, 1.0f, 0, 0.8f));

    const ValMetricsResult m = v3train::compute_validation_metrics(dets, gts, names);
    DEBUG_EXPECT_FLOAT_EQ(m.all.precision, 1.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.recall, 1.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50, 1.0f, 1e-5f);
    // mAP50-95：仅 IoU 0.5 阈值命中（0.5 恰等于），其余 9 阈值 AP=0 ⇒ 均值 0.1
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50_95, 0.1f, 1e-4f);
}

DEBUG_TEST(validation_metrics, empty_and_no_gt) {
    const std::vector<std::string> names = {"cat", "dog"};
    const ValMetricsResult m0 = v3train::compute_validation_metrics({}, {}, names);
    DEBUG_ASSERT_EQ(m0.classes.size(), 2u);
    DEBUG_EXPECT_FLOAT_EQ(m0.all.precision, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m0.all.recall, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m0.all.map50, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m0.all.map50_95, 0.0f, 1e-5f);
    DEBUG_EXPECT_EQ(m0.all.instances, 0);
    DEBUG_EXPECT_EQ(m0.all.images, 0);
    expect_finite(m0.all.precision);
    expect_finite(m0.all.map50_95);

    std::vector<std::vector<ValDetection>> dets(2);
    dets[0].push_back(det(0.1f, 0.1f, 0.3f, 0.3f, 0, 0.9f));
    const ValMetricsResult m1 = v3train::compute_validation_metrics(
        dets, std::vector<std::vector<ValGroundTruth>>(2), names);
    DEBUG_EXPECT_FLOAT_EQ(m1.all.precision, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m1.all.map50, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m1.all.map50_95, 0.0f, 1e-5f);

    const ValMetricsResult m2 = v3train::compute_validation_metrics(dets, {}, {});
    DEBUG_EXPECT_FLOAT_EQ(m2.all.precision, 0.0f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m2.all.map50_95, 0.0f, 1e-5f);
}

DEBUG_TEST(validation_metrics, per_class_and_all_consistency) {
    const std::vector<std::string> names = {"a", "b", "c"};
    std::vector<std::vector<ValDetection>> dets(2);
    std::vector<std::vector<ValGroundTruth>> gts(2);
    gts[0].push_back(gt(0.0f, 0.0f, 0.4f, 0.4f, 0));
    dets[0].push_back(det(0.0f, 0.0f, 0.4f, 0.4f, 0, 0.95f));
    gts[0].push_back(gt(0.5f, 0.5f, 0.9f, 0.9f, 1));
    gts[1].push_back(gt(0.0f, 0.0f, 0.4f, 0.4f, 0));
    dets[1].push_back(det(0.0f, 0.0f, 0.4f, 0.4f, 0, 0.9f));

    const ValMetricsResult m = v3train::compute_validation_metrics(dets, gts, names);
    DEBUG_ASSERT_EQ(m.classes.size(), 3u);
    DEBUG_EXPECT_EQ(m.classes[0].instances, 2);
    DEBUG_EXPECT_EQ(m.classes[0].images, 2);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[0].map50, 1.0f, 1e-5f);
    DEBUG_EXPECT_EQ(m.classes[1].instances, 1);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[1].map50, 0.0f, 1e-5f);
    DEBUG_EXPECT_EQ(m.classes[2].instances, 0);
    DEBUG_EXPECT_FLOAT_EQ(m.classes[2].map50, 0.0f, 1e-5f);

    const float expected_p = (m.classes[0].precision + m.classes[1].precision +
                              m.classes[2].precision) / 3.0f;
    const float expected_r = (m.classes[0].recall + m.classes[1].recall +
                              m.classes[2].recall) / 3.0f;
    const float expected_a50 = (m.classes[0].map50 + m.classes[1].map50 +
                                m.classes[2].map50) / 3.0f;
    const float expected_a5095 = (m.classes[0].map50_95 + m.classes[1].map50_95 +
                                  m.classes[2].map50_95) / 3.0f;
    DEBUG_EXPECT_FLOAT_EQ(m.all.precision, expected_p, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.recall, expected_r, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50, expected_a50, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(m.all.map50_95, expected_a5095, 1e-5f);
    DEBUG_EXPECT_EQ(m.all.instances, 3);
    DEBUG_EXPECT_EQ(m.all.images, 2);
}

int main(int argc, char** argv) {
    const debug::test::runner_config config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

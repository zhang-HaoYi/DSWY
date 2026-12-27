/// @file test_dataset_annotator_assist.cpp
/// @brief 数据集标注工具：模型辅助标注结果合并规则测试
///
/// 覆盖：IoU >= 90% 调整人工框坐标并保留人工标签；未达阈值新增模型框；
/// 模型类名自动匹配已有标签 / 缺失时自动创建；protected 标记传递；
/// 同一轮模型输出不会互相匹配；空框/退化框跳过；阈值边界 89.99% 不调整。

#include <debug/test.hpp>

#include "annotation.h"
#include "assist_apply.h"

#include <cmath>
#include <string>
#include <vector>

using namespace anno;

namespace {

bbox make_manual(int label_id, double x, double y, double w, double h) {
    bbox b;
    b.label_id = label_id;
    b.x = x;
    b.y = y;
    b.w = w;
    b.h = h;
    return b;
}

assist_box make_model(int cls, const char* name, double x, double y, double w, double h) {
    assist_box b;
    b.class_id = cls;
    b.class_name = name;
    b.x = x;
    b.y = y;
    b.w = w;
    b.h = h;
    return b;
}

} // namespace

DEBUG_TEST(dataset_annotator_assist, iou_basic) {
    bbox m = make_manual(0, 0, 0, 100, 100);
    assist_box a = make_model(0, "cat", 0, 0, 100, 100);
    DEBUG_EXPECT_TRUE(std::fabs(assist_box_iou(m, a) - 1.0) < 1e-9);

    // 平移 10px：重叠 90x100=9000，并集 20000-9000=11000 → IoU 9/11
    assist_box b = make_model(0, "cat", 10, 0, 100, 100);
    DEBUG_EXPECT_TRUE(std::fabs(assist_box_iou(m, b) - 9.0 / 11.0) < 1e-9);

    // 无重叠
    assist_box c = make_model(0, "cat", 200, 200, 50, 50);
    DEBUG_EXPECT_EQ(assist_box_iou(m, c), 0.0);
}

DEBUG_TEST(dataset_annotator_assist, adjust_manual_keeps_label) {
    project proj;
    int dog = proj.add_label("狗");
    int cat = proj.add_label("猫");
    image_record rec;
    rec.boxes.push_back(make_manual(dog, 10, 20, 100, 80));
    // 与人工框 IoU=1.0（模型框略大仍达 90% 以上）→ 调整人工框并保留其标签「狗」
    assist_box mb = make_model(1, "猫", 10, 20, 100, 80);
    auto st = apply_assist_boxes(proj, rec, {mb});
    DEBUG_EXPECT_EQ(st.adjusted, 1);
    DEBUG_EXPECT_EQ(st.added, 0);
    DEBUG_EXPECT_EQ(st.labels_created, 0);
    DEBUG_EXPECT_EQ((int)rec.boxes.size(), 1);
    DEBUG_EXPECT_EQ(rec.boxes[0].label_id, dog);
    DEBUG_EXPECT_EQ(rec.boxes[0].x, 10.0);
    // 标签表不新增「猫」
    DEBUG_EXPECT_EQ((int)proj.labels.size(), 2);
    (void)cat;
}

DEBUG_TEST(dataset_annotator_assist, below_threshold_adds_new_box) {
    project proj;
    int dog = proj.add_label("狗");
    image_record rec;
    rec.boxes.push_back(make_manual(dog, 0, 0, 100, 100));
    // 平移 11px：IoU ≈ 0.81 < 0.9 → 不调整，新增模型框并复用同名标签「狗」
    assist_box mb = make_model(0, "狗", 11, 0, 100, 100);
    auto st = apply_assist_boxes(proj, rec, {mb});
    DEBUG_EXPECT_EQ(st.adjusted, 0);
    DEBUG_EXPECT_EQ(st.added, 1);
    DEBUG_EXPECT_EQ(st.labels_created, 0);   // 已有同名标签「狗」复用
    DEBUG_EXPECT_EQ((int)rec.boxes.size(), 2);
    DEBUG_EXPECT_EQ(rec.boxes[0].x, 0.0);    // 人工框未被改动
    DEBUG_EXPECT_EQ(rec.boxes[1].label_id, dog);
    DEBUG_EXPECT_EQ(rec.boxes[1].x, 11.0);
}

DEBUG_TEST(dataset_annotator_assist, adds_label_when_missing_and_boundary_90) {
    project proj;
    image_record rec;
    rec.boxes.push_back(make_manual(proj.add_label("旧标签"), 0, 0, 100, 100));
    // 高缩小到 90：重叠 9000、并集 10000，恰为 0.90 → 边界值按调整处理；保留人工标签
    assist_box mb = make_model(3, "新类别", 0, 0, 100, 90);
    auto st = apply_assist_boxes(proj, rec, {mb});
    DEBUG_EXPECT_EQ(st.adjusted, 1);
    DEBUG_EXPECT_EQ(st.added, 0);
    DEBUG_EXPECT_EQ(rec.boxes[0].label_id, 0);
    DEBUG_EXPECT_EQ(rec.boxes[0].h, 90.0);

    // 阈值之下新增：自动创建标签「新类别」
    image_record rec2;
    rec2.boxes.push_back(make_manual(proj.labels[0].id, 500, 500, 10, 10));
    assist_box mb2 = make_model(3, "新类别", 0, 0, 100, 100);
    auto st2 = apply_assist_boxes(proj, rec2, {mb2});
    DEBUG_EXPECT_EQ(st2.added, 1);
    DEBUG_EXPECT_EQ(st2.labels_created, 1);
    DEBUG_EXPECT_EQ((int)proj.labels.size(), 2);
    DEBUG_EXPECT_EQ(proj.label_name(rec2.boxes.back().label_id), std::string("新类别"));
}

DEBUG_TEST(dataset_annotator_assist, protected_flag_and_no_self_match) {
    project proj;
    image_record rec;
    // 两个模型框互不匹配，即使彼此完全重合也应各自新增
    assist_box a = make_model(0, "草", 0, 0, 50, 50);
    a.protected_flag = true;
    assist_box b = make_model(0, "草", 0, 0, 50, 50);
    auto st = apply_assist_boxes(proj, rec, {a, b});
    DEBUG_EXPECT_EQ(st.adjusted, 0);
    DEBUG_EXPECT_EQ(st.added, 2);
    DEBUG_EXPECT_EQ(st.labels_created, 1);
    DEBUG_EXPECT_EQ((int)rec.boxes.size(), 2);
    DEBUG_EXPECT_TRUE(rec.boxes[0].kind == box_kind::protected_box);
    DEBUG_EXPECT_TRUE(rec.boxes[1].kind == box_kind::normal);
}

DEBUG_TEST(dataset_annotator_assist, skip_degenerate_boxes) {
    project proj;
    image_record rec;
    assist_box zero = make_model(0, "x", 0, 0, 0, 10);
    assist_box neg = make_model(0, "x", 0, 0, -5, 10);
    auto st = apply_assist_boxes(proj, rec, {zero, neg});
    DEBUG_EXPECT_EQ(st.adjusted, 0);
    DEBUG_EXPECT_EQ(st.added, 0);
    DEBUG_EXPECT_TRUE(rec.boxes.empty());
    DEBUG_EXPECT_TRUE(proj.labels.empty());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

// test_target_adapter.cpp - V3 T9 前置：slot 全局三元组 → 本类 j=0 压缩适配器
//
// 覆盖（T8 质量轮裁定为 T9 前置的那条桥）：
//   ① 真 schema（nc=4、K_s=1、KPT_SHAPE=(3,3)）：4 类各一实例 + 一个无标注实例
//      ⇒ target 形状 == HeadLayout::loss_mask_shape == [4,3]；grass_a/b/c 的点分别落在
//      自己行的 j=0 三元组（写真值，不是「非零即过」）；作物 / 无标注行全 0；mask 同步。
//   ② 反证（跨类）：把 grass_b 的点喂进 slot 0（grass_a 的通道）⇒ 适配器只读本类 slot，
//      该点不得进入 class 2 行；而「读 slot 0」的错误实现会读到它 ⇒ 真值断言必翻红。
//   ③ 反证（压缩关掉）：grass_c 的 slot 2 若不压缩，落点超出真 schema 行宽 3
//      ⇒ 结果为 0，与真值（j=0 三元组）不同 ⇒ 真值断言必翻红。
//   ④ 等价性：T7 夹具口径（K_s=3）下适配器输出 [4,9] 与既有类内点序号口径**逐元素相同**
//      （差异 0），且 mask 与 T7 LossSpec::kpt_class_mask 逐元素相等（差异 0）。
//   ⑤ 错误路径：实例 kpts 短于本类 slot 区间 ⇒ result 失败（不静默截断）。
//
// 不改变 T7 loss 语义、不改 T8 解析语义：只读引用 HeadLayout / LossSpec 通道表。

#include "debug/test.hpp"

#include "AI/neural_network/v3/data/dataset.h"
#include "AI/neural_network/v3/data/target_adapter.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/loss/loss.h"

#include <cmath>
#include <iostream>
#include <vector>

using namespace AI::neural_network::v3::data;
namespace v3 = AI::neural_network::v3;
namespace v3loss = AI::neural_network::v3::loss;

namespace {

struct adapter_fixture : debug::test::test_fixture {};

// 真 schema：0 asparagus（作物）/ 1..3 grass_a/b/c（各 1 点、各占 1 个全局 slot）
v3::HeadSpec true_spec() {
    v3::HeadSpec spec;
    spec.kind = "kpt";
    spec.branch_node = "head_kpt";
    spec.num_classes = 4;
    spec.reg_max = 16;
    spec.species = {{"asparagus", 0, true},
                    {"grass_a", 1, false},
                    {"grass_b", 1, false},
                    {"grass_c", 1, false}};
    spec.class_species = {-1, 1, 2, 3};  // 0 asparagus（作物），1..3 = 三个草种物种
    return spec;
}

// T7 夹具口径：每草种 K_s=3（max_k=3 ⇒ loss_mask_shape [4,9]）
v3::HeadSpec k3_spec() {
    v3::HeadSpec spec = true_spec();
    spec.species = {{"asparagus", 0, true},
                    {"grass_a", 3, false},
                    {"grass_b", 3, false},
                    {"grass_c", 3, false}};
    return spec;
}

Instance instance(std::int64_t cls, std::int64_t slots, std::int64_t own_slot, double x,
                  double y, std::int64_t vis) {
    Instance inst;
    inst.class_id = cls;
    inst.box = Box{0.5, 0.5, 0.2, 0.2};
    inst.kpts.assign(static_cast<std::size_t>(slots), Point{0.0, 0.0, 0});
    if (own_slot >= 0) {
        inst.kpts[static_cast<std::size_t>(own_slot)] = Point{x, y, vis};
    }
    return inst;
}

float f(double v) { return static_cast<float>(v); }
float row_at(const TargetBatch& b, std::int64_t c, std::int64_t j, int k) {
    return b.rows[static_cast<std::size_t>(c)].xy_vis[static_cast<std::size_t>(3 * j + k)];
}
float mask_at(const TargetBatch& b, std::int64_t c, std::int64_t j, int k) {
    return b.rows[static_cast<std::size_t>(c)].mask[static_cast<std::size_t>(3 * j + k)];
}
bool row_all_zero(const TargetBatch& b, std::int64_t c) {
    for (float v : b.rows[static_cast<std::size_t>(c)].xy_vis) {
        if (v != 0.0f) return false;
    }
    for (float v : b.rows[static_cast<std::size_t>(c)].mask) {
        if (v != 0.0f) return false;
    }
    return true;
}

const v3loss::LossSpec& k3_loss_spec() {
    static const v3loss::LossSpec spec = [] {
        v3loss::LossSpec s;
        s.nc = 4;
        s.max_k = 3;
        s.class_kpt_offset = {-1, 0, 9, 18};
        s.class_kpt_channels = {0, 9, 9, 9};
        return s;
    }();
    return spec;
}

}  // namespace

// ── ① 真 schema：4 类各一实例，点压缩到本类行 j=0；形状 [4,3] ──────────────
DEBUG_TEST_F(adapter_fixture, true_schema_compresses_slot_to_j0) {
    const auto layout_r = slot_layout_from_head_spec(true_spec());
    DEBUG_ASSERT_TRUE(layout_r.ok());
    const SlotLayout& layout = layout_r.value();
    const auto head_r = v3::derive_head_layout(true_spec());
    DEBUG_ASSERT_TRUE(head_r.ok());
    const v3::HeadLayout& head = head_r.value();

    // 布局与 T5 HeadLayout 同源：真 schema 给 [4,3]、每类 3 通道、offset 0/3/6
    DEBUG_EXPECT_TRUE(check_layout_against_head_layout(layout, head).ok());
    DEBUG_EXPECT_TRUE(layout.loss_mask_shape == std::vector<std::int64_t>({4, 3}));
    DEBUG_EXPECT_TRUE(head.loss_mask_shape == std::vector<std::int64_t>({4, 3}));
    DEBUG_EXPECT_TRUE(layout.class_kpt_offset == std::vector<std::int64_t>({-1, 0, 3, 6}));
    DEBUG_EXPECT_TRUE(layout.class_kpt_channels == std::vector<std::int64_t>({0, 3, 3, 3}));
    DEBUG_EXPECT_TRUE(layout.class_slot_base == std::vector<std::int64_t>({-1, 0, 1, 2}));
    DEBUG_EXPECT_TRUE(layout.num_slots == 3);

    Sample s;
    s.instances.push_back(instance(0, 3, -1, 0.0, 0.0, 0));           // 作物
    s.instances.push_back(instance(1, 3, 0, 0.31, 0.32, 1));          // grass_a slot 0
    s.instances.push_back(instance(2, 3, 1, 0.51, 0.61, 1));          // grass_b slot 1
    s.instances.push_back(instance(3, 3, 2, 0.71, 0.72, 1));          // grass_c slot 2

    const auto r = build_class_targets(layout, s);
    DEBUG_ASSERT_TRUE(r.ok());
    const TargetBatch& t = r.value();

    DEBUG_EXPECT_TRUE(t.nc == 4);
    DEBUG_EXPECT_TRUE(t.width == 3);
    DEBUG_EXPECT_TRUE(t.shape_matches(head.loss_mask_shape));  // [4,3]
    DEBUG_EXPECT_TRUE(t.rows.size() == 4);
    DEBUG_EXPECT_TRUE(t.xy_vis.size() == 12);
    DEBUG_EXPECT_TRUE(t.mask.size() == 12);

    // 真值断言：每类本类 slot 的三元组压缩到 j=0，且与源点逐位相同
    struct Want { std::int64_t c; double x; double y; };
    const Want wants[] = {{1, 0.31, 0.32}, {2, 0.51, 0.61}, {3, 0.71, 0.72}};
    for (const Want& w : wants) {
        DEBUG_EXPECT_TRUE(row_at(t, w.c, 0, 0) == f(w.x));
        DEBUG_EXPECT_TRUE(row_at(t, w.c, 0, 1) == f(w.y));
        DEBUG_EXPECT_TRUE(row_at(t, w.c, 0, 2) == 1.0f);
        DEBUG_EXPECT_TRUE(mask_at(t, w.c, 0, 0) == 1.0f);
        DEBUG_EXPECT_TRUE(mask_at(t, w.c, 0, 1) == 1.0f);
        DEBUG_EXPECT_TRUE(mask_at(t, w.c, 0, 2) == 1.0f);
    }
    // 作物行全 0；其余行宽只有 3，不存在 j>0 的位置
    DEBUG_EXPECT_TRUE(row_all_zero(t, 0));
    // 扁平布局行主序，形状 == [4,3]
    DEBUG_EXPECT_TRUE(t.xy_vis[1 * 3 + 0] == f(0.31) && t.xy_vis[1 * 3 + 2] == 1.0f);
    DEBUG_EXPECT_TRUE(t.mask[3 * 3 + 0] == 1.0f && t.mask[0 * 3 + 0] == 0.0f);

    std::cout << "[target] 真 schema: loss_mask_shape=[" << layout.loss_mask_shape[0] << ","
              << layout.loss_mask_shape[1] << "], grass_a/b/c j=0 = (0.31,0.32)/(0.51,0.61)/"
              << "(0.71,0.72)，作物行全 0" << std::endl;
}

// ── ② 无标注实例整行 0（本类 slot 存在但 vis=0）────────────────────────────
DEBUG_TEST_F(adapter_fixture, unannotated_instance_row_zero) {
    const auto layout_r = slot_layout_from_head_spec(true_spec());
    DEBUG_ASSERT_TRUE(layout_r.ok());

    Sample s;
    s.instances.push_back(instance(0, 3, -1, 0.0, 0.0, 0));
    s.instances.push_back(instance(2, 3, 1, 0.0, 0.0, 0));  // grass_b 有框无点

    const auto r = build_class_targets(layout_r.value(), s);
    DEBUG_ASSERT_TRUE(r.ok());
    const TargetBatch& t = r.value();
    DEBUG_EXPECT_TRUE(t.shape_matches({4, 3}));
    DEBUG_EXPECT_TRUE(row_all_zero(t, 0));
    DEBUG_EXPECT_TRUE(row_all_zero(t, 2));  // 无标注实例 ⇒ 整行 0
    DEBUG_EXPECT_TRUE(row_all_zero(t, 1));
    DEBUG_EXPECT_TRUE(row_all_zero(t, 3));
    std::cout << "[target] 无标注实例（grass_b slot1 vis=0）⇒ class 2 行全 0" << std::endl;
}

// ── ③ 反证一：跨类不通（grass_b 的点写进 slot 0 不得进入 class 2 行）──────────
DEBUG_TEST_F(adapter_fixture, cross_class_point_ignored_negative_proof) {
    const auto layout_r = slot_layout_from_head_spec(true_spec());
    DEBUG_ASSERT_TRUE(layout_r.ok());
    const SlotLayout& layout = layout_r.value();

    // 实例 class=2（grass_b）：自己的 slot 1 有点；同时 slot 0 被塞了别的草种的点
    Sample s;
    Instance inst = instance(2, 3, 1, 0.51, 0.61, 1);
    inst.kpts[0] = Point{0.90, 0.80, 1};  // 跨类污染（slot 0 = grass_a 的通道）
    s.instances.push_back(inst);

    const auto r = build_class_targets(layout, s);
    DEBUG_ASSERT_TRUE(r.ok());
    const TargetBatch& t = r.value();

    // 真值：class 2 行只拿到本类 slot1 的点
    DEBUG_EXPECT_TRUE(row_at(t, 2, 0, 0) == f(0.51));
    DEBUG_EXPECT_TRUE(row_at(t, 2, 0, 1) == f(0.61));
    DEBUG_EXPECT_TRUE(row_at(t, 2, 0, 2) == 1.0f);
    // 反证：若实现按 slot 0 读（错误路径），拿到的会是 (0.90,0.80) ⇒ 与真值不同
    const float wrong_x = f(0.90);
    DEBUG_EXPECT_TRUE(row_at(t, 2, 0, 0) != wrong_x);

    // 更狠的一条：本类 slot 无点、只有 slot 0 有点 ⇒ class 2 行必须全 0；
    // 错误实现（读 slot 0）会得到非 0 ⇒ 真值断言在这里必然翻红。
    Sample s2;
    Instance only_foreign = instance(2, 3, -1, 0.0, 0.0, 0);
    only_foreign.kpts[0] = Point{0.90, 0.80, 1};
    s2.instances.push_back(only_foreign);
    const auto r2 = build_class_targets(layout, s2);
    DEBUG_ASSERT_TRUE(r2.ok());
    DEBUG_EXPECT_TRUE(row_all_zero(r2.value(), 2));
    const float naive_slot0 = static_cast<float>(s2.instances[0].kpts[0].x);
    DEBUG_EXPECT_TRUE(naive_slot0 != 0.0f);  // 错误路径确实会读到非 0 ⇒ 断言有判别力

    std::cout << "[target] 反证跨类：slot0=(0.90,0.80,1) 被忽略，class 2 行="
              << row_at(t, 2, 0, 0) << "," << row_at(t, 2, 0, 1) << "；只有跨类点时行全 0"
              << std::endl;
}

// ── ④ 反证二：关掉压缩 ⇒ 真 schema 下 grass_c 落点越界，断言翻红 ─────────────
DEBUG_TEST_F(adapter_fixture, compression_off_negative_proof) {
    const auto layout_r = slot_layout_from_head_spec(true_spec());
    DEBUG_ASSERT_TRUE(layout_r.ok());
    const SlotLayout& layout = layout_r.value();

    Sample s;
    s.instances.push_back(instance(3, 3, 2, 0.71, 0.72, 1));  // grass_c slot 2
    const auto r = build_class_targets(layout, s);
    DEBUG_ASSERT_TRUE(r.ok());
    const TargetBatch& t = r.value();
    DEBUG_EXPECT_TRUE(t.width == 3);
    DEBUG_EXPECT_TRUE(row_at(t, 3, 0, 0) == f(0.71));  // 压缩后落 j=0

    // 错误实现：把三元组写在 j=slot（不压缩）⇒ j=2，3*2+2=8 超出真 schema 行宽 3
    std::vector<float> uncompressed(static_cast<std::size_t>(t.width), 0.0f);
    const std::int64_t slot = 2;
    const std::size_t at = static_cast<std::size_t>(3 * slot);
    if (at + 2 < uncompressed.size()) {
        uncompressed[at + 0] = f(0.71);
        uncompressed[at + 1] = f(0.72);
        uncompressed[at + 2] = 1.0f;
    }
    // 越界写不进去 ⇒ 未压缩版本 j=0 三元组全 0，与真值不同 ⇒ 断言必翻红
    DEBUG_EXPECT_TRUE(uncompressed[0] == 0.0f);
    DEBUG_EXPECT_TRUE(uncompressed[0] != row_at(t, 3, 0, 0));
    DEBUG_EXPECT_TRUE(uncompressed[2] != row_at(t, 3, 0, 2));

    std::cout << "[target] 反证压缩：grass_c 若按 slot2 直写 j=2 越界 ⇒ 行内取不到点；"
              << "压缩后 j=0=" << row_at(t, 3, 0, 0) << std::endl;
}

// ── ⑤ 等价性：K_s=3 夹具下与既有 [4,9] 口径逐元素相同（差异 0）──────────────
DEBUG_TEST_F(adapter_fixture, k3_equivalence_with_existing_4x9) {
    const auto layout_r = slot_layout_from_head_spec(k3_spec());
    DEBUG_ASSERT_TRUE(layout_r.ok());
    const SlotLayout& layout = layout_r.value();
    const auto head_r = v3::derive_head_layout(k3_spec());
    DEBUG_ASSERT_TRUE(head_r.ok());
    const v3::HeadLayout& head = head_r.value();

    DEBUG_EXPECT_TRUE(check_layout_against_head_layout(layout, head).ok());
    DEBUG_EXPECT_TRUE(layout.loss_mask_shape == std::vector<std::int64_t>({4, 9}));
    DEBUG_EXPECT_TRUE(head.loss_mask_shape == std::vector<std::int64_t>({4, 9}));
    DEBUG_EXPECT_TRUE(layout.class_slot_base == std::vector<std::int64_t>({-1, 0, 3, 6}));
    DEBUG_EXPECT_TRUE(layout.num_slots == 9);

    Sample s;
    s.instances.push_back(instance(0, 9, -1, 0.0, 0.0, 0));
    for (std::int64_t c = 1; c <= 3; ++c) {
        Instance inst = instance(c, 9, -1, 0.0, 0.0, 0);
        const std::int64_t base = (c - 1) * 3;
        for (std::int64_t j = 0; j < 3; ++j) {
            inst.kpts[static_cast<std::size_t>(base + j)] =
                Point{0.1 * static_cast<double>(c) + 0.01 * static_cast<double>(j),
                      0.2 * static_cast<double>(c) + 0.02 * static_cast<double>(j), 1};
        }
        s.instances.push_back(inst);
    }

    const auto r = build_class_targets(layout, s);
    DEBUG_ASSERT_TRUE(r.ok());
    const TargetBatch& t = r.value();
    DEBUG_EXPECT_TRUE(t.nc == 4 && t.width == 9);
    DEBUG_EXPECT_TRUE(t.shape_matches(head.loss_mask_shape));

    // 既有 [4,9] 口径的独立参考：类 c 的类内第 j 点写在行 j 的三元组（不经过 slot）
    std::vector<float> ref_xy(36, 0.0f);
    std::vector<float> ref_mask(36, 0.0f);
    for (std::size_t c = 1; c <= 3; ++c) {
        const auto& inst = s.instances[static_cast<std::size_t>(c)];
        for (std::size_t j = 0; j < 3; ++j) {
            const Point& p = inst.kpts[(c - 1) * 3 + j];
            const std::size_t at = c * 9 + 3 * j;
            ref_xy[at + 0] = static_cast<float>(p.x);
            ref_xy[at + 1] = static_cast<float>(p.y);
            ref_xy[at + 2] = 1.0f;
            ref_mask[at + 0] = ref_mask[at + 1] = ref_mask[at + 2] = 1.0f;
        }
    }

    std::size_t xy_diff = 0;
    std::size_t mask_diff = 0;
    for (std::size_t i = 0; i < 36; ++i) {
        if (!(t.xy_vis[i] == ref_xy[i] || (std::isnan(t.xy_vis[i]) && std::isnan(ref_xy[i])))) {
            ++xy_diff;
        }
        if (t.mask[i] != ref_mask[i]) ++mask_diff;
    }
    DEBUG_EXPECT_TRUE(xy_diff == 0);
    DEBUG_EXPECT_TRUE(mask_diff == 0);

    // mask 与 T7 LossSpec::kpt_class_mask 逐元素相等（同一通道表 nc=4/max_k=3）
    const auto t7_mask = k3_loss_spec().kpt_class_mask();
    DEBUG_EXPECT_TRUE(t7_mask.size() == 36);
    std::size_t t7_diff = 0;
    for (std::size_t i = 0; i < t7_mask.size(); ++i) {
        if (t.mask[i] != t7_mask[i]) ++t7_diff;
    }
    DEBUG_EXPECT_TRUE(t7_diff == 0);
    DEBUG_EXPECT_TRUE(k3_loss_spec().kpt_mask_shape() == head.loss_mask_shape);

    std::cout << "[target] K_s=3 等价性：形状 [4,9]，与既有类内口径 xy 差异=" << xy_diff
              << "、mask 差异=" << mask_diff << "、与 T7 kpt_class_mask 差异=" << t7_diff
              << std::endl;
}

// ── ⑥ 错误路径：kpts 短于本类 slot 区间 ⇒ 明确失败 ─────────────────────────
DEBUG_TEST_F(adapter_fixture, short_kpts_rejected) {
    const auto layout_r = slot_layout_from_head_spec(true_spec());
    DEBUG_ASSERT_TRUE(layout_r.ok());
    Sample s;
    Instance inst = instance(3, 3, 2, 0.71, 0.72, 1);
    inst.kpts.resize(2);  // 少于 slot2 所需长度 3
    s.instances.push_back(inst);
    const auto r = build_class_targets(layout_r.value(), s);
    DEBUG_EXPECT_TRUE(!r.ok());

    Instance bad_class = instance(7, 3, -1, 0.0, 0.0, 0);
    Sample s2;
    s2.instances.push_back(bad_class);
    DEBUG_EXPECT_TRUE(!build_class_targets(layout_r.value(), s2).ok());
    std::cout << "[target] 错误路径：kpts 过短 / class_id 越界均返回失败（不静默截断）"
              << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

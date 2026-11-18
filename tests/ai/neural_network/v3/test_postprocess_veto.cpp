// test_postprocess_veto.cpp - V3 T6 六类 veto / 一级作物双防线 / 责任边界 / 处理器注册化
//
// 覆盖（对应方案 §6 T6 与质量门）：
//   - 六类 veto_reason 每条至少一正一反用例（temporal_unstable 本阶段未实现 ⇒
//     以「规则级 + 全链路反例」覆盖，不假装第 6 步通过）；
//   - overlap_crop 携带作物类别（唯一命中 asparagus 时线上主串仍为 overlap_asparagus）；
//   - 一级作物双防线：结构（无 kpt 通道）+ 后处理（落入作物框必 veto）；
//   - 作物证据记录字段恒空、fire_allowed 无赋值路径（static_assert + JSON null 断言）；
//   - 多任务 nc=4 真实 schema（1 芦笋 + 3 草种各 1 slot）驱动一遍全链路；
//   - 新增处理器「注册 + 声明进 task ⇒ 零代码改动即被执行」对照用例（C6）；
//   - 处理器链解析的确定性错误与 stage 定序。

#include "debug/test.hpp"

#include "postprocess_test_utils.h"

#include <type_traits>
#include <utility>

namespace pp_reg = AI::neural_network::v3::registry;
namespace pp_v3 = AI::neural_network::v3;

namespace {
using pp_test::builtin_chain;
using pp_test::doc_json;
using pp_test::find_by_anchor;
using pp_test::find_record;
using pp_test::has_veto;
using pp_test::meta_of;
using pp_test::multi_crop_spec;
using pp_test::one_hot;
using pp_test::PredBuilder;
using pp_test::real_spec;
using pp_test::record_json;
using pp_test::run_full;
using pp_test::test_registry;
using pp_v3::Ir;
using pp_v3::Task;

// 结构断言辅助：检测某类型是否有指定成员（用于「fire_allowed 无赋值路径」）
template <typename T, typename = void>
struct has_fire_allowed_member : std::false_type {};
template <typename T>
struct has_fire_allowed_member<
    T, std::void_t<decltype(std::declval<T&>().fire_allowed)>> : std::true_type {};

template <typename T, typename = void>
struct has_control_safety_check_member : std::false_type {};
template <typename T>
struct has_control_safety_check_member<
    T, std::void_t<decltype(std::declval<T&>().control_safety_check)>>
    : std::true_type {};
}  // namespace

namespace pp = pp_test::pp;

static_assert(!has_fire_allowed_member<pp::FrameDocument>::value,
              "FrameDocument 不得有 fire_allowed 成员：识别侧无权判定，结构上不给默认 true 的路径");
static_assert(!has_control_safety_check_member<pp::FrameDocument>::value,
              "FrameDocument 不得有 control_safety_check 成员（归控制侧）");

// ── 1) class_ambiguous：本类置信度低 / 与次优类概率差过小（正反） ───────────
DEBUG_TEST(postprocess_veto, class_ambiguous_both_directions) {
    {
        // 正例 A：margin 过小（0.30 - 0.25 = 0.05 < 0.1）
        PredBuilder p(4, 9, 1);
        p.box(0, 100, 100, 100, 100);
        p.cls(0, 0, 0.05);
        p.cls(0, 1, 0.30);
        p.cls(0, 2, 0.25);
        p.cls(0, 3, 0.05);
        p.kpt_at(0, 0, 100.0, 100.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        pp::PostprocessConfig cfg;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "ambiguous-margin"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*r, pp::VetoReason::class_ambiguous));
        DEBUG_EXPECT_STREQ(r->veto_reason_string().c_str(), "class_ambiguous");
        DEBUG_EXPECT_FALSE(r->vision_pass);
        DEBUG_EXPECT_EQ(r->priority, -2);
    }
    {
        // 正例 B：本类置信度低于 class_gate.min_class_conf（把门槛抬到 0.5）
        PredBuilder p(4, 9, 1);
        p.box(0, 100, 100, 100, 100);
        one_hot(p, 0, 1, 0.40);  // 过 NMS 门槛（0.25）但低于 0.5
        p.kpt_at(0, 0, 100.0, 100.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        pp::PostprocessConfig cfg;
        cfg.class_gate.min_class_conf = 0.5;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "ambiguous-conf"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*r, pp::VetoReason::class_ambiguous));
    }
    {
        // 反例：margin 0.85 ⇒ 无 class_ambiguous
        PredBuilder p(4, 9, 1);
        p.box(0, 100, 100, 100, 100);
        one_hot(p, 0, 1, 0.90);
        p.kpt_at(0, 0, 100.0, 100.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        pp::PostprocessConfig cfg;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "ambiguous-clean"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_FALSE(has_veto(*r, pp::VetoReason::class_ambiguous));
        DEBUG_EXPECT_TRUE(r->vision_pass);
    }
    std::cout << "[veto] class_ambiguous both directions ok" << std::endl;
}

// ── 2) kp_out_of_box（正反） ───────────────────────────────────────────────
DEBUG_TEST(postprocess_veto, kp_out_of_box_both_directions) {
    PredBuilder p(4, 9, 1);
    p.box(0, 100, 100, 100, 100);  // (50,50)-(150,150)，容差 4 px
    one_hot(p, 0, 1, 0.90);
    pp::PostprocessConfig cfg;
    {
        // 正例：10 px 出框
        p.kpt_at(0, 0, 160.0, 100.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "oob"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*r, pp::VetoReason::kp_out_of_box));
        DEBUG_EXPECT_FALSE(r->kp_in_box.value_or(true));
    }
    {
        // 反例：框内
        p.kpt_at(0, 0, 120.0, 120.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "inbox"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_FALSE(has_veto(*r, pp::VetoReason::kp_out_of_box));
        DEBUG_EXPECT_TRUE(r->kp_in_box.value_or(false));
    }
    std::cout << "[veto] kp_out_of_box both directions ok" << std::endl;
}

// ── 3) low_kp_conf（正反） ─────────────────────────────────────────────────
DEBUG_TEST(postprocess_veto, low_kp_conf_both_directions) {
    PredBuilder p(4, 9, 1);
    p.box(0, 100, 100, 100, 100);
    one_hot(p, 0, 1, 0.90);
    pp::PostprocessConfig cfg;
    {
        p.kpt_at(0, 0, 100.0, 100.0, 0.50);  // < 0.55
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "lowkp"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*r, pp::VetoReason::low_kp_conf));
        DEBUG_EXPECT_STREQ(r->veto_reason_string().c_str(), "low_kp_conf");
    }
    {
        p.kpt_at(0, 0, 100.0, 100.0, 0.90);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "highkp"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_FALSE(has_veto(*r, pp::VetoReason::low_kp_conf));
    }
    std::cout << "[veto] low_kp_conf both directions ok" << std::endl;
}

// ── 4) overlap_asparagus（第 4 步，线上六类成员）正反 ──────────────────────
DEBUG_TEST(postprocess_veto, overlap_asparagus_both_directions) {
    pp::PostprocessConfig cfg;
    {
        // 正例：作物框与草框重叠（真实常态），草的关键点落在两者内 ⇒ 只有 overlap 族 veto
        PredBuilder p(4, 9, 2);
        p.box(0, 200, 200, 100, 100);  // 作物：(150,150)-(250,250)
        p.box(1, 200, 200, 80, 80);    // 草：(160,160)-(240,240)
        one_hot(p, 0, 0, 0.95);
        one_hot(p, 1, 1, 0.95);
        p.kpt_at(1, 0, 200.0, 200.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "overlap"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*r, pp::VetoReason::overlap_crop));
        DEBUG_EXPECT_TRUE(r->kp_in_box.value_or(false));
        DEBUG_EXPECT_FALSE(has_veto(*r, pp::VetoReason::kp_out_of_box));
        DEBUG_EXPECT_STREQ(r->veto_reason_string().c_str(), "overlap_asparagus");
        DEBUG_EXPECT_TRUE(r->kp_in_protected_box.value_or(false));
        DEBUG_EXPECT_FALSE(r->vision_pass);
    }
    {
        // 反例：关键点远离作物安全区（草框与作物框分离）
        PredBuilder p(4, 9, 2);
        p.box(0, 200, 200, 100, 100);  // 作物：(150,150)-(250,250)
        p.box(1, 400, 400, 80, 80);    // 草：(360,360)-(440,440)
        one_hot(p, 0, 0, 0.95);
        one_hot(p, 1, 1, 0.95);
        p.kpt_at(1, 0, 400.0, 400.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "no-overlap"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_FALSE(has_veto(*r, pp::VetoReason::overlap_crop));
        DEBUG_EXPECT_FALSE(r->kp_in_protected_box.value_or(true));
        DEBUG_EXPECT_TRUE(r->vision_pass);
    }
    std::cout << "[veto] overlap_asparagus both directions ok" << std::endl;
}

// ── 5) too_close（第 5 步）正反 ────────────────────────────────────────────
DEBUG_TEST(postprocess_veto, too_close_both_directions) {
    pp::PostprocessConfig cfg;
    {
        // 正例：d = 110 px = 11 mm ⇒ allowed = -0.1 < min_tol
        PredBuilder p(4, 9, 2);
        p.box(0, 260, 50, 100, 100);  // 作物：(210,0)-(310,100)
        p.box(1, 50, 50, 100, 100);   // 草：(0,0)-(100,100)
        one_hot(p, 0, 0, 0.95);
        one_hot(p, 1, 1, 0.95);
        p.kpt_at(1, 0, 100.0, 50.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "too-close"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*r, pp::VetoReason::too_close));
        DEBUG_EXPECT_STREQ(r->veto_reason_string().c_str(), "too_close");
    }
    {
        // 反例：草框远离作物（d 很大）⇒ allowed_offset 取上限 max_offset，无 too_close
        PredBuilder p(4, 9, 2);
        p.box(0, 260, 50, 100, 100);
        p.box(1, 500, 500, 80, 80);  // 草：(460,460)-(540,540)
        one_hot(p, 0, 0, 0.95);
        one_hot(p, 1, 1, 0.95);
        p.kpt_at(1, 0, 500.0, 500.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "far"));
        const pp::Record* r = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_FALSE(has_veto(*r, pp::VetoReason::too_close));
        DEBUG_ASSERT_TRUE(r->allowed_offset.has_value());
        DEBUG_EXPECT_FLOAT_EQ(*r->allowed_offset, 30.0, 1e-9);
    }
    std::cout << "[veto] too_close both directions ok" << std::endl;
}

// ── 6) temporal_unstable：T6 第二阶段已端到端可达；本用例保留其**规则级**断言 ────
// 用例名沿用第一阶段（保持用例谱系不断：本阶段只改期望值，不删用例）。
// ★ 第一阶段此处的「全链路反例（frames_seen 恒 0 / 未参与时序）」口径**已被纠正**：
//   T6 第二阶段对齐 Python 单帧 exempt 语义（postprocess.py:781-784 的
//   max(priority, single_frame_priority_floor) + temporal.py:307-316 的豁免分支），
//   因此 run_full 的单帧调用现在是「参与时序 + 显式豁免」：
//   temporal_frames_seen == 1、temporal_exemptions == [temporal_single_frame_exempt]、
//   仍然不产生 temporal_unstable（豁免 ≠ veto），participated == "true"。
//   端到端**正例**（连续帧不足 ⇒ veto temporal_unstable）见
//   tests/ai/neural_network/v3/test_postprocess_temporal.cpp 的
//   temporal_window_two_stable_vs_flash。
DEBUG_TEST(postprocess_veto, temporal_unstable_phase1) {
    // 全链路：单帧调用 ⇒ 单帧模式显式豁免（不 veto，但标记为未通过时序验证）
    PredBuilder p(4, 9, 2);
    p.box(0, 100, 100, 80, 80);
    p.box(1, 300, 100, 80, 80);
    one_hot(p, 0, 1, 0.90);
    one_hot(p, 1, 2, 0.90);
    p.kpt_at(0, 0, 100.0, 100.0, 0.9);
    p.kpt_at(1, 3, 300.0, 100.0, 0.9);
    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "temporal-exempt"));
    for (const auto& r : doc.records) {
        DEBUG_EXPECT_FALSE(has_veto(r, pp::VetoReason::temporal_unstable));
        if (r.is_target) {
            DEBUG_EXPECT_EQ(r.temporal_frames_seen, 1);  // 单帧 ⇒ frames_seen=1
            DEBUG_ASSERT_EQ(r.temporal_exemptions.size(), static_cast<std::size_t>(1));
            DEBUG_EXPECT_STREQ(r.temporal_exemptions[0].c_str(),
                               pp::kTemporalSingleFrameExempt);
            // 豁免是「降级接受」：priority 不得比 floor 更危险（max(p, floor)）
            DEBUG_EXPECT_GE(r.priority, static_cast<int>(cfg.temporal.single_frame_priority_floor));
        } else {
            // 作物证据记录恒不参与时序
            DEBUG_EXPECT_EQ(r.temporal_frames_seen, 0);
            DEBUG_EXPECT_TRUE(r.temporal_exemptions.empty());
        }
    }
    DEBUG_EXPECT_STREQ(doc.diagnostics.at("pipeline.temporal_participated").c_str(),
                       "true");
    DEBUG_EXPECT_STREQ(doc.diagnostics.at("step6_temporal_consistency.participated").c_str(),
                       "true");
    DEBUG_EXPECT_STREQ(
        doc.diagnostics.at("step6_temporal_consistency.single_frame_mode").c_str(),
        "true");

    // 规则级正例：把 temporal_unstable 写进记录 → 主因选择 / vision_pass / priority
    pp::Record r;
    r.frame_id = "f0";
    r.class_id = 1;
    r.class_name = "grass_a";
    r.class_conf = 0.9;
    r.bbox = {0.0, 0.0, 100.0, 100.0};
    r.kp = std::array<double, 2>{50.0, 50.0};
    r.kp_conf = 0.9;
    r.kp_slot = 0;
    r.is_target = true;
    r.allowed_offset = 5.0;
    r.veto_reasons = {pp::VetoReason::temporal_unstable};
    r.veto_reason = pp::select_primary_veto(r.veto_reasons);
    DEBUG_ASSERT_TRUE(r.veto_reason.has_value());
    DEBUG_EXPECT_TRUE(*r.veto_reason == pp::VetoReason::temporal_unstable);
    DEBUG_EXPECT_STREQ(r.veto_reason_string().c_str(), "temporal_unstable");
    r.vision_pass = r.is_target && r.veto_reasons.empty();
    DEBUG_EXPECT_FALSE(r.vision_pass);
    DEBUG_EXPECT_EQ(pp::grade_priority(r, cfg), -2);

    // 单帧豁免字段可表达：写完豁免标记后 priority 由 floor 抬到 2（floor 由时序阶段写入）
    pp::Record r2 = r;
    r2.veto_reasons.clear();
    r2.veto_reason.reset();
    r2.temporal_exemptions = {pp::kTemporalSingleFrameExempt};
    DEBUG_EXPECT_EQ(pp::grade_priority(r2, cfg), 2);
    DEBUG_EXPECT_EQ(pp::grade_priority(r, cfg), -2);  // veto 不受 floor 影响
    std::cout << "[veto] temporal_unstable phase1 (rule-level) ok" << std::endl;
}

// ── 7) overlap_crop 携带作物类别 + overlap_asparagus 渲染（含多作物） ───────
DEBUG_TEST(postprocess_veto, overlap_crop_carries_crop_class) {
    pp::PostprocessConfig cfg;
    // 草实例固定在 (300,300) 且其框 (280,280)-(320,320) 覆盖 kp (300,300)；
    // 作物框被放到 (300,300) 时与草框重叠（真实常态），kp 同时落在两者内 ⇒
    // 只有第 4 步 overlap（+ 第 5 步 too_close，因为 d=0），主因是 overlap。
    auto make_raw = [](bool asparagus_hit, bool pepper_hit) {
        PredBuilder p(5, 9, 3);
        p.box(0, asparagus_hit ? 300.0 : 100.0, asparagus_hit ? 300.0 : 500.0,
              60.0, 60.0);  // asparagus（class 0）
        p.box(1, pepper_hit ? 300.0 : 100.0, pepper_hit ? 300.0 : 200.0, 50.0,
              50.0);  // pepper（class 1）
        p.box(2, 300.0, 300.0, 40.0, 40.0);  // grass_a（class 2）
        one_hot(p, 0, 0, 0.95);
        one_hot(p, 1, 1, 0.95);
        one_hot(p, 2, 2, 0.95);
        p.kpt_at(2, 0, 300.0, 300.0, 0.9);
        return p;
    };
    {
        // 唯一命中 asparagus
        auto p = make_raw(true, false);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, multi_crop_spec(), cfg, doc, "overlap-asparagus"));
        const pp::Record* g = find_record(doc, 2, 0);
        DEBUG_ASSERT_TRUE(g != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*g, pp::VetoReason::overlap_crop));
        DEBUG_EXPECT_FALSE(has_veto(*g, pp::VetoReason::kp_out_of_box));
        DEBUG_EXPECT_STREQ(g->veto_reason_string().c_str(), "overlap_asparagus");
        DEBUG_EXPECT_EQ(g->overlap_crop_class_id, std::int64_t{0});
        DEBUG_EXPECT_STREQ(g->overlap_crop_class_name.c_str(), "asparagus");
        DEBUG_EXPECT_TRUE(g->overlap_crop_is_asparagus);
        DEBUG_EXPECT_EQ(g->overlap_crop_classes.size(), static_cast<std::size_t>(1));
        DEBUG_EXPECT_EQ(g->overlap_crop_classes[0], std::int64_t{0});
        // 内部类别名（veto_categories）与线上字符串分开记：第一条是 overlap_crop
        DEBUG_ASSERT_FALSE(g->veto_category_strings().empty());
        DEBUG_EXPECT_STREQ(g->veto_category_strings()[0].c_str(), "overlap_crop");
        // 六类封闭枚举里第 4 步成员仍是 overlap_asparagus（不新增第七类）
        DEBUG_ASSERT_FALSE(g->veto_reason_strings().empty());
        DEBUG_EXPECT_STREQ(g->veto_reason_strings()[0].c_str(), "overlap_asparagus");
    }
    {
        // 唯一命中 pepper（非芦笋作物）：线上仍是 overlap_asparagus，
        // 作物类别由 overlap_crop_* 携带 ⇒ 不新增第七类
        auto p = make_raw(false, true);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, multi_crop_spec(), cfg, doc, "overlap-pepper"));
        const pp::Record* g = find_record(doc, 2, 0);
        DEBUG_ASSERT_TRUE(g != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*g, pp::VetoReason::overlap_crop));
        DEBUG_EXPECT_STREQ(g->veto_reason_string().c_str(), "overlap_asparagus");
        DEBUG_EXPECT_EQ(g->overlap_crop_class_id, std::int64_t{1});
        DEBUG_EXPECT_STREQ(g->overlap_crop_class_name.c_str(), "pepper");
        DEBUG_EXPECT_FALSE(g->overlap_crop_is_asparagus);
        DEBUG_EXPECT_EQ(g->overlap_crop_classes.size(), static_cast<std::size_t>(1));
        DEBUG_EXPECT_EQ(g->overlap_crop_classes[0], std::int64_t{1});
    }
    {
        // 同时踩中两种作物：类别集合 {0,1}，is_asparagus = false（不是「唯一命中芦笋」）
        auto p = make_raw(true, true);
        const auto raw = p.build();
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(run_full(raw, multi_crop_spec(), cfg, doc, "overlap-multi"));
        const pp::Record* g = find_record(doc, 2, 0);
        DEBUG_ASSERT_TRUE(g != nullptr);
        DEBUG_EXPECT_TRUE(has_veto(*g, pp::VetoReason::overlap_crop));
        DEBUG_EXPECT_EQ(g->overlap_crop_classes.size(), static_cast<std::size_t>(2));
        DEBUG_EXPECT_EQ(g->overlap_crop_classes[0], std::int64_t{0});
        DEBUG_EXPECT_EQ(g->overlap_crop_classes[1], std::int64_t{1});
        DEBUG_EXPECT_FALSE(g->overlap_crop_is_asparagus);
    }
    std::cout << "[veto] overlap_crop carries crop class (asparagus/pepper/multi)" << std::endl;
}

// ── 8) 一级作物双防线：结构无通道 + 落入作物框必 veto（正反各一） ──────────
DEBUG_TEST(postprocess_veto, crop_double_defense) {
    // 防线一（结构）：作物类 class_kpt_channels == 0，gather 恒空
    auto binding = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(binding.ok());
    const auto* crop = binding.value().class_of(0);
    DEBUG_ASSERT_TRUE(crop != nullptr);
    DEBUG_EXPECT_TRUE(crop->crop);
    DEBUG_EXPECT_EQ(crop->kpt_channels, std::int64_t{0});
    DEBUG_EXPECT_EQ(crop->keypoints, std::int64_t{0});
    DEBUG_EXPECT_EQ(binding.value().crop_class_count(), std::int64_t{1});

    PredBuilder p(4, 9, 2);
    p.box(0, 200, 200, 100, 100);  // 作物：(150,150)-(250,250)
    p.box(1, 400, 400, 80, 80);    // 草：(360,360)-(440,440)
    one_hot(p, 0, 0, 0.95);
    one_hot(p, 1, 1, 0.95);
    // 作物类在 kpt 段写「看似有效」的值：结构上无通道 ⇒ 不会产出 kp
    p.kpt_at(0, 0, 200.0, 200.0, 0.99);
    p.kpt_at(1, 0, 400.0, 400.0, 0.9);
    const auto raw = p.build();
    DEBUG_EXPECT_FALSE(pp::gather_keypoint(raw, binding.value(), 0, 0).has_value());

    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "double-defense"));
    const pp::Record* crop_rec = find_record(doc, 0, 0);
    DEBUG_ASSERT_TRUE(crop_rec != nullptr);
    DEBUG_EXPECT_FALSE(crop_rec->kp.has_value());
    DEBUG_EXPECT_FALSE(crop_rec->is_target);

    // 防线二（后处理）正例：草的关键点落进作物框 ⇒ overlap veto（即使结构防线被绕过）
    pp::FrameDocument doc2;
    PredBuilder p2(4, 9, 2);
    p2.box(0, 200, 200, 100, 100);  // 作物：(150,150)-(250,250)
    p2.box(1, 200, 200, 80, 80);    // 草：(160,160)-(240,240)，与作物框重叠
    one_hot(p2, 0, 0, 0.95);
    one_hot(p2, 1, 1, 0.95);
    p2.kpt_at(1, 0, 200.0, 200.0, 0.9);   // 草的关键点故意放进作物框（在自己框内）
    p2.kpt_at(0, 0, 200.0, 200.0, 0.99);  // 作物 kpt 段被写值（结构上仍不产出）
    const auto raw2 = p2.build();
    DEBUG_ASSERT_TRUE(run_full(raw2, real_spec(), cfg, doc2, "double-defense-hit"));
    const pp::Record* g = find_record(doc2, 1, 0);
    DEBUG_ASSERT_TRUE(g != nullptr);
    DEBUG_EXPECT_TRUE(has_veto(*g, pp::VetoReason::overlap_crop));
    DEBUG_EXPECT_FALSE(has_veto(*g, pp::VetoReason::kp_out_of_box));
    DEBUG_EXPECT_TRUE(g->kp_in_protected_box.value_or(false));
    DEBUG_EXPECT_FALSE(g->vision_pass);
    DEBUG_EXPECT_STREQ(g->veto_reason_string().c_str(), "overlap_asparagus");

    // 防线二反例：关键点不在任何作物框/安全区 ⇒ 无 overlap veto
    pp::FrameDocument doc3;
    PredBuilder p3(4, 9, 2);
    p3.box(0, 200, 200, 100, 100);
    p3.box(1, 400, 400, 80, 80);
    one_hot(p3, 0, 0, 0.95);
    one_hot(p3, 1, 1, 0.95);
    p3.kpt_at(1, 0, 400.0, 400.0, 0.9);
    const auto raw3 = p3.build();
    DEBUG_ASSERT_TRUE(run_full(raw3, real_spec(), cfg, doc3, "double-defense-miss"));
    const pp::Record* g3 = find_record(doc3, 1, 0);
    DEBUG_ASSERT_TRUE(g3 != nullptr);
    DEBUG_EXPECT_FALSE(has_veto(*g3, pp::VetoReason::overlap_crop));
    DEBUG_EXPECT_FALSE(g3->kp_in_protected_box.value_or(true));
    std::cout << "[veto] crop double defense ok" << std::endl;
}

// ── 9) 作物证据记录字段恒空（含 JSON null 断言 + validate_record） ──────────
DEBUG_TEST(postprocess_veto, crop_evidence_fields_always_empty) {
    PredBuilder p(4, 9, 2);
    p.box(0, 200, 200, 100, 100);  // 作物
    p.box(1, 400, 400, 80, 80);    // 草
    one_hot(p, 0, 0, 0.95);
    one_hot(p, 1, 1, 0.95);
    p.kpt_at(0, 0, 200.0, 200.0, 0.99);
    p.kpt_at(1, 0, 400.0, 400.0, 0.9);
    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "crop-fields"));
    const pp::Record* crop = find_record(doc, 0, 0);
    DEBUG_ASSERT_TRUE(crop != nullptr);
    DEBUG_EXPECT_FALSE(crop->is_target);
    DEBUG_EXPECT_FALSE(crop->kp.has_value());
    DEBUG_EXPECT_FALSE(crop->kp_conf.has_value());
    DEBUG_EXPECT_FALSE(crop->kp_uncertainty.has_value());
    DEBUG_EXPECT_FALSE(crop->kp_slot.has_value());
    DEBUG_EXPECT_FALSE(crop->kp_in_box.has_value());
    DEBUG_EXPECT_FALSE(crop->kp_in_other_box.has_value());
    DEBUG_EXPECT_FALSE(crop->kp_in_protected_box.has_value());
    DEBUG_EXPECT_FALSE(crop->d_to_asparagus.has_value());
    DEBUG_EXPECT_FALSE(crop->allowed_offset.has_value());
    DEBUG_EXPECT_EQ(crop->priority, -1);
    DEBUG_EXPECT_FALSE(crop->vision_pass);
    DEBUG_EXPECT_FALSE(crop->safety_geometry.has_value());
    DEBUG_EXPECT_TRUE(pp::validate_record(*crop).ok());

    // JSON：作物记录的关键点相关字段必须是 null
    const std::string js = record_json(*crop);
    const auto j = nlohmann::json::parse(js);
    DEBUG_EXPECT_TRUE(j["kp"].is_null());
    DEBUG_EXPECT_TRUE(j["kp_conf"].is_null());
    DEBUG_EXPECT_TRUE(j["kp_uncertainty"].is_null());
    DEBUG_EXPECT_TRUE(j["kp_slot"].is_null());
    DEBUG_EXPECT_TRUE(j["d_to_asparagus"].is_null());
    DEBUG_EXPECT_TRUE(j["allowed_offset"].is_null());
    DEBUG_EXPECT_EQ(j["priority"].get<int>(), -1);
    DEBUG_EXPECT_FALSE(j["vision_pass"].get<bool>());
    DEBUG_EXPECT_FALSE(j["is_target"].get<bool>());
    std::cout << "[veto] crop evidence fields always empty ok" << std::endl;
}

// ── 10) fire_allowed 无赋值路径：JSON 显式 null + owner + 说明 ──────────────
DEBUG_TEST(postprocess_veto, fire_allowed_not_assigned) {
    PredBuilder p(4, 9, 1);
    p.box(0, 100, 100, 80, 80);
    one_hot(p, 0, 1, 0.90);
    p.kpt_at(0, 0, 100.0, 100.0, 0.9);
    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "fire"));
    const auto j = nlohmann::json::parse(doc_json(doc));
    DEBUG_EXPECT_TRUE(j["fire_allowed"].is_null());
    DEBUG_EXPECT_TRUE(j["control_safety_check"].is_null());
    DEBUG_EXPECT_TRUE(j["hardware_interlock"].is_null());
    DEBUG_EXPECT_STREQ(j["fire_allowed_owner"].get<std::string>().c_str(), "control_side");
    DEBUG_EXPECT_TRUE(j["fire_allowed_note"].get<std::string>().find("控制侧") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(j["vision_layer"].get<std::string>().find("第一层门控") !=
                      std::string::npos);
    std::cout << "[veto] fire_allowed null + owner=control_side ok" << std::endl;
}

// ── 11) 多任务 nc=4 真实 schema：1 芦笋 + 3 草种各 1 slot 驱动全链路 ────────
DEBUG_TEST(postprocess_veto, multitask_nc4_real_schema_full_chain) {
    PredBuilder p(4, 9, 4);
    p.box(0, 530, 530, 60, 60);  // asparagus
    p.box(1, 80, 80, 80, 80);    // grass_a
    p.box(2, 240, 80, 80, 80);   // grass_b
    p.box(3, 340, 340, 80, 80);  // grass_c
    one_hot(p, 0, 0, 0.95);
    one_hot(p, 1, 1, 0.90);
    one_hot(p, 2, 2, 0.88);
    one_hot(p, 3, 3, 0.86);
    p.kpt_at(0, 0, 530.0, 530.0, 0.99);  // 作物 kpt 段写值（结构上不产出）
    p.kpt_at(1, 0, 60.0, 60.0, 0.90);    // grass_a → slot 0（通道 0..2）
    p.kpt_at(2, 3, 220.0, 100.0, 0.85);  // grass_b → slot 1（通道 3..5）
    p.kpt_at(3, 6, 320.0, 360.0, 0.80);  // grass_c → slot 2（通道 6..8）

    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "nc4-full"));
    DEBUG_ASSERT_EQ(doc.records.size(), static_cast<std::size_t>(4));

    // 记录级断言：三个草种候选 + 一个作物证据
    const pp::Record* ga = find_record(doc, 1, 0);
    const pp::Record* gb = find_record(doc, 2, 0);
    const pp::Record* gc = find_record(doc, 3, 0);
    const pp::Record* crop = find_record(doc, 0, 0);
    DEBUG_ASSERT_TRUE(ga != nullptr);
    DEBUG_ASSERT_TRUE(gb != nullptr);
    DEBUG_ASSERT_TRUE(gc != nullptr);
    DEBUG_ASSERT_TRUE(crop != nullptr);
    DEBUG_EXPECT_EQ(ga->kp_slot.value_or(-1), 0);
    DEBUG_EXPECT_EQ(gb->kp_slot.value_or(-1), 1);
    DEBUG_EXPECT_EQ(gc->kp_slot.value_or(-1), 2);
    DEBUG_EXPECT_TRUE(ga->vision_pass);
    DEBUG_EXPECT_TRUE(gb->vision_pass);
    DEBUG_EXPECT_TRUE(gc->vision_pass);
    DEBUG_EXPECT_FALSE(crop->is_target);
    DEBUG_EXPECT_EQ(crop->priority, -1);
    DEBUG_EXPECT_FALSE(crop->vision_pass);
    for (const pp::Record* r : {ga, gb, gc}) {
        DEBUG_EXPECT_TRUE(r->kp.has_value());
        DEBUG_EXPECT_TRUE(r->kp_conf.has_value());
        DEBUG_EXPECT_TRUE(r->kp_uncertainty.has_value());
        DEBUG_EXPECT_TRUE(r->d_to_asparagus.has_value());
        DEBUG_EXPECT_TRUE(r->allowed_offset.has_value());
        DEBUG_EXPECT_TRUE(r->kp_in_box.value_or(false));
        DEBUG_EXPECT_EQ(r->nearest_asparagus_index, 0);
        DEBUG_EXPECT_EQ(r->nearest_asparagus_zone_index, 0);
    }

    // 帧级：派生计数 + 七步诊断齐备 + 时序未参与
    const auto j = nlohmann::json::parse(doc_json(doc));
    DEBUG_EXPECT_EQ(j["n_records"].get<int>(), 4);
    DEBUG_EXPECT_EQ(j["n_targets"].get<int>(), 3);
    DEBUG_EXPECT_EQ(j["n_vision_pass"].get<int>(), 3);
    DEBUG_EXPECT_EQ(j["image_hw"][0].get<int>(), 640);
    DEBUG_EXPECT_EQ(j["imgsz"].get<int>(), 640);
    const auto& diag = j["diagnostics"];
    DEBUG_EXPECT_TRUE(diag.contains("step1_nms.n_survivors"));
    DEBUG_EXPECT_TRUE(diag.contains("step2_class_conditioned_gather.n_grass_records"));
    DEBUG_EXPECT_TRUE(diag.contains("step3_keypoint_in_box_filter.n_out_of_box"));
    DEBUG_EXPECT_TRUE(diag.contains("step4_asparagus_safety_zone.n_overlap"));
    DEBUG_EXPECT_TRUE(diag.contains("step5_allowed_offset.n_too_close_veto"));
    DEBUG_EXPECT_TRUE(diag.contains("step6_temporal_consistency.participated"));
    DEBUG_EXPECT_TRUE(diag.contains("step7_risk_grading.n_vision_pass"));
    DEBUG_EXPECT_STREQ(diag["step6_temporal_consistency.participated"]
                           .get<std::string>()
                           .c_str(),
                       "true");  // T6 第二阶段：第 6 步已参与时序（单帧 ⇒ 显式豁免）
    const std::string trace = diag["pipeline.trace"].get<std::string>();
    DEBUG_EXPECT_TRUE(trace.find("v3.pp.nms") != std::string::npos);
    DEBUG_EXPECT_TRUE(trace.find("v3.pp.risk_grading") != std::string::npos);

    // 确定性：同输入第二次跑出的 JSON 字节完全相同
    pp::FrameDocument doc_b;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc_b, "nc4-full-2"));
    DEBUG_EXPECT_STREQ(doc_json(doc).c_str(), doc_json(doc_b).c_str());
    std::cout << "[veto] nc4 full chain: records=" << doc.records.size()
              << " targets=3 vision_pass=3" << std::endl;
}

// ── 12) C6 对照：注册一个新处理器 + 声明进 task ⇒ 零代码改动即被执行 ────────
DEBUG_TEST(postprocess_veto, custom_processor_zero_code) {
    // 隔离注册表（不污染 Registry::global()）：七个内置 + 一个自定义探针
    pp_reg::Registry reg;
    pp::ensure_builtin_processors(reg);
    pp_reg::ProcessorDesc probe;
    probe.key = "test.pp.probe";
    probe.stage = 3;
    probe.stateful = false;
    probe.consumes = {"Records"};
    probe.produces = {"Diagnostics"};
    probe.description = "对照用例：注册即被执行（管线/执行器零代码改动）";
    probe.entry = [](pp::ProcessorContext& ctx) -> mylib::result<void> {
        ctx.diagnostics["probe.marker"] = "1";
        ctx.diagnostics["probe.n_records"] = std::to_string(ctx.records.size());
        return mylib::result<void>::success();
    };
    auto reg_r = reg.register_processor(probe);
    DEBUG_ASSERT_TRUE(reg_r.ok());

    // IR 的 Task.post_processor 声明链（含自定义处理器）
    Ir ir;
    Task task;
    task.name = "kpt";
    task.kind = "kpt";
    task.post_processor =
        pp::builtin_processor_chain_spec() + ",test.pp.probe";
    ir.tasks.push_back(task);

    auto chain_r = pp::resolve_task_processor_chain(ir, "kpt", reg);
    if (!chain_r.ok()) std::cout << "[veto] chain: " << chain_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(chain_r.ok());
    const auto& chain = chain_r.value();
    DEBUG_EXPECT_EQ(chain.entries.size(), static_cast<std::size_t>(8));
    // stage 升序（解析期唯一定序点）
    int last = 0;
    bool probe_found = false;
    for (const auto& e : chain.entries) {
        DEBUG_EXPECT_TRUE(e.stage >= last);
        last = e.stage;
        if (e.key == "test.pp.probe") {
            probe_found = true;
            DEBUG_EXPECT_EQ(e.stage, 3);
            DEBUG_EXPECT_FALSE(e.stateful);
        }
    }
    DEBUG_EXPECT_TRUE(probe_found);

    // 跑管线：自定义处理器的效果必须出现在诊断里（且出现在 trace 里）
    auto binding = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(binding.ok());
    PredBuilder p(4, 9, 1);
    p.box(0, 100, 100, 80, 80);
    one_hot(p, 0, 1, 0.90);
    p.kpt_at(0, 0, 100.0, 100.0, 0.9);
    const auto raw = p.build();
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;  // T6 第二阶段：有状态处理器必须显式持有 store
    auto doc_r = pp::run_postprocess(raw, meta_of(), cfg, binding.value(), chain, &store,
                                     "test.custom_proc_stream");
    if (!doc_r.ok()) std::cout << "[veto] run: " << doc_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(doc_r.ok());
    const pp::FrameDocument& doc = doc_r.value();
    DEBUG_EXPECT_TRUE(doc.diagnostics.count("probe.marker") == 1);
    DEBUG_EXPECT_STREQ(doc.diagnostics.at("probe.marker").c_str(), "1");
    DEBUG_EXPECT_TRUE(doc.diagnostics.at("probe.n_records") == "1");
    const std::string trace = doc.diagnostics.at("pipeline.trace");
    DEBUG_EXPECT_TRUE(trace.find("test.pp.probe") != std::string::npos);
    DEBUG_EXPECT_TRUE(trace.find("v3.pp.risk_grading") != std::string::npos);
    std::cout << "[veto] custom processor executed with zero code change; trace=" << trace
              << std::endl;
}

// ── 13) 处理器链解析：确定性错误 / 同 stage 定序 / stateful 标志 / 快照契约 ──
DEBUG_TEST(postprocess_veto, chain_resolution_and_registry_contract) {
    const auto& reg = test_registry();
    // 未登记 key ⇒ V3P1002
    {
        auto r = pp::resolve_processor_chain("v3.pp.nms,not.registered", reg);
        DEBUG_EXPECT_FALSE(r.ok());
        DEBUG_EXPECT_TRUE(r.message().find("V3P1002") != std::string::npos);
    }
    // 空声明 ⇒ V3P1002
    {
        auto r = pp::resolve_processor_chain("  ,;  ", reg);
        DEBUG_EXPECT_FALSE(r.ok());
    }
    // 重复 key ⇒ V3P1002
    {
        auto r = pp::resolve_processor_chain("v3.pp.nms,v3.pp.nms", reg);
        DEBUG_EXPECT_FALSE(r.ok());
    }
    // 反序声明仍然按 stage 升序执行（定序在解析期，运行期不排序）
    {
        auto r = pp::resolve_processor_chain(
            "v3.pp.risk_grading,v3.pp.nms,v3.pp.allowed_offset", reg);
        DEBUG_ASSERT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().entries.size(), static_cast<std::size_t>(3));
        DEBUG_EXPECT_STREQ(r.value().entries[0].key.c_str(), "v3.pp.nms");
        DEBUG_EXPECT_STREQ(r.value().entries[1].key.c_str(), "v3.pp.allowed_offset");
        DEBUG_EXPECT_STREQ(r.value().entries[2].key.c_str(), "v3.pp.risk_grading");
    }
    // 有状态处理器标记（第 6 步时序）：stateful = true、stage = 6、入口存在
    {
        const auto* tp = reg.find_processor("v3.pp.temporal");
        DEBUG_ASSERT_TRUE(tp != nullptr);
        DEBUG_EXPECT_TRUE(tp->stateful);
        DEBUG_EXPECT_EQ(tp->stage, 6);
        DEBUG_EXPECT_TRUE(static_cast<bool>(tp->entry));
        DEBUG_EXPECT_TRUE(tp->consumes.size() == 1);
        DEBUG_EXPECT_TRUE(tp->produces.size() == 1);
        DEBUG_EXPECT_TRUE(tp->params_schema.size() >= 6);
    }
    // 快照契约：处理器描述是声明式字段（stage/签名/参数/入口存在性），进 rule_set_version
    {
        const std::string snap = reg.snapshot();
        DEBUG_EXPECT_TRUE(snap.find("\"stage\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(snap.find("\"has_entry\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(snap.find("\"consumes\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(snap.find("v3.pp.temporal") != std::string::npos);
        // 空处理器集合的注册表 vs 登记后：rule_set_version 变化是预期行为（§7 台账）
        pp_reg::Registry empty;
        const std::string v_empty = empty.rule_set_version();
        const std::string v_full = reg.rule_set_version();
        DEBUG_EXPECT_TRUE(v_empty != v_full);
        // 幂等：重复登记不改变快照（跨进程同输入 rule_set_version 稳定）
        pp::ensure_builtin_processors(test_registry());
        DEBUG_EXPECT_STREQ(reg.rule_set_version().c_str(), v_full.c_str());
        // 全局注册表入口：两次调用同一实例、快照稳定
        auto& g1 = pp::global_registry_with_builtin_processors();
        auto& g2 = pp::global_registry_with_builtin_processors();
        DEBUG_EXPECT_TRUE(&g1 == &g2);
        const std::string gv1 = g1.rule_set_version();
        pp::global_registry_with_builtin_processors();
        DEBUG_EXPECT_STREQ(g1.rule_set_version().c_str(), gv1.c_str());
    }
    std::cout << "[veto] chain resolution + registry contract ok" << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

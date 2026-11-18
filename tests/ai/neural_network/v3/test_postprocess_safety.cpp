// test_postprocess_safety.cpp - V3 T6 安全区几何 / u 映射 / allowed_offset 用例
//
// 覆盖（对应方案 §6 T6 与质量门）：
//   - 缺省配置 == 阈值表.md §1 当前值（硬编码期望，防漂移）+ 配置自检 + JSON 载入/回写；
//   - rect / ellipse 几何：框内点距离必须为 0（D2 修复点）、椭圆横向半轴 max 修复点；
//   - d = min(d_box) 与 in_zone = (min(d_zone) == 0) **各取全局最小、允许来自不同框**（D1）；
//   - allowed_offset = min(max_offset, d - r_spot - margin - u)，**下限不截断**（负值语义）；
//   - u 分段线性（锚点边界 + 越界钳制 + 恒 > 0）；
//   - allowed_offset < min_tol 的 veto 分支与 high_risk 分支各一条独立用例；
//   - 几何与算术可复现（同输入同输出）。

#include "debug/test.hpp"

#include "postprocess_test_utils.h"

#include <cmath>

namespace {
using pp_test::find_record;
using pp_test::has_veto;
using pp_test::one_hot;
using pp_test::PredBuilder;
using pp_test::real_spec;
using pp_test::run_full;
}  // namespace

namespace pp = pp_test::pp;

// ── 1) 缺省配置逐项 == 阈值表 §1（硬编码期望；占位值也在这里钉住） ──────────
DEBUG_TEST(postprocess_safety, default_config_matches_threshold_table) {
    const pp::PostprocessConfig cfg = pp::default_postprocess_config();
    // safety.nms.*
    DEBUG_EXPECT_FLOAT_EQ(cfg.nms.conf_threshold, 0.25, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.nms.iou_threshold, 0.7, 1e-12);
    DEBUG_EXPECT_EQ(cfg.nms.max_det, std::int64_t{100});
    DEBUG_EXPECT_FALSE(cfg.nms.class_agnostic);
    // safety.class_gate.*
    DEBUG_EXPECT_FLOAT_EQ(cfg.class_gate.min_class_conf, 0.25, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.class_gate.min_margin, 0.1, 1e-12);
    DEBUG_EXPECT_TRUE(cfg.class_gate.keep_as_evidence);
    // safety.keypoint_gate.*
    DEBUG_EXPECT_FLOAT_EQ(cfg.keypoint_gate.box_tolerance_px, 4.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.keypoint_gate.min_kp_conf, 0.55, 1e-12);
    DEBUG_EXPECT_TRUE(cfg.keypoint_gate.penalize_in_other_box);
    // safety.safety_zone.*
    DEBUG_EXPECT_TRUE(cfg.safety_zone.geometry == pp::ZoneGeometry::rect);
    DEBUG_EXPECT_FLOAT_EQ(cfg.safety_zone.ellipse_axis_ratio, 0.5, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.safety_zone.margin_mm, 10.0, 1e-12);
    // safety.offset.*（★ 占位值：mm_per_px / r_spot / min_tol / max_offset）
    DEBUG_EXPECT_FLOAT_EQ(cfg.offset.r_spot_mm, 0.5, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.offset.min_tol_mm, 1.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.offset.max_offset_mm, 30.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.offset.mm_per_px, 0.1, 1e-12);
    DEBUG_EXPECT_EQ(cfg.offset.u_conf_anchors.size(), static_cast<std::size_t>(7));
    const double want_anchors[7] = {0.0, 0.3, 0.5, 0.65, 0.75, 0.9, 1.0};
    const double want_us[7] = {8.0, 5.0, 3.5, 2.5, 1.5, 0.6, 0.2};
    for (int i = 0; i < 7; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(cfg.offset.u_conf_anchors[static_cast<std::size_t>(i)],
                              want_anchors[i], 1e-12);
        DEBUG_EXPECT_FLOAT_EQ(cfg.offset.u_mm_at_anchors[static_cast<std::size_t>(i)],
                              want_us[i], 1e-12);
    }
    DEBUG_EXPECT_TRUE(cfg.offset.below_min_tol_action == pp::BelowMinTolAction::veto);
    // safety.temporal.*
    DEBUG_EXPECT_EQ(cfg.temporal.window_frames, std::int64_t{2});
    DEBUG_EXPECT_FLOAT_EQ(cfg.temporal.assoc_tol_px_min, 3.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.temporal.assoc_tol_ratio, 0.05, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.temporal.assoc_iou_min, 0.3, 1e-12);
    DEBUG_EXPECT_TRUE(cfg.temporal.single_frame_policy ==
                      pp::SingleFramePolicy::exempt);
    DEBUG_EXPECT_EQ(cfg.temporal.single_frame_priority_floor, std::int64_t{2});
    // safety.priority.*
    DEBUG_EXPECT_EQ(cfg.priority.offset_tiers_mm.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_FLOAT_EQ(cfg.priority.offset_tiers_mm[0], 2.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.priority.offset_tiers_mm[1], 6.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(cfg.priority.offset_tiers_mm[2], 15.0, 1e-12);
    DEBUG_EXPECT_EQ(cfg.priority.in_other_box_penalty, std::int64_t{1});
    DEBUG_EXPECT_EQ(cfg.priority.min_priority, std::int64_t{-2});
    DEBUG_EXPECT_EQ(cfg.priority.max_priority, std::int64_t{9});
    // safety.output.*
    DEBUG_EXPECT_TRUE(cfg.output.write_summary);
    DEBUG_EXPECT_TRUE(cfg.output.include_asparagus_records);
    // margin_px = margin_mm / mm_per_px = 100 px（占位标定下的换算，只用于对账）
    DEBUG_EXPECT_FLOAT_EQ(pp::margin_px(cfg), 100.0, 1e-9);
    DEBUG_EXPECT_TRUE(pp::validate_postprocess_config(cfg).ok());
    std::cout << "[safety] default config == 阈值表 §1" << std::endl;
}

// ── 2) 配置 JSON 往返 + 自检拒绝非法值 ─────────────────────────────────────
DEBUG_TEST(postprocess_safety, config_json_roundtrip_and_validation) {
    const pp::PostprocessConfig cfg = pp::default_postprocess_config();
    auto j = pp::postprocess_config_to_json(cfg);
    DEBUG_ASSERT_TRUE(j.ok());
    auto back = pp::postprocess_config_from_json(j.value());
    if (!back.ok()) std::cout << "[safety] json-fail: " << back.message() << std::endl;
    DEBUG_ASSERT_TRUE(back.ok());
    auto j2 = pp::postprocess_config_to_json(back.value());
    DEBUG_ASSERT_TRUE(j2.ok());
    DEBUG_EXPECT_STREQ(j.value().c_str(), j2.value().c_str());

    // 改 geometry=ellipse 后可从 JSON 载入（键路径与 safety.yaml 同构）
    auto ell = j.value();
    const std::string from = "\"geometry\":\"rect\"";
    const std::string to = "\"geometry\":\"ellipse\"";
    const auto pos = ell.find(from);
    DEBUG_ASSERT_TRUE(pos != std::string::npos);
    ell.replace(pos, from.size(), to);
    auto loaded = pp::postprocess_config_from_json(ell);
    DEBUG_ASSERT_TRUE(loaded.ok());
    DEBUG_EXPECT_TRUE(loaded.value().safety_zone.geometry == pp::ZoneGeometry::ellipse);

    // 非法值：ellipse_axis_ratio > 1 / u 锚点非升序 / u=0 / min_tol > max_offset
    {
        pp::PostprocessConfig bad = cfg;
        bad.safety_zone.ellipse_axis_ratio = 1.5;
        auto r = pp::validate_postprocess_config(bad);
        DEBUG_EXPECT_FALSE(r.ok());
        DEBUG_EXPECT_TRUE(r.message().find("V3P1004") != std::string::npos);
    }
    {
        pp::PostprocessConfig bad = cfg;
        bad.offset.u_conf_anchors[1] = 0.0;  // 不再严格升序
        auto r = pp::validate_postprocess_config(bad);
        DEBUG_EXPECT_FALSE(r.ok());
    }
    {
        pp::PostprocessConfig bad = cfg;
        bad.offset.u_mm_at_anchors[6] = 0.0;  // u 必须 > 0
        auto r = pp::validate_postprocess_config(bad);
        DEBUG_EXPECT_FALSE(r.ok());
    }
    {
        pp::PostprocessConfig bad = cfg;
        bad.offset.min_tol_mm = 40.0;  // > max_offset
        auto r = pp::validate_postprocess_config(bad);
        DEBUG_EXPECT_FALSE(r.ok());
    }
    // JSON 缺键 ⇒ V3P1007（不做静默兜底）
    {
        auto miss = pp::postprocess_config_from_json("{\"safety\":{}}");
        DEBUG_EXPECT_FALSE(miss.ok());
        DEBUG_EXPECT_TRUE(miss.message().find("V3P1007") != std::string::npos);
    }
    // JSON 非法枚举
    {
        std::string bad = j.value();
        const std::string f = "\"geometry\":\"rect\"";
        const std::string t = "\"geometry\":\"hexagon\"";
        const auto p2 = bad.find(f);
        DEBUG_ASSERT_TRUE(p2 != std::string::npos);
        bad.replace(p2, f.size(), t);
        auto r = pp::postprocess_config_from_json(bad);
        DEBUG_EXPECT_FALSE(r.ok());
    }
    std::cout << "[safety] config json roundtrip + validation ok" << std::endl;
}

// ── 3) 框内点距离必须为 0（rect 与 ellipse 都满足，D2 修复点） ──────────────
DEBUG_TEST(postprocess_safety, zone_distance_zero_inside_box) {
    const std::array<double, 4> box{100.0, 100.0, 200.0, 200.0};  // 100×100
    const double margin = pp::margin_px(pp::default_postprocess_config());  // 100 px
    const double ratio = 0.5;
    const std::array<std::array<double, 2>, 5> pts{
        std::array<double, 2>{150.0, 150.0},  // 中心
        std::array<double, 2>{100.0, 150.0},  // 左边界中点
        std::array<double, 2>{150.0, 200.0},  // 下边界中点
        std::array<double, 2>{100.0, 100.0},  // 左上角（框内）
        std::array<double, 2>{200.0, 200.0},  // 右下角（框边界）
    };
    for (const auto& pt : pts) {
        const double d_rect = pp::zone_distance(pt[0], pt[1], box, margin,
                                                pp::ZoneGeometry::rect, ratio);
        const double d_ell = pp::zone_distance(pt[0], pt[1], box, margin,
                                               pp::ZoneGeometry::ellipse, ratio);
        DEBUG_EXPECT_FLOAT_EQ(d_rect, 0.0, 1e-12);
        DEBUG_EXPECT_FLOAT_EQ(d_ell, 0.0, 1e-12);
    }
    std::cout << "[safety] inside-box distance == 0 (rect & ellipse)" << std::endl;
}

// ── 4) 椭圆横向半轴 max 修复点：250×250 框 + 100 px margin ⇒ a = 125（不是 112.5） ─
DEBUG_TEST(postprocess_safety, ellipse_axis_max_fix) {
    const std::array<double, 4> box{100.0, 100.0, 350.0, 350.0};  // 250×250，中心 (225,225)
    const double margin = 100.0;
    const double ratio = 0.5;
    // 框右边界中点（在框内）⇒ 0（短路层）
    DEBUG_EXPECT_FLOAT_EQ(
        pp::zone_distance(350.0, 225.0, box, margin, pp::ZoneGeometry::ellipse, ratio),
        0.0, 1e-9);
    // 框外 1 px：a = max(125, (125+100)*0.5=112.5) = 125 ⇒ 距离 ≈ 1，而不是 13.5
    const double d1 = pp::zone_distance(351.0, 225.0, box, margin,
                                        pp::ZoneGeometry::ellipse, ratio);
    DEBUG_EXPECT_FLOAT_EQ(d1, 1.0, 1e-6);
    DEBUG_EXPECT_TRUE(d1 < 13.0);  // 修复前（a=112.5）会是 13.5 px
    // 纵轴距离同样从框半轴 + margin 起算：b = 125+100 = 225
    const double d2 = pp::zone_distance(225.0, 451.0, box, margin,
                                        pp::ZoneGeometry::ellipse, ratio);
    DEBUG_EXPECT_FLOAT_EQ(d2, 1.0, 1e-6);
    // rect 几何对照：外扩 100 ⇒ 右边界 450，451 距 1
    DEBUG_EXPECT_FLOAT_EQ(
        pp::zone_distance(451.0, 225.0, box, margin, pp::ZoneGeometry::rect, ratio), 1.0,
        1e-12);
    DEBUG_EXPECT_FLOAT_EQ(
        pp::zone_distance(450.0, 225.0, box, margin, pp::ZoneGeometry::rect, ratio), 0.0,
        1e-12);
    std::cout << "[safety] ellipse axis max fix: d(351)= " << d1 << std::endl;
}

// ── 5) d 与 in_zone 各取全局最小、允许来自不同框（D1 修复点） ───────────────
DEBUG_TEST(postprocess_safety, d_and_in_zone_global_min) {
    const pp::PostprocessConfig cfg = pp::default_postprocess_config();  // margin 100 px, rect
    const std::array<double, 2> kp{10.0, 10.0};
    // box A：最近点 (190,10) ⇒ d_box = 180；安全区距离 = 80
    // box B：最近点 (140,140) ⇒ d_box = 183.85；安全区距离 = 42.43（更小）
    const std::vector<std::array<double, 4>> boxes{
        std::array<double, 4>{190.0, 5.0, 400.0, 100.0},
        std::array<double, 4>{140.0, 140.0, 600.0, 600.0},
    };
    const pp::NearestProtected near = pp::nearest_protected(kp, boxes, cfg);
    DEBUG_EXPECT_EQ(near.index, 0);       // argmin(d_box) = 框 A
    DEBUG_EXPECT_EQ(near.zone_index, 1);  // argmin(d_zone) = 框 B（不同框！）
    DEBUG_EXPECT_TRUE(near.index_differs());
    DEBUG_ASSERT_TRUE(near.d_box_px.has_value());
    DEBUG_EXPECT_FLOAT_EQ(*near.d_box_px, 180.0, 1e-9);
    DEBUG_ASSERT_TRUE(near.d_zone_px.has_value());
    DEBUG_EXPECT_FLOAT_EQ(*near.d_zone_px, std::sqrt(30.0 * 30.0 + 30.0 * 30.0), 1e-9);
    DEBUG_EXPECT_FALSE(near.in_zone);
    // 「d_box 与 d_zone 只差一个 margin」不成立：框 B 上两者差 141.4 ≠ 100
    DEBUG_EXPECT_TRUE(std::abs(*near.d_box_px - *near.d_zone_px - 100.0) > 1.0);

    // 反例 1：单个框 ⇒ 两个下标相同
    const std::vector<std::array<double, 4>> one{boxes[0]};
    const pp::NearestProtected near1 = pp::nearest_protected(kp, one, cfg);
    DEBUG_EXPECT_EQ(near1.index, 0);
    DEBUG_EXPECT_EQ(near1.zone_index, 0);
    DEBUG_EXPECT_FALSE(near1.index_differs());

    // 反例 2：无框 ⇒ index = -1、距离为空、in_zone = false
    const pp::NearestProtected none = pp::nearest_protected(kp, {}, cfg);
    DEBUG_EXPECT_EQ(none.index, -1);
    DEBUG_EXPECT_EQ(none.zone_index, -1);
    DEBUG_EXPECT_FALSE(none.d_box_px.has_value());
    DEBUG_EXPECT_FALSE(none.in_zone);

    // 正例 3：kp 落在某框内 ⇒ in_zone = true、d_box = 0
    const std::array<double, 2> inside{300.0, 300.0};
    const pp::NearestProtected hit = pp::nearest_protected(inside, boxes, cfg);
    DEBUG_EXPECT_TRUE(hit.in_zone);
    DEBUG_ASSERT_TRUE(hit.d_box_px.has_value());
    DEBUG_EXPECT_FLOAT_EQ(*hit.d_box_px, 0.0, 1e-12);

    // 端到端（记录字段）：同样构造下 d_to_asparagus 来自 argmin(d_box)、
    // nearest_asparagus_index 与 nearest_asparagus_zone_index 分开记。
    // 为了让框不被原图边界裁剪，改 mm_per_px = 1.0、margin_mm = 10（margin 10 px）。
    pp::PostprocessConfig ecfg;
    ecfg.offset.mm_per_px = 1.0;
    ecfg.safety_zone.margin_mm = 10.0;
    PredBuilder p(4, 9, 3);
    p.box(0, 94.0, 62.5, 52.0, 35.0);    // 作物 A：(68,45)-(120,80)
    p.box(1, 91.5, 91.5, 57.0, 57.0);    // 作物 B：(63,63)-(120,120)
    p.box(2, 50.0, 50.0, 20.0, 20.0);    // 草：(40,40)-(60,60)
    one_hot(p, 0, 0, 0.90);
    one_hot(p, 1, 0, 0.85);
    one_hot(p, 2, 1, 0.95);
    p.kpt_at(2, 0, 50.0, 50.0, 0.9);
    const auto raw = p.build();
    pp::FrameDocument doc;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), ecfg, doc, "d1-end2end"));
    const pp::Record* grass = find_record(doc, 1, 0);
    DEBUG_ASSERT_TRUE(grass != nullptr);
    DEBUG_EXPECT_EQ(grass->nearest_asparagus_index, 0);
    DEBUG_EXPECT_EQ(grass->nearest_asparagus_zone_index, 1);
    DEBUG_ASSERT_TRUE(grass->d_to_asparagus.has_value());
    DEBUG_EXPECT_FLOAT_EQ(*grass->d_to_asparagus, 18.0, 1e-9);  // 18 px × 1.0 mm/px
    DEBUG_EXPECT_FALSE(has_veto(*grass, pp::VetoReason::overlap_crop));
    std::cout << "[safety] D1: d_from_box=" << near.index << " zone=" << near.zone_index
              << " end2end d_mm=" << *grass->d_to_asparagus
              << " idx=" << grass->nearest_asparagus_index
              << "/" << grass->nearest_asparagus_zone_index << std::endl;
}

// ── 6) allowed_offset 公式 + 负值不截断（§5.3） ────────────────────────────
DEBUG_TEST(postprocess_safety, allowed_offset_formula_negative_not_clamped) {
    const pp::PostprocessConfig cfg = pp::default_postprocess_config();
    // d = 20 mm、kp_conf = 1.0 ⇒ u = 0.2 ⇒ 20 - 0.5 - 10 - 0.2 = 9.3（不小于 min_tol）
    {
        const pp::OffsetResult r =
            pp::allowed_offset_from_distance(20.0, 1.0, cfg);
        DEBUG_ASSERT_TRUE(r.d_mm.has_value());
        DEBUG_EXPECT_FLOAT_EQ(r.u_mm, 0.2, 1e-12);
        DEBUG_EXPECT_FLOAT_EQ(r.allowed_offset, 9.3, 1e-12);
        DEBUG_EXPECT_FALSE(r.below_min_tol);
        DEBUG_EXPECT_FALSE(r.unbounded);
        DEBUG_EXPECT_FLOAT_EQ(r.allowed_offset_clamped, 9.3, 1e-12);
    }
    // d = 11 mm ⇒ 11 - 0.5 - 10 - 0.2 = 0.3 < min_tol 1.0 ⇒ below；clamped = max(0.3,1.0)
    {
        const pp::OffsetResult r =
            pp::allowed_offset_from_distance(11.0, 1.0, cfg);
        DEBUG_EXPECT_FLOAT_EQ(r.allowed_offset, 0.3, 1e-12);
        DEBUG_EXPECT_TRUE(r.below_min_tol);
        DEBUG_EXPECT_FLOAT_EQ(r.allowed_offset_clamped, 1.0, 1e-12);
        DEBUG_EXPECT_TRUE(r.action == pp::BelowMinTolAction::veto);
    }
    // d = 9 mm ⇒ -1.7：**负值不截断**（截断会让 below_min_tol 永假）
    {
        const pp::OffsetResult r =
            pp::allowed_offset_from_distance(9.0, 1.0, cfg);
        DEBUG_EXPECT_TRUE(r.allowed_offset < 0.0);
        DEBUG_EXPECT_FLOAT_EQ(r.allowed_offset, -1.7, 1e-12);
        DEBUG_EXPECT_TRUE(r.below_min_tol);
        DEBUG_EXPECT_FLOAT_EQ(r.allowed_offset_clamped, 1.0, 1e-12);
    }
    // d 很大 ⇒ 上限 max_offset（30）
    {
        const pp::OffsetResult r =
            pp::allowed_offset_from_distance(200.0, 1.0, cfg);
        DEBUG_EXPECT_FLOAT_EQ(r.allowed_offset, 30.0, 1e-12);
        DEBUG_EXPECT_FALSE(r.below_min_tol);
    }
    // 本帧无保护区作物框 ⇒ 取上限且 unbounded = true（不是「一个大距离」冒充）
    {
        const pp::OffsetResult r =
            pp::allowed_offset_from_distance(std::nullopt, 0.5, cfg);
        DEBUG_EXPECT_TRUE(r.unbounded);
        DEBUG_EXPECT_FLOAT_EQ(r.allowed_offset, 30.0, 1e-12);
        DEBUG_EXPECT_FALSE(r.d_mm.has_value());
    }
    std::cout << "[safety] allowed_offset formula ok" << std::endl;
}

// ── 7) u 分段线性（锚点边界、中点、越界钳制、恒 > 0） ──────────────────────
DEBUG_TEST(postprocess_safety, uncertainty_piecewise_linear) {
    const pp::PostprocessConfig cfg = pp::default_postprocess_config();
    const auto& a = cfg.offset.u_conf_anchors;
    const auto& u = cfg.offset.u_mm_at_anchors;
    // 锚点本身
    const double expect_at_anchor[7] = {8.0, 5.0, 3.5, 2.5, 1.5, 0.6, 0.2};
    for (int i = 0; i < 7; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(a[static_cast<std::size_t>(i)], a, u),
                              expect_at_anchor[i], 1e-12);
    }
    // 锚点之间线性插值
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(0.15, a, u), 6.5, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(0.4, a, u), 4.25, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(0.575, a, u), 3.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(0.7, a, u), 2.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(0.825, a, u), 1.05, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(0.95, a, u), 0.4, 1e-12);
    // 越界钳制（不外推：外推会让 kp_conf→1 时 u 变负）
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(-0.5, a, u), 8.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(0.0, a, u), 8.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ(pp::uncertainty_from_conf(1.5, a, u), 0.2, 1e-12);
    // 恒 > 0
    for (double conf = 0.0; conf <= 1.0; conf += 0.05) {
        DEBUG_EXPECT_TRUE(pp::uncertainty_from_conf(conf, a, u) > 0.0);
    }
    std::cout << "[safety] u piecewise linear ok" << std::endl;
}

// ── 8) allowed_offset < min_tol：veto 分支（缺省）独立用例 ─────────────────
DEBUG_TEST(postprocess_safety, below_min_tol_veto_branch) {
    PredBuilder p(4, 9, 2);
    p.box(0, 260.0, 50.0, 100.0, 100.0);  // 作物：(210,0)-(310,100)
    p.box(1, 50.0, 50.0, 100.0, 100.0);   // 草：(0,0)-(100,100)，kp 在右边界
    one_hot(p, 0, 0, 0.95);
    one_hot(p, 1, 1, 0.95);
    p.kpt_at(1, 0, 100.0, 50.0, 0.9);     // d = 110 px = 11 mm ⇒ allowed = -0.1
    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;  // below_min_tol_action = veto
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "veto-branch"));
    const pp::Record* grass = find_record(doc, 1, 0);
    DEBUG_ASSERT_TRUE(grass != nullptr);
    DEBUG_ASSERT_TRUE(grass->d_to_asparagus.has_value());
    DEBUG_EXPECT_FLOAT_EQ(*grass->d_to_asparagus, 11.0, 1e-9);
    DEBUG_ASSERT_TRUE(grass->allowed_offset.has_value());
    DEBUG_EXPECT_TRUE(*grass->allowed_offset < cfg.offset.min_tol_mm);
    DEBUG_EXPECT_FALSE(grass->risk_flag.has_value());  // veto 分支不置 risk_flag
    DEBUG_EXPECT_TRUE(has_veto(*grass, pp::VetoReason::too_close));
    DEBUG_EXPECT_FALSE(grass->vision_pass);
    DEBUG_EXPECT_EQ(grass->priority, -2);
    std::cout << "[safety] below_min_tol veto: allowed=" << *grass->allowed_offset
              << " veto=" << grass->veto_reason_string() << std::endl;
}

// ── 9) allowed_offset < min_tol：high_risk 分支独立用例 ────────────────────
DEBUG_TEST(postprocess_safety, below_min_tol_high_risk_branch) {
    PredBuilder p(4, 9, 2);
    p.box(0, 260.0, 50.0, 100.0, 100.0);
    p.box(1, 50.0, 50.0, 100.0, 100.0);
    one_hot(p, 0, 0, 0.95);
    one_hot(p, 1, 1, 0.95);
    p.kpt_at(1, 0, 100.0, 50.0, 0.9);
    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    cfg.offset.below_min_tol_action = pp::BelowMinTolAction::high_risk;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "highrisk-branch"));
    const pp::Record* grass = find_record(doc, 1, 0);
    DEBUG_ASSERT_TRUE(grass != nullptr);
    DEBUG_ASSERT_TRUE(grass->allowed_offset.has_value());
    DEBUG_EXPECT_TRUE(*grass->allowed_offset < cfg.offset.min_tol_mm);
    DEBUG_EXPECT_FALSE(has_veto(*grass, pp::VetoReason::too_close));  // 不放 veto
    DEBUG_ASSERT_TRUE(grass->risk_flag.has_value());
    DEBUG_EXPECT_STREQ(grass->risk_flag->c_str(), pp::kRiskFlagBelowMinTol);
    DEBUG_EXPECT_TRUE(grass->vision_pass);       // 无 veto ⇒ 第一层门控放行
    // ★ T6 第二阶段期望变更（原期望 0）：第 6 步现在会参与时序。单帧调用 ⇒ 单帧模式 +
    //   single_frame_policy=exempt ⇒ 记录带 temporal_single_frame_exempt，第 7 步按
    //   Python postprocess.py:781-784 施加 `priority = max(priority, floor)`，**对
    //   priority > -1 的每一档都生效**（high_risk 的 0 档也在此列）⇒ 0 被抬到 floor=2。
    DEBUG_EXPECT_EQ(grass->priority, 2);
    DEBUG_EXPECT_GE(grass->priority,
                    static_cast<int>(cfg.temporal.single_frame_priority_floor));
    DEBUG_EXPECT_EQ(grass->temporal_exemptions.size(), static_cast<std::size_t>(1));
    std::cout << "[safety] below_min_tol high_risk: flag=" << *grass->risk_flag
              << " priority=" << grass->priority << std::endl;
}

// ── 10) 几何/算术可复现 ────────────────────────────────────────────────────
DEBUG_TEST(postprocess_safety, geometry_reproducible) {
    const pp::PostprocessConfig cfg = pp::default_postprocess_config();
    const std::array<double, 4> box{10.0, 20.0, 210.0, 260.0};
    for (auto geom : {pp::ZoneGeometry::rect, pp::ZoneGeometry::ellipse}) {
        const double d0 = pp::zone_distance(400.0, 400.0, box, 100.0, geom, 0.5);
        const double d1 = pp::zone_distance(400.0, 400.0, box, 100.0, geom, 0.5);
        DEBUG_EXPECT_TRUE(d0 == d1);  // 位级可复现（固定扫描/迭代次数）
    }
    const auto o0 = pp::allowed_offset_from_distance(13.0, 0.42, cfg);
    const auto o1 = pp::allowed_offset_from_distance(13.0, 0.42, cfg);
    DEBUG_EXPECT_TRUE(o0.allowed_offset == o1.allowed_offset);
    DEBUG_EXPECT_TRUE(o0.u_mm == o1.u_mm);
    const std::array<double, 2> kp{55.5, 66.25};
    const std::vector<std::array<double, 4>> boxes{{100.0, 100.0, 200.0, 200.0}};
    const auto n0 = pp::nearest_protected(kp, boxes, cfg);
    const auto n1 = pp::nearest_protected(kp, boxes, cfg);
    DEBUG_EXPECT_TRUE(n0.d_box_px == n1.d_box_px);
    DEBUG_EXPECT_EQ(n0.index, n1.index);
    std::cout << "[safety] reproducible ok" << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

// test_postprocess_decode.cpp - V3 T6 无状态解码（第 1-3 步）用例
//
// 覆盖（对应方案 §6 T6 与质量门）：
//   - NMS 四个维度正反例：conf 阈值 / IoU 抑制 / max_det / class_agnostic；
//   - 类别条件 gather：按检测类别取本类那一个 slot；作物类结构上无 kpt 通道；
//   - 框滤三布尔分开记（kp_in_box / kp_in_other_box / kp_in_protected_box，D3 语义）
//     与 box_tolerance_px 容差边界；
//   - low_kp_conf 只作用于草种本 slot；
//   - ★ T5 残留③：杂草多实例同帧的**实例级**断言（3 个草种 4 个实例，跨种串通道计数 0）；
//   - 解码可复现（同输入同输出，JSON 字节相等）。

#include "debug/test.hpp"

#include "postprocess_test_utils.h"

namespace {
using pp_test::builtin_chain;
using pp_test::find_by_anchor;
using pp_test::find_record;
using pp_test::has_veto;
using pp_test::meta_of;
using pp_test::one_hot;
using pp_test::PredBuilder;
using pp_test::real_spec;
using pp_test::run_full;
}  // namespace

namespace pp = pp_test::pp;

// ── 1) NMS conf 阈值：严格大于门槛才存活（0.30 留、0.25 恰等门槛不留、0.24 不留） ─
DEBUG_TEST(postprocess_decode, nms_conf_threshold) {
    PredBuilder p(4, 9, 3);
    p.box(0, 50, 50, 40, 40);
    p.box(1, 150, 50, 40, 40);
    p.box(2, 250, 50, 40, 40);
    one_hot(p, 0, 1, 0.30);
    one_hot(p, 1, 1, 0.25);  // 恰好等于 conf_threshold ⇒ 不留（严格大于）
    one_hot(p, 2, 1, 0.24);
    pp::PostprocessConfig cfg;
    const auto raw = p.build();
    auto binding = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(binding.ok());

    const auto s0 = pp::nms_per_class(raw, binding.value(), cfg.nms);
    DEBUG_EXPECT_EQ(s0.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(s0[0].anchor, std::int64_t{0});

    // 反例：把门槛降到 0.24 以下 ⇒ 三个 anchor 全部存活
    cfg.nms.conf_threshold = 0.2;
    const auto s1 = pp::nms_per_class(raw, binding.value(), cfg.nms);
    DEBUG_EXPECT_EQ(s1.size(), static_cast<std::size_t>(3));
    std::cout << "[decode] nms conf: keep=" << s0.size() << " relaxed=" << s1.size()
              << std::endl;
}

// ── 2) NMS IoU 抑制：IoU=0.6 的重复框在 0.7 门槛下保留、在 0.5 门槛下被抑制 ────
DEBUG_TEST(postprocess_decode, nms_iou_suppression) {
    PredBuilder p(4, 9, 2);
    // 两个 100×100 框，横向错开 25 px ⇒ 交 75×100=7500、并 12500 ⇒ IoU = 0.6
    p.box(0, 50, 50, 100, 100);
    p.box(1, 75, 50, 100, 100);
    one_hot(p, 0, 1, 0.90);
    one_hot(p, 1, 1, 0.80);
    const auto raw = p.build();
    auto binding = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(binding.ok());

    pp::PostprocessConfig cfg;
    const auto s_default = pp::nms_per_class(raw, binding.value(), cfg.nms);
    DEBUG_EXPECT_EQ(s_default.size(), static_cast<std::size_t>(2));  // 0.6 <= 0.7 不抑制

    cfg.nms.iou_threshold = 0.5;
    const auto s_tight = pp::nms_per_class(raw, binding.value(), cfg.nms);
    DEBUG_EXPECT_EQ(s_tight.size(), static_cast<std::size_t>(1));  // 0.6 > 0.5 抑制
    DEBUG_EXPECT_EQ(s_tight[0].anchor, std::int64_t{0});           // 保留高分框
    std::cout << "[decode] nms iou: default=" << s_default.size()
              << " tight=" << s_tight.size() << std::endl;
}

// ── 3) NMS max_det：0 = 不限；>0 = 每类上限（正反例） ───────────────────────
DEBUG_TEST(postprocess_decode, nms_max_det) {
    PredBuilder p(4, 9, 3);
    p.box(0, 50, 50, 20, 20);
    p.box(1, 150, 50, 20, 20);
    p.box(2, 250, 50, 20, 20);
    one_hot(p, 0, 1, 0.90);
    one_hot(p, 1, 1, 0.80);
    one_hot(p, 2, 1, 0.70);
    const auto raw = p.build();
    auto binding = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(binding.ok());

    pp::PostprocessConfig cfg;
    cfg.nms.max_det = 2;
    const auto s2 = pp::nms_per_class(raw, binding.value(), cfg.nms);
    DEBUG_EXPECT_EQ(s2.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(s2[0].anchor, std::int64_t{0});
    DEBUG_EXPECT_EQ(s2[1].anchor, std::int64_t{1});

    cfg.nms.max_det = 0;  // 0 = 不限
    const auto s_all = pp::nms_per_class(raw, binding.value(), cfg.nms);
    DEBUG_EXPECT_EQ(s_all.size(), static_cast<std::size_t>(3));
    std::cout << "[decode] nms max_det: cap2=" << s2.size()
              << " unlimited=" << s_all.size() << std::endl;
}

// ── 4) NMS class_agnostic：false = 按类独立；true = 跨类抑制（每 anchor 只留最优类） ─
DEBUG_TEST(postprocess_decode, nms_class_agnostic_switch) {
    PredBuilder p(4, 9, 2);
    p.box(0, 50, 50, 40, 40);
    p.box(1, 300, 300, 40, 40);
    // anchor0：class0=0.90 / class1=0.85（同一 anchor 两类都过门槛）；anchor1：class0=0.80
    p.cls(0, 0, 0.90);
    p.cls(0, 1, 0.85);
    p.cls(0, 2, 0.05);
    p.cls(0, 3, 0.05);
    p.cls(1, 0, 0.80);
    p.cls(1, 1, 0.05);
    p.cls(1, 2, 0.05);
    p.cls(1, 3, 0.05);
    const auto raw = p.build();
    auto binding = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(binding.ok());

    pp::PostprocessConfig cfg;
    cfg.nms.class_agnostic = false;
    const auto s_per = pp::nms_per_class(raw, binding.value(), cfg.nms);
    DEBUG_EXPECT_EQ(s_per.size(), static_cast<std::size_t>(3));  // 0/c0、1/c0、0/c1

    cfg.nms.class_agnostic = true;
    const auto s_agn = pp::nms_per_class(raw, binding.value(), cfg.nms);
    DEBUG_EXPECT_EQ(s_agn.size(), static_cast<std::size_t>(2));  // 每 anchor 只留最优类
    std::cout << "[decode] nms class_agnostic: per=" << s_per.size()
              << " agnostic=" << s_agn.size() << std::endl;
}

// ── 5) 类别条件 gather：每个实例取自己类别的 slot，不串通道 ────────────────
DEBUG_TEST(postprocess_decode, class_gather_uses_own_slot) {
    PredBuilder p(4, 9, 2);
    p.box(0, 50, 50, 100, 100);    // grass_a
    p.box(1, 350, 350, 100, 100);  // grass_b
    one_hot(p, 0, 1, 0.90);
    one_hot(p, 1, 2, 0.90);
    // 本类 slot：grass_a → 通道 0..2；grass_b → 通道 3..5
    p.kpt_at(0, 0, 10.0, 20.0, 0.9);
    p.kpt_at(1, 3, 300.0, 400.0, 0.8);
    // 反证：把别的草种 slot 写进明显在框外的值（若串通道，kp_out_of_box 必触发）
    p.kpt_at(0, 3, 520.0, 520.0, 0.99);
    p.kpt_at(1, 0, 520.0, 520.0, 0.99);

    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "gather"));
    DEBUG_EXPECT_EQ(doc.records.size(), static_cast<std::size_t>(2));

    const pp::Record* a = find_record(doc, 1, 0);
    const pp::Record* b = find_record(doc, 2, 0);
    DEBUG_ASSERT_TRUE(a != nullptr);
    DEBUG_ASSERT_TRUE(b != nullptr);
    DEBUG_ASSERT_TRUE(a->kp.has_value());
    DEBUG_ASSERT_TRUE(b->kp.has_value());
    DEBUG_EXPECT_FLOAT_EQ((*a->kp)[0], 10.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ((*a->kp)[1], 20.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ((*b->kp)[0], 300.0, 1e-12);
    DEBUG_EXPECT_FLOAT_EQ((*b->kp)[1], 400.0, 1e-12);
    DEBUG_EXPECT_EQ(a->kp_slot.value_or(-1), 0);
    DEBUG_EXPECT_EQ(b->kp_slot.value_or(-1), 1);
    DEBUG_EXPECT_FALSE(has_veto(*a, pp::VetoReason::kp_out_of_box));
    DEBUG_EXPECT_FALSE(has_veto(*b, pp::VetoReason::kp_out_of_box));
    std::cout << "[decode] gather: a=(" << (*a->kp)[0] << "," << (*a->kp)[1]
              << ") slot=" << a->kp_slot.value_or(-1) << " b=(" << (*b->kp)[0] << ","
              << (*b->kp)[1] << ") slot=" << b->kp_slot.value_or(-1) << std::endl;
}

// ── 6) 作物类结构上无 kpt 通道：kpt 段写了值也不产出关键点 ──────────────────
DEBUG_TEST(postprocess_decode, crop_never_gathers_keypoint) {
    auto binding = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(binding.ok());
    const auto* crop = binding.value().class_of(0);
    DEBUG_ASSERT_TRUE(crop != nullptr);
    DEBUG_EXPECT_FALSE(crop->has_keypoints);
    DEBUG_EXPECT_EQ(crop->kpt_channels, std::int64_t{0});
    DEBUG_EXPECT_EQ(crop->slot, std::int64_t{-1});

    PredBuilder p(4, 9, 1);
    p.box(0, 300, 300, 100, 100);
    one_hot(p, 0, 0, 0.95);
    // 结构防线：即使 kpt 段被写入看似有效的值，作物类也没有 kpt 通道可 gather
    p.kpt_at(0, 0, 300.0, 300.0, 0.99);

    const auto raw = p.build();
    const auto kp = pp::gather_keypoint(raw, binding.value(), 0, 0);
    DEBUG_EXPECT_FALSE(kp.has_value());

    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "crop"));
    DEBUG_ASSERT_EQ(doc.records.size(), static_cast<std::size_t>(1));
    const pp::Record& r = doc.records[0];
    DEBUG_EXPECT_FALSE(r.is_target);
    DEBUG_EXPECT_FALSE(r.kp.has_value());
    DEBUG_EXPECT_FALSE(r.kp_conf.has_value());
    DEBUG_EXPECT_FALSE(r.kp_slot.has_value());
    std::cout << "[decode] crop no-kp: is_target=" << r.is_target
              << " kp_set=" << r.kp.has_value() << std::endl;
}

// ── 7) 框滤三布尔分开记 + 容差边界（D3 修复语义） ──────────────────────────
DEBUG_TEST(postprocess_decode, box_gate_three_booleans) {
    // 场景 A：kp 同时落在自己框 + 另一株草框里（in_other=true、in_protected=false）
    {
        PredBuilder p(4, 9, 2);
        p.box(0, 50, 50, 100, 100);  // grass_a：(0,0)-(100,100)
        p.box(1, 90, 90, 100, 100);  // grass_b：(40,40)-(140,140) 覆盖 (50,50)
        one_hot(p, 0, 1, 0.90);
        one_hot(p, 1, 2, 0.90);
        p.kpt_at(0, 0, 50.0, 50.0, 0.9);
        p.kpt_at(1, 3, 120.0, 120.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        pp::PostprocessConfig cfg;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "boxA"));
        const pp::Record* a = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(a != nullptr);
        DEBUG_EXPECT_TRUE(a->kp_in_box.value_or(false));
        DEBUG_EXPECT_TRUE(a->kp_in_other_box.value_or(false));
        DEBUG_EXPECT_FALSE(a->kp_in_protected_box.value_or(true));
        DEBUG_EXPECT_FALSE(has_veto(*a, pp::VetoReason::kp_out_of_box));
    }
    // 场景 B：kp 落在作物框里 ⇒ in_protected=true、in_other=false
    {
        PredBuilder p(4, 9, 2);
        p.box(0, 300, 300, 40, 40);  // grass_a：(280,280)-(320,320)
        p.box(1, 300, 300, 20, 20);  // asparagus：(290,290)-(310,310) 覆盖 kp (300,300)
        one_hot(p, 0, 1, 0.90);
        one_hot(p, 1, 0, 0.95);
        p.kpt_at(0, 0, 300.0, 300.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        pp::PostprocessConfig cfg;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "boxB"));
        const pp::Record* a = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(a != nullptr);
        DEBUG_EXPECT_TRUE(a->kp_in_box.value_or(false));
        DEBUG_EXPECT_FALSE(a->kp_in_other_box.value_or(true));
        DEBUG_EXPECT_TRUE(a->kp_in_protected_box.value_or(false));
        // 落到作物框里必然同时被第 4 步 overlap 判据拦下（六类 veto）
        DEBUG_EXPECT_TRUE(has_veto(*a, pp::VetoReason::overlap_crop));
    }
    // 场景 C：容差边界 —— 超出自己框 3.9 px 算框内、4.1 px 算框外
    {
        PredBuilder p(4, 9, 2);
        p.box(0, 50, 50, 100, 100);  // grass_a：(0,0)-(100,100)
        p.box(1, 450, 450, 40, 40);  // grass_b：远处，不覆盖
        one_hot(p, 0, 1, 0.90);
        one_hot(p, 1, 2, 0.90);
        p.kpt_at(0, 0, 103.9, 50.0, 0.9);
        p.kpt_at(1, 3, 450.0, 450.0, 0.9);
        const auto raw = p.build();
        pp::FrameDocument doc;
        pp::PostprocessConfig cfg;
        DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "boxC-inside"));
        const pp::Record* a = find_record(doc, 1, 0);
        DEBUG_ASSERT_TRUE(a != nullptr);
        DEBUG_EXPECT_TRUE(a->kp_in_box.value_or(false));
        DEBUG_EXPECT_FALSE(has_veto(*a, pp::VetoReason::kp_out_of_box));

        p.kpt_at(0, 0, 104.1, 50.0, 0.9);
        const auto raw2 = p.build();
        pp::FrameDocument doc2;
        DEBUG_ASSERT_TRUE(run_full(raw2, real_spec(), cfg, doc2, "boxC-outside"));
        const pp::Record* a2 = find_record(doc2, 1, 0);
        DEBUG_ASSERT_TRUE(a2 != nullptr);
        DEBUG_EXPECT_FALSE(a2->kp_in_box.value_or(true));
        DEBUG_EXPECT_TRUE(has_veto(*a2, pp::VetoReason::kp_out_of_box));
    }
    std::cout << "[decode] box gate three booleans ok" << std::endl;
}

// ── 8) low_kp_conf 只作用于草种本 slot（作物没有 kp 通道，天然不参与） ─────
DEBUG_TEST(postprocess_decode, low_kp_conf_only_for_grass_slot) {
    PredBuilder p(4, 9, 3);
    p.box(0, 50, 50, 100, 100);    // grass_a，vis 0.54 < 0.55 ⇒ veto low_kp_conf
    p.box(1, 250, 250, 100, 100);  // grass_b，vis 0.56 ⇒ 不 veto
    p.box(2, 450, 450, 100, 100);  // asparagus（作物，kpt 段写 0.99 也不参与）
    one_hot(p, 0, 1, 0.90);
    one_hot(p, 1, 2, 0.90);
    one_hot(p, 2, 0, 0.95);
    p.kpt_at(0, 0, 50.0, 50.0, 0.54);
    p.kpt_at(1, 3, 250.0, 250.0, 0.56);
    p.kpt_at(2, 0, 450.0, 450.0, 0.99);

    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "lowkp"));
    const pp::Record* a = find_record(doc, 1, 0);
    const pp::Record* b = find_record(doc, 2, 0);
    const pp::Record* c = find_record(doc, 0, 0);
    DEBUG_ASSERT_TRUE(a != nullptr);
    DEBUG_ASSERT_TRUE(b != nullptr);
    DEBUG_ASSERT_TRUE(c != nullptr);
    DEBUG_ASSERT_TRUE(a->kp_conf.has_value());
    DEBUG_EXPECT_FLOAT_EQ(*a->kp_conf, 0.54, 1e-12);
    DEBUG_EXPECT_TRUE(has_veto(*a, pp::VetoReason::low_kp_conf));
    DEBUG_EXPECT_FALSE(has_veto(*b, pp::VetoReason::low_kp_conf));
    DEBUG_EXPECT_FALSE(c->kp.has_value());
    DEBUG_EXPECT_FALSE(c->is_target);
    std::cout << "[decode] low_kp_conf: a=" << a->veto_reason_string()
              << " b_veto=" << b->veto_reason_string() << std::endl;
}

// ── 9) ★ T5 残留③：杂草多实例同帧的实例级断言（跨种串通道计数 == 0） ────────
DEBUG_TEST(postprocess_decode, grass_multi_instance_same_frame_isolation) {
    // 4 个草实例跨 3 个草种（grass_a 两个实例、grass_b、grass_c）+ 1 个芦笋（远处）
    // 每个实例的本类 slot 写入「只在本实例框内」的值；其他 slot 写入远处值 ——
    // 一旦按检测类别 gather 出错（拿别的草种的点），kp 必然落到自己的框外。
    struct Instance {
        std::int64_t anchor;
        std::int64_t class_id;
        std::int64_t kpt_channel;
        double cx, cy;
        double kx, ky;
        int expect_slot;
    };
    const std::vector<Instance> inst = {
        {0, 1, 0, 80.0, 80.0, 60.0, 70.0, 0},      // grass_a #1
        {1, 1, 0, 200.0, 80.0, 180.0, 95.0, 0},    // grass_a #2
        {2, 2, 3, 320.0, 200.0, 300.0, 215.0, 1},  // grass_b
        {3, 3, 6, 480.0, 300.0, 460.0, 315.0, 2},  // grass_c
    };
    PredBuilder p(4, 9, 5);
    for (const auto& it : inst) {
        p.box(it.anchor, it.cx, it.cy, 80, 80);
        one_hot(p, it.anchor, it.class_id, 0.90);
        p.kpt_at(it.anchor, it.kpt_channel, it.kx, it.ky, 0.9);
        // 其他草种 slot 一律写远处值（串通道即出框）
        for (std::int64_t ch : {std::int64_t{0}, std::int64_t{3}, std::int64_t{6}}) {
            if (ch == it.kpt_channel) continue;
            p.kpt_at(it.anchor, ch, 600.0, 600.0, 0.95);
        }
    }
    // asparagus 远在右下角，不与任何草实例的安全区相交
    p.box(4, 600, 600, 60, 60);
    one_hot(p, 4, 0, 0.95);

    const auto raw = p.build();
    pp::FrameDocument doc;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc, "multi"));
    // 记录数 == 实例数（4 草 + 1 芦笋证据）
    DEBUG_EXPECT_EQ(doc.records.size(), static_cast<std::size_t>(5));

    int grass_records = 0;
    int cross_channel_hits = 0;
    int kp_out_of_box = 0;
    for (const auto& it : inst) {
        const pp::Record* r = find_by_anchor(doc, static_cast<int>(it.anchor));
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_ASSERT_TRUE(r->kp.has_value());
        ++grass_records;
        // 每个实例的 kp 必须来自自己的 slot
        DEBUG_EXPECT_FLOAT_EQ((*r->kp)[0], it.kx, 1e-9);
        DEBUG_EXPECT_FLOAT_EQ((*r->kp)[1], it.ky, 1e-9);
        DEBUG_EXPECT_EQ(r->kp_slot.value_or(-1), it.expect_slot);
        // 每个实例的 kp 必须落在自己的框内（否则说明 gather 串了通道）
        DEBUG_EXPECT_TRUE(r->kp_in_box.value_or(false));
        if (!r->kp_in_box.value_or(false)) ++kp_out_of_box;
        const double x = (*r->kp)[0], y = (*r->kp)[1];
        const bool in_own = (it.cx - 40.0) <= x && x <= (it.cx + 40.0) &&
                            (it.cy - 40.0) <= y && y <= (it.cy + 40.0);
        if (!in_own) ++cross_channel_hits;
    }
    DEBUG_EXPECT_EQ(grass_records, 4);
    DEBUG_EXPECT_EQ(cross_channel_hits, 0);
    DEBUG_EXPECT_EQ(kp_out_of_box, 0);

    // 芦笋记录：结构上没有关键点（与 kpt 段被写值无关）
    const pp::Record* crop = find_record(doc, 0, 0);
    DEBUG_ASSERT_TRUE(crop != nullptr);
    DEBUG_EXPECT_FALSE(crop->kp.has_value());

    // 每个草实例各自 vision_pass（干净数据）且优先级在允许区间
    for (const auto& r : doc.records) {
        if (!r.is_target) continue;
        DEBUG_EXPECT_TRUE(r.vision_pass);
        DEBUG_EXPECT_TRUE(r.priority >= cfg.priority.min_priority &&
                          r.priority <= cfg.priority.max_priority);
        DEBUG_EXPECT_TRUE(r.d_to_asparagus.has_value());
    }
    std::cout << "[decode] multi-instance: grass=" << grass_records
              << " cross_channel=" << cross_channel_hits
              << " records=" << doc.records.size() << std::endl;
}

// ── 10) 解码可复现：同输入两次同输出（含 JSON 字节相等） ───────────────────
DEBUG_TEST(postprocess_decode, decode_is_reproducible) {
    PredBuilder p(4, 9, 3);
    p.box(0, 80, 80, 60, 60);
    p.box(1, 240, 240, 60, 60);
    p.box(2, 600, 600, 60, 60);
    one_hot(p, 0, 1, 0.90);
    one_hot(p, 1, 2, 0.75);
    one_hot(p, 2, 0, 0.95);
    p.kpt_at(0, 0, 70.0, 90.0, 0.8);
    p.kpt_at(1, 3, 230.0, 250.0, 0.7);
    const auto raw = p.build();

    auto b0 = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(b0.ok());
    const auto d0 = pp::decode_detections(raw, b0.value(), pp::PostprocessConfig{}.nms);
    const auto d1 = pp::decode_detections(raw, b0.value(), pp::PostprocessConfig{}.nms);
    DEBUG_EXPECT_EQ(d0.size(), d1.size());
    for (std::size_t i = 0; i < d0.size(); ++i) {
        DEBUG_EXPECT_EQ(d0[i].anchor_index, d1[i].anchor_index);
        DEBUG_EXPECT_EQ(d0[i].class_id, d1[i].class_id);
        for (int k = 0; k < 4; ++k) DEBUG_EXPECT_EQ(d0[i].bbox[k], d1[i].bbox[k]);
    }

    pp::FrameDocument doc0, doc1;
    pp::PostprocessConfig cfg;
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc0, "repro0"));
    DEBUG_ASSERT_TRUE(run_full(raw, real_spec(), cfg, doc1, "repro1"));
    const std::string j0 = pp_test::doc_json(doc0);
    const std::string j1 = pp_test::doc_json(doc1);
    DEBUG_EXPECT_FALSE(j0.empty());
    DEBUG_EXPECT_STREQ(j0.c_str(), j1.c_str());
    std::cout << "[decode] reproducible json bytes=" << j0.size() << std::endl;
}

// ── 11) ★ T13-C C-2：det 子集视图（raw 有 kpt 段、head 无 kpt 通道 ⇒ 只解框） ──
// 该助手是纯结构化的（不改算子数值）：按 decode.h「det 行在前」的既有约定把 values 截到
// (4+nc)*anchors，并把 kpt_channels 归零。这里验证：
//   ① 截断前：det-only head 上 check_raw_prediction 必报 V3P1001（前提成立，才有兜底需求）；
//   ② 截断后：rows()/values 长度 == (4+nc)*anchors、check_raw_prediction 通过（无 V3P1001）；
//   ③ det 段（box/cls 行）逐位等于截断前的前 (4+nc) 行，且解码出的框与 det 段一致；
//   ④ needs_det_only_fallback 的门：只对「raw 有 kpt、head 无 kpt」为真；
//   ⑤ OnceNotice 只放行第一次（demo 靠它保证 WARN 在本运行只出现一次）。
DEBUG_TEST(postprocess_decode, det_subset_view_drops_kpt_segment) {
    const std::int64_t nc = 4;
    const std::int64_t kpt = 9;   // 3 点 × 3
    const std::int64_t anchors = 3;
    PredBuilder p(nc, kpt, anchors);
    p.box(0, 80, 80, 60, 60);
    p.box(1, 240, 240, 60, 60);
    p.box(2, 600, 600, 60, 60);
    one_hot(p, 0, 1, 0.90);
    one_hot(p, 1, 2, 0.75);
    one_hot(p, 2, 0, 0.95);
    p.kpt_at(0, 0, 70.0, 90.0, 0.8);
    p.kpt_at(1, 3, 230.0, 250.0, 0.7);
    p.kpt_at(2, 6, 590.0, 610.0, 0.6);
    const auto raw = p.build();

    // det-only head（kind="det"、class_species 全 -1、无 species ⇒ kpt_channels == 0）
    AI::neural_network::v3::HeadSpec det_spec;
    det_spec.kind = "det";
    det_spec.branch_node = "head_det";
    det_spec.num_classes = nc;
    det_spec.reg_max = 16;
    det_spec.class_species.assign(static_cast<std::size_t>(nc), -1);  // 无物种 ⇒ 无 kpt 通道
    const auto det_head = pp::make_head_binding(det_spec);
    DEBUG_ASSERT_TRUE(det_head.ok());
    DEBUG_EXPECT_EQ(det_head.value().kpt_channels, std::int64_t{0});

    // ① 前提：raw 带 kpt 段而 head 无 kpt 通道 ⇒ 原本结构上必然被拒（V3P1001）
    DEBUG_EXPECT_TRUE(pp::needs_det_only_fallback(raw, det_head.value()));
    const auto before = pp::check_raw_prediction(raw, det_head.value());
    DEBUG_EXPECT_FALSE(before.ok());
    if (!before.ok()) {
        std::cout << "[decode] det-subset before: " << before.message() << std::endl;
        DEBUG_EXPECT_TRUE(before.message().find("V3P1001") != std::string::npos);
    }

    // ② 截断：kpt_channels=0、values 恰好 (4+nc)*anchors
    const pp::RawPrediction det = pp::det_only_view(raw);
    DEBUG_EXPECT_EQ(det.nc, nc);
    DEBUG_EXPECT_EQ(det.kpt_channels, std::int64_t{0});
    DEBUG_EXPECT_EQ(det.anchors, anchors);
    DEBUG_EXPECT_EQ(det.rows(), std::int64_t{4 + nc});
    DEBUG_EXPECT_EQ(det.values.size(),
                    static_cast<std::size_t>((4 + nc) * anchors));
    // 几何/布局字段原样保留（截断只动 kpt 段）
    DEBUG_EXPECT_FLOAT_EQ(det.letterbox_ratio, raw.letterbox_ratio, 1e-12);
    DEBUG_EXPECT_EQ(det.image_hw[0], raw.image_hw[0]);
    DEBUG_EXPECT_EQ(det.image_hw[1], raw.image_hw[1]);
    DEBUG_EXPECT_FALSE(pp::needs_det_only_fallback(det, det_head.value()));
    const auto after = pp::check_raw_prediction(det, det_head.value());
    DEBUG_ASSERT_TRUE(after.ok());

    // ③ det 段逐位一致（box 与类别分数都取截断前的前 (4+nc) 行）
    int mismatched = 0;
    for (std::int64_t row = 0; row < 4 + nc; ++row) {
        for (std::int64_t a = 0; a < anchors; ++a) {
            if (det.values[static_cast<std::size_t>(row * anchors + a)] !=
                raw.values[static_cast<std::size_t>(row * anchors + a)]) {
                ++mismatched;
            }
        }
    }
    DEBUG_EXPECT_EQ(mismatched, 0);

    // 用 det 子集视图解码：框与「直接按 det 段解」一致、且不带任何关键点
    const auto d_det = pp::decode_detections(det, det_head.value(),
                                             pp::PostprocessConfig{}.nms);
    const auto d_raw_det = pp::decode_detections(
        pp::det_only_view(raw), det_head.value(), pp::PostprocessConfig{}.nms);
    DEBUG_EXPECT_EQ(d_det.size(), d_raw_det.size());
    DEBUG_EXPECT_EQ(d_det.size(), static_cast<std::size_t>(3));
    for (std::size_t i = 0; i < d_det.size() && i < d_raw_det.size(); ++i) {
        DEBUG_EXPECT_EQ(d_det[i].anchor_index, d_raw_det[i].anchor_index);
        for (int k = 0; k < 4; ++k) DEBUG_EXPECT_EQ(d_det[i].bbox[k], d_raw_det[i].bbox[k]);
    }
    // Detection 结构本身不含关键点字段（det-only 解码的结构性保证），无需逐条断言

    // ④ 门的反例：正常多任务 head（kpt 通道 9）不触发兜底；det raw 也不触发
    const auto kpt_head = pp::make_head_binding(real_spec());
    DEBUG_ASSERT_TRUE(kpt_head.ok());
    DEBUG_EXPECT_FALSE(pp::needs_det_only_fallback(raw, kpt_head.value()));
    PredBuilder pd(nc, 0, anchors);
    pd.box(0, 80, 80, 60, 60);
    const auto raw_det = pd.build();
    DEBUG_EXPECT_FALSE(pp::needs_det_only_fallback(raw_det, det_head.value()));

    // ⑤ 提示门：第一次 true，之后 false；reset 后可再放行一次
    pp::OnceNotice notice;
    DEBUG_EXPECT_TRUE(notice.first());
    DEBUG_EXPECT_FALSE(notice.first());
    DEBUG_EXPECT_FALSE(notice.first());
    notice.reset();
    DEBUG_EXPECT_TRUE(notice.first());
    std::cout << "[decode] det-subset: raw_rows=" << raw.rows()
              << " det_rows=" << det.rows()
              << " det_values=" << det.values.size() << " mismatched=" << mismatched
              << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

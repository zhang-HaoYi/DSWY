// test_postprocess_temporal.cpp - V3 T6 第二阶段：时序状态处理器 / 状态生命周期 / 并发契约
//
// 覆盖（对应方案 §6 T6 质量门与 T6 第二阶段交付清单）：
//   1) window=2 连续稳定入候选 与 单帧闪光被 veto temporal_unstable（正反，端到端可达）；
//   2) 单帧 exempt 语义（frames_seen=1 + 豁免标记 + floor=2 + 无 temporal_unstable +
//      priority 方向：原本 1 档的记录被抬到 2 档）；veto / error 两档策略可配可走；
//   3) 两 stream 交错输入互不污染；reset 无残留（计数/轨迹/内存断言）；destroy/clear_all；
//   4) 多帧在途按 ordered 推进结果确定（与逐帧串行逐字段一致）；
//   5) 乱序帧计数 +1 且状态不推进；丢帧计数 + 连续计数重置；
//   6) 关联门限两条各自的反例（距离够但 IoU 不够 / IoU 够但距离超限）；
//   7) 无状态处理器多线程并行结果一致；有状态处理器同 stream 冲突被检测且计数 +1；
//   8) stateful 处理器缺 store ⇒ 确定性错误码（V3P1008 / V3P1009 正反）；
//   9) 活跃轨迹数有界（内存断言）与 T11 stats 的计数合同（字段名固定）。
//
// 语义真源：Python src/temporal.py + src/postprocess.py 第 6/7 步（见 stream_state.h 注释）。

#include "debug/test.hpp"

#include "postprocess_test_utils.h"

#include <array>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace pp = pp_test::pp;

namespace {

// 单草帧：框 80×80 居中 (cx,cy)，关键点 (kx,ky)。
// cls 只取 1/2/3（grass_a/b/c）：real_spec 的 slot 顺序 ⇒ kpt 通道 = (cls-1)*3。
pp::RawPrediction grass_frame(double cx, double cy, double kx, double ky,
                             std::int64_t cls = 1) {
    pp_test::PredBuilder p(4, 9, 1);
    p.box(0, cx, cy, 80, 80);
    pp_test::one_hot(p, 0, cls, 0.90);
    p.kpt_at(0, (cls - 1) * 3, kx, ky, 0.9);
    return p.build();
}

// 手动构造一条草种候选记录（直接测 store 的 advance 用）
pp::Record grass_record(double cx, double cy, double kx, double ky, int anchor = 0) {
    pp::Record r;
    r.frame_id = "f";
    r.class_id = 1;
    r.class_name = "grass_a";
    r.class_conf = 0.9;
    r.bbox = {cx - 40.0, cy - 40.0, cx + 40.0, cy + 40.0};
    r.kp = std::array<double, 2>{kx, ky};
    r.kp_conf = 0.9;
    r.kp_slot = 0;
    r.is_target = true;
    r.raw_index = anchor;
    return r;
}

bool msg_has(const std::string& msg, const char* code) {
    return msg.find(code) != std::string::npos;
}

}  // namespace

// ── 1) window=2：连续 2 帧稳定入候选 vs 单帧闪光被 veto（端到端正反） ────────
DEBUG_TEST(postprocess_temporal, tempo_window_two_stable_vs_flash) {
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;
    const std::string sid = "cam0";
    // 声明 3 帧序列 ⇒ 非单帧模式（sequence_length >= window_frames）
    DEBUG_ASSERT_TRUE(store.create(sid, 3).ok());

    // frame 0：首次出现 ⇒ frames_seen=1 < window=2 ⇒ temporal_unstable（正例）
    pp::FrameDocument d0;
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, sid, grass_frame(100, 100, 100, 100),
                                         pp_test::real_spec(), cfg, d0,
                                         pp_test::meta_of("f0", 0)));
    const pp::Record* r0 = pp_test::find_record(d0, 1);
    DEBUG_ASSERT_TRUE(r0 != nullptr);
    DEBUG_EXPECT_TRUE(pp_test::has_veto(*r0, pp::VetoReason::temporal_unstable));
    DEBUG_EXPECT_STREQ(r0->veto_reason_string().c_str(), "temporal_unstable");
    DEBUG_EXPECT_EQ(r0->temporal_frames_seen, 1);
    DEBUG_EXPECT_TRUE(r0->temporal_exemptions.empty());
    DEBUG_EXPECT_FALSE(r0->vision_pass);
    DEBUG_EXPECT_EQ(r0->priority, -2);  // 有 veto ⇒ -2（不受 floor 影响）
    DEBUG_EXPECT_STREQ(
        d0.diagnostics.at("step6_temporal_consistency.single_frame_mode").c_str(),
        "false");
    DEBUG_EXPECT_STREQ(
        d0.diagnostics.at("step6_temporal_consistency.n_temporal_unstable").c_str(), "1");
    DEBUG_EXPECT_STREQ(
        d0.diagnostics.at("step6_temporal_consistency.n_exempted_single_frame").c_str(),
        "0");

    // frame 1：同一轨迹（kp 移动 2 px <= 门限 5 px，IoU=1）⇒ frames_seen=2 ⇒ 入候选（反例）
    pp::FrameDocument d1;
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, sid, grass_frame(100, 100, 102, 100),
                                         pp_test::real_spec(), cfg, d1,
                                         pp_test::meta_of("f1", 1)));
    const pp::Record* r1 = pp_test::find_record(d1, 1);
    DEBUG_ASSERT_TRUE(r1 != nullptr);
    DEBUG_EXPECT_FALSE(pp_test::has_veto(*r1, pp::VetoReason::temporal_unstable));
    DEBUG_EXPECT_EQ(r1->temporal_frames_seen, 2);
    DEBUG_EXPECT_TRUE(r1->vision_pass);
    DEBUG_EXPECT_STREQ(
        d1.diagnostics.at("step6_temporal_consistency.n_temporal_unstable").c_str(), "0");

    // frame 2：单帧闪光（kp 跳到 130，距离 28 > 门限 5 ⇒ 新轨迹）⇒ frames_seen=1 ⇒ veto
    pp::FrameDocument d2;
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, sid, grass_frame(100, 100, 130, 100),
                                         pp_test::real_spec(), cfg, d2,
                                         pp_test::meta_of("f2", 2)));
    const pp::Record* r2 = pp_test::find_record(d2, 1);
    DEBUG_ASSERT_TRUE(r2 != nullptr);
    DEBUG_EXPECT_TRUE(pp_test::has_veto(*r2, pp::VetoReason::temporal_unstable));
    DEBUG_EXPECT_EQ(r2->temporal_frames_seen, 1);
    DEBUG_EXPECT_FALSE(r2->vision_pass);

    auto c = store.stream_counters(sid);
    DEBUG_ASSERT_TRUE(c.ok());
    DEBUG_EXPECT_EQ(c.value().frames_advanced, std::int64_t{3});
    DEBUG_EXPECT_EQ(c.value().observations, std::int64_t{3});
    DEBUG_EXPECT_EQ(c.value().tracks_created, std::int64_t{2});  // frame0 与 frame2 各一条新轨迹
    DEBUG_EXPECT_EQ(c.value().temporal_unstable, std::int64_t{2});
    DEBUG_EXPECT_EQ(c.value().exempted_single_frame, std::int64_t{0});
    std::cout << "[temporal] window=2: frames_seen=1 veto -> 2 pass -> flash veto" << std::endl;
}

// ── 2) 单帧 exempt：对齐 Python（frames_seen=1 + 豁免标记 + floor 方向） ─────
DEBUG_TEST(postprocess_temporal, tempo_single_frame_exempt_matches_python) {
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;
    const std::string sid = "single";
    // 不调用 create ⇒ 未声明序列长度 ⇒ 单帧模式（对齐 Python tracker=None 的 begin_sequence(1)）
    pp_test::PredBuilder p(4, 9, 2);
    p.box(0, 275, 50, 100, 100);  // 作物：(225,0)-(325,100) ⇒ 与 kp(100,50) 的 d = 125 px
    p.box(1, 50, 50, 100, 100);   // 草：(0,0)-(100,100)，kp 在右边界 (100,50)
    pp_test::one_hot(p, 0, 0, 0.95);
    pp_test::one_hot(p, 1, 1, 0.95);
    p.kpt_at(1, 0, 100.0, 50.0, 0.9);  // kp_conf=0.9 ⇒ u=0.6
    const auto raw = p.build();

    pp::FrameDocument doc;
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, sid, raw, pp_test::real_spec(), cfg, doc,
                                         pp_test::meta_of("f0", 0)));
    const pp::Record* g = pp_test::find_record(doc, 1);
    DEBUG_ASSERT_TRUE(g != nullptr);
    // 几何前提：d=12.5 mm、allowed = 12.5-0.5-10-0.6 = 1.4 mm（1 档 < 2.0，未 too_close）
    DEBUG_ASSERT_TRUE(g->d_to_asparagus.has_value());
    DEBUG_EXPECT_FLOAT_EQ(*g->d_to_asparagus, 12.5, 1e-9);
    DEBUG_ASSERT_TRUE(g->allowed_offset.has_value());
    DEBUG_EXPECT_FLOAT_EQ(*g->allowed_offset, 1.4, 1e-9);
    DEBUG_EXPECT_FALSE(pp_test::has_veto(*g, pp::VetoReason::too_close));

    // ★ 单帧 exempt 四件事：frames_seen=1、豁免标记、无 temporal_unstable、floor=2
    DEBUG_EXPECT_EQ(g->temporal_frames_seen, 1);
    DEBUG_ASSERT_EQ(g->temporal_exemptions.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(g->temporal_exemptions[0].c_str(),
                       pp::kTemporalSingleFrameExempt);
    DEBUG_EXPECT_FALSE(pp_test::has_veto(*g, pp::VetoReason::temporal_unstable));
    DEBUG_EXPECT_TRUE(g->vision_pass);
    DEBUG_EXPECT_EQ(g->priority, 2);

    // priority 方向证明：清掉豁免标记后同一条记录是 1 档 ⇒ floor 把它从 1 抬到 2
    pp::Record without = *g;
    without.temporal_exemptions.clear();
    DEBUG_EXPECT_EQ(pp::grade_priority(without, cfg), 1);
    DEBUG_EXPECT_GT(g->priority, pp::grade_priority(without, cfg));  // 数值更大 = 更不危险

    // 作物证据记录恒不参与时序（Python 同口径：只有 has_kp 的记录进 grass_observations）
    const pp::Record* crop = pp_test::find_record(doc, 0);
    DEBUG_ASSERT_TRUE(crop != nullptr);
    DEBUG_EXPECT_EQ(crop->temporal_frames_seen, 0);
    DEBUG_EXPECT_TRUE(crop->temporal_exemptions.empty());
    DEBUG_EXPECT_EQ(crop->priority, -1);

    DEBUG_EXPECT_STREQ(
        doc.diagnostics.at("step6_temporal_consistency.single_frame_mode").c_str(), "true");
    DEBUG_EXPECT_STREQ(
        doc.diagnostics.at("step6_temporal_consistency.single_frame_policy").c_str(),
        "exempt");
    DEBUG_EXPECT_STREQ(
        doc.diagnostics.at("step6_temporal_consistency.n_exempted_single_frame").c_str(),
        "1");
    DEBUG_EXPECT_STREQ(
        doc.diagnostics.at("step6_temporal_consistency.single_frame_priority_floor")
            .c_str(),
        "2");
    std::cout << "[temporal] single-frame exempt: frames_seen=1, floor 1->2, no veto"
              << std::endl;
}

// ── 3) 单帧策略 veto / error 两档可配可走（error 有确定性错误码） ────────────
DEBUG_TEST(postprocess_temporal, tempo_single_frame_policy_veto_and_error) {
    const auto raw = grass_frame(100, 100, 100, 100);
    {  // veto：单帧 ⇒ 全部按 temporal_unstable 处理
        pp::PostprocessConfig cfg;
        cfg.temporal.single_frame_policy = pp::SingleFramePolicy::veto;
        pp::PerStreamStateStore store;
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "vt", raw, pp_test::real_spec(),
                                             cfg, doc, pp_test::meta_of("f0", 0)));
        const pp::Record* r = pp_test::find_record(doc, 1);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_EQ(r->temporal_frames_seen, 1);
        DEBUG_EXPECT_TRUE(r->temporal_exemptions.empty());
        DEBUG_EXPECT_TRUE(pp_test::has_veto(*r, pp::VetoReason::temporal_unstable));
        DEBUG_EXPECT_FALSE(r->vision_pass);
        DEBUG_EXPECT_EQ(r->priority, -2);
        DEBUG_EXPECT_STREQ(
            doc.diagnostics.at("step6_temporal_consistency.single_frame_mode").c_str(),
            "true");
    }
    {  // error：单帧模式 ⇒ 确定性 V3P1012（拒绝在无法满足时序要求时给出候选）
        pp::PostprocessConfig cfg;
        cfg.temporal.single_frame_policy = pp::SingleFramePolicy::error;
        pp::PerStreamStateStore store;
        DEBUG_ASSERT_TRUE(store.create("er", 1).ok());  // 1 < window=2 ⇒ 单帧模式
        pp::FrameDocument doc;
        std::string err;
        DEBUG_EXPECT_FALSE(pp_test::run_frame(store, "er", raw, pp_test::real_spec(),
                                             cfg, doc, pp_test::meta_of("f0", 0), &err));
        DEBUG_EXPECT_TRUE(msg_has(err, "V3P1012"));
        auto c = store.stream_counters("er");
        DEBUG_ASSERT_TRUE(c.ok());
        DEBUG_EXPECT_EQ(c.value().frames_advanced, std::int64_t{0});  // 状态未推进
    }
    {  // error 策略但序列够长（2 帧 = window）⇒ 不触发；首帧仍按 window 判定
        pp::PostprocessConfig cfg;
        cfg.temporal.single_frame_policy = pp::SingleFramePolicy::error;
        pp::PerStreamStateStore store;
        DEBUG_ASSERT_TRUE(store.create("ok", 2).ok());
        pp::FrameDocument doc;
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "ok", raw, pp_test::real_spec(),
                                             cfg, doc, pp_test::meta_of("f0", 0)));
        const pp::Record* r = pp_test::find_record(doc, 1);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_EQ(r->temporal_frames_seen, 1);
        DEBUG_EXPECT_TRUE(pp_test::has_veto(*r, pp::VetoReason::temporal_unstable));
        DEBUG_EXPECT_STREQ(
            doc.diagnostics.at("step6_temporal_consistency.single_frame_mode").c_str(),
            "false");
    }
    std::cout << "[temporal] policy veto/error both walkable (V3P1012)" << std::endl;
}

// ── 4) 两 stream 交错输入互不污染（per-stream 隔离） ────────────────────────
DEBUG_TEST(postprocess_temporal, tempo_stream_isolation_two_streams) {
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;
    DEBUG_ASSERT_TRUE(store.create("A", 4).ok());
    DEBUG_ASSERT_TRUE(store.create("B", 4).ok());
    DEBUG_EXPECT_EQ(store.stream_count(), static_cast<std::size_t>(2));

    // A：class 1 在 (100,100)；B：class 2 在 (400,400)（互不相干的轨迹）
    auto run = [&](const char* sid, double center, double kp, std::int64_t cls,
                   std::int64_t idx, pp::FrameDocument& out) {
        pp::RawPrediction raw = grass_frame(center, center, kp, kp, cls);
        return pp_test::run_frame(store, sid, raw, pp_test::real_spec(), cfg, out,
                                  pp_test::meta_of(sid, idx));
    };

    pp::FrameDocument a0, b0, a1, b1;
    DEBUG_ASSERT_TRUE(run("A", 100, 100, 1, 0, a0));
    DEBUG_ASSERT_TRUE(run("B", 400, 400, 2, 0, b0));
    DEBUG_ASSERT_TRUE(run("A", 100, 101, 1, 1, a1));  // kp 移动 1 px ⇒ 同一轨迹
    DEBUG_ASSERT_TRUE(run("B", 400, 401, 2, 1, b1));

    const pp::Record* ra0 = pp_test::find_record(a0, 1);
    const pp::Record* rb0 = pp_test::find_record(b0, 2);
    const pp::Record* ra1 = pp_test::find_record(a1, 1);
    const pp::Record* rb1 = pp_test::find_record(b1, 2);
    DEBUG_ASSERT_TRUE(ra0 && rb0 && ra1 && rb1);
    DEBUG_EXPECT_EQ(ra0->temporal_frames_seen, 1);
    DEBUG_EXPECT_EQ(rb0->temporal_frames_seen, 1);
    // ★ 交错输入不得把 B 的帧算进 A 的轨迹（也不得清掉 A 的轨迹）
    DEBUG_EXPECT_EQ(ra1->temporal_frames_seen, 2);
    DEBUG_EXPECT_EQ(rb1->temporal_frames_seen, 2);
    DEBUG_EXPECT_TRUE(ra1->vision_pass);
    DEBUG_EXPECT_TRUE(rb1->vision_pass);
    DEBUG_EXPECT_FALSE(pp_test::has_veto(*ra1, pp::VetoReason::temporal_unstable));
    DEBUG_EXPECT_FALSE(pp_test::has_veto(*rb1, pp::VetoReason::temporal_unstable));

    auto ca = store.stream_counters("A");
    auto cb = store.stream_counters("B");
    DEBUG_ASSERT_TRUE(ca.ok());
    DEBUG_ASSERT_TRUE(cb.ok());
    DEBUG_EXPECT_EQ(ca.value().frames_advanced, std::int64_t{2});
    DEBUG_EXPECT_EQ(cb.value().frames_advanced, std::int64_t{2});
    DEBUG_EXPECT_EQ(ca.value().observations, std::int64_t{2});
    DEBUG_EXPECT_EQ(cb.value().observations, std::int64_t{2});
    DEBUG_EXPECT_EQ(ca.value().temporal_unstable, std::int64_t{1});
    DEBUG_EXPECT_EQ(cb.value().temporal_unstable, std::int64_t{1});
    DEBUG_EXPECT_EQ(ca.value().tracks_active, std::int64_t{1});
    DEBUG_EXPECT_EQ(cb.value().tracks_active, std::int64_t{1});

    auto total = store.total_counters();
    DEBUG_ASSERT_TRUE(total.ok());
    DEBUG_EXPECT_EQ(total.value().frames_advanced, std::int64_t{4});
    DEBUG_EXPECT_EQ(total.value().streams_created, std::int64_t{2});
    const auto ids = store.stream_ids();
    DEBUG_ASSERT_EQ(ids.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_STREQ(ids[0].c_str(), "A");
    DEBUG_EXPECT_STREQ(ids[1].c_str(), "B");
    std::cout << "[temporal] two streams interleaved: no cross contamination" << std::endl;
}

// ── 5) 显式生命周期：reset 无残留 / destroy / clear_all ────────────────────
DEBUG_TEST(postprocess_temporal, tempo_lifecycle_reset_no_residue) {
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;
    DEBUG_ASSERT_TRUE(store.create("A", 4).ok());
    DEBUG_ASSERT_TRUE(store.create("B", 4).ok());
    pp::FrameDocument tmp;
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                         pp_test::real_spec(), cfg, tmp,
                                         pp_test::meta_of("a0", 0)));
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                         pp_test::real_spec(), cfg, tmp,
                                         pp_test::meta_of("a1", 1)));
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "B", grass_frame(400, 400, 400, 400),
                                         pp_test::real_spec(), cfg, tmp,
                                         pp_test::meta_of("b0", 0)));
    {
        auto sa = store.snapshot("A");
        DEBUG_ASSERT_TRUE(sa.ok());
        DEBUG_EXPECT_EQ(sa.value().tracks.size(), static_cast<std::size_t>(1));
        DEBUG_EXPECT_EQ(sa.value().last_frame_index, std::int64_t{1});
        DEBUG_EXPECT_EQ(sa.value().counters.frames_advanced, std::int64_t{2});
        DEBUG_EXPECT_EQ(sa.value().counters.tracks_created, std::int64_t{1});
    }

    DEBUG_ASSERT_TRUE(store.reset("A").ok());
    {
        // ★ reset 后**无残留**：轨迹/帧号/下一轨迹 id/全部计数都清零，只剩 resets=1
        auto sa = store.snapshot("A");
        DEBUG_ASSERT_TRUE(sa.ok());
        DEBUG_EXPECT_EQ(sa.value().tracks.size(), static_cast<std::size_t>(0));
        DEBUG_EXPECT_EQ(sa.value().next_track_id, std::int64_t{0});
        DEBUG_EXPECT_EQ(sa.value().last_frame_index, std::int64_t{-1});
        const auto& c = sa.value().counters;
        DEBUG_EXPECT_EQ(c.frames_advanced, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.observations, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.tracks_created, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.tracks_matched, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.tracks_evicted, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.tracks_active, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.max_tracks_active, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.temporal_unstable, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.exempted_single_frame, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.out_of_order_frames, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.dropped_frames, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.drop_events, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.enter_conflicts, std::int64_t{0});
        DEBUG_EXPECT_EQ(c.resets, std::int64_t{1});
    }
    {  // reset 后 A 可从 frames_seen=1 重新起算（帧号不要求续接）
        pp::FrameDocument d;
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                             pp_test::real_spec(), cfg, d,
                                             pp_test::meta_of("a7", 7)));
        const pp::Record* r = pp_test::find_record(d, 1);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_EQ(r->temporal_frames_seen, 1);
        auto sa = store.snapshot("A");
        DEBUG_ASSERT_TRUE(sa.ok());
        DEBUG_EXPECT_EQ(sa.value().last_frame_index, std::int64_t{7});
        DEBUG_EXPECT_EQ(sa.value().counters.frames_advanced, std::int64_t{1});
        DEBUG_EXPECT_EQ(sa.value().counters.tracks_created, std::int64_t{1});
    }
    {  // B 完全不受 A 的 reset 影响
        auto sb = store.snapshot("B");
        DEBUG_ASSERT_TRUE(sb.ok());
        DEBUG_EXPECT_EQ(sb.value().counters.frames_advanced, std::int64_t{1});
        DEBUG_EXPECT_EQ(sb.value().tracks.size(), static_cast<std::size_t>(1));
        DEBUG_EXPECT_EQ(sb.value().last_frame_index, std::int64_t{0});
    }
    // destroy 幂等；clear_all 清空
    DEBUG_ASSERT_TRUE(store.destroy("B").ok());
    DEBUG_EXPECT_EQ(store.stream_count(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_TRUE(store.destroy("B").ok());  // 幂等
    DEBUG_EXPECT_EQ(store.stream_count(), static_cast<std::size_t>(1));
    store.clear_all();
    DEBUG_EXPECT_EQ(store.stream_count(), static_cast<std::size_t>(0));
    DEBUG_EXPECT_TRUE(store.stream_ids().empty());
    auto total = store.total_counters();
    DEBUG_ASSERT_TRUE(total.ok());
    DEBUG_EXPECT_EQ(total.value().tracks_active, std::int64_t{0});
    DEBUG_EXPECT_EQ(total.value().frames_advanced, std::int64_t{0});
    std::cout << "[temporal] reset no residue / destroy / clear_all ok" << std::endl;
}

// ── 6) 多帧在途按 ordered 推进：结果确定、与逐帧串行逐字段一致 ──────────────
DEBUG_TEST(postprocess_temporal, tempo_ordered_three_frames_deterministic) {
    pp::PostprocessConfig cfg;
    const auto spec = pp_test::real_spec();
    // 在途 3 帧：**先全部备好**（模拟同时提交），再按 frame_index 递增推进
    std::array<pp::RawPrediction, 3> raws{
        grass_frame(100, 100, 100, 100),
        grass_frame(100, 100, 101, 100),
        grass_frame(100, 100, 102, 100),
    };
    pp::PerStreamStateStore inflight;
    DEBUG_ASSERT_TRUE(inflight.create("A", 3).ok());
    std::array<pp::FrameDocument, 3> docs_inflight;
    for (std::int64_t i = 0; i < 3; ++i) {
        const pp::FrameMeta meta = pp_test::meta_of("f", i);
        DEBUG_ASSERT_TRUE(pp_test::run_frame(
            inflight, "A", raws[static_cast<std::size_t>(i)], spec, cfg,
            docs_inflight[static_cast<std::size_t>(i)], meta));
    }
    // 逐帧串行（每帧现做现跑，raw 与在途路径同源 ⇒ 输出必须逐字节一致）
    pp::PerStreamStateStore serial;
    DEBUG_ASSERT_TRUE(serial.create("A", 3).ok());
    std::array<pp::FrameDocument, 3> docs_serial;
    for (std::int64_t i = 0; i < 3; ++i) {
        const pp::FrameMeta meta = pp_test::meta_of("f", i);
        DEBUG_ASSERT_TRUE(pp_test::run_frame(
            serial, "A", grass_frame(100, 100, 100.0 + 1.0 * static_cast<double>(i),
                                     100),
            spec, cfg, docs_serial[static_cast<std::size_t>(i)], meta));
    }
    // 逐字段一致：整帧 JSON（含 diagnostics 与全部记录字段）逐字节相同
    for (std::size_t i = 0; i < 3; ++i) {
        DEBUG_EXPECT_STREQ(pp_test::doc_json(docs_inflight[i]).c_str(),
                           pp_test::doc_json(docs_serial[i]).c_str());
        const pp::Record* r = pp_test::find_record(docs_inflight[i], 1);
        DEBUG_ASSERT_TRUE(r != nullptr);
        DEBUG_EXPECT_EQ(r->temporal_frames_seen, static_cast<int>(i + 1));
    }
    // 同输入第二次运行 ⇒ 输出逐字节一致（确定性）
    pp::PerStreamStateStore again;
    DEBUG_ASSERT_TRUE(again.create("A", 3).ok());
    for (std::int64_t i = 0; i < 3; ++i) {
        pp::FrameDocument d;
        DEBUG_ASSERT_TRUE(pp_test::run_frame(
            again, "A", raws[static_cast<std::size_t>(i)], spec, cfg, d,
            pp_test::meta_of("f", i)));
        DEBUG_EXPECT_STREQ(pp_test::doc_json(d).c_str(),
                           pp_test::doc_json(docs_inflight[static_cast<std::size_t>(i)])
                               .c_str());
    }
    auto c = inflight.stream_counters("A");
    DEBUG_ASSERT_TRUE(c.ok());
    DEBUG_EXPECT_EQ(c.value().frames_advanced, std::int64_t{3});
    DEBUG_EXPECT_EQ(c.value().out_of_order_frames, std::int64_t{0});
    DEBUG_EXPECT_EQ(c.value().dropped_frames, std::int64_t{0});
    std::cout << "[temporal] ordered 3-frame in-flight == serial (byte identical)"
              << std::endl;
}

// ── 7) 乱序帧：确定性拒绝 + 计数 +1 + 状态不推进 ───────────────────────────
DEBUG_TEST(postprocess_temporal, tempo_out_of_order_rejected_state_frozen) {
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;
    const auto spec = pp_test::real_spec();
    DEBUG_ASSERT_TRUE(store.create("A", 6).ok());
    pp::FrameDocument d;
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                         spec, cfg, d, pp_test::meta_of("f0", 0)));

    std::string err;
    pp::FrameDocument bad;
    // 同帧号重复（frame_index <= last）⇒ V3P1011
    DEBUG_EXPECT_FALSE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                          spec, cfg, bad, pp_test::meta_of("f0", 0),
                                          &err));
    DEBUG_EXPECT_TRUE(msg_has(err, "V3P1011"));
    {
        auto c = store.stream_counters("A");
        DEBUG_ASSERT_TRUE(c.ok());
        DEBUG_EXPECT_EQ(c.value().out_of_order_frames, std::int64_t{1});
        DEBUG_EXPECT_EQ(c.value().frames_advanced, std::int64_t{1});  // 状态未推进
        auto s = store.snapshot("A");
        DEBUG_ASSERT_TRUE(s.ok());
        DEBUG_EXPECT_EQ(s.value().last_frame_index, std::int64_t{0});
        DEBUG_ASSERT_EQ(s.value().tracks.size(), static_cast<std::size_t>(1));
        DEBUG_EXPECT_EQ(s.value().tracks[0].frames_seen, std::int64_t{1});
    }
    // 后续有序帧继续推进（乱序帧不留副作用）
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 101, 100),
                                         spec, cfg, d, pp_test::meta_of("f1", 1)));
    DEBUG_EXPECT_EQ(pp_test::find_record(d, 1)->temporal_frames_seen, 2);
    // 更早的帧号 ⇒ 再次拒绝
    err.clear();
    DEBUG_EXPECT_FALSE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                          spec, cfg, bad, pp_test::meta_of("f0b", 0),
                                          &err));
    DEBUG_EXPECT_TRUE(msg_has(err, "V3P1011"));
    auto c2 = store.stream_counters("A");
    DEBUG_ASSERT_TRUE(c2.ok());
    DEBUG_EXPECT_EQ(c2.value().out_of_order_frames, std::int64_t{2});
    DEBUG_EXPECT_EQ(c2.value().frames_advanced, std::int64_t{2});
    std::cout << "[temporal] out-of-order rejected (V3P1011), state frozen" << std::endl;
}

// ── 8) 丢帧：计数 + 轨迹连续性中断（连续计数重置为 1） ─────────────────────
DEBUG_TEST(postprocess_temporal, tempo_dropped_frame_breaks_continuity) {
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;
    const auto spec = pp_test::real_spec();
    DEBUG_ASSERT_TRUE(store.create("A", 6).ok());
    pp::FrameDocument d;
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                         spec, cfg, d, pp_test::meta_of("f0", 0)));
    DEBUG_EXPECT_EQ(pp_test::find_record(d, 1)->temporal_frames_seen, 1);

    // 跳号：frame 0 -> frame 3（丢 2 帧）⇒ 连续性中断 ⇒ 即使位置完全一致也从 1 起算
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                         spec, cfg, d, pp_test::meta_of("f3", 3)));
    const pp::Record* r3 = pp_test::find_record(d, 1);
    DEBUG_ASSERT_TRUE(r3 != nullptr);
    DEBUG_EXPECT_EQ(r3->temporal_frames_seen, 1);
    DEBUG_EXPECT_TRUE(pp_test::has_veto(*r3, pp::VetoReason::temporal_unstable));
    {
        auto c = store.stream_counters("A");
        DEBUG_ASSERT_TRUE(c.ok());
        DEBUG_EXPECT_EQ(c.value().dropped_frames, std::int64_t{2});  // 跳号 4-1-1 = 2
        DEBUG_EXPECT_EQ(c.value().drop_events, std::int64_t{1});
        DEBUG_EXPECT_EQ(c.value().tracks_cleared_on_discontinuity, std::int64_t{1});
        DEBUG_EXPECT_EQ(c.value().frames_advanced, std::int64_t{2});
        DEBUG_EXPECT_EQ(c.value().out_of_order_frames, std::int64_t{0});
    }
    // 紧接着的 frame 4：连续性重新建立 ⇒ frames_seen=2
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 101, 100),
                                         spec, cfg, d, pp_test::meta_of("f4", 4)));
    DEBUG_EXPECT_EQ(pp_test::find_record(d, 1)->temporal_frames_seen, 2);
    auto c2 = store.stream_counters("A");
    DEBUG_ASSERT_TRUE(c2.ok());
    DEBUG_EXPECT_EQ(c2.value().dropped_frames, std::int64_t{2});
    DEBUG_EXPECT_EQ(c2.value().drop_events, std::int64_t{1});
    std::cout << "[temporal] dropped frames counted + continuity reset" << std::endl;
}

// ── 9) 关联门限：IoU 与关键点距离**两条都要满足**（各自反例 + 正例） ────────
DEBUG_TEST(postprocess_temporal, tempo_association_requires_iou_and_distance) {
    pp::PostprocessConfig cfg;
    const auto spec = pp_test::real_spec();
    // 门限公式本身：max(assoc_tol_px_min=3, ratio=0.05 × 框短边)
    DEBUG_EXPECT_FLOAT_EQ(pp::temporal_assoc_tolerance_px({0.0, 0.0, 400.0, 100.0},
                                                         cfg.temporal),
                          5.0, 1e-12);  // 短边 100 ⇒ 5.0 > 3.0
    DEBUG_EXPECT_FLOAT_EQ(pp::temporal_assoc_tolerance_px({0.0, 0.0, 100.0, 20.0},
                                                         cfg.temporal),
                          3.0, 1e-12);  // 短边 20 ⇒ max(3, 1) = 3
    {
        // 反例 A：距离满足（kp 不动）但 IoU=0.111 < 0.3 ⇒ 不关联 ⇒ frames_seen=1
        pp::PerStreamStateStore store;
        DEBUG_ASSERT_TRUE(store.create("A", 3).ok());
        pp::FrameDocument d0, d1;
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(50, 50, 90, 50),
                                             spec, cfg, d0, pp_test::meta_of("f0", 0)));
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(130, 50, 90, 50),
                                             spec, cfg, d1, pp_test::meta_of("f1", 1)));
        const pp::Record* r1 = pp_test::find_record(d1, 1);
        DEBUG_ASSERT_TRUE(r1 != nullptr);
        DEBUG_EXPECT_EQ(r1->temporal_frames_seen, 1);
        DEBUG_EXPECT_TRUE(pp_test::has_veto(*r1, pp::VetoReason::temporal_unstable));
        DEBUG_EXPECT_FALSE(pp_test::has_veto(*r1, pp::VetoReason::kp_out_of_box));
        auto c = store.stream_counters("A");
        DEBUG_ASSERT_TRUE(c.ok());
        DEBUG_EXPECT_EQ(c.value().tracks_created, std::int64_t{2});
        DEBUG_EXPECT_EQ(c.value().tracks_matched, std::int64_t{0});
    }
    {
        // 反例 B：IoU=1（同框）但 kp 距离 20 px > 门限 5 px ⇒ 不关联 ⇒ frames_seen=1
        pp::PerStreamStateStore store;
        DEBUG_ASSERT_TRUE(store.create("B", 3).ok());
        pp::FrameDocument d0, d1;
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "B", grass_frame(100, 100, 90, 100),
                                             spec, cfg, d0, pp_test::meta_of("f0", 0)));
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "B", grass_frame(100, 100, 110, 100),
                                             spec, cfg, d1, pp_test::meta_of("f1", 1)));
        const pp::Record* r1 = pp_test::find_record(d1, 1);
        DEBUG_ASSERT_TRUE(r1 != nullptr);
        DEBUG_EXPECT_EQ(r1->temporal_frames_seen, 1);
        DEBUG_EXPECT_TRUE(pp_test::has_veto(*r1, pp::VetoReason::temporal_unstable));
        auto c = store.stream_counters("B");
        DEBUG_ASSERT_TRUE(c.ok());
        DEBUG_EXPECT_EQ(c.value().tracks_matched, std::int64_t{0});
    }
    {
        // 正例：同框 + kp 移动 2 px <= 门限 ⇒ 关联 ⇒ frames_seen=2、无 veto
        pp::PerStreamStateStore store;
        DEBUG_ASSERT_TRUE(store.create("C", 3).ok());
        pp::FrameDocument d0, d1;
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "C", grass_frame(100, 100, 90, 100),
                                             spec, cfg, d0, pp_test::meta_of("f0", 0)));
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "C", grass_frame(100, 100, 92, 100),
                                             spec, cfg, d1, pp_test::meta_of("f1", 1)));
        const pp::Record* r1 = pp_test::find_record(d1, 1);
        DEBUG_ASSERT_TRUE(r1 != nullptr);
        DEBUG_EXPECT_EQ(r1->temporal_frames_seen, 2);
        DEBUG_EXPECT_FALSE(pp_test::has_veto(*r1, pp::VetoReason::temporal_unstable));
        auto c = store.stream_counters("C");
        DEBUG_ASSERT_TRUE(c.ok());
        DEBUG_EXPECT_EQ(c.value().tracks_matched, std::int64_t{1});
    }
    std::cout << "[temporal] association needs BOTH iou and distance" << std::endl;
}

// ── 10) stateful 处理器缺 store / 缺 stream 键 ⇒ 确定性错误码（正反） ───────
DEBUG_TEST(postprocess_temporal, tempo_stateful_requires_store) {
    pp::PostprocessConfig cfg;
    const auto spec = pp_test::real_spec();
    const auto raw = grass_frame(100, 100, 100, 100);
    auto binding = pp::make_head_binding(spec);
    DEBUG_ASSERT_TRUE(binding.ok());
    const auto chain = pp_test::builtin_chain();

    {  // 反例 1：有状态链 + store == nullptr ⇒ V3P1008
        auto doc = pp::run_postprocess(raw, pp_test::meta_of(), cfg, binding.value(),
                                       chain, nullptr, "s0");
        DEBUG_EXPECT_FALSE(doc.ok());
        DEBUG_EXPECT_TRUE(msg_has(doc.message(), "V3P1008"));
    }
    {  // 反例 2：store 非空但 stream 键为空 ⇒ V3P1009
        pp::PerStreamStateStore store;
        auto doc = pp::run_postprocess(raw, pp_test::meta_of(), cfg, binding.value(),
                                       chain, &store, "");
        DEBUG_EXPECT_FALSE(doc.ok());
        DEBUG_EXPECT_TRUE(msg_has(doc.message(), "V3P1009"));
    }
    {  // 正例：store + stream 键 ⇒ 成功且参与时序
        pp::PerStreamStateStore store;
        auto doc = pp::run_postprocess(raw, pp_test::meta_of(), cfg, binding.value(),
                                       chain, &store, "s0");
        DEBUG_ASSERT_TRUE(doc.ok());
        DEBUG_EXPECT_STREQ(
            doc.value()
                .diagnostics.at("step6_temporal_consistency.participated")
                .c_str(),
            "true");
        DEBUG_EXPECT_EQ(doc.value()
                            .diagnostics.at("step6_temporal_consistency.stream_id"),
                        std::string("s0"));
    }
    {  // 正例：无状态链不需要 store（可并行的前提）
        auto doc = pp::run_postprocess(raw, pp_test::meta_of(), cfg, binding.value(),
                                       pp_test::stateless_chain(), nullptr, "");
        DEBUG_ASSERT_TRUE(doc.ok());
        DEBUG_EXPECT_STREQ(
            doc.value().diagnostics.at("pipeline.temporal_participated").c_str(),
            "false");
    }
    {  // require_stateful_context 的直接契约（run 期唯一判定点）
        DEBUG_EXPECT_FALSE(
            pp::require_stateful_context(chain, nullptr, "s0").ok());
        pp::PerStreamStateStore store;
        DEBUG_EXPECT_FALSE(pp::require_stateful_context(chain, &store, "").ok());
        DEBUG_EXPECT_TRUE(pp::require_stateful_context(chain, &store, "s0").ok());
        DEBUG_EXPECT_TRUE(
            pp::require_stateful_context(pp_test::stateless_chain(), nullptr, "").ok());
    }
    {  // store 层：空 stream 键 / 缺配置 ⇒ 确定性错误码
        pp::PerStreamStateStore store;
        pp::ProcessorContext ctx;
        pp::FrameMeta meta = pp_test::meta_of("f0", 0);
        ctx.config = &cfg;
        ctx.frame = &meta;
        ctx.stream_id = "";
        ctx.records.push_back(grass_record(100, 100, 100, 100));
        auto r1 = store.advance(ctx);
        DEBUG_EXPECT_FALSE(r1.ok());
        DEBUG_EXPECT_TRUE(msg_has(r1.message(), "V3P1009"));

        ctx.stream_id = "sX";
        ctx.config = nullptr;
        auto r2 = store.advance(ctx);
        DEBUG_EXPECT_FALSE(r2.ok());
        DEBUG_EXPECT_TRUE(msg_has(r2.message(), "V3P1008"));

        // 正例：未创建的 stream 由 advance 隐式创建（未声明序列 ⇒ 单帧模式）
        ctx.config = &cfg;
        auto r3 = store.advance(ctx);
        DEBUG_EXPECT_TRUE(r3.ok());
        DEBUG_EXPECT_TRUE(ctx.temporal.participated);
        DEBUG_EXPECT_TRUE(ctx.temporal.single_frame_mode);
        DEBUG_EXPECT_EQ(ctx.temporal.n_exempted, std::int64_t{1});
        DEBUG_EXPECT_EQ(store.stream_count(), static_cast<std::size_t>(1));
    }
    std::cout << "[temporal] stateful requires store (V3P1008/V3P1009 both ways)"
              << std::endl;
}

// ── 11) 无状态处理器可并行：多线程对不同 stream 同时调用，结果一致 ──────────
DEBUG_TEST(postprocess_temporal, tempo_stateless_parallel_matches_serial) {
    pp::PostprocessConfig cfg;
    const auto spec = pp_test::real_spec();
    auto binding = pp::make_head_binding(spec);
    DEBUG_ASSERT_TRUE(binding.ok());
    const auto chain = pp_test::stateless_chain();

    std::array<pp::RawPrediction, 4> raws{
        grass_frame(100, 100, 100, 100, 1),
        grass_frame(200, 200, 200, 200, 2),
        grass_frame(300, 300, 300, 300, 3),
        grass_frame(400, 100, 400, 100, 1),
    };
    auto run_one = [&](std::size_t i) -> std::string {
        const pp::FrameMeta meta = pp_test::meta_of("f", static_cast<std::int64_t>(i));
        auto doc = pp::run_postprocess(raws[i], meta, cfg, binding.value(), chain,
                                       nullptr, "");
        return doc.ok() ? pp_test::doc_json(doc.value())
                        : std::string("FAIL:") + doc.message();
    };
    std::array<std::string, 4> ref;
    for (std::size_t i = 0; i < 4; ++i) ref[i] = run_one(i);
    for (std::size_t i = 0; i < 4; ++i) {
        DEBUG_EXPECT_TRUE(ref[i].find("FAIL:") == std::string::npos);
        const auto j = nlohmann::json::parse(ref[i]);
        DEBUG_EXPECT_EQ(j["n_records"].get<int>(), 1);
    }
    // 两个线程各跑两帧（不同 stream 语义：无状态链本就不持有状态）
    std::array<std::string, 4> par;
    std::thread t0([&] { par[0] = run_one(0); par[1] = run_one(1); });
    std::thread t1([&] { par[2] = run_one(2); par[3] = run_one(3); });
    t0.join();
    t1.join();
    for (std::size_t i = 0; i < 4; ++i) {
        DEBUG_EXPECT_STREQ(par[i].c_str(), ref[i].c_str());  // 与串行逐字节一致
    }
    std::cout << "[temporal] stateless chain parallel == serial (4 frames, 2 threads)"
              << std::endl;
}

// ── 12) 有状态同 stream 不可并发进入：2 线程确定性观察 busy 拒绝 + 计数 ────
DEBUG_TEST(postprocess_temporal, tempo_same_stream_concurrency_detected) {
    pp::PostprocessConfig cfg;
    const auto spec = pp_test::real_spec();
    const auto raw = grass_frame(100, 100, 100, 100);
    pp::PerStreamStateStore store;
    DEBUG_ASSERT_TRUE(store.create("A", 4).ok());

    // 主线程持有独占凭证 ⇒ 同 stream 的其它进入一律确定性 busy
    auto lease = store.try_lease("A");
    DEBUG_ASSERT_TRUE(lease.ok());
    DEBUG_EXPECT_TRUE(lease.value().owns());
    {
        auto again = store.try_lease("A");
        DEBUG_EXPECT_FALSE(again.ok());
        DEBUG_EXPECT_TRUE(msg_has(again.message(), "V3P1010"));
    }
    // 第二个线程（真实并发）在同一 stream 上推进 ⇒ V3P1010（不阻塞、不死锁）
    std::atomic<bool> worker_ok{true};
    std::string worker_msg;
    std::thread worker([&] {
        pp::FrameDocument d;
        std::string err;
        const bool ok = pp_test::run_frame(store, "A", raw, spec, cfg, d,
                                          pp_test::meta_of("f0", 0), &err);
        worker_ok.store(ok);
        worker_msg = err;
    });
    worker.join();
    DEBUG_EXPECT_FALSE(worker_ok.load());
    DEBUG_EXPECT_TRUE(msg_has(worker_msg, "V3P1010"));
    {
        // 主线程仍持有独占凭证 ⇒ 计数读取也走同一把 try_lock ⇒ 同样确定性 busy
        // （契约一致：持有 StreamLease 期间该 stream 的任何进入/读取都被拒绝）
        auto c = store.stream_counters("A");
        DEBUG_EXPECT_FALSE(c.ok());
        DEBUG_EXPECT_TRUE(msg_has(c.message(), "V3P1010"));
    }
    // 释放凭证后可正常推进（无死锁、无粘滞 busy）
    lease.value().release();
    {
        // 两次进入冲突都被检测到并计数（lease 冲突 1 + worker advance 冲突 1）
        auto c = store.stream_counters("A");
        DEBUG_ASSERT_TRUE(c.ok());
        DEBUG_EXPECT_EQ(c.value().enter_conflicts, std::int64_t{2});
        DEBUG_EXPECT_EQ(c.value().frames_advanced, std::int64_t{0});  // 状态未被推进
    }
    pp::FrameDocument d0;
    DEBUG_ASSERT_TRUE(
        pp_test::run_frame(store, "A", raw, spec, cfg, d0, pp_test::meta_of("f0", 0)));
    DEBUG_EXPECT_EQ(pp_test::find_record(d0, 1)->temporal_frames_seen, 1);
    auto c2 = store.stream_counters("A");
    DEBUG_ASSERT_TRUE(c2.ok());
    DEBUG_EXPECT_EQ(c2.value().frames_advanced, std::int64_t{1});
    DEBUG_EXPECT_EQ(c2.value().enter_conflicts, std::int64_t{2});
    {  // 不同 stream 并发：两个线程各自推进不同 stream ⇒ 都成功、无新增冲突
        DEBUG_ASSERT_TRUE(store.create("B", 4).ok());
        std::string e1, e2;
        pp::FrameDocument b0, b1;
        std::thread ta([&] {
            pp_test::run_frame(store, "A", grass_frame(100, 100, 101, 100), spec, cfg,
                               b0, pp_test::meta_of("a1", 1), &e1);
        });
        std::thread tb([&] {
            pp_test::run_frame(store, "B", grass_frame(300, 300, 300, 300), spec, cfg,
                               b1, pp_test::meta_of("b0", 0), &e2);
        });
        ta.join();
        tb.join();
        DEBUG_EXPECT_TRUE(e1.empty());
        DEBUG_EXPECT_TRUE(e2.empty());
        auto ca = store.stream_counters("A");
        auto cb = store.stream_counters("B");
        DEBUG_ASSERT_TRUE(ca.ok());
        DEBUG_ASSERT_TRUE(cb.ok());
        DEBUG_EXPECT_EQ(ca.value().frames_advanced, std::int64_t{2});
        DEBUG_EXPECT_EQ(cb.value().frames_advanced, std::int64_t{1});
        DEBUG_EXPECT_EQ(ca.value().enter_conflicts, std::int64_t{2});  // 不同 stream 不冲突
    }
    std::cout << "[temporal] same-stream concurrency detected (busy), different streams "
                 "parallel ok"
              << std::endl;
}

// ── 13) 活跃轨迹有界（内存断言）：严格连续淘汰 ⇒ 不超过本帧观测数 ───────────
DEBUG_TEST(postprocess_temporal, tempo_tracks_memory_bounded) {
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;
    const auto spec = pp_test::real_spec();
    const std::int64_t kFrames = 50;
    DEBUG_ASSERT_TRUE(store.create("A", kFrames).ok());
    // 5 个框位置固定、kp 每帧在框内左右交替（跳 20 px > 门限 3 px）⇒ 永远不关联
    const std::array<std::array<double, 2>, 5> centers{
        std::array<double, 2>{100.0, 150.0}, std::array<double, 2>{250.0, 150.0},
        std::array<double, 2>{400.0, 150.0}, std::array<double, 2>{100.0, 400.0},
        std::array<double, 2>{250.0, 400.0}};
    std::int64_t max_seen_active = 0;
    for (std::int64_t f = 0; f < kFrames; ++f) {
        const double dx = (f % 2 == 0) ? -10.0 : 10.0;
        pp_test::PredBuilder p(4, 9, 5);
        for (std::size_t k = 0; k < centers.size(); ++k) {
            p.box(static_cast<std::int64_t>(k), centers[k][0], centers[k][1], 80, 80);
            pp_test::one_hot(p, static_cast<std::int64_t>(k), static_cast<std::int64_t>(k % 3) + 1,
                             0.90);
            p.kpt_at(static_cast<std::int64_t>(k),
                     static_cast<std::int64_t>(k % 3) * 3, centers[k][0] + dx,
                     centers[k][1], 0.9);
        }
        const auto raw = p.build();
        pp::FrameDocument d;
        DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", raw, spec, cfg, d,
                                             pp_test::meta_of("f", f)));
        auto s = store.snapshot("A");
        DEBUG_ASSERT_TRUE(s.ok());
        DEBUG_EXPECT_LE(s.value().tracks.size(), static_cast<std::size_t>(5));
        max_seen_active = std::max(max_seen_active, s.value().counters.tracks_active);
    }
    auto c = store.stream_counters("A");
    DEBUG_ASSERT_TRUE(c.ok());
    DEBUG_EXPECT_EQ(c.value().frames_advanced, kFrames);
    DEBUG_EXPECT_EQ(c.value().tracks_created,
                    std::int64_t{5} * kFrames);  // 每帧 5 条新轨迹
    DEBUG_EXPECT_EQ(c.value().tracks_evicted, std::int64_t{5} * (kFrames - 1));
    DEBUG_EXPECT_EQ(c.value().tracks_matched, std::int64_t{0});
    DEBUG_EXPECT_EQ(c.value().tracks_active, std::int64_t{5});
    DEBUG_EXPECT_EQ(c.value().max_tracks_active, std::int64_t{5});
    DEBUG_EXPECT_EQ(max_seen_active, std::int64_t{5});
    // 内存断言：活跃轨迹数恒 = 本帧观测数（有界，不随帧数增长）
    DEBUG_EXPECT_EQ(c.value().max_tracks_active, c.value().tracks_active);
    std::cout << "[temporal] tracks bounded: created=" << c.value().tracks_created
              << " evicted=" << c.value().tracks_evicted
              << " active=" << c.value().tracks_active << std::endl;
}

// ── 14) 计数合同：字段名固定、可从 store 读出（供 T11 Session::stats 用） ───
DEBUG_TEST(postprocess_temporal, tempo_counters_contract_for_stats) {
    pp::PostprocessConfig cfg;
    pp::PerStreamStateStore store;
    const auto spec = pp_test::real_spec();
    DEBUG_ASSERT_TRUE(store.create("A", 3).ok());
    pp::FrameDocument d0, d1;
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 100, 100),
                                         spec, cfg, d0, pp_test::meta_of("f0", 0)));
    DEBUG_ASSERT_TRUE(pp_test::run_frame(store, "A", grass_frame(100, 100, 101, 100),
                                         spec, cfg, d1, pp_test::meta_of("f1", 1)));
    // 帧级诊断里的累计字段名与 store 计数逐项一致（T11 直接读这些键）
    const auto& diag = d1.diagnostics;
    for (const char* key :
         {"step6_temporal_consistency.frames_advanced",
          "step6_temporal_consistency.observations",
          "step6_temporal_consistency.tracks_created",
          "step6_temporal_consistency.tracks_matched",
          "step6_temporal_consistency.tracks_evicted",
          "step6_temporal_consistency.tracks_active",
          "step6_temporal_consistency.max_tracks_active",
          "step6_temporal_consistency.out_of_order_frames",
          "step6_temporal_consistency.dropped_frames",
          "step6_temporal_consistency.drop_events",
          "step6_temporal_consistency.enter_conflicts",
          "step6_temporal_consistency.n_observations",
          "step6_temporal_consistency.n_temporal_unstable",
          "step6_temporal_consistency.n_exempted_single_frame",
          "step6_temporal_consistency.n_tracks_active",
          "step6_temporal_consistency.n_tracks_created",
          "step6_temporal_consistency.n_tracks_evicted",
          "step6_temporal_consistency.stream_id",
          "step6_temporal_consistency.single_frame_mode",
          "step6_temporal_consistency.window_frames"}) {
        DEBUG_EXPECT_TRUE(diag.count(key) == 1);
    }
    auto c = store.stream_counters("A");
    DEBUG_ASSERT_TRUE(c.ok());
    DEBUG_EXPECT_STREQ(diag.at("step6_temporal_consistency.frames_advanced").c_str(),
                       std::to_string(c.value().frames_advanced).c_str());
    DEBUG_EXPECT_STREQ(diag.at("step6_temporal_consistency.observations").c_str(),
                       std::to_string(c.value().observations).c_str());
    DEBUG_EXPECT_STREQ(diag.at("step6_temporal_consistency.tracks_active").c_str(),
                       std::to_string(c.value().tracks_active).c_str());
    DEBUG_EXPECT_EQ(c.value().frames_advanced, std::int64_t{2});
    DEBUG_EXPECT_EQ(c.value().observations, std::int64_t{2});
    DEBUG_EXPECT_EQ(c.value().tracks_created, std::int64_t{1});
    DEBUG_EXPECT_EQ(c.value().tracks_matched, std::int64_t{1});
    DEBUG_EXPECT_EQ(c.value().tracks_evicted, std::int64_t{0});
    DEBUG_EXPECT_EQ(c.value().tracks_active, std::int64_t{1});
    DEBUG_EXPECT_EQ(c.value().max_tracks_active, std::int64_t{1});
    DEBUG_EXPECT_EQ(c.value().exempted_single_frame, std::int64_t{0});
    auto s = store.snapshot("A");
    DEBUG_ASSERT_TRUE(s.ok());
    DEBUG_EXPECT_EQ(s.value().sequence_length, std::int64_t{3});
    DEBUG_EXPECT_EQ(s.value().single_frame_mode, false);
    DEBUG_EXPECT_EQ(s.value().last_frame_index, std::int64_t{1});
    DEBUG_ASSERT_EQ(s.value().tracks.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(s.value().tracks[0].frames_seen, std::int64_t{2});
    DEBUG_EXPECT_EQ(s.value().tracks[0].last_seen_frame, std::int64_t{1});
    std::cout << "[temporal] counters contract readable from store (T11 stats)"
              << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

// test_yolov8_assign_state.cpp - R2a+R2b 分配器状态贯穿测试
//
// 背景（多图崩第 2 根因）：CQGLW_TAA 分配器状态跨图共享 ——
//   R2a：compute() 与 gradient() 各调一次 assign（每样本每步状态机推进 2 次，
//        且报告的 loss 与反向用的分配可能不同）；evaluate 直调 compute
//        推进训练状态（验证集污染）。
//   R2b：q_ema_/q_align_ per-anchor 记忆按 anchor 下标持久、跨样本共享
//        ⇒ 多图时选样键/soft 90% 由他图历史主导；ema_/last_neg_max_ 全局门
//        有意共享（不动）。
//
// 覆盖用例：
//  1) compute_gradient_single_assign —— 一次 compute→gradient 配对只 assign
//     1 次（assign_invoke_count 探针）；改造前该断言红（计数为 2）。
//     另断言：缓存复用的梯度与「全新实例 gradient 单调用」逐位一致
//     （复用结果 == compute 侧同源分配）。
//  2) eval_compute_readonly —— set_eval_mode(true) 下 compute 前后
//     phase_switch_count()/q_ema_at()/assign_invoke_count() 全部不变
//     （浅拷贝分配器执行，成员状态不动）。
//  3) cross_sample_memory_isolation —— 先跑样本 A 建立记忆，再跑样本 B，
//     B 的 loss 必须等于「干净状态单跑 B」（换样本 switch_sample_memory 切到
//     B 自己的记忆仓：新样本开仓为空，与全新实例同源 ⇒ 无跨样本污染）。
//     修复前必红：A 的正样本锚在 B 中为负样本，q_ema 加权抬高 B 的 loss。
//     「回 A」段：R4 后恢复 A 自己的记忆（不再清空）——本 fixture 全程阶段A，
//     阶段A 的 soft/选样不读记忆、A 内负样本从未正样本化（q_ema≡0）⇒ 恢复
//     记忆不改变本次分配，a1 仍与干净 A 逐位相等。
//  4) reset_anchor_memory_mechanism —— 分配器级：污染对照（不重置）vs
//     重置后 vs 全新实例三组分配结果，证明重置充分且记忆是唯一差异源，
//     同时断言全局门/诊断计数不被 reset 清除。
//  5) switch_sample_memory_persists —— 分配器直调：A 建记忆 → 切 B（隔离，
//     idx9 归 0）→ 切回 A（逐位恢复）→ 同 key 幂等。把 switch 改回 clear
//     则「切回 A 恢复」断言必红（持久化核心钉子）。

#include "debug/test.hpp"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/core/tensor.h"

#include <string>
#include <memory>
#include <vector>
#include <map>
#include <any>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <sstream>
#include <iomanip>

using namespace AI::neural_network;
using namespace AI::neural_network::loss;
using AI::neural_network::training::CqglwTaaAssigner;

class assign_state_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

namespace {

// 手动注册 cqglw（夹具不清理注册表，重复注册 already_exists，先判后注册）
void ensure_cqglw_registered() {
    if (!registry::AssignerRegistry::has_assigner("cqglw_taa")) {
        auto rr = registry::AssignerRegistry::register_assigner("cqglw_taa",
            []() { return std::make_unique<CqglwTaaAssigner>(); });
        (void)rr;
    }
}

// 统一 fixture：1 类、reg_max=16、S=64（尺度 8/4/2 → 1344 anchors × 65 = 87360）
std::map<std::string, std::any> cqglw_params() {
    std::map<std::string, std::any> p;
    p["num_classes"] = 1;
    p["reg_max"] = 16;
    p["scale_sizes"] = std::vector<std::pair<int, int>>{{8, 8}, {4, 4}, {2, 2}};
    p["block_order"] = std::string("cls_first");
    p["assigner_type"] = std::string("cqglw_taa");
    return p;
}

size_t pred_total() {
    const size_t S = 64;
    const int per_anchor = 1 + 16 * 4;
    return ((S / 8) * (S / 8) + (S / 4) * (S / 4) + (S / 2) * (S / 2)) *
           static_cast<size_t>(per_anchor);
}

// 确定性小值预测：logits ∈ [-0.1, 0.1] ⇒ 负样本 max sigmoid ≈ 0.525 ≥ 0.5
// ⇒ ema_ 恒 ≥ 0.5 ⇒ 全程阶段A（门状态在各对照组间不引入分配差异）。
Tensor make_pred() {
    std::vector<float> d(pred_total(), 0.0f);
    for (size_t i = 0; i < d.size(); ++i)
        d[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    return Tensor({d.size()}, d);
}

// 浮点位级打印（hex 基线风格，便于排障）
std::string hex_of(float v) {
    uint32_t u;
    std::memcpy(&u, &v, sizeof(u));
    std::ostringstream os;
    os << "0x" << std::hex << std::uppercase << u;
    return os.str();
}

} // namespace

// ═══════════════════ 1) compute→gradient 单次分配 ═══════════════════
// 一次配对只 assign 1 次（缓存复用）；第二次独立 gradient（缓存已消费）才再 +1。
// 改造前（compute/gradient 各 assign 一次）：配对后计数为 2 ⇒ 本断言红。
DEBUG_TEST_F(assign_state_fixture, compute_gradient_single_assign) {
    ensure_cqglw_registered();
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(cqglw_params()).ok());

    Tensor pred = make_pred();
    Tensor target({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});

    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_invoke_count()), 0);

    auto lv = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(lv.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_invoke_count()), 1);   // compute 恰 1 次

    auto gs = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(gs.ok());
    // 关键断言：gradient 命中缓存复用 compute 的分配，不二次推进状态机
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_invoke_count()), 1);

    // 缓存一次性消费：再调 gradient（无 compute）→ 独立 assign +1
    auto gs2 = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(gs2.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_invoke_count()), 2);

    // 复用一致性：缓存复用梯度 == 全新实例「gradient 单调用」的梯度
    // （两侧的分配都源自全新状态、同一输入 ⇒ 逐位同源；改造前 gradient 走
    // 第二次 assign，状态机多推进一次，此对照在阶段B 下会分叉）
    Yolov8Loss fresh;
    DEBUG_EXPECT_TRUE(fresh.setup(cqglw_params()).ok());
    auto gs_ref = fresh.gradient(pred, target);
    DEBUG_EXPECT_TRUE(gs_ref.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(fresh.assign_invoke_count()), 1);
    DEBUG_EXPECT_EQ(gs.value().size(), gs_ref.value().size());
    const auto& g1 = gs.value().values();
    const auto& g2 = gs_ref.value().values();
    size_t mism = 0;
    for (size_t i = 0; i < g1.size() && i < g2.size(); ++i)
        if (std::memcmp(&g1[i], &g2[i], sizeof(float)) != 0) ++mism;
    DEBUG_EXPECT_EQ(static_cast<int>(mism), 0);
    std::cout << "[R2A] compute+gradient assigns=" << loss.assign_invoke_count()
              << " grad_bitwise_mismatch=" << mism
              << " g0=" << hex_of(g1[0]) << std::endl;
}

// ═══════════════════ 2) evaluate 只读 ═══════════════════
// set_eval_mode(true) 下 compute：成员分配器完全不动（浅拷贝执行）——
// assign_invoke_count / phase_switch_count / q_ema_at 三处读数冻结。
// 改造前（直调成员 assign）：q_ema 每次推进、计数 +1 ⇒ 断言红。
DEBUG_TEST_F(assign_state_fixture, eval_compute_readonly) {
    ensure_cqglw_registered();
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(cqglw_params()).ok());

    Tensor pred = make_pred();
    // 小 GT（像素 [16,25.6]²）：唯一覆盖 scale0 中心 (20,20) 的候选锚 = idx 18
    // （总候选 3 ≤ topk 13 ⇒ 必被选中 ⇒ q_ema[18] > 0 可作记忆探针）
    Tensor target({1, 5}, {0.0f, 0.25f, 0.25f, 0.4f, 0.4f});

    // 先跑两次训练态 compute：挂载 q_ema 记忆，让「记忆是否变动」可测
    DEBUG_EXPECT_TRUE(loss.compute(pred, target).ok());
    DEBUG_EXPECT_TRUE(loss.gradient(pred, target).ok());
    DEBUG_EXPECT_TRUE(loss.compute(pred, target).ok());

    auto* cq = dynamic_cast<CqglwTaaAssigner*>(loss.assigner().get());
    DEBUG_EXPECT_TRUE(cq != nullptr);
    if (!cq) return;

    // 取正样本锚（idx 18 = scale0 行2列2，中心 (20,20)，本 GT 下必选中）：
    // 其 q_ema/q_align 每次非只读 assign 都会被推进 —— 只读失效时读数必变。
    const size_t probe = 18;
    const int ps = cq->phase_switch_count();
    const float q0 = cq->q_ema_at(probe);        // 已挂载且为正样本锚 ⇒ > 0
    const float qa0 = cq->q_align_at(probe);
    const int pa0 = cq->phase_a_calls();
    const size_t cnt = loss.assign_invoke_count();
    DEBUG_EXPECT_TRUE(q0 > 0.0f);                // 前提自检：记忆确实挂上了

    loss.set_eval_mode(true);
    auto ev1 = loss.compute(pred, target);
    auto ev2 = loss.compute(pred, target);
    loss.set_eval_mode(false);
    DEBUG_EXPECT_TRUE(ev1.ok() && ev2.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(ev1.value()));

    // 成员分配器状态冻结（任一变化 ⇒ 只读失效 ⇒ 红）
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_invoke_count()), static_cast<int>(cnt));
    DEBUG_EXPECT_EQ(cq->phase_switch_count(), ps);
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe) == q0);      // 未动 → 精确位级相等
    DEBUG_EXPECT_TRUE(cq->q_align_at(probe) == qa0);
    DEBUG_EXPECT_EQ(cq->phase_a_calls(), pa0);

    // 退出只读：训练路径恢复推进（+1）
    DEBUG_EXPECT_TRUE(loss.compute(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_invoke_count()), static_cast<int>(cnt + 1));
    std::cout << "[R2A] eval readonly: cnt=" << cnt << " q0=" << hex_of(q0)
              << " phase_switch=" << ps << "（三处冻结 + 退出恢复）" << std::endl;
}

// ═══════════════════ 3) 跨样本身份隔离（loss 级，修复前必红）═══════════════════
// 样本 A（GT 左上）与样本 B（GT 右下）几何不相交：A 的正样本锚在 B 中必为
// 负样本。修复前 q_ema 记忆跨样本共享 ⇒ B 的负样本权重 1+(k−1)q > 1 ⇒
// lossB_污染 > lossB_干净；R4 后换样本 switch_sample_memory 切到 B 自己的
// 记忆仓（新样本开仓为空）⇒ 与干净实例逐位相等。
// （ema_/last_neg_max_ 全局门虽共享，但 fixture 全程阶段A ⇒ 门不参与分配差异。）
DEBUG_TEST_F(assign_state_fixture, cross_sample_memory_isolation) {
    ensure_cqglw_registered();
    Tensor pred = make_pred();
    Tensor targetA({1, 5}, {0.0f, 0.1f, 0.1f, 0.5f, 0.5f});    // 像素 [6.4,32]²
    Tensor targetB({1, 5}, {0.0f, 0.6f, 0.6f, 0.95f, 0.95f});  // 像素 [38.4,60.8]²（与 A 不相交）

    // L1：跑样本 A 若干轮建立 per-anchor 记忆（compute→gradient 模拟训练配对）
    Yolov8Loss l1;
    DEBUG_EXPECT_TRUE(l1.setup(cqglw_params()).ok());
    for (int k = 0; k < 4; ++k) {
        DEBUG_EXPECT_TRUE(l1.compute(pred, targetA).ok());
        DEBUG_EXPECT_TRUE(l1.gradient(pred, targetA).ok());
    }
    auto* cq1 = dynamic_cast<CqglwTaaAssigner*>(l1.assigner().get());
    DEBUG_EXPECT_TRUE(cq1 != nullptr);
    if (cq1) {
        // 前提自检：A 的记忆确实建立了（存在 q_ema > 0 的锚）
        bool any_mem = false;
        for (size_t i = 0; i < pred_total(); ++i)
            if (cq1->q_ema_at(i) > 0.0f) { any_mem = true; break; }
        DEBUG_EXPECT_TRUE(any_mem);
    }

    // 换样本 B：身份变化 ⇒ switch 到 B 自己的记忆仓（B 首访开仓为空）⇒
    // 分配与干净实例同源，loss 应完全一致
    auto b1 = l1.compute(pred, targetB);
    DEBUG_EXPECT_TRUE(b1.ok());

    // 干净对照：全新实例直接跑 B
    Yolov8Loss l2;
    DEBUG_EXPECT_TRUE(l2.setup(cqglw_params()).ok());
    auto b2 = l2.compute(pred, targetB);
    DEBUG_EXPECT_TRUE(b2.ok());

    std::cout << "[R2B] lossB after A = " << std::setprecision(9) << b1.value()
              << " (" << hex_of(b1.value()) << ")"
              << " | clean B = " << b2.value() << " (" << hex_of(b2.value()) << ")"
              << "（修复后必须逐位相等；未重置时污染侧更大）" << std::endl;
    // 逐位断言：修复后 B 在「重置后的状态」与「全新状态」下结果完全同源
    DEBUG_EXPECT_TRUE(b1.value() == b2.value());

    // 再回样本 A：身份再次变化 → switch 回 A 自己的记忆仓（R4 持久化：A 的
    // 记忆逐位恢复而非清空）。本 fixture 全程阶段A——阶段A 的 soft/选样不读
    // q_ema/q_align，A 内负样本从未正样本化（q_ema≡0，falloff w≡1）⇒ 恢复记忆
    // 不改变本次分配 ⇒ a1 仍应与干净实例 a2 逐位相等。
    auto a1 = l1.compute(pred, targetA);
    Yolov8Loss l3;
    DEBUG_EXPECT_TRUE(l3.setup(cqglw_params()).ok());
    auto a2 = l3.compute(pred, targetA);
    DEBUG_EXPECT_TRUE(a1.ok() && a2.ok());
    DEBUG_EXPECT_TRUE(a1.value() == a2.value());
    std::cout << "[R2B] back to A (memory restored): " << a1.value() << " vs clean "
              << a2.value() << std::endl;
}

// ═══════════════════ 4) reset_anchor_memory 机制（分配器级对照）═══════════════════
// 三组：污染（不重置）/ 重置后 / 全新实例。断言：
//   ① 污染组在 A 的正样本锚（B 中为负）权重 > 1（污染可见，证明该机制必要）；
//   ② 重置组与全新组 target_scores/target_weights 逐位一致（重置充分）；
//   ③ reset 为完全记忆复位（清活跃两向量 + 记忆仓），诊断计数（phase_a_calls）不动。
DEBUG_TEST_F(assign_state_fixture, reset_anchor_memory_mechanism) {
    // ── 构造分配器直调输入：8×8 网格（stride 8，S=64），60px 方框 ──
    const int H = 8, W = 8;
    std::vector<std::pair<float, float>> centers;
    std::vector<std::array<float, 4>> boxes;
    for (int h = 0; h < H; ++h) {
        for (int w = 0; w < W; ++w) {
            const float cx = (w + 0.5f) * 8.0f;
            const float cy = (h + 0.5f) * 8.0f;
            centers.emplace_back(cx, cy);
            boxes.push_back({cx - 30.0f, cy - 30.0f, cx + 30.0f, cy + 30.0f});
        }
    }
    std::vector<std::vector<float>> scores(centers.size(), {0.0f});   // sigmoid=0.5
    const std::vector<training::Target> gtA = {training::Target{0, 6.f, 6.f, 32.f, 32.f}};
    const std::vector<training::Target> gtB = {training::Target{0, 38.f, 38.f, 61.f, 61.f}};

    CqglwTaaAssigner asg;
    for (int k = 0; k < 5; ++k) {
        auto r = asg.assign(centers, boxes, scores, gtA);
        DEBUG_EXPECT_TRUE(r.ok());
    }
    // 锚 (12,12) = 行1列1 → idx 9：A 的正样本锚（中心 ∈ [6,32]²、IoU>0）
    DEBUG_EXPECT_TRUE(asg.q_ema_at(9) > 0.0f);   // 记忆已建立

    // 污染对照：保留记忆直接跑 B
    CqglwTaaAssigner contam = asg;
    auto r_contam = contam.assign(centers, boxes, scores, gtB);
    DEBUG_EXPECT_TRUE(r_contam.ok());

    // 重置：只清 per-anchor 记忆
    const int pa_before = asg.phase_a_calls();
    asg.reset_anchor_memory();
    DEBUG_EXPECT_TRUE(asg.q_ema_at(9) == -1.0f);          // 记忆已清（未挂载返回 -1）
    DEBUG_EXPECT_TRUE(asg.q_align_at(9) == -1.0f);
    DEBUG_EXPECT_EQ(asg.phase_a_calls(), pa_before);      // 诊断计数不被 reset 清除
    auto r_reset = asg.assign(centers, boxes, scores, gtB);
    DEBUG_EXPECT_TRUE(r_reset.ok());

    // 全新实例直接跑 B
    CqglwTaaAssigner fresh;
    auto r_fresh = fresh.assign(centers, boxes, scores, gtB);
    DEBUG_EXPECT_TRUE(r_fresh.ok());

    // ① 污染可见：idx9 在 B 中为负样本，权重被 A 的 q_ema 抬高（>1）；
    //    全新组未挂载 ⇒ 恒 1
    DEBUG_EXPECT_TRUE(r_contam.value().target_weights[9] > 1.05f);
    DEBUG_EXPECT_TRUE(r_fresh.value().target_weights[9] == 1.0f);
    DEBUG_EXPECT_TRUE(r_reset.value().target_weights[9] == 1.0f);

    // ② 重置充分：scores/weights 与全新实例逐位一致（记忆是唯一差异源；
    //    ema_/last_neg_max_ 虽不同但两组都稳定在阶段A ⇒ 不参与分配）
    size_t diff = 0;
    const auto& rr = r_reset.value();
    const auto& rf = r_fresh.value();
    DEBUG_EXPECT_EQ(rr.target_scores.size(), rf.target_scores.size());
    DEBUG_EXPECT_EQ(rr.target_weights.size(), rf.target_weights.size());
    for (size_t i = 0; i < rr.target_scores.size() && i < rf.target_scores.size(); ++i) {
        if (std::memcmp(&rr.target_scores[i], &rf.target_scores[i], sizeof(float)) != 0) ++diff;
        if (std::memcmp(&rr.target_weights[i], &rf.target_weights[i], sizeof(float)) != 0) ++diff;
    }
    DEBUG_EXPECT_EQ(static_cast<int>(diff), 0);

    // ③ 污染组与重置组确实不同（区分力：若实现没生效，两组相等 ⇒ ① 已红，
    //    此处再钉一次权重差异）
    bool any_w_diff = false;
    for (size_t i = 0; i < r_contam.value().target_weights.size(); ++i)
        if (r_contam.value().target_weights[i] != rr.target_weights[i]) { any_w_diff = true; break; }
    DEBUG_EXPECT_TRUE(any_w_diff);

    std::cout << "[R2B] w[9] contam=" << r_contam.value().target_weights[9]
              << " reset=" << rr.target_weights[9]
              << " fresh=" << rf.target_weights[9]
              << " | reset-vs-fresh bitwise diff=" << diff << std::endl;
}

// ═══════════════════ 5) switch_sample_memory 持久化（分配器直调核心钉子）═══════════════════
// 流程：切 A → assign(gtA)×4 建记忆 → 切 B（隔离：idx9 归 0/变值）→
//      **不 assign** 直接切回 A → q_ema[9] 逐位恢复（持久化恢复）→
//      同 key 再切幂等不丢（再断一次相等）。
// 若有人把 switch 改回「清空」语义，「切回 A 逐位恢复」断言必红。
DEBUG_TEST_F(assign_state_fixture, switch_sample_memory_persists) {
    // ── 构造分配器直调输入：同第 4 用例 8×8 网格、60px 方框（scores 全 0 → 全程阶段A）──
    const int H = 8, W = 8;
    std::vector<std::pair<float, float>> centers;
    std::vector<std::array<float, 4>> boxes;
    for (int h = 0; h < H; ++h) {
        for (int w = 0; w < W; ++w) {
            const float cx = (w + 0.5f) * 8.0f;
            const float cy = (h + 0.5f) * 8.0f;
            centers.emplace_back(cx, cy);
            boxes.push_back({cx - 30.0f, cy - 30.0f, cx + 30.0f, cy + 30.0f});
        }
    }
    std::vector<std::vector<float>> scores(centers.size(), {0.0f});   // sigmoid=0.5
    const std::vector<training::Target> gtA = {training::Target{0, 6.f, 6.f, 32.f, 32.f}};
    const std::vector<training::Target> gtB = {training::Target{0, 38.f, 38.f, 61.f, 61.f}};

    const uint64_t kA = 0xAAAAull;
    const uint64_t kB = 0xBBBBull;
    CqglwTaaAssigner asg;

    // 切到样本 A（首访开仓，活跃空）
    asg.switch_sample_memory(kA);
    for (int k = 0; k < 4; ++k) {
        auto r = asg.assign(centers, boxes, scores, gtA);
        DEBUG_EXPECT_TRUE(r.ok());
    }
    // 锚 (12,12) = 行1列1 → idx 9：A 的正样本锚，记忆建立
    const float q_a = asg.q_ema_at(9);
    DEBUG_EXPECT_TRUE(q_a > 0.0f);

    // 切到样本 B：A 记忆存仓、B 新开仓（隔离生效）→ idx9 不再是 A 的记忆值
    asg.switch_sample_memory(kB);
    auto rb = asg.assign(centers, boxes, scores, gtB);
    DEBUG_EXPECT_TRUE(rb.ok());
    const float q_b = asg.q_ema_at(9);
    // B 记忆里 idx9 ≈ 0（idx9 不在 gtB 内，从未正样本化）或至少与 A 不同值 ⇒ 隔离
    DEBUG_EXPECT_TRUE(q_b != q_a);

    // 不 assign 直接切回 A：A 自己的记忆逐位恢复（持久化恢复生效）
    asg.switch_sample_memory(kA);
    const float q_a2 = asg.q_ema_at(9);
    DEBUG_EXPECT_TRUE(q_a2 == q_a);   // 浮点逐位相等（恢复的是存仓原值）

    // 同 key 再次 switch：幂等，活跃记忆不丢
    asg.switch_sample_memory(kA);
    DEBUG_EXPECT_TRUE(asg.q_ema_at(9) == q_a2);

    std::cout << "[R4] switch persistence: qA=" << hex_of(q_a)
              << " qB=" << hex_of(q_b)
              << " qA_restored=" << hex_of(q_a2)
              << "（切回 A 逐位恢复 + 同 key 幂等）" << std::endl;
}

// ═══════════════════ 单图不变性：同一样本跨步记忆保留 ═══════════════════
// 单图 dataset：target 内容逐步不变 ⇒ 指纹恒定 ⇒ 永不 reset ⇒
// q_ema 记忆跨步累积（与旧行为一致）。本用例钉住该语义：多轮
// compute→gradient 后记忆仍在（若误判「每样本都重置」⇒ 记忆永远为 0 ⇒ 红）。
DEBUG_TEST_F(assign_state_fixture, single_sample_memory_persists_across_steps) {
    ensure_cqglw_registered();
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(cqglw_params()).ok());
    Tensor pred = make_pred();
    Tensor target({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});   // 同一「样本」跨步

    for (int step = 0; step < 4; ++step) {
        DEBUG_EXPECT_TRUE(loss.compute(pred, target).ok());
        DEBUG_EXPECT_TRUE(loss.gradient(pred, target).ok());
    }
    auto* cq = dynamic_cast<CqglwTaaAssigner*>(loss.assigner().get());
    DEBUG_EXPECT_TRUE(cq != nullptr);
    if (!cq) return;
    bool any_mem = false;
    for (size_t i = 0; i < pred_total(); ++i)
        if (cq->q_ema_at(i) > 0.0f) { any_mem = true; break; }
    DEBUG_EXPECT_TRUE(any_mem);   // 单图记忆跨步累积保留
    std::cout << "[R2B] single-sample memory persists: q_ema sampled ok"
              << " assigns=" << loss.assign_invoke_count() << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}

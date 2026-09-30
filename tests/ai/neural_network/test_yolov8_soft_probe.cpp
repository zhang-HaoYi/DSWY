// test_yolov8_soft_probe.cpp - 症状2 soft 分布诊断探针（只读观测）
//
// 取证背景（R2b 历史缺陷，R4 已修）：note_sample_identity 对 target 做 FNV-1a
// 指纹，旧实现换样本即 reset_anchor_memory() 清空 q_ema_/q_align_。多图训练
// 每 batch 内样本交替 ⇒ 每次 assign 前记忆都被清空：
//   · 阶段B soft = min(1, q_ema_i/gtmin)（cqglw_taa_assigner.cpp soft 公式）——
//     记忆恒空 ⇒ 阶段B 正样本 soft 恒 ≡ 0（正样本分类目标被压到 0）；
//   · 负样本 w = 1+(k−1)·q_ema —— 记忆恒空 ⇒ w 恒 ≡ 1，falloff 压制失效；
//   · 单图指纹不变、从不切换 ⇒ 记忆跨步累积 ⇒ 一切正常（对照组）。
// R4 修复：换样本改 switch_sample_memory 切到该样本身份自己的记忆（持久化），
// 生产链路多图记忆应与单图同量级累积。
//
// Part 1：分配器直调四组对照（全新实例各 40 次 assign）
//   MULTI   —— 策略对照：每样本清空（R4 已否决的重置方案行为存档）；
//   SINGLE  —— 单图对照：从不切换，恒用 gtA（记忆正常累积）；
//   POLLUTE —— R2b 修复前旧行为参照：从不重置，GT 交替 A/B（跨样本记忆污染）；
//   SWITCH  —— 生产语义的分配器级视图：每轮 switch_sample_memory 按样本身份
//              切仓（交替 A/B），记忆按样本持久化累积（R4 修复后行为）。
// Part 2：Yolov8Loss 真实链路（compute→读 last_train_assign→gradient 循环 40 轮，
//   target 每轮交替），确认 R4 switch 在 compute→gradient 循环里真实生效
//   （阶段B soft_max 应 > 0.05，忘接线则恒 0）。
//
// 断言原则（结构性，避免把历史缺陷行为钉死）：
//   · 各组门都必须打开、阶段B 都出现过 num_pos>0（探针有效性前提）；
//   · SINGLE 阶段B soft_max > 0.1（单图记忆确实能抬升 —— 对照有效性）；
//   · SWITCH 阶段B soft_max > 0.1（R4 持久化生效 —— 修复有效性，同 SINGLE 量级）；
//   · Part2 阶段B soft_max > 0.05（真实链路记忆真的持久累积）；
//   · 【不断言】MULTI 的 soft==0（那是已否决清空策略的存档行为，只打印【证据】行）。
// 不引入 hex 金标（只在 MSVC 下有意义）。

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
#include <cstddef>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <limits>

using namespace AI::neural_network;
using namespace AI::neural_network::loss;
using AI::neural_network::training::CqglwTaaAssigner;

class soft_probe_fixture : public debug::test::test_fixture {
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

// 总 pred 元素数（per-scale：每尺度 cls 平面 nc*H*W + reg 平面 64*H*W）
size_t pred_total() {
    const size_t S = 64;
    const int per_anchor = 1 + 16 * 4;
    return ((S / 8) * (S / 8) + (S / 4) * (S / 4) + (S / 2) * (S / 2)) *
           static_cast<size_t>(per_anchor);
}

// ─── 单次 assign 结果的观测统计（正/负样本分流）───
struct ProbeStat {
    int num_pos = 0;
    bool has_pos = false;
    float soft_min = 0.0f, soft_mean = 0.0f, soft_max = 0.0f;
    float frac_soft_lt005 = 0.0f;   // 正样本中 soft<0.05 占比
    int num_neg = 0;
    bool has_neg = false;
    float wneg_mean = 0.0f, wneg_max = 0.0f;
    float frac_wneg_gt101 = 0.0f;   // 负样本中 w>1.01 占比
};

ProbeStat stat_of(const training::AssignerResult& r) {
    ProbeStat s;
    float soft_sum = 0.0f;
    int soft_lt = 0;
    float w_sum = 0.0f;
    int w_gt = 0;
    s.soft_min = std::numeric_limits<float>::max();
    s.wneg_max = std::numeric_limits<float>::lowest();
    for (size_t i = 0; i < r.target_classes.size(); ++i) {
        if (r.target_classes[i] >= 0) {
            // 正样本：soft 取 target_scores
            const float v = (i < r.target_scores.size()) ? r.target_scores[i] : 0.0f;
            ++s.num_pos;
            s.has_pos = true;
            soft_sum += v;
            s.soft_min = std::min(s.soft_min, v);
            s.soft_max = std::max(s.soft_max, v);
            if (v < 0.05f) ++soft_lt;
        } else {
            // 负样本：w 取 target_weights（分配器未填充时为空 = 恒 1）
            const float w = (i < r.target_weights.size()) ? r.target_weights[i] : 1.0f;
            ++s.num_neg;
            s.has_neg = true;
            w_sum += w;
            s.wneg_max = std::max(s.wneg_max, w);
            if (w > 1.01f) ++w_gt;
        }
    }
    if (s.has_pos) {
        s.soft_mean = soft_sum / static_cast<float>(s.num_pos);
        s.frac_soft_lt005 = static_cast<float>(soft_lt) / static_cast<float>(s.num_pos);
    } else {
        s.soft_min = 0.0f;
    }
    if (s.has_neg) {
        s.wneg_mean = w_sum / static_cast<float>(s.num_neg);
        s.frac_wneg_gt101 = static_cast<float>(w_gt) / static_cast<float>(s.num_neg);
    } else {
        s.wneg_max = 0.0f;
    }
    return s;
}

// 探针行打印（tag 允许 [PROBE] / [PROBE-LOSS] 复用同款格式）
void print_probe(const char* tag, const char* group, int call, bool phase_b,
                 float ema, const ProbeStat& s) {
    std::ostringstream os;
    os << tag << " group=" << group << " call=" << call
       << " phase=" << (phase_b ? "B" : "A")
       << " ema=" << std::fixed << std::setprecision(4) << ema
       << " num_pos=" << s.num_pos;
    os << " soft(min/mean/max)=";
    if (s.has_pos)
        os << std::setprecision(4) << s.soft_min << "/" << s.soft_mean << "/" << s.soft_max;
    else
        os << "n/a";
    os << " frac_soft_lt_0.05=";
    if (s.has_pos) os << std::setprecision(3) << s.frac_soft_lt005; else os << "n/a";
    os << " wneg(mean/max)=";
    if (s.has_neg) os << std::setprecision(4) << s.wneg_mean << "/" << s.wneg_max;
    else os << "n/a";
    os << " frac_wneg_gt_1.01=";
    if (s.has_neg) os << std::setprecision(3) << s.frac_wneg_gt101; else os << "n/a";
    std::cout << os.str() << std::endl;
}

// 组级聚合（跨 40 次 assign）
struct GroupAgg {
    int calls = 0;
    int phase_switch = 0;          // A→B 切换次数（phase_switch_count）
    int phase_b_calls = 0;         // 阶段B 内次数
    int phase_b_pos_calls = 0;     // 阶段B 内 num_pos>0 的次数
    float phase_b_soft_max = -1.0f;// 阶段B 正样本 soft 最大值（-1 = 无数据）
    float wneg_max = 0.0f;         // 全程负样本 w 最大值
};

// 汇总行（每组结束打一条）
void print_group_sum(const char* group, const GroupAgg& a) {
    std::ostringstream os;
    os << "[PROBE-SUM] group=" << group
       << " calls=" << a.calls
       << " phase_switch=" << a.phase_switch
       << " phaseB_calls=" << a.phase_b_calls
       << " phaseB_pos_calls=" << a.phase_b_pos_calls
       << " phaseB_soft_max=";
    if (a.phase_b_soft_max < 0.0f)
        os << "n/a";
    else
        os << std::fixed << std::setprecision(6) << a.phase_b_soft_max;
    os << " wneg_max=" << std::fixed << std::setprecision(4) << a.wneg_max;
    std::cout << os.str() << std::endl;
}

} // namespace

// ═══════════════════ Part 1：分配器直调三组对照 ═══════════════════
// 几何同 test_yolov8_assign_state.cpp 第 4 用例：8×8 网格、锚中心 (w+0.5)*8、
// pred 框 cx±30（60px 方框）、gtA/gtB 不相交、pred_scores 全 -2.0
// （sigmoid≈0.119 → 负样本 negMax 低 → 门约 9 次后开）。
DEBUG_TEST_F(soft_probe_fixture, assigner_multi_single_pollute_probe) {
    ensure_cqglw_registered();

    // ── 构造分配器直调输入 ──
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
    // 1 类、logit=-2 → sigmoid≈0.119：负样本 negMax 低，门约 9 次后开
    std::vector<std::vector<float>> scores(centers.size(), {-2.0f});
    const std::vector<training::Target> gtA = {training::Target{0, 6.f, 6.f, 32.f, 32.f}};
    const std::vector<training::Target> gtB = {training::Target{0, 38.f, 38.f, 61.f, 61.f}};

    const int kCalls = 40;

    // ── 四组运行器：mode 决定记忆策略；alternate=GT A/B 交替 ──
    //   mode 0 = MULTI：每样本清空（R4 已否决的重置方案行为存档）
    //   mode 1 = 不切换（SINGLE 恒 gtA / POLLUTE 交替）
    //   mode 2 = SWITCH：每轮按样本身份 switch_sample_memory 切仓（R4 生产语义）
    auto run_group = [&](const char* name, int mode, bool alternate) -> GroupAgg {
        CqglwTaaAssigner asg;   // 全新实例
        GroupAgg agg;
        for (int k = 1; k <= kCalls; ++k) {
            const bool is_b = alternate && (k % 2 == 0);
            const auto& gt = is_b ? gtB : gtA;
            if (mode == 0)
                asg.reset_anchor_memory();   // 存档：每样本清空策略
            else if (mode == 2)
                asg.switch_sample_memory(is_b ? 0xBBBBull : 0xAAAAull);  // R4：按样本身份切仓
            auto r = asg.assign(centers, boxes, scores, gt);
            if (!r.ok()) {
                std::cout << "[PROBE] group=" << name << " call=" << k
                          << " assign FAILED: " << r.error_string() << std::endl;
                DEBUG_EXPECT_TRUE(false);
                break;
            }
            const ProbeStat st = stat_of(r.value());
            const bool pb = asg.in_phase_b();
            // 打印节流：阶段B 每次都打；阶段A 首行 + 每 5 次打一行防刷屏
            if (pb || k == 1 || k % 5 == 0)
                print_probe("[PROBE]", name, k, pb, asg.ema_value(), st);

            ++agg.calls;
            if (pb) {
                ++agg.phase_b_calls;
                if (st.num_pos > 0) {
                    ++agg.phase_b_pos_calls;
                    agg.phase_b_soft_max = std::max(agg.phase_b_soft_max, st.soft_max);
                }
            }
            if (st.has_neg) agg.wneg_max = std::max(agg.wneg_max, st.wneg_max);
        }
        agg.phase_switch = asg.phase_switch_count();
        print_group_sum(name, agg);
        return agg;
    };

    std::cout << "── [PROBE] Part1 四组对照开始（各 40 次 assign，全新实例）──" << std::endl;
    const GroupAgg multi   = run_group("MULTI",   /*mode=*/0, /*alternate=*/true);
    const GroupAgg single  = run_group("SINGLE",  /*mode=*/1, /*alternate=*/false);
    const GroupAgg pollute = run_group("POLLUTE", /*mode=*/1, /*alternate=*/true);
    const GroupAgg swit    = run_group("SWITCH",  /*mode=*/2, /*alternate=*/true);   // R4 生产语义

    // ── 结论行（数值全部来自上面实测聚合，不许硬编码）──
    {
        std::ostringstream os;
        os << std::fixed << std::setprecision(6);
        // 【证据1】MULTI 阶段B soft
        os << "【证据1】MULTI 阶段B soft_max=" << multi.phase_b_soft_max;
        if (multi.phase_b_soft_max >= 0.0f && multi.phase_b_soft_max < 0.05f)
            os << " → 恒≈0（正样本分类目标被压 0）";
        else
            os << " → 非零（与假设不符，如实记录）";
        std::cout << os.str() << std::endl;
    }
    {
        std::ostringstream os;
        os << std::fixed << std::setprecision(6);
        // 【证据2】MULTI 负样本 w
        os << "【证据2】MULTI 负样本 w_max=" << multi.wneg_max;
        if (multi.wneg_max <= 1.0001f)
            os << " → 恒 1（falloff 压制失效）";
        else
            os << " → 非 1（与假设不符，如实记录）";
        std::cout << os.str() << std::endl;
    }
    {
        std::ostringstream os;
        os << std::fixed << std::setprecision(6);
        os << "【证据3】SINGLE 阶段B soft_max=" << single.phase_b_soft_max
           << "（记忆正常累积的对照）";
        std::cout << os.str() << std::endl;
    }
    {
        std::ostringstream os;
        os << std::fixed << std::setprecision(6);
        os << "【证据4】POLLUTE 阶段B soft_max=" << pollute.phase_b_soft_max
           << "（旧行为非零 = R2b 前软目标存在但跨样本污染）";
        std::cout << os.str() << std::endl;
    }
    {
        std::ostringstream os;
        os << std::fixed << std::setprecision(6);
        os << "【证据-SWITCH】SWITCH 阶段B soft_max=" << swit.phase_b_soft_max
           << "（R4 按样本身份切仓：记忆持久累积，应达 SINGLE 量级）";
        std::cout << os.str() << std::endl;
    }

    // ── 结构性断言（不钉死 MULTI 已否决策略的存档行为）──
    // ① 四组门都必须打开（否则探针无意义）
    DEBUG_EXPECT_TRUE(multi.phase_switch >= 1);
    DEBUG_EXPECT_TRUE(single.phase_switch >= 1);
    DEBUG_EXPECT_TRUE(pollute.phase_switch >= 1);
    DEBUG_EXPECT_TRUE(swit.phase_switch >= 1);
    // ② 四组阶段B 内都出现过 num_pos>0（否则 soft 统计为空）
    DEBUG_EXPECT_TRUE(multi.phase_b_pos_calls > 0);
    DEBUG_EXPECT_TRUE(single.phase_b_pos_calls > 0);
    DEBUG_EXPECT_TRUE(pollute.phase_b_pos_calls > 0);
    DEBUG_EXPECT_TRUE(swit.phase_b_pos_calls > 0);
    // ③ SINGLE 阶段B soft_max > 0.1（单图记忆确实能抬升；理论值≈0.38，余量足够）
    DEBUG_EXPECT_TRUE(single.phase_b_soft_max > 0.1f);
    // ④ SWITCH 阶段B soft_max > 0.1（R4 持久化生效，单样本记忆累积应达 SINGLE
    //    量级 ≈0.37；若红说明切仓没生效/记忆被清空）
    DEBUG_EXPECT_TRUE(swit.phase_b_soft_max > 0.1f);
    // ⑤ 不断言 MULTI 的 soft==0 —— 那是已否决清空策略的存档行为（只打印【证据】）。
}

// ═══════════════════ Part 2：Yolov8Loss 真实链路验证 ═══════════════════
// 确认 R4 的 switch_sample_memory 在 compute→gradient 循环里真实生效：
// target 每轮交替 A/B（指纹变化 → note_sample_identity → switch_sample_memory
// 按样本身份切仓），每样本记忆跨轮持久累积 ⇒ 阶段B soft_max 应 > 0.05
//（若忘接线（仍走清空）此断言必红）。
// 每轮 compute 恰一次 assign（R2a 缓存），gradient 只消费不二次推进。
//
// pred 布局按 yolov8_loss.cpp compute 解析段真实实现（与简报的 per-anchor 交错
// 描述不同，以真实代码为准）：**per-scale 平面布局**，cls_first ⇒ 每尺度先
// nc*H*W 的 cls 平面、再 64*H*W 的 reg 平面，offset 按尺度推进；本例 nc=1。
// cls 平面全 -2.0（开门条件：sigmoid≈0.119 → 约 9 次 assign 后门开）；
// reg 平面小正弦（DFL 解码≈7.5 格 × stride ≈ 60px/边 ⇒ 约 120px 方框，与 GT 有交叠）。
namespace {

Tensor make_probe_pred() {
    std::vector<float> d(pred_total(), 0.0f);
    // reg 平面：确定性小正弦
    for (size_t i = 0; i < d.size(); ++i)
        d[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    // cls 平面覆盖为 -2.0（cls_first：每尺度块首 H*W 个元素，nc=1）。
    // hws 必须与 cqglw_params 的 scale_sizes {8,8}/{4,4}/{2,2} 一致（64/16/4）——
    // 曾误写成 (S/8)²/(S/4)²/(S/2)²={64,256,1024}，导致 scale2 cls 平面（offset 5200）
    // 漏覆盖读到正弦值 ⇒ negMax≈0.52、门永不开。
    const size_t hws[3] = {8 * 8, 4 * 4, 2 * 2};
    size_t off = 0;
    for (size_t hw : hws) {
        for (size_t k = 0; k < hw; ++k) d[off + k] = -2.0f;
        off += hw + 64 * hw;   // 每尺度推进 cls_size + reg_size
    }
    return Tensor({d.size()}, d);
}

} // namespace

DEBUG_TEST_F(soft_probe_fixture, loss_multisample_reset_probe) {
    ensure_cqglw_registered();
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(cqglw_params()).ok());

    Tensor pred = make_probe_pred();
    const Tensor targetA({1, 5}, {0.0f, 0.1f, 0.1f, 0.5f, 0.5f});    // 像素 [6.4,32]²
    const Tensor targetB({1, 5}, {0.0f, 0.6f, 0.6f, 0.95f, 0.95f});  // 像素 [38.4,60.8]²（与 A 不相交）

    auto* cq = dynamic_cast<CqglwTaaAssigner*>(loss.assigner().get());
    DEBUG_EXPECT_TRUE(cq != nullptr);
    if (!cq) return;

    const int kRounds = 40;
    int phase_b_calls = 0, phase_b_pos_calls = 0;
    float phase_b_soft_max = -1.0f;
    float wneg_max_all = 0.0f;

    std::cout << "── [PROBE-LOSS] Part2 真实链路开始（40 轮 compute→gradient，target 交替 A/B）──"
              << std::endl;

    for (int k = 1; k <= kRounds; ++k) {
        const Tensor& tgt = (k % 2 == 0) ? targetB : targetA;
        auto lv = loss.compute(pred, tgt);
        DEBUG_EXPECT_TRUE(lv.ok());
        if (!lv.ok()) break;

        // compute 后、gradient 前：R2a 缓存有效 → last_train_assign 非空
        const training::AssignerResult* ar = loss.last_train_assign();
        DEBUG_EXPECT_TRUE(ar != nullptr);
        if (!ar) break;

        const ProbeStat st = stat_of(*ar);
        const bool pb = cq->in_phase_b();
        // 打印节流：阶段B 每轮打；阶段A 首轮 + 每 5 轮打一行防刷屏
        if (pb || k == 1 || k % 5 == 0)
            print_probe("[PROBE-LOSS]", "LOSS-MULTI", k, pb, cq->ema_value(), st);

        if (pb) {
            ++phase_b_calls;
            if (st.num_pos > 0) {
                ++phase_b_pos_calls;
                phase_b_soft_max = std::max(phase_b_soft_max, st.soft_max);
            }
        }
        if (st.has_neg) wneg_max_all = std::max(wneg_max_all, st.wneg_max);

        // gradient 消费缓存（一次性）：消费后 last_train_assign 应归空
        auto gs = loss.gradient(pred, tgt);
        DEBUG_EXPECT_TRUE(gs.ok());
        DEBUG_EXPECT_TRUE(loss.last_train_assign() == nullptr);
    }

    std::cout << "[PROBE-LOSS-SUM] calls=" << loss.assign_invoke_count()
              << " phase_switch=" << cq->phase_switch_count()
              << " phaseB_calls=" << phase_b_calls
              << " phaseB_pos_calls=" << phase_b_pos_calls
              << " phaseB_soft_max=" << std::fixed << std::setprecision(6)
              << phase_b_soft_max
              << " wneg_max=" << std::setprecision(4) << wneg_max_all
              << std::endl;

    // 【证据5】loss 级多图链路（数值来自实测聚合；R4 后期望非零）
    {
        std::ostringstream os;
        os << std::fixed << std::setprecision(6);
        os << "【证据5】loss 级多图链路阶段B soft_max=" << phase_b_soft_max;
        if (phase_b_soft_max >= 0.0f && phase_b_soft_max < 0.05f)
            os << " → ≈0（R4 持久化未生效/接线缺失：真实链路记忆仍被清空，异常）";
        else
            os << " → 非零（R4 持久化生效：真实链路每样本记忆跨轮累积）";
        std::cout << os.str() << std::endl;
    }

    // ── 断言：门打开；阶段B 出现过 num_pos>0；每 compute 恰 1 次 assign；
    //    阶段B soft_max > 0.05（R4 生产链路记忆真的持久累积 —— 若忘接线必红）──
    DEBUG_EXPECT_TRUE(cq->phase_switch_count() >= 1);
    DEBUG_EXPECT_TRUE(phase_b_pos_calls > 0);
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_invoke_count()), kRounds);
    DEBUG_EXPECT_TRUE(phase_b_soft_max > 0.05f);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}

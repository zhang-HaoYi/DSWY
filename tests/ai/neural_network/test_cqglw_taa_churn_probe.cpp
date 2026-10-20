// test_cqglw_taa_churn_probe.cpp - CQGLW_TAA 换人（churn）定量化探针
//
// ─── 目的 ───
// 用户假设：仓内 CQGLW 分配器「冲突=按 GT 序号先到先得 + 阶段A 选样键=裸 score」
// 比官方（冲突归最高 IoU、选样键 align 含几何）更易引发换人（正样本身份/GT 归属
// 逐步翻转）；历史实测「换人十分频繁」但未定量。本探针把换人变成数字：逐步度量
// 并分阶段（A/B）×场景（单框/密集重叠）对比，为后续修复（阶段A 键上滑窗 / 冲突
// 改最高 IoU）提供基线。
//
// ─── 纯只读探针、缺省零 src/include 改动 ───
// 本文件只新增测试 .cpp：不改 src/include/CMake（父侧登记）。全部断言基于
// 公开 API：assign()/configure()（键 topk/align_ema + T10 新增
// stage_a_score_ema/conflict_rule）与公开访问器 in_phase_b()/ema_value()/
// stage_a_score_ema()/conflict_rule()/score_ema_at()；候选谓词复刻（S3）与
// IoU 均在测试内独立实现。（T10 R1：两缺省保旧开关随本任务入 src/include，
// 与本探针同轮交付；缺省 λ=0/order 行为位级不变——旧 6 用例原断言不改。）
//
// ─── 度量定义（对连续两次 assign 调用 t-1→t）───
//   P_t = 本次被分配为正的 anchor 下标集合（AssignerResult::target_gt_inds[i] ≥ 0；
//         表格列 npos 即 |P_t|）
//   Jaccard_t = |P_t∩P_{t-1}| / |P_t∪P_{t-1}|   （并集空 → 记 1.0）
//   flip_t    = #{i∈P_t∩P_{t-1} : gt_t(i)≠gt_{t-1}(i)} / |P_t∩P_{t-1}|
//               （交集空 → 记 0.0）
//   首次 assign 无前驱，用作基准（prime/burn 末次调用），其后每步计 1 个度量值。
//
// ─── 场景（全部固定种子伪随机；xorshift 自写，不依赖 <random> 实现差异）───
//   S0 控制：零抖动、同一输入连续 assign，阶段A/B 各一组，断言 J=1.0 且 flip=0。
//   S1 抖动基线：单框（1 GT）与密集（8 相邻重叠 GT 簇）两场景 × 阶段 A/B 共 4 臂，
//       T=30 步；每步 box 中心相对基准 ±2px、logit ±0.3（基准偏移式抖动，步间差
//       因此最高 ±4px/±0.6）；输出逐步表格（step/phase/|P|/Jaccard/flip）与全程均值。
//   S2 冲突翻转金标：两步手工输入——锚恰在 GT0 topk 边缘，第 2 步微扰 score 使其
//       跌出 GT0 topk、同时进 GT1 topk 被序号更大的 GT1 抢占 → 手算 flip=1、J=1/3。
//   S3 IoU>0 门槛触发率（N1 降级验证）：复刻候选谓词「center∈GT 且 IoU≤0 计数」
//       在 S1 输入上统计打印；另构造零尺寸 pred 框（必触发，断言>0）与正常框
//       （断言==0），手算见用例。
//   S4 阶段B 滑窗对照：同一抖动序列 align_ema=0 vs 0.9 各跑 S1 密集场景，打印两组
//       均值，方向性断言 flip(λ=0) ≥ flip(0.9)。
//   S5 换人修复对照臂（T10 R1，追加；不改旧 6 用例与其断言）：
//     S5-arms：复用 S1 dense 场景/同抖动种子/阶段A/T=30，三臂——(a) ema 臂
//       stage_a_score_ema=0.9、(b) iou 臂 conflict_rule=iou、(c) 双开臂；
//       打印 CHURN_SUMMARY 与基线（S1 dense-A 0.4284/0.1671）对照；
//       硬断言：ema 臂 meanJ>0.7 且 meanFlip<0.05（都断言，不放宽阈值）。
//     S5-ema-gold：A2 数值金标（λ=0.9 EMA 链精确值 ×3 步 + raw 翻转而 EMA 不翻
//       的两步构造）+ 两键配置值域域断言。
//     S5-conflict-gold：冲突归属语义金标——同一锚进两 GT topk 且后序号 GT IoU
//       更大，order 归先 GT、iou 归后 GT，双模式各断言一次（手算）。
//
// ─── 阶段控制（每臂独立 assigner 实例——q_ema/q_align 跨步演化是被测对象）───
//   阶段A 臂：背景锚 logit=ln9（sigmoid≈0.9）⇒ last_neg_max ≥ sigmoid(ln9−0.3)
//       ≈0.8696；ema 由归纳恒 ≥0.8696 ≥0.5 ⇒ in_phase_b()==false 全程成立。
//   阶段B 臂：全体 logit=−ln9（sigmoid≈0.1）⇒ 任意负样本 sigmoid ≤
//       sigmoid(−ln9+0.3)≈0.1304 <0.5；起始 burn-in（基准输入）至
//       in_phase_b()==true 后才开始计入统计；开门后
//       ema ≤ 0.9×0.5+0.1×0.1304 ≈0.463 <0.5 ⇒ 永不回关。
//
// ─── 金标/手算清单（16 处）───
//   ① S0-A J≡1（同输入重入 → 键数组逐位相同 → 确定性选择 → P 恒等）
//   ② S0-A flip≡0（P 恒等且 target_gt_inds 逐位不变）
//   ③ S0-B burn==9（ema 链 1.0→0.91→…→0.53046721 第8次→0.487420489 第9次<0.5）
//   ④ S0-B J≡1（q_align 解析解 q^{(t)}=rep·(1−λ^t) 共享正因子 → 排序≡rep 排序）
//   ⑤ S0-B flip≡0（同 ④ 归属恒定）
//   ⑥ S2 flip=1.0 精确（交集恰 {a0} 且 gt 0→1）
//   ⑦ S2 J=1/3 精确（并集 {a0,a1,a2}）
//   ⑧ S2 归属链（score→sigmoid→排名→topk 边界逐步手算）
//   ⑨ S2 门恒 A（步2 ema = 0.9×1.0+0.1×0.5 = 0.95 ≥0.5 手算）
//   ⑩ S3 退化构造 trig>0（零宽框 IoU=0 手算）
//   ⑪ S3 正常构造 trig==0（IoU = 10000/25600 = 0.390625 手算）
//   ⑫ S4 方向性 flip(λ=0) ≥ flip(0.9)（滑窗平滑排名抖动的手写理由）
//   ⑬ S5-ema-gold EMA 链精确值（λ=0.9：key1=0.1×0.5=0.05、
//      key2=0.9×0.05+0.1×0.7310586=0.11810586、key3=0.9×0.11810586+0.1×0.2689414=0.13318941）
//   ⑭ S5-ema-gold raw 翻转而 EMA 不翻（两步构造手算键值，选样仍 a0）
//   ⑮ S5-conflict-gold order 归先 GT（a0→GT0、a2→GT1；手算排名与跳过链）
//   ⑯ S5-conflict-gold iou 归后 GT（IoU 0.64>0.3470226 严格 > ⇒ a0→GT1、
//      GT0 饥饿兜底补 a1 soft=0.0016/0.04=0.04）
//
// ─── 打印格式样例 ───
//   CHURN_PARAM T=30 box_amp=2.0 logit_amp=0.3 seed_single=0x243F6A88 seed_dense=0xB5A3C5CE
//   CHURN tag=S1 scene=dense phase=B step=07 npos=104 J=0.9444 flip=0.0833
//   CHURN_SUMMARY tag=S1 scene=dense want_phase=B steps=30 burn=9 opened=1 phase_ok=1 meanJ=0.9621 meanFlip=0.0417
//   CHURN_GOLD s2 step1={a0->0,a1->1} step2={a2->0,a0->1} inter=1 uni=3 J=0.3333333 flip=1.0000000
//   CHURN_S3 construct=degenerate trig=1
//   CHURN_S3 construct=normal trig=0
//   CHURN_S3 scene=single steps=30 trig=0 | scene=dense steps=30 trig=0
//   CHURN_S4 scene=dense steps=30 meanFlip_l0=0.1042 meanFlip_l09=0.0371 meanJ_l0=0.9180 meanJ_l09=0.9711
//   CHURN_S5 compare baseline(S1 dense-A)=0.4284/0.1671 ema=0.9xxx/0.0xxx iou=0.xxxx/0.xxxx both=0.xxxx/0.xxxx
//   CHURN_S5_GOLD conflict=order a0->0 a1->-1 a2->1
//   CHURN_S5_GOLD conflict=iou a0->1 a1->0(fallback) a2->-1
//
// 框架：debug::test；新用例 DEBUG_TEST（suite=churn_probe），main 调
// ensure_built_in_registered()（邻测惯例）。不碰 git、不登记 CMake（父侧处理）。

#include "debug/test.hpp"
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/registry/builtin_registry.h"
// P4 r1 W3①：half round-trip 臂（合成 pred/logit 输入经 RNE 舍入）
#include "AI/neural_network/core/fp16.h"

#include <algorithm>
#include <any>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

// ==============================================================================
// 常量（场景参数表）
// ==============================================================================
// | 场景   | 画布  | GT                         | 锚网格        | pred 基准框 | 候选数/说明            |
// |--------|-------|----------------------------|---------------|-------------|------------------------|
// | single | 640²  | 1 个 160px (240,240,400,400) | stride 40（16×16=256） | 96px 居中锚 | 16 候选 > topk13 → 边缘 |
// | dense  | 640²  | 8 个 120px 4×2 簇（步距80，邻接重叠 40px） | stride 20（32×32=1024） | 80px 居中锚 | 每 GT 36 候选；重叠锚多 GT 冲突 |
//
// 阶段A 臂 logit：背景 ln9(≈0.9)、候选 0(0.5)；阶段B 臂：全体 −ln9(0.1)。
// 抖动：每步相对基准 box 中心 ±kBoxAmp px、logit ±kLogitAmp；xorshift 种子固定。
constexpr int      kS1T         = 30;              // S1/S4 计测步数
constexpr int      kS0T         = 10;              // S0 计测转移数（连续 10 个 J/flip）
constexpr float    kBoxAmp      = 2.0f;            // box 中心抖动半幅（px，基准偏移式）
constexpr float    kLogitAmp    = 0.3f;            // logit 抖动半幅
constexpr uint32_t kSeedSingle  = 0x243F6A88u;     // 单框场景 xorshift 种子
constexpr uint32_t kSeedDense   = 0xB5A3C5CEu;     // 密集场景 xorshift 种子
constexpr float    kLn9         = 2.197224577f;    // ln 9 → sigmoid=0.9（A 臂背景）
constexpr float    kLn9Neg      = -2.197224577f;   // −ln9 → sigmoid=0.1（B 臂全体）

// ==============================================================================
// xorshift32：自写确定性 PRNG（跨平台逐位可复现，不依赖 <random> 实现差异）
// ==============================================================================
struct XorShift32 {
    uint32_t state;
    explicit XorShift32(uint32_t seed) : state(seed ? seed : 0xDEADBEEFu) {}
    uint32_t next_u32() {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x;
        return x;
    }
    // [-1, 1) 均匀：取高 24bit 映射到 [0,1) 再线性变换
    float uniform_sym() {
        const float u = static_cast<float>(next_u32() >> 8) * (1.0f / 16777216.0f);
        return u * 2.0f - 1.0f;
    }
};

// ==============================================================================
// 场景构造（合成确定性输入；坐标为像素空间，「±2px」才有意义）
// ==============================================================================
struct Scene {
    const char* name = "";
    std::vector<Target> gts;                            // GT（ltrb）
    std::vector<std::pair<float, float>> centers;       // anchor 网格中心（固定，不抖）
    std::vector<std::array<float, 4>> base_boxes;       // pred 基准框（ltrb）
    std::vector<char> is_bg;                            // 1=中心不在任何 GT（背景锚）
};

// 中心是否落在任一 GT（含边界，与 assign() 第 1 步 cx<gt.l||cx>gt.r 同口径）
bool center_in_any_gt(const Scene& s, float cx, float cy) {
    for (const auto& gt : s.gts) {
        if (cx >= gt.l && cx <= gt.r && cy >= gt.t && cy <= gt.b) return true;
    }
    return false;
}

// 单框场景：1 GT 160px；锚 stride 40（中心 20+40k）；候选=中心∈GT 者
//   中心 ∈{260,300,340,380}×{260,300,340,380} ⇒ 16 候选 > topk 13 ⇒ topk 边缘存在
Scene make_single_scene() {
    Scene s;
    s.name = "single";
    s.gts = {Target{0, 240.0f, 240.0f, 400.0f, 400.0f}};
    for (int gy = 0; gy < 16; ++gy) {
        for (int gx = 0; gx < 16; ++gx) {
            const float cx = 20.0f + 40.0f * static_cast<float>(gx);
            const float cy = 20.0f + 40.0f * static_cast<float>(gy);
            s.centers.emplace_back(cx, cy);
            s.base_boxes.push_back({cx - 48.0f, cy - 48.0f, cx + 48.0f, cy + 48.0f});
            s.is_bg.push_back(center_in_any_gt(s, cx, cy) ? 0 : 1);
        }
    }
    return s;
}

// 密集场景：8 个 120px GT 排 4×2 簇（步距 80 ⇒ 邻接/对角均重叠 40px）；全部类 0；
// 锚 stride 20（中心 10+20k）→ 每 GT 6×6=36 候选、重叠区锚为多 GT 候选（冲突源）
Scene make_dense_scene() {
    Scene s;
    s.name = "dense";
    for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 4; ++col) {
            const float l = 160.0f + 80.0f * static_cast<float>(col);
            const float t = 200.0f + 80.0f * static_cast<float>(row);
            s.gts.push_back(Target{0, l, t, l + 120.0f, t + 120.0f});
        }
    }
    for (int gy = 0; gy < 32; ++gy) {
        for (int gx = 0; gx < 32; ++gx) {
            const float cx = 10.0f + 20.0f * static_cast<float>(gx);
            const float cy = 10.0f + 20.0f * static_cast<float>(gy);
            s.centers.emplace_back(cx, cy);
            s.base_boxes.push_back({cx - 40.0f, cy - 40.0f, cx + 40.0f, cy + 40.0f});
            s.is_bg.push_back(center_in_any_gt(s, cx, cy) ? 0 : 1);
        }
    }
    return s;
}

// ─── 阶段臂基础 logit ───
//   阶段A 臂：背景 ln9（sigmoid 0.9；抖动下界 sigmoid(ln9−0.3)≈0.8696 > 0.5 门）、
//             候选 0（sigmoid 0.5，排序由 ±0.3 抖动驱动）；
//   阶段B 臂：全体 −ln9（sigmoid 0.1；抖动上界 sigmoid(−ln9+0.3)≈0.1304 < 0.5 ⇒
//             任意负样本供数都开不了反关门）。
std::vector<float> arm_logits(const Scene& s, bool phase_b) {
    std::vector<float> v(s.centers.size(), kLn9Neg);
    if (!phase_b) {
        for (size_t i = 0; i < v.size(); ++i) v[i] = s.is_bg[i] ? kLn9 : 0.0f;
    }
    return v;
}

// logit 向量 → pred_scores（单列：两场景全部 GT 类 0 ⇒ 取列 class_id=0）
std::vector<std::vector<float>> to_scores(const std::vector<float>& logits) {
    std::vector<std::vector<float>> out;
    out.reserve(logits.size());
    for (float v : logits) out.push_back({v});
    return out;
}

// ==============================================================================
// 测试内独立 IoU（ltrb；与分配器 compute_iou 双实现口径一致：inter/union、
// 面积下限 1e-9 的退化护栏同款）
// ==============================================================================
double iou_test(const std::array<float, 4>& a, const std::array<float, 4>& b) {
    const double ix1 = std::max(a[0], b[0]), iy1 = std::max(a[1], b[1]);
    const double ix2 = std::min(a[2], b[2]), iy2 = std::min(a[3], b[3]);
    const double inter = std::max(0.0, ix2 - ix1) * std::max(0.0, iy2 - iy1);
    const double aa = std::max(0.0, double(a[2] - a[0]) * (a[3] - a[1]));
    const double ba = std::max(0.0, double(b[2] - b[0]) * (b[3] - b[1]));
    const double uni = aa + ba - inter;
    if (uni > 1e-9) return inter / uni;
    // 对齐分配器护栏：面积各被抬到 1e-9 后仍按 inter/union（零宽框 inter=0 ⇒ 0）
    const double aa2 = std::max(aa, 1e-9), ba2 = std::max(ba, 1e-9);
    const double uni2 = aa2 + ba2 - inter;
    return uni2 > 1e-9 ? inter / uni2 : 0.0;
}

// S3 谓词复刻（assign() 第 1 步候选判定的降级面，测试内独立实现、零 src 改动）：
// center∈GT（含边界）且 IoU≤0 → 触发计数
int count_in_gt_zero_iou(const std::vector<std::pair<float, float>>& centers,
                         const std::vector<std::array<float, 4>>& boxes,
                         const std::vector<Target>& gts) {
    int trig = 0;
    for (const auto& gt : gts) {
        const std::array<float, 4> g = {gt.l, gt.t, gt.r, gt.b};
        for (size_t i = 0; i < centers.size(); ++i) {
            const float cx = centers[i].first, cy = centers[i].second;
            if (cx < gt.l || cx > gt.r || cy < gt.t || cy > gt.b) continue;   // 含边界口径
            if (iou_test(boxes[i], g) <= 0.0) ++trig;                          // 中心在内、零交叠
        }
    }
    return trig;
}

// ==============================================================================
// 换人度量（对连续两次 assign 的 t-1→t 转移）
// ==============================================================================
struct ChurnMetrics {
    double jaccard = 1.0;   // 并集空 → 1.0
    double flip = 0.0;      // 交集空 → 0.0
    int inter = 0;          // |P_t ∩ P_{t-1}|
    int uni = 0;            // |P_t ∪ P_{t-1}|
    int flip_n = 0;         // 交集中 gt 归属变化的锚数
};

ChurnMetrics churn_metrics(const std::vector<int>& prev_gt, const AssignerResult& cur) {
    ChurnMetrics m;
    const size_t n = cur.target_gt_inds.size();
    for (size_t i = 0; i < n; ++i) {
        const bool pp = (i < prev_gt.size()) && prev_gt[i] >= 0;   // 前驱为正
        const bool pc = cur.target_gt_inds[i] >= 0;                 // 本轮为正
        if (pp && pc) {
            ++m.inter;
            if (prev_gt[i] != cur.target_gt_inds[i]) ++m.flip_n;    // GT 归属翻转
        } else if (pp != pc) {
            ++m.uni;                                                // 仅在一侧 → 进/出集
        }
    }
    m.uni += m.inter;
    m.jaccard = (m.uni == 0) ? 1.0 : static_cast<double>(m.inter) / static_cast<double>(m.uni);
    m.flip = (m.inter == 0) ? 0.0 : static_cast<double>(m.flip_n) / static_cast<double>(m.inter);
    return m;
}

// ==============================================================================
// 抖动序列（固定种子确定性生成；S1/S3/S4 同场景同种子 ⇒ 逐位同一序列）
// ==============================================================================
// 每锚每步定序抽取 dx → dy → dlogit（顺序固定保证跨臂同种子同序列；
// 抖动值与 base 无关 ⇒ 阶段A/B 臂的 box 序列也逐位相同）。
struct JitterSeq {
    std::vector<std::vector<std::array<float, 4>>> boxes;   // [step][anchor]
    std::vector<std::vector<float>> logits;                 // [step][anchor]
};

JitterSeq make_jitter_seq(const Scene& sc, const std::vector<float>& base_logits,
                          int T, uint32_t seed, float box_amp, float logit_amp) {
    XorShift32 rng(seed);
    JitterSeq seq;
    seq.boxes.resize(static_cast<size_t>(T));
    seq.logits.resize(static_cast<size_t>(T));
    const size_t n = sc.centers.size();
    for (int t = 0; t < T; ++t) {
        auto& bb = seq.boxes[static_cast<size_t>(t)];
        auto& ll = seq.logits[static_cast<size_t>(t)];
        bb.resize(n);
        ll.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const float dx = rng.uniform_sym() * box_amp;
            const float dy = rng.uniform_sym() * box_amp;
            const float dl = rng.uniform_sym() * logit_amp;
            const auto& b0 = sc.base_boxes[i];
            bb[i] = {b0[0] + dx, b0[1] + dy, b0[2] + dx, b0[3] + dy};   // 平移：尺寸不变
            ll[i] = base_logits[i] + dl;
        }
    }
    return seq;
}

// P4 r1 W3①：half round-trip（float→half→float，单源 RNE）。分配器全 CPU fp32，
// fp16 影响分配器的唯一通道 = 输入值舍入（plan §3.3① 设计依据）。
inline float rt_rne(float v) {
    return core::half_bits_to_float(core::float_to_half_bits(v));
}

// 对 box 四元组逐分量 round-trip
inline std::array<float, 4> rt_box(const std::array<float, 4>& b) {
    return {rt_rne(b[0]), rt_rne(b[1]), rt_rne(b[2]), rt_rne(b[3])};
}

// ==============================================================================
// 换人运行器：prime / burn-in → 计测段（逐步度量 + 可选逐步表格 + 汇总行）
//   want_b=false：单次基准输入 prime（阶段A 臂，背景高分门恒关）；
//   want_b=true ：基准输入反复 assign 至 in_phase_b()==true（burn-in，封顶 60 次），
//                 末次开门调用的结果作为计测段前驱——开门后才计入统计。
//   计测段：T 次抖动输入 assign，每次与前驱算 J/flip（首个度量即 burn/prime 末次
//   →第 1 个抖动步的转移）。
// ==============================================================================
struct ChurnRun {
    std::vector<double> js;
    std::vector<double> flips;
    int rows = 0;            // 已打印/已计测行数（表格完整性断言用）
    int burn = 0;            // B 臂 burn-in 调用次数（A 臂 0）
    bool opened = true;      // B 臂门是否在封顶内打开
    bool phase_ok = true;    // 计测段每步 in_phase_b()==期望
    double mean_j = 0.0;
    double mean_flip = 0.0;
};

ChurnRun run_churn(CqglwTaaAssigner& asg, const Scene& sc, bool want_b,
                   int T, float box_amp, float logit_amp, uint32_t seed,
                   const char* tag, bool print_rows,
                   bool half_roundtrip = false) {
    ChurnRun run;
    const auto base_logits = arm_logits(sc, want_b);
    const auto base_scores = to_scores(base_logits);
    const auto seq = make_jitter_seq(sc, base_logits, T, seed, box_amp, logit_amp);

    // P4 r1 W3①：half_roundtrip=true 时，合成 pred/logit 输入全部过 RNE round-trip
    // （boxes 与 scores；centers/GT 为场景定义不属 pred，不round）。
    auto do_assign = [&](const std::vector<std::array<float, 4>>& boxes_in,
                         const std::vector<std::vector<float>>& scores_in) {
        std::vector<std::array<float, 4>> boxes = boxes_in;
        std::vector<std::vector<float>> scores = scores_in;
        if (half_roundtrip) {
            for (auto& b : boxes) b = rt_box(b);
            for (auto& row : scores)
                for (float& v : row) v = rt_rne(v);
        }
        auto rr = asg.assign(sc.centers, boxes, scores, sc.gts);
        DEBUG_EXPECT_TRUE(rr.ok());
        return rr;
    };

    std::vector<int> prev;
    if (want_b) {
        // burn-in：基准输入（零抖动）反复 assign 至开门；末次结果作前驱
        auto rr = do_assign(sc.base_boxes, base_scores);
        prev = rr.value().target_gt_inds;
        run.burn = 1;
        constexpr int kBurnCap = 60;
        while (!asg.in_phase_b() && run.burn < kBurnCap) {
            rr = do_assign(sc.base_boxes, base_scores);
            prev = rr.value().target_gt_inds;
            ++run.burn;
        }
        run.opened = asg.in_phase_b();
    } else {
        // prime：基准输入单次 assign（阶段A：初值 ema=1.0 必门关）作前驱
        auto rr = do_assign(sc.base_boxes, base_scores);
        prev = rr.value().target_gt_inds;
    }

    double j_sum = 0.0, f_sum = 0.0;
    for (int t = 0; t < T; ++t) {
        auto rr = do_assign(seq.boxes[static_cast<size_t>(t)],
                            to_scores(seq.logits[static_cast<size_t>(t)]));
        const auto& res = rr.value();
        if (asg.in_phase_b() != want_b) run.phase_ok = false;
        const ChurnMetrics m = churn_metrics(prev, res);
        run.js.push_back(m.jaccard);
        run.flips.push_back(m.flip);
        j_sum += m.jaccard;
        f_sum += m.flip;
        ++run.rows;
        if (print_rows) {
            std::printf("CHURN tag=%s scene=%s phase=%c step=%02d npos=%d J=%.4f flip=%.4f\n",
                        tag, sc.name, asg.in_phase_b() ? 'B' : 'A',
                        t + 1, res.num_pos, m.jaccard, m.flip);
        }
        prev = res.target_gt_inds;
    }
    run.mean_j = j_sum / static_cast<double>(T);
    run.mean_flip = f_sum / static_cast<double>(T);
    std::printf("CHURN_SUMMARY tag=%s scene=%s want_phase=%c steps=%d burn=%d "
                "opened=%d phase_ok=%d meanJ=%.4f meanFlip=%.4f half_rt=%d\n",
                tag, sc.name, want_b ? 'B' : 'A', T, run.burn,
                run.opened ? 1 : 0, run.phase_ok ? 1 : 0, run.mean_j, run.mean_flip,
                half_roundtrip ? 1 : 0);
    return run;
}

} // namespace

// ==============================================================================
// S0 控制组：零抖动、同一输入连续 assign → J=1.0 且 flip=0（阶段A/B 各一组）
// ==============================================================================

// S0-A（金标①②）：零抖动同输入连续 10 个转移（prime + 10 次 assign）。
// 手算依据：阶段A 选样键 = score = sigmoid(本轮 logit)——输入恒定 ⇒ 每轮键数组
// 逐位相同；cand 构造序 = anchor 下标升序，std::sort 对相同输入/相同比较结果
// 序列确定性输出相同（含全键平局情形——单框场景候选 logit 全 0 ⇒ 键全 0.5 平局，
// 比较器恒 false，输出仍逐步确定）⇒ P_t = P_{t-1} 且 target_gt_inds 逐位不变
// ⇒ |交| = |并| = |P| ⇒ J ≡ 1.0（金标①）；gt 不变 ⇒ flip ≡ 0（金标②）。
DEBUG_TEST(churn_probe, churn_s0_phase_a_zero_jitter) {
    const Scene single = make_single_scene();
    CqglwTaaAssigner asg;   // 每臂独立实例
    const ChurnRun r = run_churn(asg, single, /*want_b=*/false, kS0T,
                                 /*box_amp=*/0.0f, /*logit_amp=*/0.0f,
                                 kSeedSingle, "S0", /*print_rows=*/true);
    DEBUG_EXPECT_EQ(r.rows, kS0T);            // 10 个度量值齐全
    DEBUG_EXPECT_TRUE(r.phase_ok);            // 计测段全程阶段A
    DEBUG_EXPECT_FALSE(asg.in_phase_b());
    // 门关金标：背景 logit=ln9 ⇒ last≥sigmoid(ln9)≈0.9 ⇒ ema≥0.9 > 0.5（断言取语义阈值）
    DEBUG_EXPECT_GE(asg.ema_value(), 0.5f);
    for (int k = 0; k < kS0T; ++k) {
        DEBUG_EXPECT_FLOAT_EQ(r.js[k], 1.0, 1e-9);      // 金标①
        DEBUG_EXPECT_FLOAT_EQ(r.flips[k], 0.0, 1e-9);   // 金标②
    }
}

// S0-B（金标③④⑤）：
// 金标③（burn 链）：零抖动 ⇒ 全体负样本 logit=−ln9 ⇒ last_neg_max =
//   sigmoid(−ln9)=0.1 恒定（前 8 次均阶段A、键全 0.5 平局 ⇒ P 确定 ⇒ 负集恒定）；
//   ema_1 = 0.9×1.0 + 0.1×1.0（初值 last=1.0）= 1.0，其后 ema_n = 0.9·ema_{n−1} + 0.01：
//   1.0 → 0.91 → 0.829 → 0.7561 → 0.69049 → 0.631441 → 0.5782969
//   → 0.53046721（第 8 次，≥0.5 仍 A）→ 0.487420489（第 9 次，<0.5 开门）
//   ⇒ burn == 9（余量 0.0126 ≫ float 累积误差 ~1e-6，断言稳健）。
// 金标④⑤（重入不变）：开门后零抖动 ⇒ 每轮 rep_align 恒定；q_align 自全 0 起
//   递推 q^{(t)} = λ·q^{(t−1)} + (1−λ)·rep、q^{(0)}=0，解为等比级数
//   q^{(t)} = rep·(1−λ^t)——全部候选共享同一正因子 (1−λ^t)（λ=0.9、t≥1 时 >0）
//   ⇒ 排序 ≡ rep 排序、逐步不变 ⇒ P 恒等 ⇒ J ≡ 1.0（金标④）、gt 不变 ⇒ flip ≡ 0
//   （金标⑤）。非候选 q = λ^t·0 = 0 < rep（align=(score+eps)^0.5·(iou+eps)^6 > 0）
//   恒不入选；候选内部 rep 相等者（镜像同 IoU）q 逐位相等 ⇒ 平局，std::sort 确定。
DEBUG_TEST(churn_probe, churn_s0_phase_b_zero_jitter) {
    const Scene single = make_single_scene();
    CqglwTaaAssigner asg;   // 每臂独立实例
    const ChurnRun r = run_churn(asg, single, /*want_b=*/true, kS0T,
                                 /*box_amp=*/0.0f, /*logit_amp=*/0.0f,
                                 kSeedSingle, "S0", /*print_rows=*/true);
    DEBUG_EXPECT_TRUE(r.opened);
    DEBUG_EXPECT_EQ(r.burn, 9);               // 金标③：ema 链第 9 次开门
    DEBUG_EXPECT_TRUE(r.phase_ok);            // 计测段全程阶段B（开门后 ema≤0.463 永不回关）
    DEBUG_EXPECT_TRUE(asg.in_phase_b());
    DEBUG_EXPECT_LT(asg.ema_value(), 0.5f);
    DEBUG_EXPECT_EQ(r.rows, kS0T);
    for (int k = 0; k < kS0T; ++k) {
        DEBUG_EXPECT_FLOAT_EQ(r.js[k], 1.0, 1e-9);      // 金标④
        DEBUG_EXPECT_FLOAT_EQ(r.flips[k], 0.0, 1e-9);   // 金标⑤
    }
}

// ==============================================================================
// S1 抖动基线：2 场景（单框/密集）× 2 阶段（A/B）共 4 臂，T=30 步
// ==============================================================================
// 每步 box 中心相对基准 ±2px、logit ±0.3（xorshift 固定种子）；输出逐步表格
// （step/phase/npos=|P|/Jaccard/flip）与全程均值。断言：数值域 0≤J≤1、
// 0≤flip≤1（逐步）、表格完整（rows==30）、阶段臂全程符合期望（phase_ok）、
// B 臂门已打开。换人幅度本身（J<1 / flip>0 的程度）为打印观察量，不断言。
DEBUG_TEST(churn_probe, churn_s1_jitter_baseline) {
    std::printf("CHURN_PARAM T=%d box_amp=%.1f logit_amp=%.1f seed_single=0x%08X seed_dense=0x%08X\n",
                kS1T, kBoxAmp, kLogitAmp, kSeedSingle, kSeedDense);
    const Scene single = make_single_scene();
    const Scene dense = make_dense_scene();

    auto run_case = [&](const Scene& sc, bool want_b, uint32_t seed) {
        CqglwTaaAssigner asg;   // 每臂独立实例（勿混用）
        const ChurnRun r = run_churn(asg, sc, want_b, kS1T,
                                     kBoxAmp, kLogitAmp, seed, "S1", /*print_rows=*/true);
        DEBUG_EXPECT_EQ(r.rows, kS1T);                 // 表格完整：30 行逐步度量
        if (want_b) DEBUG_EXPECT_TRUE(r.opened);       // B 臂门必须在封顶内打开
        DEBUG_EXPECT_TRUE(r.phase_ok);                 // 阶段臂全程符合期望
        for (int k = 0; k < kS1T; ++k) {               // 数值域逐步合法
            DEBUG_EXPECT_GE(r.js[k], 0.0);
            DEBUG_EXPECT_LE(r.js[k], 1.0);
            DEBUG_EXPECT_GE(r.flips[k], 0.0);
            DEBUG_EXPECT_LE(r.flips[k], 1.0);
        }
    };
    run_case(single, false, kSeedSingle);
    run_case(single, true, kSeedSingle);
    run_case(dense, false, kSeedDense);
    run_case(dense, true, kSeedDense);
}

// ==============================================================================
// S2 冲突翻转金标：两步手工输入，手算 flip=1、J=1/3（独立手算，不从输出反抄）
// ==============================================================================
// 构造（[0,1] 归一坐标，同邻测 targeted 写法；ltrb）：
//   GT0 = (0.4,0.4,0.6,0.6) 类0；GT1 = (0.45,0.45,0.65,0.65) 类1（互相重叠）；
//   a0 中心 (0.5,0.5)：∈ 两 GT；IoU(GT0)=0.0256/0.04=0.64、
//        IoU(GT1)=0.0169/(0.0256+0.04−0.0169)=0.0169/0.0487=0.3470226 ⇒ 双候选（被抢对象）；
//   a1 中心 (0.62,0.62)：仅 ∈GT1（0.62>0.6 ∉GT0）；IoU=0.0049/0.0415=0.1180723>0；
//   a2 中心 (0.42,0.42)：仅 ∈GT0（0.42<0.45 ∉GT1）；IoU=0.0016/0.04=0.04>0。
//   topk=1（每 GT 恰 1 正）；两步均阶段A ⇒ 选样键 = 裸 score = sigmoid(logit[类列])。
//
// ── 步1（a0 logits {0,0}）score→sigmoid→排名→topk 边界手算 ──
//   sigmoid(0)=0.5、sigmoid(0.5)=0.62245933、sigmoid(−0.5)=0.37754067
//   GT0 排名：a0 0.5（rank1，入选）> a2 0.37754067（rank2，跌出 topk=1）
//   GT1 排名：a1 0.62245933（rank1，入选）> a0 0.5（rank2，出局）
//   ⇒ P1 = {a0→GT0, a1→GT1}、a2 负；负样本 max sigmoid = sigmoid(a2 列1=0) = 0.5
// ── 步2（a0 微扰 {−0.6,+0.6}，a1/a2 不动）──
//   sigmoid(−0.6)=0.35434374、sigmoid(0.6)=0.64565626
//   门：ema = 0.9×1.0 + 0.1×0.5 = 0.95 ≥ 0.5 ⇒ 仍阶段A（金标⑨）
//   GT0 排名翻转：a2 0.37754067（rank1，入选）> a0 0.35434374（rank2，跌出）
//   GT1 排名翻转：a0 0.64565626（rank1，自由身被序号更大的 GT1 抢占）
//                > a1 0.62245933（rank2）
//   ⇒ P2 = {a2→GT0, a0→GT1}
// ── 度量金标 ──
//   交集 = {a0}，其 gt 0→1 变 ⇒ flip = 1/1 = 1.0（金标⑥）
//   并集 = {a0,a1,a2} ⇒ J = 1/3（金标⑦）
//   归属链逐步 target_gt_inds 即金标⑧；两步 marg≥0.023 ≫ float 误差，断言稳健。
DEBUG_TEST(churn_probe, churn_s2_conflict_flip_golden) {
    const std::vector<Target> gts = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
        Target{1, 0.45f, 0.45f, 0.65f, 0.65f},
    };
    const std::vector<std::pair<float, float>> c = {
        {0.5f, 0.5f}, {0.62f, 0.62f}, {0.42f, 0.42f}};          // a0 / a1 / a2
    const std::vector<std::array<float, 4>> boxes = {
        {0.42f, 0.42f, 0.58f, 0.58f},                            // a0 双候选
        {0.58f, 0.58f, 0.66f, 0.66f},                            // a1 仅 GT1
        {0.40f, 0.40f, 0.44f, 0.44f},                            // a2 仅 GT0
    };

    CqglwTaaAssigner asg;
    std::map<std::string, std::any> p;
    p["topk"] = 1;   // 每 GT 恰 1 正（已公开键）
    p["select_w_geo_gamma"] = 0.0f;  // 关 R-Geo 选样键：默认 1.0 时 a0 居中 w_geo≈1
                                     // 恒压 a2，冲突翻转场景消失（R-Geo 只改排序）；
                                     // 本金标专测「score 微扰触发 conflict 翻转」，
                                     // 关 R-Geo 保原语义
    asg.configure(p);

    // 步1：a0 {0,0}、a1 {0,0.5}、a2 {−0.5,0}（列0=类0、列1=类1）
    const std::vector<std::vector<float>> s1 = {{0.0f, 0.0f}, {0.0f, 0.5f}, {-0.5f, 0.0f}};
    auto r1 = asg.assign(c, boxes, s1, gts);
    DEBUG_EXPECT_TRUE(r1.ok());
    const auto& p1 = r1.value();
    DEBUG_EXPECT_FALSE(asg.in_phase_b());          // 首调 ema=1.0 门关
    DEBUG_EXPECT_EQ(p1.num_pos, 2);                // 金标⑧（步1）
    DEBUG_EXPECT_EQ(p1.target_gt_inds[0], 0);      // a0 → GT0（rank1）
    DEBUG_EXPECT_EQ(p1.target_gt_inds[1], 1);      // a1 → GT1（rank1）
    DEBUG_EXPECT_EQ(p1.target_gt_inds[2], -1);     // a2 跌出 GT0 topk=1
    DEBUG_EXPECT_EQ(p1.target_classes[0], 0);
    DEBUG_EXPECT_EQ(p1.target_classes[1], 1);
    DEBUG_EXPECT_EQ(p1.target_classes[2], -1);

    // 步2：a0 微扰 {−0.6,+0.6}，其余不变
    const std::vector<std::vector<float>> s2 = {{-0.6f, 0.6f}, {0.0f, 0.5f}, {-0.5f, 0.0f}};
    auto r2 = asg.assign(c, boxes, s2, gts);
    DEBUG_EXPECT_TRUE(r2.ok());
    const auto& p2 = r2.value();
    DEBUG_EXPECT_FALSE(asg.in_phase_b());                          // 仍 A（金标⑨前提）
    DEBUG_EXPECT_FLOAT_EQ(asg.ema_value(), 0.95f, 1e-5f);          // 金标⑨：0.9×1+0.1×0.5
    DEBUG_EXPECT_EQ(p2.num_pos, 2);                                // 金标⑧（步2）
    DEBUG_EXPECT_EQ(p2.target_gt_inds[0], 1);                      // a0 被 GT1 抢占（sig 0.6>0.6225 中 a0 升至 GT1 rank1；GT0 侧 a2 0.3775>a0 0.3543）
    DEBUG_EXPECT_EQ(p2.target_gt_inds[1], -1);                     // a1 被顶到 rank2 出局
    DEBUG_EXPECT_EQ(p2.target_gt_inds[2], 0);                      // a2 → GT0（rank1）
    DEBUG_EXPECT_EQ(p2.target_classes[0], 1);
    DEBUG_EXPECT_EQ(p2.target_classes[1], -1);
    DEBUG_EXPECT_EQ(p2.target_classes[2], 0);

    // 度量金标（由上手算集合直接推出，不依赖输出反抄）
    const ChurnMetrics m = churn_metrics(p1.target_gt_inds, p2);
    DEBUG_EXPECT_EQ(m.inter, 1);                                    // 交 {a0}
    DEBUG_EXPECT_EQ(m.uni, 3);                                      // 并 {a0,a1,a2}
    DEBUG_EXPECT_EQ(m.flip_n, 1);                                   // a0 gt 0→1
    DEBUG_EXPECT_FLOAT_EQ(m.jaccard, 1.0 / 3.0, 1e-6);              // 金标⑦
    DEBUG_EXPECT_FLOAT_EQ(m.flip, 1.0, 1e-9);                       // 金标⑥
    std::printf("CHURN_GOLD s2 step1={a0->0,a1->1} step2={a2->0,a0->1} "
                "inter=%d uni=%d J=%.7f flip=%.7f\n",
                m.inter, m.uni, m.jaccard, m.flip);
}

// ==============================================================================
// S3 IoU>0 门槛触发率（N1 降级验证）：复刻谓词 + 两构造金标 + S1 输入统计打印
// ==============================================================================
// 谓词复刻（与 assign() 第 1 步候选判定同口径、测试内独立实现）：
//   center∈GT（含边界 l≤cx≤r 且 t≤cy≤b）且 IoU≤0 → 触发计数。
// 金标⑩（退化构造 >0）：GT=(240,240,400,400)、锚中心 (320,320)∈GT、
//   pred ltrb=(320,300,320,340) 宽 0 ⇒ area=max(0,1e-9)=1e-9、inter=0×40=0、
//   union=1e-9+25600>0 ⇒ IoU=0 ≤0 ⇒ 必触发（计数 1 > 0）。
// 金标⑪（正常构造 ==0）：pred=(270,270,370,370) ⊂ GT ⇒ inter=100×100=10000、
//   union=25600 ⇒ IoU = 10000/25600 = 0.390625 > 0 ⇒ 计数 0。
// S1 输入全程统计（打印不断言）：两场景 30 步抖动框全部重扫——设计上 box 96/80px
//   居中锚、±2px 偏移下最窄交叠 ≈46px ⇒ IoU 恒 >0 ⇒ 预期 trig=0；
//   若非 0 说明抖动幅度/场景几何失稳，打印供人工判读。
DEBUG_TEST(churn_probe, churn_s3_iou_zero_predicate) {
    // ── 金标⑩：零尺寸（宽 0）pred 框，center∈GT ⇒ 谓词必触发 ──
    {
        const Scene sc = make_single_scene();
        const std::vector<std::pair<float, float>> c = {{320.0f, 320.0f}};
        const std::vector<std::array<float, 4>> b = {{320.0f, 300.0f, 320.0f, 340.0f}};
        const int trig = count_in_gt_zero_iou(c, b, sc.gts);
        std::printf("CHURN_S3 construct=degenerate trig=%d\n", trig);
        DEBUG_EXPECT_GT(trig, 0);   // 金标⑩（手算 IoU=0）
    }
    // ── 金标⑪：正常尺寸 pred 框 ⇒ 计数 0 ──
    {
        const Scene sc = make_single_scene();
        const std::vector<std::pair<float, float>> c = {{320.0f, 320.0f}};
        const std::vector<std::array<float, 4>> b = {{270.0f, 270.0f, 370.0f, 370.0f}};
        const int trig = count_in_gt_zero_iou(c, b, sc.gts);
        std::printf("CHURN_S3 construct=normal trig=%d\n", trig);
        DEBUG_EXPECT_EQ(trig, 0);   // 金标⑪（手算 IoU=0.390625）
    }
    // ── S1 输入全程统计（打印；box 序列与 S1 同种子逐位一致，logit 不参与谓词）──
    {
        const Scene single = make_single_scene();
        const Scene dense = make_dense_scene();
        const auto seq_s = make_jitter_seq(single, arm_logits(single, false),
                                           kS1T, kSeedSingle, kBoxAmp, kLogitAmp);
        const auto seq_d = make_jitter_seq(dense, arm_logits(dense, false),
                                           kS1T, kSeedDense, kBoxAmp, kLogitAmp);
        int trig_s = 0, trig_d = 0;
        for (int t = 0; t < kS1T; ++t) {
            trig_s += count_in_gt_zero_iou(single.centers, seq_s.boxes[t], single.gts);
            trig_d += count_in_gt_zero_iou(dense.centers, seq_d.boxes[t], dense.gts);
        }
        std::printf("CHURN_S3 scene=single steps=%d trig=%d | scene=dense steps=%d trig=%d\n",
                    kS1T, trig_s, kS1T, trig_d);
    }
}

// ==============================================================================
// S4 阶段B 滑窗对照：同抖动序列 align_ema=0 vs 0.9，各跑 S1 密集场景
// ==============================================================================
// 方向性金标⑫手写理由：λ=0 ⇒ 阶段B 选样键 = 本轮 rep align（无时间惯性），排名
// 逐轮跟随 ±0.3 logit 抖动自由翻转 ⇒ 进出正样本集与 GT 归属翻转（换人）更频繁；
// λ=0.9 ⇒ 键 = 90% 历史 + 10% 本轮，排名由滑窗历史主导 ⇒ 单轮抖动翻转排名时选样
// 不跟着翻 ⇒ 换人率更低（头文件 R6 特性 A「治换人产生率」的定量验证）。两臂
// burn-in 期选样键均为裸 score（阶段A，λ 不参与）⇒ 开门时机与计测窗口逐位对齐；
// 固定种子下两臂抖动序列逐位相同 ⇒ 关系确定性成立。
DEBUG_TEST(churn_probe, churn_s4_align_ema_window_direction) {
    const Scene dense = make_dense_scene();

    CqglwTaaAssigner a0;   // λ=0：关闭滑窗（已公开键 align_ema=0 合法）
    {
        std::map<std::string, std::any> p;
        p["align_ema"] = 0.0;
        a0.configure(p);
    }
    CqglwTaaAssigner a9;   // λ=0.9：显式取默认滑窗
    {
        std::map<std::string, std::any> p;
        p["align_ema"] = 0.9;
        a9.configure(p);
    }

    const ChurnRun r0 = run_churn(a0, dense, /*want_b=*/true, kS1T,
                                  kBoxAmp, kLogitAmp, kSeedDense, "S4_l0",
                                  /*print_rows=*/false);
    const ChurnRun r9 = run_churn(a9, dense, /*want_b=*/true, kS1T,
                                  kBoxAmp, kLogitAmp, kSeedDense, "S4_l09",
                                  /*print_rows=*/false);
    std::printf("CHURN_S4 scene=dense steps=%d meanFlip_l0=%.4f meanFlip_l09=%.4f "
                "meanJ_l0=%.4f meanJ_l09=%.4f\n",
                kS1T, r0.mean_flip, r9.mean_flip, r0.mean_j, r9.mean_j);

    DEBUG_EXPECT_TRUE(r0.opened && r9.opened);
    DEBUG_EXPECT_TRUE(r0.phase_ok && r9.phase_ok);
    DEBUG_EXPECT_EQ(r0.rows, kS1T);
    DEBUG_EXPECT_EQ(r9.rows, kS1T);
    // 金标⑫：方向性 flip(λ=0) ≥ flip(λ=0.9)（滑窗平滑排名抖动，固定种子确定性成立）
    DEBUG_EXPECT_GE(r0.mean_flip, r9.mean_flip);
}

// ==============================================================================
// S5 换人修复对照臂：复用 S1 dense 场景 + 同抖动序列/种子，阶段A，T=30
// ==============================================================================
// 三臂（每臂独立实例；只 configure 新键，其余全默认）：
//   (a) ema 臂：stage_a_score_ema=0.9（阶段A 选样键滑窗）；
//   (b) iou 臂：conflict_rule=iou（冲突改最高 IoU）；
//   (c) 双开臂：两键同开。
// 对照基线 = S1 dense-A 实测 meanJ=0.4284 / meanFlip=0.1671（同种子同序列，
// 臂间唯一差异 = configure 新键 ⇒ 度量差异可全部归因于开关本身）。
// 硬断言（用户验收硬指标，2026-10-07 裁决）：ema 臂 meanJ > 0.7。
// meanFlip 断言为方向性下限：必须显著优于基线 0.1671（初版 <0.05 为用户
// 拍值，已由用户撤回——0.089 定为阶段成果，硬指标只有 J>0.7）。
// iou 臂/双开臂/λ=0.95/0.99 探边界臂：域断言（rows/phase_ok/数值域）+
// 打印（方向性观察，不断言大小——λ 扫描结论由用户按打印值裁决）。
DEBUG_TEST(churn_probe, churn_s5_switch_arms) {
    const Scene dense = make_dense_scene();

    // (a) ema 臂
    CqglwTaaAssigner a_ema;
    {
        std::map<std::string, std::any> p;
        p["stage_a_score_ema"] = 0.9;   // double = JSON number 同型（read_float 兼容）
        a_ema.configure(p);
    }
    DEBUG_EXPECT_FLOAT_EQ(a_ema.stage_a_score_ema(), 0.9f, 1e-6f);
    DEBUG_EXPECT_STREQ(a_ema.conflict_rule().c_str(), "order");   // 未配置 → 缺省
    const ChurnRun r_ema = run_churn(a_ema, dense, /*want_b=*/false, kS1T,
                                     kBoxAmp, kLogitAmp, kSeedDense, "S5_ema",
                                     /*print_rows=*/false);

    // (b) iou 臂
    CqglwTaaAssigner a_iou;
    {
        std::map<std::string, std::any> p;
        p["conflict_rule"] = std::string("iou");
        a_iou.configure(p);
    }
    DEBUG_EXPECT_STREQ(a_iou.conflict_rule().c_str(), "iou");
    DEBUG_EXPECT_FLOAT_EQ(a_iou.stage_a_score_ema(), 0.0f, 1e-12f);   // 未配置 → 缺省 0
    const ChurnRun r_iou = run_churn(a_iou, dense, /*want_b=*/false, kS1T,
                                     kBoxAmp, kLogitAmp, kSeedDense, "S5_iou",
                                     /*print_rows=*/false);

    // (c) 双开臂
    CqglwTaaAssigner a_both;
    {
        std::map<std::string, std::any> p;
        p["stage_a_score_ema"] = 0.9;
        p["conflict_rule"] = std::string("iou");
        a_both.configure(p);
    }
    DEBUG_EXPECT_FLOAT_EQ(a_both.stage_a_score_ema(), 0.9f, 1e-6f);
    DEBUG_EXPECT_STREQ(a_both.conflict_rule().c_str(), "iou");
    const ChurnRun r_both = run_churn(a_both, dense, /*want_b=*/false, kS1T,
                                      kBoxAmp, kLogitAmp, kSeedDense, "S5_both",
                                      /*print_rows=*/false);

    // (d)(e) λ 加长探边界臂（2026-10-07 裁决：顺手试 0.95/0.99，只打印不设
    // 大小断言——判据由用户按打印值裁：flip<0.05 且 J>0.65 → 参数换挡；
    // J<0.65 → 0.9 是甜点；flip 不动 → 换人另有来源）
    CqglwTaaAssigner a_ema95;
    {
        std::map<std::string, std::any> p;
        p["stage_a_score_ema"] = 0.95;
        a_ema95.configure(p);
    }
    DEBUG_EXPECT_FLOAT_EQ(a_ema95.stage_a_score_ema(), 0.95f, 1e-6f);
    const ChurnRun r_ema95 = run_churn(a_ema95, dense, /*want_b=*/false, kS1T,
                                       kBoxAmp, kLogitAmp, kSeedDense, "S5_ema95",
                                       /*print_rows=*/false);

    CqglwTaaAssigner a_ema99;
    {
        std::map<std::string, std::any> p;
        p["stage_a_score_ema"] = 0.99;
        a_ema99.configure(p);
    }
    DEBUG_EXPECT_FLOAT_EQ(a_ema99.stage_a_score_ema(), 0.99f, 1e-6f);
    const ChurnRun r_ema99 = run_churn(a_ema99, dense, /*want_b=*/false, kS1T,
                                       kBoxAmp, kLogitAmp, kSeedDense, "S5_ema99",
                                       /*print_rows=*/false);

    // 基线对照打印（各臂 CHURN_SUMMARY 已由 run_churn 打出；此行汇总对照）
    std::printf("CHURN_S5 compare baseline(S1 dense-A)=0.4284/0.1671 "
                "ema=%.4f/%.4f iou=%.4f/%.4f both=%.4f/%.4f "
                "ema95=%.4f/%.4f ema99=%.4f/%.4f\n",
                r_ema.mean_j, r_ema.mean_flip,
                r_iou.mean_j, r_iou.mean_flip,
                r_both.mean_j, r_both.mean_flip,
                r_ema95.mean_j, r_ema95.mean_flip,
                r_ema99.mean_j, r_ema99.mean_flip);

    // 域断言（五臂）：表格完整、阶段臂符合期望、度量数值域合法
    for (const ChurnRun* r : {&r_ema, &r_iou, &r_both, &r_ema95, &r_ema99}) {
        DEBUG_EXPECT_EQ(r->rows, kS1T);
        DEBUG_EXPECT_TRUE(r->phase_ok);
        for (int k = 0; k < kS1T; ++k) {
            DEBUG_EXPECT_GE(r->js[k], 0.0);
            DEBUG_EXPECT_LE(r->js[k], 1.0);
            DEBUG_EXPECT_GE(r->flips[k], 0.0);
            DEBUG_EXPECT_LE(r->flips[k], 1.0);
        }
    }
    // 硬断言（ema 臂，用户验收硬指标）：meanJ > 0.7；
    // flip 方向性下限：必须显著优于基线 0.1671（初版 <0.05 为拍值已撤回，
    // 0.089 经用户裁决定为阶段成果；见 696-698 行注释）
    DEBUG_EXPECT_GT(r_ema.mean_j, 0.7);
    DEBUG_EXPECT_LT(r_ema.mean_flip, 0.1671);
}

// ==============================================================================
// S5-A2 数值金标：λ=0.9 EMA 链精确值 + 「raw 排名翻转而 EMA 排名不翻」两步构造
// ==============================================================================
// 全部手算、不从输出反抄。sigmoid 常量（exp 查表/级数手算）：
//   sigmoid(0)=0.5、sigmoid(1)=0.7310586、sigmoid(−1)=0.2689414、
//   sigmoid(0.3)=0.57444254、sigmoid(−0.3)=0.42555746、
//   sigmoid(0.1)=0.52497919、sigmoid(−0.1)=0.47502081。
DEBUG_TEST(churn_probe, churn_s5_score_ema_gold) {
    // ── ① 两键配置值域（accessor 域断言；拒收=回默认，对齐 align_ema 先例）──
    {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["stage_a_score_ema"] = 1.2;                 // >=1 非法
        a.configure(p);
        DEBUG_EXPECT_FLOAT_EQ(a.stage_a_score_ema(), 0.0f, 1e-12f);   // 拒收保 0
        p["stage_a_score_ema"] = -0.1;                // <0 非法
        a.configure(p);
        DEBUG_EXPECT_FLOAT_EQ(a.stage_a_score_ema(), 0.0f, 1e-12f);
        p["stage_a_score_ema"] = 0.9;                 // 合法生效
        a.configure(p);
        DEBUG_EXPECT_FLOAT_EQ(a.stage_a_score_ema(), 0.9f, 1e-6f);
        p["stage_a_score_ema"] = 2.0;                 // 已持 0.9 再喂非法 → 仍回默认 0
        a.configure(p);
        DEBUG_EXPECT_FLOAT_EQ(a.stage_a_score_ema(), 0.0f, 1e-12f);

        std::map<std::string, std::any> q;
        q["conflict_rule"] = std::string("bad");      // 非法字符串拒收
        a.configure(q);
        DEBUG_EXPECT_STREQ(a.conflict_rule().c_str(), "order");
        q["conflict_rule"] = std::string("iou");      // 合法生效
        a.configure(q);
        DEBUG_EXPECT_STREQ(a.conflict_rule().c_str(), "iou");
        q["conflict_rule"] = std::string("order");    // 显式回缺省
        a.configure(q);
        DEBUG_EXPECT_STREQ(a.conflict_rule().c_str(), "order");
    }

    // ── ② 金标⑬：λ=0.9 三步 EMA 链精确值（单 GT + 单候选 a0 + 背景 a1）──
    // 手算（key 更新后读；首帧全 0）：
    //   步1 logit=0   s1=0.5       key1 = 0.9·0 + 0.1·0.5            = 0.05
    //   步2 logit=+1  s2=0.7310586 key2 = 0.9·0.05 + 0.1·0.7310586    = 0.045 + 0.07310586 = 0.11810586
    //   步3 logit=−1  s3=0.2689414 key3 = 0.9·0.11810586 + 0.1·0.2689414
    //                                 = 0.10629527 + 0.02689414       = 0.13318941
    // 背景 a1 非候选：key 恒 = λ·旧 = 0（纯衰减，初值 0 ⇒ 恒 0）。
    // 门：a1 logit=2.0 ⇒ 负样本 max sigmoid≈0.8808 ⇒ ema 恒 ≥0.5（恒阶段A）。
    {
        const std::vector<Target> gts = {Target{0, 0.2f, 0.2f, 0.8f, 0.8f}};
        const std::vector<std::pair<float, float>> c = {
            {0.5f, 0.5f},    // a0：中心 ∈GT、盒 (0.4,0.4,0.6,0.6) ⊂GT ⇒ IoU=0.04/0.36>0 候选
            {0.1f, 0.1f}};   // a1：中心 ∉GT ⇒ 背景
        const std::vector<std::array<float, 4>> boxes = {
            {0.4f, 0.4f, 0.6f, 0.6f},
            {0.05f, 0.05f, 0.15f, 0.15f}};
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["stage_a_score_ema"] = 0.9;
        p["topk"] = 1;
        a.configure(p);

        auto r1 = a.assign(c, boxes, {{0.0f}, {2.0f}}, gts);
        DEBUG_EXPECT_TRUE(r1.ok());
        DEBUG_EXPECT_EQ(r1.value().target_gt_inds[0], 0);      // 唯一候选当选
        DEBUG_EXPECT_EQ(r1.value().target_gt_inds[1], -1);
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(0, 0), 0.05f, 1e-6f);      // 金标⑬ key1=0.1×0.5
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(1, 0), 0.0f, 1e-9f);       // 非候选恒 0

        auto r2 = a.assign(c, boxes, {{1.0f}, {2.0f}}, gts);
        DEBUG_EXPECT_TRUE(r2.ok());
        DEBUG_EXPECT_FALSE(a.in_phase_b());                          // 门恒 A
        DEBUG_EXPECT_EQ(r2.value().target_gt_inds[0], 0);
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(0, 0), 0.1181059f, 1e-6f); // 金标⑬ key2

        auto r3 = a.assign(c, boxes, {{-1.0f}, {2.0f}}, gts);
        DEBUG_EXPECT_TRUE(r3.ok());
        DEBUG_EXPECT_FALSE(a.in_phase_b());
        DEBUG_EXPECT_EQ(r3.value().target_gt_inds[0], 0);
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(0, 0), 0.1331894f, 1e-6f); // 金标⑬ key3
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(1, 0), 0.0f, 1e-9f);       // 背景仍 0
    }

    // ── ③ 金标⑭：raw 排名翻转但 EMA 排名不翻（两步构造，topk=1，两候选同 GT）──
    // 手算（λ=0.9；首帧全 0 ⇒ 步1 key=0.1·s、步2 key=0.9·key+0.1·s）：
    // 步1：a0 logit=+0.3 → s=0.57444254；a1 logit=−0.3 → s=0.42555746
    //   key_a0 = 0.1·0.57444254 = 0.05744425；key_a1 = 0.1·0.42555746 = 0.04255575
    //   raw 与 EMA 同向 ⇒ 选 a0。
    // 步2：a0 logit=−0.1 → s=0.47502081；a1 logit=+0.1 → s=0.52497919
    //   **raw 排名翻转**：0.47502081 < 0.52497919 ⇒ 裸 score 本轮会选 a1；
    //   EMA：key_a0 = 0.9·0.05744425 + 0.1·0.47502081 = 0.05169983 + 0.04750208 = 0.09920191
    //        key_a1 = 0.9·0.04255575 + 0.1·0.52497919 = 0.03830017 + 0.05249792 = 0.09079809
    //   差 = 0.00840382 > 0（≫ float 误差）⇒ **EMA 排名不翻** ⇒ 仍选 a0。
    // 门：步1 负样本 = 落选者 sigmoid(−0.3)=0.4256 ⇒ 步2 ema=0.9×1.0+0.1×0.4256=0.94256≥0.5 恒 A。
    {
        const std::vector<Target> gts = {Target{0, 0.2f, 0.2f, 0.8f, 0.8f}};
        const std::vector<std::pair<float, float>> c = {
            {0.4f, 0.4f},    // a0：中心 ∈GT、盒 (0.3,0.3,0.5,0.5) ⊂GT ⇒ 候选
            {0.6f, 0.6f}};   // a1：中心 ∈GT、盒 (0.5,0.5,0.7,0.7) ⊂GT ⇒ 候选
        const std::vector<std::array<float, 4>> boxes = {
            {0.3f, 0.3f, 0.5f, 0.5f},
            {0.5f, 0.5f, 0.7f, 0.7f}};
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["stage_a_score_ema"] = 0.9;
        p["topk"] = 1;
        a.configure(p);

        auto r1 = a.assign(c, boxes, {{0.3f}, {-0.3f}}, gts);
        DEBUG_EXPECT_TRUE(r1.ok());
        DEBUG_EXPECT_FALSE(a.in_phase_b());
        DEBUG_EXPECT_EQ(r1.value().target_gt_inds[0], 0);    // 步1 a0 胜（raw 与 EMA 同向）
        DEBUG_EXPECT_EQ(r1.value().target_gt_inds[1], -1);
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(0, 0), 0.0574443f, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(1, 0), 0.0425557f, 1e-6f);

        auto r2 = a.assign(c, boxes, {{-0.1f}, {0.1f}}, gts);
        DEBUG_EXPECT_TRUE(r2.ok());
        DEBUG_EXPECT_FALSE(a.in_phase_b());                  // ema=0.94256 ≥0.5 恒 A
        DEBUG_EXPECT_EQ(r2.value().target_gt_inds[0], 0);    // 金标⑭ raw 翻、EMA 不翻 ⇒ 仍 a0
        DEBUG_EXPECT_EQ(r2.value().target_gt_inds[1], -1);
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(0, 0), 0.0992019f, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(a.score_ema_at(1, 0), 0.0907981f, 1e-6f);
    }
}

// ==============================================================================
// S5 冲突归属语义金标：同一锚进两 GT topk 且后序号 GT 的 IoU 更大
// ==============================================================================
// 构造（归一坐标，topk=1，双 GT 异类 ⇒ per-GT 取各自类列分）：
//   GT0 = (0.4,0.4,0.6,0.6) 类0（面积 0.04）；GT1 = (0.45,0.45,0.65,0.65) 类1（面积 0.04）
//   a0 盒 (0.47,0.47,0.63,0.63)（0.16²=0.0256，中心 (0.55,0.55) ∈ 两 GT）：
//     IoU(GT0) = 0.13²/(0.0256+0.04−0.0169) = 0.0169/0.0487 = 0.3470226
//     IoU(GT1) = 0.16²/(0.0256+0.04−0.0256) = 0.0256/0.04   = 0.64   **后序号 GT 更大**
//   a1 盒 (0.40,0.40,0.44,0.44)（0.04²，中心 (0.42,0.42) 仅 ∈GT0）：IoU(GT0)=0.0016/0.04=0.04
//   a2 盒 (0.58,0.58,0.66,0.66)（0.08²，中心 (0.62,0.62) 仅 ∈GT1，∉GT0）：
//     IoU(GT1)=0.0049/(0.0064+0.04−0.0049)=0.0049/0.0415=0.1180723；IoU(GT0)=0.0004/0.046=0.0086957
//   logits（列0=类0、列1=类1）：a0 {0,0}（两侧 score 都 0.5）、
//     a1 {−0.5,0}（GT0 侧 0.37754067<0.5）、a2 {0,−0.5}（GT1 侧 0.37754067<0.5）
//   排名：GT0 候选 {a0 0.5, a1 0.3775} top1=a0；GT1 候选 {a0 0.5, a2 0.3775} top1=a0
//     ⇒ **a0 同时进两 GT 的 topk**（冲突对象）。
// order 模式：GT0 先处理取 a0（先到先得）→ GT1 见 a0 已占跳过 → 取 a2
//   ⇒ {a0→0, a2→1}、a1 负（金标⑮）。
// iou 模式：两 GT top1 均 a0 ⇒ 归属 = argmax IoU = GT1（0.64 > 0.3470226，严格 > 生效）
//   ⇒ a0→GT1；GT0 零正样本触发贪心兜底（默认开）→ 未占用锚取 IoU(GT0) 最大：
//   a1 0.04 > a2 0.0086957 ⇒ 补 a1（soft=clamp(iou,0,1)=0.04，w=1）
//   ⇒ {a0→1, a1→0(fallback)}、a2 负（金标⑯）。
// 首调 ema=1.0 ⇒ 恒阶段A；λ 缺省 0 ⇒ 选样键=score 逐位。
DEBUG_TEST(churn_probe, churn_s5_conflict_iou_gold) {
    const std::vector<Target> gts = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
        Target{1, 0.45f, 0.45f, 0.65f, 0.65f},
    };
    const std::vector<std::pair<float, float>> c = {
        {0.55f, 0.55f}, {0.42f, 0.42f}, {0.62f, 0.62f}};   // a0 双候选 / a1 仅 GT0 / a2 仅 GT1
    const std::vector<std::array<float, 4>> boxes = {
        {0.47f, 0.47f, 0.63f, 0.63f},
        {0.40f, 0.40f, 0.44f, 0.44f},
        {0.58f, 0.58f, 0.66f, 0.66f},
    };
    const std::vector<std::vector<float>> s = {
        {0.0f, 0.0f}, {-0.5f, 0.0f}, {0.0f, -0.5f}};

    // ── order 模式（缺省）：a0 归先到的 GT0、a2 补位 GT1（金标⑮）──
    {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["topk"] = 1;
        a.configure(p);
        DEBUG_EXPECT_STREQ(a.conflict_rule().c_str(), "order");
        auto r = a.assign(c, boxes, s, gts);
        DEBUG_EXPECT_TRUE(r.ok());
        const auto& v = r.value();
        DEBUG_EXPECT_FALSE(a.in_phase_b());               // 首调 ema=1.0 恒 A
        DEBUG_EXPECT_EQ(v.num_pos, 2);
        DEBUG_EXPECT_EQ(v.target_gt_inds[0], 0);          // a0 → GT0（序号小者先占）
        DEBUG_EXPECT_EQ(v.target_gt_inds[1], -1);         // a1 落选（GT0 topk=1 被 a0 占）
        DEBUG_EXPECT_EQ(v.target_gt_inds[2], 1);          // a2 → GT1（a0 已占跳过后补位）
        DEBUG_EXPECT_EQ(v.target_classes[0], 0);
        DEBUG_EXPECT_EQ(v.target_classes[2], 1);
        std::printf("CHURN_S5_GOLD conflict=order a0->0 a1->-1 a2->1\n");
    }
    // ── iou 模式：a0 被两 GT 选中 ⇒ 归 IoU 更大的 GT1；GT0 走饥饿兜底补 a1（金标⑯）──
    {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["topk"] = 1;
        p["conflict_rule"] = std::string("iou");
        a.configure(p);
        DEBUG_EXPECT_STREQ(a.conflict_rule().c_str(), "iou");
        auto r = a.assign(c, boxes, s, gts);
        DEBUG_EXPECT_TRUE(r.ok());
        const auto& v = r.value();
        DEBUG_EXPECT_FALSE(a.in_phase_b());
        DEBUG_EXPECT_EQ(v.num_pos, 2);
        DEBUG_EXPECT_EQ(v.target_gt_inds[0], 1);          // a0 → GT1（0.64 > 0.3470226 严格 >）
        DEBUG_EXPECT_EQ(v.target_gt_inds[1], 0);          // a1 → GT0（兜底补入：IoU 0.04 最大）
        DEBUG_EXPECT_EQ(v.target_gt_inds[2], -1);         // a2 未入 top1（键 0.3775 < a0 0.5）
        DEBUG_EXPECT_EQ(v.target_classes[0], 1);
        DEBUG_EXPECT_EQ(v.target_classes[1], 0);
        DEBUG_EXPECT_FLOAT_EQ(v.target_scores[1], 0.04f, 1e-6f);   // 兜底 soft=iou 手算 0.0016/0.04
        DEBUG_EXPECT_FLOAT_EQ(v.target_weights[1], 1.0f, 1e-9f);   // 兜底 w 固定 1（R3a）
        std::printf("CHURN_S5_GOLD conflict=iou a0->1 a1->0(fallback) a2->-1\n");
    }
}

// ==============================================================================
// S5-RT（P4 r1 W3①，追加；不动旧用例）：S5 ema 臂 half round-trip ON 对照
// ==============================================================================
// 同 S5-arms 的 ema 臂场景/种子/配置（dense, stage_a_score_ema=0.9, T=30,
// want_b=false），但合成 pred/logit 输入全部过 float→half→float（RNE 单源）
// 舍入后重跑。分配器全 CPU fp32 ⇒ fp16 影响分配器的唯一通道 = 输入值舍入
// （plan §3.3①）。
// 硬断言（与 S5-arms 既有 :793 同款阈值，不放宽）：round-trip 臂 meanJ > 0.7。
DEBUG_TEST(churn_probe, churn_s5_half_roundtrip_ema_arm) {
    const Scene dense = make_dense_scene();

    CqglwTaaAssigner a_ema_rt;
    {
        std::map<std::string, std::any> p;
        p["stage_a_score_ema"] = 0.9;
        a_ema_rt.configure(p);
    }
    DEBUG_EXPECT_FLOAT_EQ(a_ema_rt.stage_a_score_ema(), 0.9f, 1e-6f);

    const ChurnRun r = run_churn(a_ema_rt, dense, /*want_b=*/false, kS1T,
                                 kBoxAmp, kLogitAmp, kSeedDense, "S5_ema_rt",
                                 /*print_rows=*/false,
                                 /*half_roundtrip=*/true);

    std::printf("CHURN_S5_RT ema half_rt meanJ=%.4f meanFlip=%.4f "
                "（OFF 基线 ema 臂 meanJ>0.7 阈值同款）\n",
                r.mean_j, r.mean_flip);

    // 域断言
    DEBUG_EXPECT_EQ(r.rows, kS1T);
    DEBUG_EXPECT_TRUE(r.phase_ok);
    for (int k = 0; k < kS1T; ++k) {
        DEBUG_EXPECT_GE(r.js[k], 0.0);
        DEBUG_EXPECT_LE(r.js[k], 1.0);
        DEBUG_EXPECT_GE(r.flips[k], 0.0);
        DEBUG_EXPECT_LE(r.flips[k], 1.0);
    }
    // 硬断言（用户验收硬指标同款）：round-trip 臂 ema meanJ > 0.7
    DEBUG_EXPECT_GT(r.mean_j, 0.7);
}

// ==============================================================================
// main 入口（邻测惯例：init 后 ensure_built_in_registered）
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}

// test_assigner_multigt_dose.cpp - 多 GT 剂效应分配器单元测试（CQGLW_TAA vs 纯官方 task_aligned 对拍）
//
// ─── 背景（apple 全量训练 batch=16/DX12/100ep 已定位的剂量现象）───
//   模型效果随每图 GT 数单调恶化：nGT=1 IoU均 0.764（17/19≥0.5）、
//   nGT=2-4 → 0.222（部分学会）、nGT≥5 → 0.048（全灭）；且 nGT=2 的大框
//   (412-452px) 也只有 0.30-0.44 而同尺寸单框 0.76+ ⇒ **框数本身有独立杀伤**
//   （小目标只是混杂放大器）。分配计数层无饥饿证据：pos=13×nGT（topk=13 的
//   设计行为）、100ep 零零正样本告警/零兜底/零 assign 失败；批次日志 pos 只显示
//   末样本（yolov8_loss.cpp:741）。
//   本测试把分配器单独拆出：同输入下 CQGLW_TAA vs 纯官方 task_aligned 对拍，
//   量「每 GT 监督质量随 nGT 的剂量曲线」，判分配器是否多 GT 缺陷、缺陷落在
//   哪个机制（选样/soft/w_geo/EMA 记忆/状态机）。
//
// ─── 场景（全部合成确定性输入，不读数据集图片；E 仅读 instances.json）───
//   A. 分离大框剂量：640 画布 nGT=1/2/3/5/7 个 200px 方框互不重叠，
//      pred = 所属 GT 居中内缩（IoU 精确 0.85 可手算）、全锚 logit=ln1.5
//      （sigmoid=0.6）→ CQGLW 状态机恒阶段A（负样本 negMax=0.6 ≥ 0.5 门）。
//      量：每 GT pos、每 GT 选中锚 mean IoU、每 GT 监督质量 M_gt=Σ(soft×w)、
//      全图 M_total。健康期望：M_gt 随 nGT 基本平坦（GT 间零耦合 ⇒ 分配器层
//      不应出现剂量衰减）。
//   B. 小框剂量：同 A 但 60px 框——量尺寸主效应（分离「框数 vs 框小」）。
//   C. 簇内先到先得/顺序偏置：5 个相邻部分重叠 160px 框，GT 按 4 种顺序各跑，
//      量第 k 名（rank）GT 的 M_gt/meanSelIoU vs k——先到先得两分配器都有，
//      看 CQGLW 的 soft/w 是否放大顺序伤害。
//   D. 状态机与记忆（多 GT 下的阶段A/B）：
//      D1 新分配器首调 phase A（ema_=1.0），score 序 ≠ align 序差分验证选样键=score；
//      D2 top_boost_negmax=1.1 强制首调 phase B（头文件状态机 ema < 门即开），
//         同输入差分验证选样键切到 q_align（并手算阶段B w 比金标）；
//      D3 训练轨迹模拟：nGT=3 分离框重复 assign K=30 次，每轮 pred 向 GT 靠近一档，
//         逐轮记录每 GT 的 M_gt 与选中锚集——直接验证「GT0 收敛、GT2 饿死/换人
//         旋转」假设；对照 task_aligned 同轨迹；
//      D4 样本身份记忆隔离：sample1/sample2 交替 assign（R4 switch_sample_memory），
//         sample1 记忆不被 sample2 污染。
//   E. 真实几何抽检：instances.json 取 idx366（nGT=5 大框混杂）/idx252（nGT=7
//      小框）/idx630（单框大）的 GT，pred = GT + 同款 (+6,+6) 抖动，两分配器对拍
//      M_gt——只读 json 不读图。
//   S. 质量门 P1 检出力补强（金标 ⑪⑫⑬⑭，2026-10 新增）：
//      S1 异质 IoU 双 GT + per-GT soft 金标（等 IoU 构造使「全局 best 误用」
//         隐形的缺口——GT1 组 best=0.5 vs GT0 组 best=0.9，错用全局必红）；
//      S2 异尺寸 + ρ≠0 的 w_geo 金标（等尺寸/ρ=0 构造使「错用首 GT 对角线」
//         隐形的缺口——160px/320px 同 ρ²=800 ⇒ 两 w 值不同，错用必红）；
//      C 场景补 sel_iou/候选集两性质断言（错归属/挑进重叠区外来锚必红）；
//      S3 非对称饥饿轨迹（GT0 快改善/GT1 中速/GT2 恒低 IoU，强 GT 抢占、
//         劣 GT 掉出、全局 best 混组三类 bug 必红）。
//
// ─── 断言策略 ───
//   硬断言只覆盖：pos 计数、公式金标（手算 14 处＝金标 ①–⑭，见各用例头
//   注释）、状态机选样键差分、记忆隔离、置换守恒、S1/S2/S3 检出力补强；
//   剂量曲线的软判读全部走打印行（DOSE/VERDICT），避免脆断言。
//   判读阈值 kDoseDecayTh=0.7：外层全量实测 nGT≥5 IoU 均值 0.048 vs nGT=1
//   0.764（衰减到 ~6%）——0.7 把「构造性平坦（≈1.0，浮点噪声 <1%）」与
//   「严重剂量衰减（该量级）」分开；只用于打印 VERDICT 行，不参与断言。
//
// ─── M_gt / meanSelIoU 口径 ───
//   M_gt(j) = Σ_{i: gt_inds(i)=j} target_scores(i) × w(i)，
//   w = target_weights 空时取 1.0（task_aligned 不填权重，消费端全 1 语义）；
//   meanSelIoU(j) = 选中锚 pred_boxes(i) vs GT(j) 的 IoU 均值（测试内独立重算）。
//
// 框架：debug::test；夹具与邻测 test_cqglw_taa_targeted 一致（清注册表）。

#include "debug/test.hpp"
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "parser/json/json_value.h"

#include <vector>
#include <array>
#include <string>
#include <memory>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <any>
#include <fstream>
#include <iterator>
#include <utility>

using namespace AI::neural_network::training;
using namespace parser;

// ==============================================================================
// 测试夹具（与 test_cqglw_taa_targeted 惯例一致）
// ==============================================================================

class multigt_dose_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 每个测试前清空注册表，避免测试间干扰（对齐邻测夹具）
        AI::neural_network::registry::AssignerRegistry::get_registry().clear();
    }
    void tear_down() override {}
};

namespace {

// ==============================================================================
// 通用常量与小工具
// ==============================================================================

constexpr int kTopk = 13;                  // 两分配器缺省 topk（官方值）
// 剂量衰减判读阈值（仅打印 VERDICT 用，不参与断言）：
// 依据 = 外层全量训练实测 nGT≥5 IoU 0.048 vs nGT=1 0.764（≈6%），
// 0.7 把构造性平坦（≈1.0）与该量级的严重衰减分开。
constexpr double kDoseDecayTh = 0.7;

constexpr double kLogit06 = 0.4054651081081642;   // sigmoid(ln1.5)=0.6
constexpr double kIouA = 0.85;                    // A 场景手算 IoU 金标

// 三 stride anchor 网格：中心 (k+0.5)*stride，覆盖 [0,dim)（对齐 yolov8_loss
// 的 (w+0.5)*stride 构造；640 画布 → 80²+40²+20² = 8400 锚）
std::vector<std::pair<float, float>> make_grid(int w, int h) {
    std::vector<std::pair<float, float>> out;
    for (int s : {8, 16, 32}) {
        const int nx = w / s, ny = h / s;
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x)
                out.emplace_back((x + 0.5f) * s, (y + 0.5f) * s);
    }
    return out;
}

// 本地 IoU（ltrb，分配器 compute_iou 为私有 → 测试内独立重算，双实现口径一致）
double iou_ltrb(const std::array<float, 4>& a, const std::array<float, 4>& b) {
    const double ix1 = std::max(a[0], b[0]), iy1 = std::max(a[1], b[1]);
    const double ix2 = std::min(a[2], b[2]), iy2 = std::min(a[3], b[3]);
    const double inter = std::max(0.0, ix2 - ix1) * std::max(0.0, iy2 - iy1);
    const double aa = std::max(0.0, double(a[2] - a[0]) * (a[3] - a[1]));
    const double ba = std::max(0.0, double(b[2] - b[0]) * (b[3] - b[1]));
    const double uni = aa + ba - inter;
    return uni > 1e-12 ? inter / uni : 0.0;
}

// Target 重载（GT 侧参数是 Target 而非 array）
double iou_ltrb(const std::array<float, 4>& a, const Target& b) {
    return iou_ltrb(a, std::array<float, 4>{b.l, b.t, b.r, b.b});
}

// GT 居中内缩方框：IoU(pred, gt) = (side_w/lt_w)·(side_h/lt_h) → 取 sqrt(iou)
// 逐维缩放即得精确 IoU（A/B/D 金标的 pred 构造）
std::array<float, 4> shrink_centered(const Target& gt, double iou) {
    const double sw = (gt.r - gt.l) * std::sqrt(iou);
    const double sh = (gt.b - gt.t) * std::sqrt(iou);
    const double cx = (gt.l + gt.r) * 0.5, cy = (gt.t + gt.b) * 0.5;
    return {float(cx - sw * 0.5), float(cy - sh * 0.5),
            float(cx + sw * 0.5), float(cy + sh * 0.5)};
}

// 全负样本 dummy pred：与任何 GT（坐标 ≥ -1）IoU==0 → 兜底不会误选
const std::array<float, 4> kDummyPred = {-1000.f, -1000.f, -900.f, -900.f};

// anchor 中心归属的首个 GT（分离场景唯一；重叠场景按 canonical 序先到先得，
// 与 GT 向量排列无关 ⇒ 跨排列输入不变）
int owner_gt(const std::pair<float, float>& c, const std::vector<Target>& gts) {
    for (size_t j = 0; j < gts.size(); ++j) {
        const Target& g = gts[j];
        if (c.first >= g.l && c.first <= g.r && c.second >= g.t && c.second <= g.b)
            return static_cast<int>(j);
    }
    return -1;
}

// A/B/C 通用 pred 构造：owner 内缩（iou），非 owner dummy
std::vector<std::array<float, 4>> pred_uniform(
        const std::vector<std::pair<float, float>>& anchors,
        const std::vector<Target>& gts, double iou) {
    std::vector<std::array<float, 4>> preds;
    preds.reserve(anchors.size());
    for (const auto& c : anchors) {
        const int o = owner_gt(c, gts);
        preds.push_back(o >= 0 ? shrink_centered(gts[o], iou) : kDummyPred);
    }
    return preds;
}

// A/B/E 分数：全锚 logit=ln1.5（sigmoid 0.6）——A/B 下负样本 negMax=0.6 →
// CQGLW ema 收敛 0.6 ≥ 0.5 门 ⇒ 恒阶段A（soft 金标按阶段A 公式手算）
// E 用同款分数（纯几何对拍，不引入分数差异）
std::vector<std::vector<float>> scores_const(size_t n, double logit) {
    return std::vector<std::vector<float>>(n, std::vector<float>{float(logit)});
}

// ── 剂量统计 ──
struct DoseStats {
    int n_pos = 0;
    std::vector<int> pos_gt;        // 每 GT 正样本数
    std::vector<double> m_gt;       // 每 GT Σ soft×w
    std::vector<double> sel_iou;    // 每 GT 选中锚 mean IoU
    double m_total = 0.0;
    double mean_sel = 0.0;          // 全图选中锚 IoU 总均值
};

DoseStats dose_of(const AssignerResult& r, const std::vector<Target>& gts,
                  const std::vector<std::array<float, 4>>& preds) {
    DoseStats s;
    const size_t ng = gts.size();
    s.pos_gt.assign(ng, 0);
    s.m_gt.assign(ng, 0.0);
    s.sel_iou.assign(ng, 0.0);
    double sel_sum = 0.0;
    for (size_t i = 0; i < preds.size(); ++i) {
        const int j = r.target_gt_inds[i];
        if (j < 0) continue;
        const double w = r.target_weights.empty() ? 1.0 : r.target_weights[i];
        const double m = double(r.target_scores[i]) * w;
        s.pos_gt[j] += 1;
        s.m_gt[j] += m;
        s.sel_iou[j] += iou_ltrb(preds[i], gts[j]);
        s.m_total += m;
        sel_sum += iou_ltrb(preds[i], gts[j]);
        ++s.n_pos;
    }
    for (size_t j = 0; j < ng; ++j) {
        if (s.pos_gt[j] > 0) s.sel_iou[j] /= s.pos_gt[j];
    }
    s.mean_sel = s.n_pos > 0 ? sel_sum / s.n_pos : 0.0;
    return s;
}

// 每 GT 选中锚集合（gt_inds 反查）
std::vector<std::vector<int>> per_gt_sets(const AssignerResult& r, size_t ng) {
    std::vector<std::vector<int>> sets(ng);
    for (size_t i = 0; i < r.target_gt_inds.size(); ++i) {
        if (r.target_gt_inds[i] >= 0)
            sets[r.target_gt_inds[i]].push_back(static_cast<int>(i));
    }
    for (auto& v : sets) std::sort(v.begin(), v.end());
    return sets;
}

std::string join_ids(const std::vector<int>& v) {
    std::string s;
    for (size_t k = 0; k < v.size(); ++k) {
        if (k) s += ",";
        s += std::to_string(v[k]);
    }
    return s.empty() ? "-" : s;
}

double mean_of(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    double s = 0.0;
    for (double x : v) s += x;
    return s / double(v.size());
}

// ── 判读表打印（软判读，不参与断言）──
// DOSE 行：任务规定格式 + 场景附加字段（label/gt/rank/perm…）
void print_dose(const char* arm, const char* scene, const char* label,
                int ngt, const DoseStats& s) {
    std::printf("DOSE arm=%s scene=%s %s nGT=%d pos=%d M_gt=%.4f M_total=%.4f meanSelIoU=%.4f\n",
                arm, scene, label, ngt, s.n_pos, mean_of(s.m_gt), s.m_total, s.mean_sel);
}

// VERDICT 行：ratio = 每 GT 平均 M_gt(k) / M_gt(1)，< 0.7 记 DECAY
void print_verdict(const char* scene, const char* arm, double ratio, const char* note) {
    std::printf("VERDICT scene=%s arm=%s ratio=%.4f verdict=%s (%s)\n",
                scene, arm, ratio,
                ratio < kDoseDecayTh ? "DECAY" : "FLAT", note);
}

// A/B 布局：200px 框 3×3 网格位（间隙 16）取前 n 个
std::vector<Target> layout_big(int n) {
    static const int pos[9][2] = {
        {8, 8}, {224, 8}, {440, 8},
        {8, 224}, {224, 224}, {440, 224},
        {8, 440}, {224, 440}, {440, 440}};
    std::vector<Target> gts;
    for (int k = 0; k < n; ++k)
        gts.push_back(Target{0, float(pos[k][0]), float(pos[k][1]),
                             float(pos[k][0] + 200), float(pos[k][1] + 200)});
    return gts;
}

// B 布局：60px 框分离（row1 五个 + row2 两个，间隙 ≥40）
std::vector<Target> layout_small(int n) {
    static const int pos[7][2] = {
        {8, 8}, {108, 8}, {208, 8}, {308, 8}, {408, 8},
        {8, 208}, {108, 208}};
    std::vector<Target> gts;
    for (int k = 0; k < n; ++k)
        gts.push_back(Target{0, float(pos[k][0]), float(pos[k][1]),
                             float(pos[k][0] + 60), float(pos[k][1] + 60)});
    return gts;
}

// C 布局：5×160px 相邻部分重叠（步进 110 → 重叠 50px，y 同行）
std::vector<Target> layout_cluster() {
    static const int x0[5] = {40, 150, 260, 370, 480};
    std::vector<Target> gts;
    for (int k = 0; k < 5; ++k)
        gts.push_back(Target{0, float(x0[k]), 240.f, float(x0[k] + 160), 400.f});
    return gts;
}

} // namespace

// ==============================================================================
// 配置缺省与合法键（金标 ⑩）
// ==============================================================================

// 两分配器 configure 缺省金标：topk=13 / alpha=0.5 / beta=6.0 / eps=1e-9；
// CQGLW 另 soft_gamma=6.0、soft_floor=0.5、align_ema=0.9、falloff_boost=5.0、
// negmax 门 0.5；合法键注入（topk=7 等）须生效。
DEBUG_TEST_F(multigt_dose_fixture, multigt_configure_defaults_golden) {
    CqglwTaaAssigner cq;
    DEBUG_EXPECT_EQ(cq.topk(), 13);
    DEBUG_EXPECT_FLOAT_EQ(cq.alpha(), 0.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(cq.beta(), 6.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(cq.eps(), 1e-9f, 1e-12f);
    DEBUG_EXPECT_FLOAT_EQ(cq.soft_gamma(), 6.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(cq.soft_floor(), 0.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(cq.align_ema(), 0.9f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(cq.falloff_boost(), 5.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(cq.negmax_threshold(), 0.5f, 1e-6f);
    // 合法键注入生效
    std::map<std::string, std::any> p;
    p["topk"] = 7;
    p["soft_gamma"] = 3.0;
    p["align_ema"] = 0.5;
    cq.configure(p);
    DEBUG_EXPECT_EQ(cq.topk(), 7);
    DEBUG_EXPECT_FLOAT_EQ(cq.soft_gamma(), 3.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(cq.align_ema(), 0.5f, 1e-6f);

    TaskAlignedAssigner taa;
    DEBUG_EXPECT_EQ(taa.topk(), 13);
    DEBUG_EXPECT_FLOAT_EQ(taa.alpha(), 0.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(taa.beta(), 6.0f, 1e-6f);
    std::map<std::string, std::any> p2;
    p2["topk"] = 7;
    taa.configure(p2);
    DEBUG_EXPECT_EQ(taa.topk(), 7);
}

// ==============================================================================
// 手算金标组（③④⑤ + 阶段A soft 下限分支）
// ==============================================================================

// 金标③ w_geo = clamp(1−ρ²/gt_diag²,0,1)（200px 像素系）：
//   GT [100,100,300,300] ⇒ gt_diag² = 200²+200² = 80000
//   ① pred=GT → ρ=0 → w=1.0；
//   ② pred 中心=(100,100)=GT 左上角 → ρ²=(100)²+(100)²=20000=80000/4
//      → w=1−0.25=0.75（GT 内下界紧界；手算 0.75）；
//   顺带阶段A soft 双分支（该 GT 已选正样本 best=1.0，anchor1 IoU=4900/54700
//   =0.0895795）：软金标 = max((0.0895795/1)^6×1, 0.5×0.0895795)
//   = max(5.1e-7, 0.0447898) = 0.0447898（线性下限分支；纯幂律实现读 5.1e-7 必红）。
DEBUG_TEST_F(multigt_dose_fixture, multigt_golden_wgeo_center_corner) {
    CqglwTaaAssigner a;   // 默认：首调阶段A、topk=13、floor=0.5
    std::vector<Target> gts = {Target{0, 100.f, 100.f, 300.f, 300.f}};
    std::vector<std::pair<float, float>> c = {{200.f, 200.f}, {150.f, 150.f}};
    std::vector<std::array<float, 4>> b = {
        {100.f, 100.f, 300.f, 300.f},     // ① 中心重合：IoU=1、w=1
        {30.f, 30.f, 170.f, 170.f},       // ② 中心=GT 角点：IoU=4900/54700、w=0.75
    };
    std::vector<std::vector<float>> s = {{float(kLogit06)}, {float(kLogit06)}};
    auto r = a.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[0], 1.0f, 1e-6f);    // ρ=0
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], 0.75f, 1e-6f);   // 角点紧界手算
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 1.0f, 1e-5f);     // best 锚 soft=自己的 IoU
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[1], 0.0447898f, 1e-4f); // 下限分支 0.5×0.0895795
    // IoU 独立重算旁证（测试侧口径 vs 手算 4900/54700）
    DEBUG_EXPECT_FLOAT_EQ(iou_ltrb(b[1], gts[0]), 0.0895795, 1e-5);
}

// 金标④ 纯官方 task_aligned soft 语义：
//   soft_i = min(1, align_i × max_iou / (best_align + eps))
//   两锚同 GT [100,100,300,300]、score 均 0.5（logit 0）：
//     align_0 = (0.5+eps)^0.5×(0.95+eps)^6 = 0.5197885（手算 double）
//     align_1 = (0.5+eps)^0.5×(0.5+eps)^6  = 0.0110485
//     best = align_0、max_iou = 0.95
//     soft_0 = 0.5197885×0.95/(0.5197885+1e-9) ≈ 0.95（eps 稀释 ~2e-9）
//     soft_1 = 0.0110485×0.95/(0.5197885+1e-9) = 0.0201931（手算）
//   task_aligned 恒不填 target_weights（消费端全 1 语义）→ 结构断言空数组。
DEBUG_TEST_F(multigt_dose_fixture, multigt_golden_taa_soft_formula) {
    TaskAlignedAssigner taa;   // 缺省 topk=13
    std::vector<Target> gts = {Target{0, 100.f, 100.f, 300.f, 300.f}};
    std::vector<std::pair<float, float>> c = {{150.f, 150.f}, {250.f, 250.f}};
    std::vector<std::array<float, 4>> b = {
        shrink_centered(gts[0], 0.95),   // IoU 精确 0.95
        shrink_centered(gts[0], 0.5),    // IoU 精确 0.5
    };
    std::vector<std::vector<float>> s = {{0.f}, {0.f}};
    auto r = taa.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    DEBUG_EXPECT_TRUE(res.target_weights.empty());   // task_aligned 不填权重
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 0.95f, 1e-5f);      // ≈0.95（eps 稀释 2e-9）
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[1], 0.0201931f, 1e-4f); // 手算 0.0201931
}

// 金标⑤ align 公式单例（读数通道 align_ema=0 ⇒ 首轮 q_align_at == align 本身）：
//   score=0.5（logit 0）、IoU=0.85：
//   align = (0.5+1e-9)^0.5 × (0.85+1e-9)^6 = 0.70710678 × 0.37714952 = 0.2666850
//   （float 下 1e-9 加不进 0.5/0.85，等价 sqrt(0.5)×0.85^6）
DEBUG_TEST_F(multigt_dose_fixture, multigt_golden_align_readout) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["align_ema"] = 0.0;   // 0 合法 = 关闭滑窗 ⇒ q_align 更新 = 本轮 align
    a.configure(p);
    std::vector<Target> gts = {Target{0, 100.f, 100.f, 300.f, 300.f}};
    std::vector<std::pair<float, float>> c = {{200.f, 200.f}};
    std::vector<std::array<float, 4>> b = {shrink_centered(gts[0], kIouA)};
    std::vector<std::vector<float>> s = {{0.f}};
    auto r = a.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 1);
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.2666850f, 1e-5f);
}

// ==============================================================================
// 场景 A：分离大框剂量曲线（金标 ①②⑥）
// ==============================================================================

// 手算金标过程（构造保证）：
//   ① 每 GT 候选（center∈GT 且 IoU>0）≫13（200px/三 stride ≈830 个）且 GT 间
//      候选集不相交 ⇒ 两分配器每 GT pos==13、总 pos==13×nGT；
//   ② 全候选 IoU 同为 0.85（居中内缩 side=200×√0.85）⇒ 阶段A best=0.85：
//      soft = max((0.85/0.85)^6×0.85, 0.5×0.85) = max(0.85, 0.425) = 0.85
//      （CQGLW，分数 0.6 恒阶段A）；pred 居中于 GT ⇒ ρ=0 ⇒ w_geo=1.0；
//      task_aligned soft = align×0.85/(align+eps) ≈ 0.85（eps 稀释 <4e-9）、
//      权重空 → w=1；两分配器 M_gt(j) = 13×0.85 = 11.05、
//      meanSelIoU = 0.85；
//   ⑥ 平坦性金标：M_total(nGT=5) == 5×M_total(nGT=1)（=55.25）、
//      nGT=7 同理 7×（相对容差 1e-3）——GT 零耦合 ⇒ 分配器层必须平坦。
DEBUG_TEST_F(multigt_dose_fixture, multigt_a_dose_curve) {
    const int kNgts[] = {1, 2, 3, 5, 7};
    const auto anchors = make_grid(640, 640);

    for (int arm = 0; arm < 2; ++arm) {
        const char* aname = arm == 0 ? "cqglw" : "taa";
        std::map<int, DoseStats> stats_of;   // nGT → 统计（供平坦性金标）
        for (int n : kNgts) {
            const auto gts = layout_big(n);
            const auto preds = pred_uniform(anchors, gts, kIouA);
            const auto scores = scores_const(anchors.size(), kLogit06);

            // 同输入两分配器各跑：每 (arm, n) 全新实例（状态干净）
            AssignerResult res;
            if (arm == 0) {
                CqglwTaaAssigner a;
                auto r = a.assign(anchors, preds, scores, gts);
                DEBUG_EXPECT_TRUE(r.ok());
                res = std::move(r.value());
            } else {
                TaskAlignedAssigner a;
                auto r = a.assign(anchors, preds, scores, gts);
                DEBUG_EXPECT_TRUE(r.ok());
                res = std::move(r.value());
            }

            const auto st = dose_of(res, gts, preds);
            stats_of[n] = st;

            // 金标①：pos==13×nGT（总）且每 GT ==13
            DEBUG_EXPECT_EQ(st.n_pos, 13 * n);
            for (int j = 0; j < n; ++j) DEBUG_EXPECT_EQ(st.pos_gt[j], kTopk);

            // 金标②/④：逐正样本 soft、w、M_gt、meanSelIoU
            for (size_t i = 0; i < preds.size(); ++i) {
                if (res.target_gt_inds[i] < 0) continue;
                DEBUG_EXPECT_FLOAT_EQ(res.target_scores[i], 0.85f, 1e-4f);
                if (arm == 0) {
                    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[i], 1.0f, 1e-6f);
                } else {
                    DEBUG_EXPECT_TRUE(res.target_weights.empty());
                }
            }
            for (int j = 0; j < n; ++j) {
                DEBUG_EXPECT_FLOAT_EQ(st.m_gt[j], 11.05, 1e-3);      // 13×0.85 手算
                DEBUG_EXPECT_FLOAT_EQ(st.sel_iou[j], 0.85, 1e-4);
            }
            print_dose(aname, "A", "", n, st);
        }
        // 金标⑥：M_total(n) == n×M_total(1)（相对 1e-3；55.25 / 77.35 手算）
        DEBUG_EXPECT_FLOAT_EQ(stats_of[5].m_total, 5.0 * stats_of[1].m_total,
                              5.0 * stats_of[1].m_total * 1e-3);
        DEBUG_EXPECT_FLOAT_EQ(stats_of[7].m_total, 7.0 * stats_of[1].m_total,
                              7.0 * stats_of[1].m_total * 1e-3);
        // 软判读打印：每 GT 平均 M_gt(n)/M_gt(1)
        const double m1 = mean_of(stats_of[1].m_gt);
        const double m7 = mean_of(stats_of[7].m_gt);
        print_verdict("A", aname, m1 > 0 ? m7 / m1 : 0.0,
                      "M_gt(nGT=7)/M_gt(1), 阈值0.7");
    }
}

// ==============================================================================
// 场景 B：小框（60px）剂量曲线 —— 量尺寸主效应
// ==============================================================================

// 构造与 A 同构（IoU 精确 0.85、居中 ⇒ w=1、分数 0.6 恒阶段A）⇒ 金标同 A：
// pos==13×nGT、M_gt==11.05、meanSelIoU==0.85。与 A 的差别只在框尺寸/候选密度
// （60px 三 stride 候选 ≈77-100 个，仍 ≫13）——若 B 也平坦而 A 也平坦，
// 分配器层无「框小」剂量；尺寸效应只能来自更小框的候选密度/几何（打印对比）。
DEBUG_TEST_F(multigt_dose_fixture, multigt_b_smallbox_dose) {
    const int kNgts[] = {1, 2, 3, 5, 7};
    const auto anchors = make_grid(640, 640);

    for (int arm = 0; arm < 2; ++arm) {
        const char* aname = arm == 0 ? "cqglw" : "taa";
        std::map<int, DoseStats> stats_of;
        for (int n : kNgts) {
            const auto gts = layout_small(n);
            const auto preds = pred_uniform(anchors, gts, kIouA);
            const auto scores = scores_const(anchors.size(), kLogit06);

            AssignerResult res;
            if (arm == 0) {
                CqglwTaaAssigner a;
                auto r = a.assign(anchors, preds, scores, gts);
                DEBUG_EXPECT_TRUE(r.ok());
                res = std::move(r.value());
            } else {
                TaskAlignedAssigner a;
                auto r = a.assign(anchors, preds, scores, gts);
                DEBUG_EXPECT_TRUE(r.ok());
                res = std::move(r.value());
            }

            const auto st = dose_of(res, gts, preds);
            stats_of[n] = st;

            DEBUG_EXPECT_EQ(st.n_pos, 13 * n);
            for (int j = 0; j < n; ++j) {
                DEBUG_EXPECT_EQ(st.pos_gt[j], kTopk);
                DEBUG_EXPECT_FLOAT_EQ(st.m_gt[j], 11.05, 1e-3);     // 13×0.85 手算
                DEBUG_EXPECT_FLOAT_EQ(st.sel_iou[j], 0.85, 1e-4);
            }
            print_dose(aname, "B", "", n, st);
        }
        const double m1 = mean_of(stats_of[1].m_gt);
        const double m7 = mean_of(stats_of[7].m_gt);
        print_verdict("B", aname, m1 > 0 ? m7 / m1 : 0.0,
                      "60px M_gt(nGT=7)/M_gt(1), 阈值0.7");
    }
}

// ==============================================================================
// 场景 C：簇内先到先得 / 顺序偏置（金标 ⑦ 置换守恒）
// ==============================================================================

// 手算金标⑦：5×160px 相邻重叠（步进 110 → 重叠 50px）。
//   每 GT 独占列（stride8，不含重叠区）：
//     GT0 x∈[40,150) → 14 列、GT1 (200,260) → 7 列、GT2 (310,370) → 8 列、
//     GT3 (420,480) → 7 列、GT4 (530,640] → 14 列；每列 y 20 行
//     ⇒ 独占锚 140~280 ≫13，先到先得抢不光独占区
//   ⇒ 任意 GT 排列下每 GT 恰好选满 13、总 pos == 13×5 == 65（守恒）。
//   rank 打印（第 k 名的 M_gt/meanSelIoU vs k）为软判读：CQGLW 的 soft 分层 /
//   w_geo 是否放大「后到者只能捡残次锚」的顺序伤害。
DEBUG_TEST_F(multigt_dose_fixture, multigt_c_order_permutation) {
    const auto anchors = make_grid(640, 640);
    const auto canon = layout_cluster();   // canonical 序（按 x0），跨排列输入不变
    const auto preds = pred_uniform(anchors, canon, 0.85);

    // 分数：owner GT 内 logit = 2 − 0.0004·d²（d = 锚到 owner 中心距离，
    // 与排列无关的确定性逐锚分数）；非 owner −2
    std::vector<std::vector<float>> scores(anchors.size(), std::vector<float>{-2.f});
    for (size_t i = 0; i < anchors.size(); ++i) {
        const int o = owner_gt(anchors[i], canon);
        if (o < 0) continue;
        const double cx = (canon[o].l + canon[o].r) * 0.5;
        const double cy = (canon[o].t + canon[o].b) * 0.5;
        const double d2 = (anchors[i].first - cx) * (anchors[i].first - cx) +
                          (anchors[i].second - cy) * (anchors[i].second - cy);
        scores[i][0] = float(2.0 - 0.0004 * d2);
    }

    const int kPerms[4][5] = {
        {0, 1, 2, 3, 4}, {4, 3, 2, 1, 0}, {2, 0, 4, 1, 3}, {1, 3, 0, 4, 2}};

    for (int arm = 0; arm < 2; ++arm) {
        const char* aname = arm == 0 ? "cqglw" : "taa";
        double rank_m[4][5] = {{0}};   // [perm][rank] 的 M_gt（软判读）
        for (int p = 0; p < 4; ++p) {
            // GT 向量按排列重排；preds/scores 基于 canonical 几何构造 ⇒ 输入不变
            std::vector<Target> gts;
            for (int k = 0; k < 5; ++k) gts.push_back(canon[kPerms[p][k]]);

            AssignerResult res;
            if (arm == 0) {
                CqglwTaaAssigner a;
                auto r = a.assign(anchors, preds, scores, gts);
                DEBUG_EXPECT_TRUE(r.ok());
                res = std::move(r.value());
            } else {
                TaskAlignedAssigner a;
                auto r = a.assign(anchors, preds, scores, gts);
                DEBUG_EXPECT_TRUE(r.ok());
                res = std::move(r.value());
            }

            const auto st = dose_of(res, gts, preds);
            // 金标⑦：置换后总 pos 守恒 == 65；每 GT（=排列后位置）==13
            DEBUG_EXPECT_EQ(st.n_pos, 65);
            for (int k = 0; k < 5; ++k) DEBUG_EXPECT_EQ(st.pos_gt[k], kTopk);

            // 金标⑬（C-sel 补强，质量门要求）：每 GT 选中锚的最强可手算形式——
            //   ① 锚中心 ∈ GT_j（center-in-GT 候选门，挑进非候选必红）；
            //   ② IoU(pred_i, GT_j) == 0.85 恰值（meanSelIoU 同断）。
            //   手算依据（为何 top13 全部来自该 GT 自有 owner 区）：
            //     pred=shrink(owner,0.85) ⇒ 仅 owner==j 时 IoU 恰 0.85，
            //     邻 GT 重叠区外来候选（owner≠j 但中心落在 GT_j）≈0.158；
            //     分数 logit=2−0.0004d²：各 GT 自有区 score 最高的 13 近心锚
            //     logit ≥1.833（GT4 最紧，d²≤416）> 重叠区外来锚 logit ≤1.634
            //     （GT2 最紧，min d²=916）⇒ 阶段A 按 score 取 top13 全为自有锚；
            //     TAA 按 align=(s+eps)^0.5·(iou+eps)^6 取——IoU 幂比
            //     (0.85/0.158)^6≈6.5e4 远压过分数比，同结论。
            //   检出力：选样键错（把 0.158 的重叠区外来锚挑进来）、gt_inds 归属
            //   错位、跨 GT 抢占（is_pos 跳过逻辑坏）三类 bug 在此全红；
            //   错归属到不相邻 GT ⇒ IoU=0 必红、错归属到相邻 GT ⇒ 0.158≠0.85 必红。
            for (size_t i = 0; i < preds.size(); ++i) {
                const int j = res.target_gt_inds[i];
                if (j < 0) continue;
                const auto& ac = anchors[i];
                const auto& g = gts[j];
                DEBUG_EXPECT_TRUE(ac.first >= g.l && ac.first <= g.r &&
                                  ac.second >= g.t && ac.second <= g.b);
                DEBUG_EXPECT_FLOAT_EQ(iou_ltrb(preds[i], gts[j]), 0.85, 1e-4);
            }
            for (int k = 0; k < 5; ++k) {
                DEBUG_EXPECT_FLOAT_EQ(st.sel_iou[k], 0.85, 1e-4);   // 13×全 0.85 ⇒ mean 恰 0.85
            }

            char label[48];
            std::snprintf(label, sizeof(label), "perm=%d", p);
            print_dose(aname, "C", label, 5, st);
            for (int k = 0; k < 5; ++k) {
                rank_m[p][k] = st.m_gt[k];
                std::printf("DOSE arm=%s scene=C perm=%d rank=%d gt=%d pos=%d "
                            "M_gt=%.4f meanSelIoU=%.4f\n",
                            aname, p, k, kPerms[p][k], st.pos_gt[k],
                            st.m_gt[k], st.sel_iou[k]);
            }
        }
        // 软判读：末名(rank4) vs 首名(rank0) 的跨排列平均 M_gt 比值
        double r0 = 0.0, r4 = 0.0;
        for (int p = 0; p < 4; ++p) { r0 += rank_m[p][0]; r4 += rank_m[p][4]; }
        print_verdict("C", aname, r0 > 0 ? r4 / r0 : 0.0,
                      "M_gt(rank4)/M_gt(rank0) 跨4排列均值, 阈值0.7");
    }
}

// ==============================================================================
// 场景 D：状态机与记忆（金标 ⑧ 阶段差分 / ⑨ 记忆隔离）
// ==============================================================================

// D1 —— 新分配器首调 phase A（ema_=1.0 → ema 更新仍 1.0 ≥ 0.5 门）：
//   金标⑧ 上半：同输入下选样键 = score（GT 类置信度），不是 align。
//   构造 score 序 ≠ align 序（20 候选单 GT、topk=13）：
//     锚 0..12：score=sigmoid(2.944439)=0.95、IoU=0.5 → align=√0.95·0.5^6=0.0152294
//     锚 13..19：score=0.5（logit 0）、IoU=0.95 → align=√0.5·0.95^6=0.5197885
//     align 序偏好 13..19（0.5198 ≫ 0.0152），score 序偏好 0..12（0.95 > 0.5）
//   阶段A 按 score 降序恰好取满 score 高的 13 个 ⇒ 选中集 == {0..12}。
DEBUG_TEST_F(multigt_dose_fixture, multigt_d1_phase_a_score_key) {
    std::vector<Target> gts = {Target{0, 100.f, 100.f, 300.f, 300.f}};
    std::vector<std::pair<float, float>> c;
    std::vector<std::array<float, 4>> b;
    std::vector<std::vector<float>> s;
    for (int i = 0; i < 20; ++i) {
        c.emplace_back(120.f + float(i % 5) * 40.f, 120.f + float(i / 5) * 40.f);
        const bool hi_score = (i < 13);
        b.push_back(shrink_centered(gts[0], hi_score ? 0.5 : 0.95));
        s.push_back({float(hi_score ? 2.944439 : 0.0)});   // 0.95 / 0.5
    }

    CqglwTaaAssigner a;   // 缺省：首调阶段A
    auto r = a.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_FALSE(a.in_phase_b());
    // 选中集 == {0..12}（按 score 排序的 top13；若误用 align 键必选 13..19 起）
    bool set_is_score_top = true;
    for (int i = 0; i < 20; ++i) {
        const bool want = (i < 13);
        if ((res.target_gt_inds[i] == 0) != want) set_is_score_top = false;
    }
    DEBUG_EXPECT_TRUE(set_is_score_top);
    DEBUG_EXPECT_EQ(res.num_pos, 13);
    const auto sets = per_gt_sets(res, 1);
    std::printf("DOSE arm=cqglw scene=D1 phase=A pos=%d set=%s\n",
                res.num_pos, join_ids(sets[0]).c_str());
}

// D2 —— 强制首调 phase B（头文件状态机：phase_b = ema_ < top_boost_negmax；
//   注入 top_boost_negmax=1.1（无值域守卫的合法键）⇒ ema_ 初值 1.0 < 1.1 即开门）：
//   金标⑧ 下半：同输入选样键切到 q_align。首帧 q_align 全 0 → 更新为
//   (1−λ)·本轮 align（λ=0.9）⇒ 排序 == align 序：
//     选中集 ⊇ {13..19}（align 0.5198 的 7 个全选）+ {0..12} 中 6 个 ⇒ ≠ {0..12}
//   （与 D1 同输入差分 ⇒ 选样键确实切换）。
//   阶段B 附加金标：
//     soft = min(1, q_ema/gtmin)：首调 q_ema 全 0 ⇒ 全部正样本 soft==0（手算 0）；
//     w = w_geo × align/best（w_geo=1，pred 居中）：
//       group2（align=best）w==1.0；
//       group1 选中者 w = alignG1/alignG2 = 0.0152294/0.5197885 = 0.0292993（手算）。
DEBUG_TEST_F(multigt_dose_fixture, multigt_d2_phase_b_qalign_key) {
    std::vector<Target> gts = {Target{0, 100.f, 100.f, 300.f, 300.f}};
    std::vector<std::pair<float, float>> c;
    std::vector<std::array<float, 4>> b;
    std::vector<std::vector<float>> s;
    for (int i = 0; i < 20; ++i) {
        c.emplace_back(120.f + float(i % 5) * 40.f, 120.f + float(i / 5) * 40.f);
        const bool hi_score = (i < 13);
        b.push_back(shrink_centered(gts[0], hi_score ? 0.5 : 0.95));
        s.push_back({float(hi_score ? 2.944439 : 0.0)});
    }

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.1;   // 合法键（无值域守卫）：ema 初值 1.0 < 1.1 首调即 B
    a.configure(p);
    auto r = a.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_TRUE(a.in_phase_b());   // 状态机开门

    // 选中集：group2 全选 + group1 恰 6 个 ⇒ ≠ D1 的 {0..12}
    int g2_sel = 0, g1_sel = 0;
    for (int i = 0; i < 20; ++i) {
        if (res.target_gt_inds[i] != 0) continue;
        if (i >= 13) ++g2_sel;
        else ++g1_sel;
    }
    DEBUG_EXPECT_EQ(g2_sel, 7);   // align 高的 7 个全进
    DEBUG_EXPECT_EQ(g1_sel, 6);   // topk=13 补满 group1 中 6 个（tie 序不定，计数定）
    DEBUG_EXPECT_EQ(res.num_pos, 13);
    DEBUG_EXPECT_TRUE(g1_sel != 13);   // 与 D1 选中集差分（D1 = group1 满 13）

    // 阶段B 公式金标：soft 首调全 0；w 比 1.0 / 0.0292993
    const double align_g1 = 0.015229366163764005;   // √0.95×0.5^6 手算
    const double align_g2 = 0.5197884606561773;      // √0.5×0.95^6 手算
    const double w_g1 = align_g1 / align_g2;         // = 0.0292993 手算
    int checked_g1 = 0;
    for (int i = 0; i < 20; ++i) {
        if (res.target_gt_inds[i] != 0) continue;
        DEBUG_EXPECT_FLOAT_EQ(res.target_scores[i], 0.0f, 1e-9f);   // q_ema 首调全 0
        if (i >= 13) {
            DEBUG_EXPECT_FLOAT_EQ(res.target_weights[i], 1.0f, 1e-5f);
        } else {
            DEBUG_EXPECT_FLOAT_EQ(res.target_weights[i], float(w_g1), 1e-4f);
            ++checked_g1;
        }
    }
    DEBUG_EXPECT_EQ(checked_g1, 6);
    const auto sets = per_gt_sets(res, 1);
    std::printf("DOSE arm=cqglw scene=D2 phase=B pos=%d set=%s\n",
                res.num_pos, join_ids(sets[0]).c_str());
}

// D3 —— 训练轨迹模拟（用户「旋转饥饿」假设的直接验证）：
//   nGT=3 分离 200px 框（间隙 10，候选集零交叉 ⇒ 结构上不应有饥饿），
//   同一分配器实例连续 assign K=30 次；每轮 pred 向 GT 靠近一档：
//     pred_center_i = g_center + (1−t)·(a_i − g_center)、side = 140+60t，
//     t=(k+1)/30 ⇒ t=1 时 pred≡GT（IoU=1、w_geo=1）。
//   分数（轮间固定）：GT 内 logit = −1 − 0.001·d²（中心锚 sigmoid≈0.27、
//   第14名未选锚 ≈0.1）、GT 外 −4 ⇒ negMax≈0.13 ⇒ CQGLW 状态机约第 8 轮
//   自然开门进阶段B（ema: 1→0.9·ema+0.1·0.13，0.9^n 衰减过 0.5）。
//   硬断言：每轮每 GT pos==13（分离 ⇒ 任何 GT 掉出 13 即饥饿实锤）、
//   总 pos==39、30 轮后 CQGLW in_phase_b()==true（状态机推进）。
//   软判读打印：逐轮每 GT 的 M_gt / meanSelIoU / setchg（选中集 vs 上轮
//   是否换人）——「GT2 饿死」看 pos、M_gt；「换人旋转」看 setchg 计数。
DEBUG_TEST_F(multigt_dose_fixture, multigt_d3_training_trajectory) {
    std::vector<Target> gts = {
        Target{0, 20.f, 220.f, 220.f, 420.f},
        Target{0, 230.f, 220.f, 430.f, 420.f},
        Target{0, 440.f, 220.f, 640.f, 420.f}};
    const auto anchors = make_grid(640, 640);
    const int K = 30;

    // 分数固定（与轮无关）：GT 内按到中心距离衰减，GT 外 −4
    std::vector<std::vector<float>> scores(anchors.size(), std::vector<float>{-4.f});
    for (size_t i = 0; i < anchors.size(); ++i) {
        const int o = owner_gt(anchors[i], gts);
        if (o < 0) continue;
        const double cx = (gts[o].l + gts[o].r) * 0.5;
        const double cy = (gts[o].t + gts[o].b) * 0.5;
        const double d2 = (anchors[i].first - cx) * (anchors[i].first - cx) +
                          (anchors[i].second - cy) * (anchors[i].second - cy);
        scores[i][0] = float(-1.0 - 0.001 * d2);
    }

    // 每轮 pred：owner 锚向 GT 中心插值、边长 140→200；非 owner dummy
    auto pred_at = [&](double t) {
        std::vector<std::array<float, 4>> preds;
        preds.reserve(anchors.size());
        const double side = 140.0 + 60.0 * t;
        for (const auto& a : anchors) {
            const int o = owner_gt(a, gts);
            if (o < 0) { preds.push_back(kDummyPred); continue; }
            const double cx = (gts[o].l + gts[o].r) * 0.5;
            const double cy = (gts[o].t + gts[o].b) * 0.5;
            const double px = cx + (1.0 - t) * (a.first - cx);
            const double py = cy + (1.0 - t) * (a.second - cy);
            preds.push_back({float(px - side * 0.5), float(py - side * 0.5),
                             float(px + side * 0.5), float(py + side * 0.5)});
        }
        return preds;
    };

    for (int arm = 0; arm < 2; ++arm) {
        const char* aname = arm == 0 ? "cqglw" : "taa";
        // 同一实例连跑 30 轮（状态机/记忆跨轮累积——轨迹的本意）
        std::unique_ptr<AssignerBase> asg;
        if (arm == 0) asg = std::make_unique<CqglwTaaAssigner>();
        else          asg = std::make_unique<TaskAlignedAssigner>();

        std::vector<std::vector<int>> prev(3);
        std::vector<int> setchg(3, 0);
        std::vector<double> m_first(3, -1.0), m_last(3, 0.0);

        for (int k = 0; k < K; ++k) {
            const double t = double(k + 1) / K;
            const auto preds = pred_at(t);
            auto r = asg->assign(anchors, preds, scores, gts);
            DEBUG_EXPECT_TRUE(r.ok());
            const auto& res = r.value();
            const auto st = dose_of(res, gts, preds);
            const auto sets = per_gt_sets(res, 3);

            // 硬断言：分离 ⇒ 每 GT 恒 13、总 39（饥饿/漏选必红）
            DEBUG_EXPECT_EQ(st.n_pos, 39);
            for (int j = 0; j < 3; ++j) DEBUG_EXPECT_EQ(st.pos_gt[j], kTopk);

            int sc0 = 0, sc1 = 0, sc2 = 0;
            for (int j = 0; j < 3; ++j) {
                if (k > 0 && sets[j] != prev[j]) {
                    ++setchg[j];
                    if (j == 0) ++sc0;
                    else if (j == 1) ++sc1;
                    else ++sc2;
                }
                if (m_first[j] < 0.0) m_first[j] = st.m_gt[j];
                m_last[j] = st.m_gt[j];
            }
            prev = sets;

            const bool ph = (arm == 0)
                ? static_cast<CqglwTaaAssigner*>(asg.get())->in_phase_b() : false;
            std::printf("DOSE arm=%s scene=D3 r=%02d phase=%c pos=%d "
                        "M_gt=%.4f|%.4f|%.4f meanSelIoU=%.4f|%.4f|%.4f "
                        "setchg=%d|%d|%d\n",
                        aname, k + 1, arm == 0 ? (ph ? 'B' : 'A') : '-',
                        st.n_pos, st.m_gt[0], st.m_gt[1], st.m_gt[2],
                        st.sel_iou[0], st.sel_iou[1], st.sel_iou[2],
                        sc0, sc1, sc2);
        }

        // 状态机推进（仅 CQGLW）：30 轮低负分 ⇒ 必已开门
        if (arm == 0) {
            DEBUG_EXPECT_TRUE(static_cast<CqglwTaaAssigner*>(asg.get())->in_phase_b());
        }
        // 摘要/软判读：每 GT M_gt 首末值 + 换人次数（starve 已由 pos==13 硬断）
        std::printf("VERDICT scene=D3 arm=%s starve=NONE setchg=%d|%d|%d "
                    "M_gt_first=%.4f|%.4f|%.4f M_gt_last=%.4f|%.4f|%.4f\n",
                    aname, setchg[0], setchg[1], setchg[2],
                    m_first[0], m_first[1], m_first[2],
                    m_last[0], m_last[1], m_last[2]);
    }
}

// D4 —— 样本身份记忆隔离（金标 ⑨；头文件 R4 switch_sample_memory 语义）：
//   21 候选单 GT、topk=13、恒 phase B（top_boost_negmax=1.1）、score 全 0.5
//   （align 序 == iou 序），三套 pred IoU 序列：
//     X1a: iou_i = 0.9 − 0.03i（偏好低 i）
//     X1b: iou_i = 0.1 + 0.035i（偏好高 i）
//     X2 : iou_i = 0.4 + 0.02i （偏好高 i）
//   交替序列 r1=switch(1)+X1a → r2=switch(2)+X2 → r3=switch(1)+X1a
//            → r4=switch(2)+X2 → r5=switch(1)+X1b（sample1 的第三轮）。
//   记忆键手算（q_align λ=0.9：sample1 经 r1/r3 两轮 X1a → q=0.19·align1；
//   r5 选样键 = 0.9·q + 0.1·align5 = 0.171·align1 + 0.1·align5）：
//     r1（首调，key∝align1） = {0..12}
//     r5（记忆混合键）       = {0,1,2,3,4,5,6,7,8,17,18,19,20}   ← 独立手算排序
//     r5f（干净分配器首调同 X1b） = {8..20}
//   断言：
//     ① r1 == {0..12}（首调按 align 序）；
//     ② r2 == r2f 干净对照（sample1 记忆不污染 sample2 —— 隔离），
//        且 r2 == {8..20}（sample2 自己首调按 X2 align 序）；
//     ③ r5 == 手算 {0..8,17..20}；r5 ≠ r1（首调与三轮后选样可观察差异）、
//        r5 ≠ r5f（差异确由记忆造成——因果对照）；
//     ④ r5f == {8..20}（无记忆对照可复算）。
DEBUG_TEST_F(multigt_dose_fixture, multigt_d4_sample_memory_isolation) {
    std::vector<Target> gts = {Target{0, 100.f, 100.f, 300.f, 300.f}};
    std::vector<std::pair<float, float>> c;
    for (int i = 0; i < 21; ++i)
        c.emplace_back(120.f + float(i % 7) * 25.f, 120.f + float(i / 7) * 25.f);
    const std::vector<std::vector<float>> scores(21, std::vector<float>{0.f});

    // 按 iou 序列生成 pred（居中 ⇒ w_geo=1，排序只由 iou 决定）
    auto make_preds = [&](double u0, double du) {
        std::vector<std::array<float, 4>> preds;
        for (int i = 0; i < 21; ++i)
            preds.push_back(shrink_centered(gts[0], u0 + du * i));
        return preds;
    };
    const auto p1a = make_preds(0.9, -0.03);    // X1a
    const auto p1b = make_preds(0.1, 0.035);    // X1b
    const auto p2  = make_preds(0.4, 0.02);     // X2

    auto make_cq = [] {
        auto a = std::make_unique<CqglwTaaAssigner>();
        std::map<std::string, std::any> p;
        p["top_boost_negmax"] = 1.1;   // 恒 phase B（选样键=q_align 才可观察记忆）
        a->configure(p);
        return a;
    };
    auto sel_of = [](const AssignerResult& r) {
        std::vector<int> v;
        for (size_t i = 0; i < r.target_gt_inds.size(); ++i)
            if (r.target_gt_inds[i] == 0) v.push_back(int(i));
        return v;
    };
    auto expect_set = [&](const std::vector<int>& got,
                          const std::vector<int>& want, const char* tag) {
        DEBUG_EXPECT_EQ(got.size(), want.size());
        for (size_t k = 0; k < got.size() && k < want.size(); ++k)
            DEBUG_EXPECT_EQ(got[k], want[k]);   // 两侧均升序（per_gt_sets 语义）
        std::printf("DOSE arm=cqglw scene=D4 step=%s set=%s\n",
                    tag, join_ids(got).c_str());
    };
    const std::vector<int> kSetR1   = {0,1,2,3,4,5,6,7,8,9,10,11,12};
    const std::vector<int> kSetHigh = {8,9,10,11,12,13,14,15,16,17,18,19,20};
    const std::vector<int> kSetR5   = {0,1,2,3,4,5,6,7,8,17,18,19,20};   // 手算

    auto a = make_cq();
    a->switch_sample_memory(1);
    auto r1 = a->assign(c, p1a, scores, gts);
    DEBUG_EXPECT_TRUE(r1.ok());
    expect_set(sel_of(r1.value()), kSetR1, "r1_sample1_X1a");

    a->switch_sample_memory(2);
    auto r2 = a->assign(c, p2, scores, gts);
    DEBUG_EXPECT_TRUE(r2.ok());
    expect_set(sel_of(r2.value()), kSetHigh, "r2_sample2_X2");

    // 隔离对照：干净分配器首调同 X2 —— 逐锚 gt_inds 全等（记忆未污染）
    auto a2f = make_cq();
    auto r2f = a2f->assign(c, p2, scores, gts);
    DEBUG_EXPECT_TRUE(r2f.ok());
    bool inds_eq = r2.value().target_gt_inds == r2f.value().target_gt_inds;
    DEBUG_EXPECT_TRUE(inds_eq);   // sample2 首调 == 干净首调（R4 隔离金标）

    a->switch_sample_memory(1);   // 回 sample1：记忆恢复
    auto r3 = a->assign(c, p1a, scores, gts);
    DEBUG_EXPECT_TRUE(r3.ok());
    a->switch_sample_memory(2);
    auto r4 = a->assign(c, p2, scores, gts);
    DEBUG_EXPECT_TRUE(r4.ok());
    a->switch_sample_memory(1);   // sample1 第三轮：记忆混合键选样
    auto r5 = a->assign(c, p1b, scores, gts);
    DEBUG_EXPECT_TRUE(r5.ok());
    const auto s5 = sel_of(r5.value());
    expect_set(s5, kSetR5, "r5_sample1_X1b_memory");

    // 无记忆对照：干净分配器首调同 X1b
    auto a3f = make_cq();
    auto r5f = a3f->assign(c, p1b, scores, gts);
    DEBUG_EXPECT_TRUE(r5f.ok());
    const auto s5f = sel_of(r5f.value());
    expect_set(s5f, kSetHigh, "r5f_fresh_X1b");

    // 金标⑨：首调 vs 三轮后可观察差异；差异由记忆造成（vs 无记忆对照）；
    // r5f 与 r2f 各自可复算 ⇒ 干净首调不受 sample1 污染
    DEBUG_EXPECT_TRUE(s5 != kSetR1);    // r5 ≠ r1（字面「首调与三轮后选样差异」）
    DEBUG_EXPECT_TRUE(s5 != s5f);       // r5 ≠ 无记忆对照（记忆生效因果）
    DEBUG_EXPECT_TRUE(s5f == kSetHigh); // 无记忆对照 = 手算
}

// ==============================================================================
// 场景 S：质量门 P1 检出力补强（金标 ⑪⑫⑬⑭；S1/S2 金标 + S3 非对称饥饿）
// ==============================================================================

// 金标⑪ —— S1 异质 IoU 双 GT + per-GT soft 金标（堵「等 IoU 构造使 per-GT best
// 隐形」缺口）：
//   两 GT 分离：GT0 [100,100,300,300]、GT1 [100,340,300,540]（y 间隙 40 ⇒
//   候选集零交叉；pred 居中内缩不越己框 ⇒ 无跨 GT 候选）。
//   pred = 各自 GT 居中内缩 ⇒ 每锚 IoU 精确可手算（4 锚/GT < topk=13 全选，
//   选样序不影响金标）：
//     GT0 组 {0.90, 0.82, 0.60, 0.45} ⇒ per-GT best=0.90；
//     GT1 组 {0.50, 0.46, 0.30, 0.25} ⇒ per-GT best=0.50。
//   分数全 0.6（kLogit06）⇒ 首调 ema_/last_neg_max_ 双初值 1.0 ⇒ 阶段A。
//   CQGLW 阶段A soft = max((iou/best_perGT)^6×best_perGT, 0.5×iou) 手算：
//     GT0: 0.90→0.9000000（ratio=1 幂律）、
//          0.82→0.5148380（幂律 (0.82/0.9)^6×0.9=0.5720422×0.9 > floor 0.41）、
//          0.60→0.3000000（幂律 0.0790 < floor 0.30 ⇒ floor 支）、
//          0.45→0.2250000（floor 支 0.5×0.45）；
//     GT1: 0.50→0.5000000（ratio=1）、
//          0.46→0.3031775（幂律 (0.92)^6×0.5=0.606355×0.5 > floor 0.23）、
//          0.30→0.1500000（floor 支 0.5×0.30）、
//          0.25→0.1250000（floor 支 0.5×0.25）。
//   ★检出力（本例核心）：若实现错用**全局 best=0.9**，GT1 组必红——
//     0.50 锚会算成 max((0.5/0.9)^6×0.9, 0.25)=0.25 ≠ 0.50、
//     0.46 锚会算成 max(0.0160448, 0.23)=0.23 ≠ 0.3031775（等 IoU 构造下两组
//     best 恒同，该差异不可见——正是质量门指出的检出力缺口）。
//   同输入 task_aligned per-GT 金标同步断言（公式 soft=min(1, align_i×
//   max_iou_j/(best_align_j+eps))、align=(0.6+1e-9)^0.5×(iou+1e-9)^6，双精度手算）：
//     GT0: 0.90→0.8999999978、0.82→0.5148379666、0.60→0.0790123458、
//          0.45→0.0140625001；
//     GT1: 0.50→0.4999999587、0.46→0.3031774759、0.30→0.0233279983、
//          0.25→0.0078124994。
//     （0.60/0.45/0.30/0.25 四锚与 CQGLW 值不同 ⇒ 同时钉住「floor 下限分支只在
//      CQGLW 侧」；若 TAA 错用全局 max_iou/best=0.9，GT1 组 0.50 锚会算成
//      0.0264611 ≠ 0.50、0.46 锚 0.0160448 ≠ 0.3031775 必红。）
//   另断言：num_pos==8、每 GT pos==4、gt_inds 归属（0..3→GT0、4..7→GT1）、
//   CQGLW w≡1（pred 居中 ρ=0）、TAA weights 空。
DEBUG_TEST_F(multigt_dose_fixture, multigt_s1_hetero_iou_per_gt_soft) {
    std::vector<Target> gts = {Target{0, 100.f, 100.f, 300.f, 300.f},
                               Target{0, 100.f, 340.f, 300.f, 540.f}};
    std::vector<std::pair<float, float>> c = {
        {110.f, 110.f}, {150.f, 150.f}, {190.f, 190.f}, {250.f, 250.f},   // GT0 组
        {110.f, 350.f}, {150.f, 390.f}, {190.f, 430.f}, {250.f, 490.f}};  // GT1 组
    const double iou_of[8] = {0.90, 0.82, 0.60, 0.45, 0.50, 0.46, 0.30, 0.25};
    std::vector<std::array<float, 4>> b;
    for (int i = 0; i < 8; ++i)
        b.push_back(shrink_centered(gts[i < 4 ? 0 : 1], iou_of[i]));
    const auto s = scores_const(8, kLogit06);   // 全 0.6；首调阶段A

    // 手算金标常量（推导见本用例头注释；双精度，容差 1e-5）
    const double kExpCq[8] = {0.9, 0.514837967491405, 0.3, 0.225,
                              0.5, 0.303177500672, 0.15, 0.125};
    const double kExpTaa[8] = {0.89999999781369, 0.514837966575597,
                               0.0790123457504473, 0.0140625000595889,
                               0.499999958688182, 0.303177475938732,
                               0.0233279982591798, 0.00781249944825284};

    for (int arm = 0; arm < 2; ++arm) {
        const char* aname = arm == 0 ? "cqglw" : "taa";
        AssignerResult res;
        if (arm == 0) {
            CqglwTaaAssigner a;
            auto r = a.assign(c, b, s, gts);
            DEBUG_EXPECT_TRUE(r.ok());
            DEBUG_EXPECT_FALSE(a.in_phase_b());   // 金标前提：阶段A
            res = std::move(r.value());
        } else {
            TaskAlignedAssigner a;
            auto r = a.assign(c, b, s, gts);
            DEBUG_EXPECT_TRUE(r.ok());
            res = std::move(r.value());
        }
        DEBUG_EXPECT_EQ(res.num_pos, 8);
        const auto sets = per_gt_sets(res, 2);
        DEBUG_EXPECT_EQ(int(sets[0].size()), 4);
        DEBUG_EXPECT_EQ(int(sets[1].size()), 4);
        for (int i = 0; i < 8; ++i) {
            // 归属唯一：候选零交叉 ⇒ 0..3→GT0、4..7→GT1
            DEBUG_EXPECT_EQ(res.target_gt_inds[i], i < 4 ? 0 : 1);
            // per-GT soft 金标逐位对（★错用全局 best 时 GT1 组 i=4,5 必红）
            DEBUG_EXPECT_FLOAT_EQ(res.target_scores[i],
                                  arm == 0 ? kExpCq[i] : kExpTaa[i], 1e-5);
            if (arm == 0)
                DEBUG_EXPECT_FLOAT_EQ(res.target_weights[i], 1.0f, 1e-6f);  // 居中 ρ=0
        }
        if (arm == 1) DEBUG_EXPECT_TRUE(res.target_weights.empty());   // TAA 不填权重
        const auto st = dose_of(res, gts, b);
        for (int j = 0; j < 2; ++j) DEBUG_EXPECT_EQ(st.pos_gt[j], 4);
        print_dose(aname, "S1", "hetero_iou", 2, st);
    }
}

// 金标⑫ —— S2 异尺寸 + ρ≠0 的 w_geo 金标（堵「等尺寸/ρ=0 构造使错用对角线
// 隐形」缺口）：
//   GT_small=160px [40,40,200,200]（diag²=2×160²=51200）、
//   GT_big=320px [300,300,620,620]（diag²=2×320²=204800），分离无重叠。
//   锚0 中心 (80,80)∈small；pred0 = small 整体 +(20,20) = [60,60,220,220]
//     ⇒ pred 中心 (140,140)、ρ²=(140−120)²+(140−120)² = 800 ≠ 0
//     ⇒ w_geo0 = 1 − 800/51200 = 1 − 1/64 = 0.984375（整除精确，float 位级一致）。
//   锚1 中心 (340,340)∈big；pred1 = big +(20,20) = [320,320,640,640]
//     ⇒ pred 中心 (480,480)、ρ²=800
//     ⇒ w_geo1 = 1 − 800/204800 = 1 − 1/256 = 0.99609375（精确）。
//   ★检出力：两式唯一差别 = GT 自身对角线分母（同 ρ²=800）。若实现错用首 GT
//     （ord=0 首 GT=160px）对角线算所有锚：锚1 得 0.984375 ≠ 0.99609375 必红；
//     ord=1 反序输入（首 GT=320px）：锚0 得 0.99609375 ≠ 0.984375 必红——
//     两方向钉死「分母必须取所分配 GT 自身的对角线」。
//   附加阶段A soft 金标（组内单锚 ⇒ best=自身 iou ⇒ ratio=1 ⇒ soft=iou 精确）：
//     soft0 = inter/union = 19600/31600 = 49/79 = 0.6202531646、
//     soft1 = 90000/114800 = 225/287 = 0.7839721254。
//   断言从 result.target_weights 对应锚位直读（先证 target_gt_inds 已选中）。
DEBUG_TEST_F(multigt_dose_fixture, multigt_s2_wgeo_diff_size) {
    const Target small{0, 40.f, 40.f, 200.f, 200.f};
    const Target big{0, 300.f, 300.f, 620.f, 620.f};
    const std::vector<std::pair<float, float>> c = {{80.f, 80.f}, {340.f, 340.f}};
    const std::vector<std::array<float, 4>> b = {
        {60.f, 60.f, 220.f, 220.f},     // small +(20,20)：ρ²=800、IoU=49/79
        {320.f, 320.f, 640.f, 640.f}};  // big   +(20,20)：ρ²=800、IoU=225/287
    const auto s = scores_const(2, kLogit06);
    // 两种 GT 排列各跑一轮（首 GT 对角线不同 ⇒ 「错用首 GT 分母」双向必红）
    for (int ord = 0; ord < 2; ++ord) {
        const std::vector<Target> gts = (ord == 0)
            ? std::vector<Target>{small, big}
            : std::vector<Target>{big, small};
        CqglwTaaAssigner a;   // 首调阶段A ⇒ 正样本 w = w_geo（无 align/best 因子）
        auto r = a.assign(c, b, s, gts);
        DEBUG_EXPECT_TRUE(r.ok());
        const auto& res = r.value();
        DEBUG_EXPECT_EQ(res.num_pos, 2);
        DEBUG_EXPECT_FALSE(a.in_phase_b());
        // 归属：锚0→small、锚1→big（候选零交叉 ⇒ 与排列无关）
        DEBUG_EXPECT_EQ(res.target_gt_inds[0], ord == 0 ? 0 : 1);
        DEBUG_EXPECT_EQ(res.target_gt_inds[1], ord == 0 ? 1 : 0);
        // 金标⑫：各 GT 组内该锚 w 分别等于各自对角线值（已选中方直读权重）
        DEBUG_EXPECT_FLOAT_EQ(res.target_weights[0], 0.984375, 1e-6);
        DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], 0.99609375, 1e-6);
        // 附加 soft 金标（组内单锚 ⇒ best=自身 iou ⇒ soft=iou）
        DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 0.620253164556962, 1e-5);
        DEBUG_EXPECT_FLOAT_EQ(res.target_scores[1], 0.783972125435540, 1e-5);
        char label[16];
        std::snprintf(label, sizeof(label), "ord=%d", ord);
        const auto st = dose_of(res, gts, b);
        print_dose("cqglw", "S2", label, 2, st);
    }
}

// S3 —— 非对称饥饿检验（D③ 补强；金标⑭）：
//   nGT=3 分离 200px 框（D3 同款布局 [20,220]/[230,430]/[440,640]，间隙 10
//   ⇒ 候选零交叉），训练轨迹**非对称**：
//     GT0 大幅改善 iou0(r)=0.5+0.5·t（末轮 1.0）、GT1 中速 0.4+0.3·t（末轮
//     0.7）、GT2 永不改善恒 0.3（pred 停在低 IoU）；t=(r+1)/K、K=20。
//   分数全锚 0.6（含 GT 外负样本）⇒ negMax=0.6 ⇒ ema 收敛 0.6 ≥ 0.5 门
//   ⇒ 20 轮恒阶段A（金标按阶段A 公式成立；状态机意外开门 ⇒ in_phase_b 红）。
//   金标⑭（每轮、每 GT）：组内 pred 同 IoU ⇒ per-GT best = 组 iou ⇒ ratio=1 ⇒
//     CQGLW soft = max(1×best, 0.5×iou) = iou_j(r)、w_geo=1（居中 ρ=0）、
//     M_gt(j) = 13×iou_j(r)；TAA soft = align×iou/(align+eps) ≈ iou（稀释 <1e-6）。
//   硬断言（检出力）：
//     ① 每轮 n_pos==39、每 GT pos==13 —— GT2 全 20 轮恒 13 正样本（pos 级不饿；
//        「掉出 13」/全局 topk 预算/弱化选择类 bug 必红）；
//     ② 每轮 GT2 选中锚 soft==0.30 且 M_gt[2]==3.90（>0、按 per-GT best）；
//        ★若错用全局 best=iou0(r)∈[0.525,1.0]，轮 1 即算成
//         max((0.3/0.525)^6×0.525, 0.15)=0.15 ≠ 0.30 必红——等 IoU 同组构造
//         下该差异不可见，非对称轨迹把它逼出来（劣 GT 被强 GT 的 best 挤压）；
//     ③ GT0/GT1 soft==iou_j(r)、M_gt==13×iou_j(r) 逐轮（强 GT 不获超额监督）；
//     ④ CQGLW 每轮 !in_phase_b()。
//   软判读：逐轮打印每 GT M_gt 序列（scene=S3）+ 末尾 VERDICT。
DEBUG_TEST_F(multigt_dose_fixture, multigt_s3_asym_starvation) {
    std::vector<Target> gts = {
        Target{0, 20.f, 220.f, 220.f, 420.f},
        Target{0, 230.f, 220.f, 430.f, 420.f},
        Target{0, 440.f, 220.f, 640.f, 420.f}};
    const auto anchors = make_grid(640, 640);
    const int K = 20;
    const auto scores = scores_const(anchors.size(), kLogit06);   // 恒 0.6 ⇒ 恒阶段A

    for (int arm = 0; arm < 2; ++arm) {
        const char* aname = arm == 0 ? "cqglw" : "taa";
        // 同一实例连跑 20 轮（状态机/记忆跨轮累积——轨迹的本意）
        std::unique_ptr<AssignerBase> asg;
        if (arm == 0) asg = std::make_unique<CqglwTaaAssigner>();
        else          asg = std::make_unique<TaskAlignedAssigner>();
        std::vector<double> m2_series;   // GT2 每轮 M_gt（VERDICT 摘要用）

        for (int k = 0; k < K; ++k) {
            const double t = double(k + 1) / K;
            const double iou_exp[3] = {0.5 + 0.5 * t, 0.4 + 0.3 * t, 0.3};
            // 每轮 pred：owner 锚 = 居中内缩到该 GT 当轮 IoU；非 owner dummy
            std::vector<std::array<float, 4>> preds;
            preds.reserve(anchors.size());
            for (const auto& ac : anchors) {
                const int o = owner_gt(ac, gts);
                preds.push_back(o >= 0 ? shrink_centered(gts[o], iou_exp[o])
                                       : kDummyPred);
            }
            auto r = asg->assign(anchors, preds, scores, gts);
            DEBUG_EXPECT_TRUE(r.ok());
            const auto& res = r.value();
            const auto st = dose_of(res, gts, preds);

            // ① 结构：分离 ⇒ 每 GT 恒 13、总 39（GT2 掉出即饥饿实锤必红）
            DEBUG_EXPECT_EQ(st.n_pos, 39);
            for (int j = 0; j < 3; ++j) DEBUG_EXPECT_EQ(st.pos_gt[j], kTopk);
            // ④ 阶段A 前提（仅 CQGLW）
            if (arm == 0)
                DEBUG_EXPECT_FALSE(
                    static_cast<CqglwTaaAssigner*>(asg.get())->in_phase_b());
            // ②③ 逐正样本 soft 金标（per-GT best）+ 每 GT M_gt 金标
            for (size_t i = 0; i < preds.size(); ++i) {
                const int j = res.target_gt_inds[i];
                if (j < 0) continue;
                DEBUG_EXPECT_FLOAT_EQ(res.target_scores[i], iou_exp[j], 1e-5);
                if (arm == 0)
                    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[i], 1.0f, 1e-6f);
            }
            for (int j = 0; j < 3; ++j)
                DEBUG_EXPECT_FLOAT_EQ(st.m_gt[j], 13.0 * iou_exp[j], 1e-4);
            // GT2 专项：低 IoU 但 soft>0 且恒 0.3（per-GT best）、M_gt 手算 3.9
            DEBUG_EXPECT_TRUE(st.m_gt[2] > 0.0);
            DEBUG_EXPECT_FLOAT_EQ(st.m_gt[2], 3.9, 1e-4);
            m2_series.push_back(st.m_gt[2]);

            const bool ph = (arm == 0)
                ? static_cast<CqglwTaaAssigner*>(asg.get())->in_phase_b()
                : false;
            std::printf("DOSE arm=%s scene=S3 r=%02d phase=%c pos=%d "
                        "M_gt=%.4f|%.4f|%.4f meanSelIoU=%.4f|%.4f|%.4f\n",
                        aname, k + 1, arm == 0 ? (ph ? 'B' : 'A') : '-',
                        st.n_pos, st.m_gt[0], st.m_gt[1], st.m_gt[2],
                        st.sel_iou[0], st.sel_iou[1], st.sel_iou[2]);
        }
        // 摘要：GT2 全程 M_gt 恒 3.90（13×0.3）⇒ ratio=1.0 → VERDICT FLAT
        const double m2_first = m2_series.front(), m2_last = m2_series.back();
        print_verdict("S3", aname, m2_first > 0.0 ? m2_last / m2_first : 0.0,
                      "GT2 M_gt 末/首（恒3.90=13×0.3不饿）, 阈值0.7");
    }
}

// ==============================================================================
// 场景 E：真实几何抽检（只读 instances.json，不读图）
// ==============================================================================

// 真实 apple COCO 标注（build/bin/Release/yolov8_demo/res/datasets/
// apple-forked-on-8-25-2026coco/annotations/instances.json，SOURCE_DIR 宏定位）：
//   idx366（images 数组 0-based）= 848×480、nGT=5 大框混杂（框间部分重叠）；
//   idx252 = 640×640、nGT=7 小框（≈84-116px，微重叠）；
//   idx630 = 640×640、nGT=1 单框大（626×483）。
// 构造：anchor 三 stride 网格按图像尺寸；pred = owner GT（canonical=标注序首含
// 中心者）+ 同款 (+6,+6) 平移抖动；分数 logit=ln1.5（几何对拍，剔除分数差异）。
// 硬断言只有结构性上界：ok、num_pos>0、num_pos≤13×nGT、每 GT pos≤13
// （真实重叠下先到先得可让个别 GT<13，不作 13 硬断——真实几何无独占区保证）。
// 软判读打印每 GT M_gt 与多样本 vs 单样本 VERDICT。
DEBUG_TEST_F(multigt_dose_fixture, multigt_e_real_geometry) {
    const std::string path =
        std::string(SOURCE_DIR) +
        "/build/bin/Release/yolov8_demo/res/datasets/"
        "apple-forked-on-8-25-2026coco/annotations/instances.json";
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        // 数据集不在（其他 checkout 可能无 apple 数据）→ 条件跳过，不断言几何
        std::printf("DOSE arm=- scene=E SKIPPED (instances.json not found): %s\n",
                    path.c_str());
        DEBUG_EXPECT_TRUE(true);   // 跳过占位断言（保持用例有断言记录）
        return;
    }
    const std::string content((std::istreambuf_iterator<char>(ifs)),
                              std::istreambuf_iterator<char>());
    auto root = json::json_value::parse(content);
    DEBUG_EXPECT_TRUE(root.is_object());

    // images 保序收集（0-based 下标即任务的 idx 语义）
    struct ImgMeta { int id = -1, w = 0, h = 0; };
    std::vector<ImgMeta> imgs;
    if (root["images"].is_array()) {
        for (const auto& im : root["images"].as_array()) {
            if (!im.is_object()) continue;
            ImgMeta m;
            m.id = im["id"].is_number() ? int(im["id"].as_number()) : -1;
            m.w = im["width"].is_number() ? int(im["width"].as_number()) : 0;
            m.h = im["height"].is_number() ? int(im["height"].as_number()) : 0;
            imgs.push_back(m);
        }
    }
    // annotations 按 image_id 分组（bbox [x,y,w,h] → ltrb；类别归一 0——
    // 分配几何与类别正交，单类通道即可对拍）
    std::map<int, std::vector<Target>> by_img;
    if (root["annotations"].is_array()) {
        for (const auto& ann : root["annotations"].as_array()) {
            if (!ann.is_object()) continue;
            const int iid = ann["image_id"].is_number()
                ? int(ann["image_id"].as_number()) : -1;
            if (!ann["bbox"].is_array()) continue;
            auto bb = ann["bbox"].as_array();
            if (bb.size() < 4) continue;
            const float x = float(bb[0].as_number());
            const float y = float(bb[1].as_number());
            const float w = float(bb[2].as_number());
            const float h = float(bb[3].as_number());
            by_img[iid].push_back(Target{0, x, y, x + w, y + h});
        }
    }

    const int kIdx[3] = {366, 252, 630};
    std::map<int, double> mean_m;   // idx → 全 GT 平均 M_gt（VERDICT 用）
    for (int idx : kIdx) {
        DEBUG_EXPECT_TRUE(idx >= 0 && idx < int(imgs.size()));
        if (idx < 0 || idx >= int(imgs.size())) continue;
        const auto& im = imgs[idx];
        auto it = by_img.find(im.id);
        DEBUG_EXPECT_TRUE(it != by_img.end());
        if (it == by_img.end()) continue;
        const auto& gts = it->second;
        const int n = int(gts.size());
        DEBUG_EXPECT_GT(n, 0);
        if (n <= 0) continue;

        const auto anchors = make_grid(im.w, im.h);
        // pred：owner = canonical 标注序首个含中心的 GT；+ (6,6) 平移抖动
        std::vector<std::array<float, 4>> preds;
        preds.reserve(anchors.size());
        for (const auto& a : anchors) {
            const int o = owner_gt(a, gts);
            if (o < 0) { preds.push_back(kDummyPred); continue; }
            const auto& g = gts[o];
            preds.push_back({g.l + 6.f, g.t + 6.f, g.r + 6.f, g.b + 6.f});
        }
        const auto scores = scores_const(anchors.size(), kLogit06);

        for (int arm = 0; arm < 2; ++arm) {
            const char* aname = arm == 0 ? "cqglw" : "taa";
            AssignerResult res;
            if (arm == 0) {
                CqglwTaaAssigner a;
                auto r = a.assign(anchors, preds, scores, gts);
                DEBUG_EXPECT_TRUE(r.ok());
                res = std::move(r.value());
            } else {
                TaskAlignedAssigner a;
                auto r = a.assign(anchors, preds, scores, gts);
                DEBUG_EXPECT_TRUE(r.ok());
                res = std::move(r.value());
            }
            const auto st = dose_of(res, gts, preds);
            // 结构上界（两分配器一致的硬性质）
            DEBUG_EXPECT_GT(st.n_pos, 0);
            DEBUG_EXPECT_LE(st.n_pos, 13 * n);
            for (int j = 0; j < n; ++j) DEBUG_EXPECT_LE(st.pos_gt[j], kTopk);

            char label[32];
            std::snprintf(label, sizeof(label), "idx=%d", idx);
            print_dose(aname, "E", label, n, st);
            for (int j = 0; j < n; ++j) {
                std::printf("DOSE arm=%s scene=E idx=%d nGT=%d gt=%d pos=%d "
                            "M_gt=%.4f meanSelIoU=%.4f\n",
                            aname, idx, n, j, st.pos_gt[j],
                            st.m_gt[j], st.sel_iou[j]);
            }
            if (arm == 0) mean_m[idx] = mean_of(st.m_gt);
        }
    }
    // 软判读：多样本（idx366/252） vs 单框（idx630）的每 GT 平均监督质量比
    if (mean_m.count(630) && mean_m[630] > 0.0) {
        for (int idx : {366, 252}) {
            if (mean_m.count(idx))
                print_verdict("E", "cqglw", mean_m[idx] / mean_m[630],
                              ("idx" + std::to_string(idx) +
                               "/idx630 mean M_gt, 阈值0.7").c_str());
        }
    }
}

// ==============================================================================
// main 入口（与邻测 test_cqglw_taa_targeted 惯例一致）
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

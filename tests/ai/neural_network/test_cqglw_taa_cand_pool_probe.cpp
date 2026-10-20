// test_cqglw_taa_cand_pool_probe.cpp - CQGLW_TAA 候选池「面积比合理锚」只读探针
//
// ── 背景（R1 size_select_gamma 预研的陷阱问题）──
// apple 密集图多图不泛化，主嫌疑=尺度失配；计划把尺寸因子
//   f(r) = min(1, (gt_area/pred_area)^γ)（γ 缺省 0 保旧，实验臂 0/0.5/1.0）
// 压入 CQGLW_TAA 分配器的选样键（阶段A score×f、阶段B q_align×f）。
// 动手前必须回答：密集小 GT 的【候选池】里到底存不存在「面积比合理」
// （f 不被压死，如 f_0.5≥0.5 ⟺ ratio≤4）的锚？
//   有 → 选样键重排能浮出好锚，taa 层可修；
//   无 → 键重排只能在全坏锚里换人，taa 层无解（需模型/数据层）。
//
// ── 候选池筛选步骤（源自 src/AI/neural_network/training/cqglw_taa_assigner.cpp
//    assign() 全函数走读，行号为本仓库当前版本）──
//   S1 center-in-GT : :330-343  锚心（anchor_centers，缺省回退 pred 中心）∈ GT，
//                      闭区间（cx<gt.l||cx>gt.r 才剔）——纯几何，与 pred 尺寸无关；
//   S2 候选 is_cand : :345-350  S1 ∧ IoU(pred,gt)>0（compute_iou :163-172）；
//   S3 选样集       : :434(order)/:464(iou)  S2 ∧ iou≥min_pos_iou（新键，缺省 0=关闭
//                      ⇒ iou>0 恒不被滤 ⇒ S3≡S2 位级保旧）——唯一按 IoU 的成员资格
//                      过滤；贪心兜底不过此滤（:420-424 注释）；
//   S4 Top-K        : :437-443(order)/:467-472(iou)  每 GT 按【选样键】降序取 topk=13：
//                      阶段A 键=score_ema_[i][j]（A2，stage_a_score_ema λ 缺省 0 ⇒
//                      逐位=本轮 score=sigmoid(pred_logit[class])）；阶段B 键=q_align_[i]
//                      （对齐记忆滑窗，:369-388 先更新后选样；fresh 实例 =0.1×rep_align）。
//                      R-Geo（select_w_geo_gamma 默认 1.0=线性乘）：键再 × w_geo^γ
//                      （geo_weight=clamp(1−ρ²/gt_diag²,0,1)，居中锚优先）；
//                      R1 size_select_gamma 默认 0 关闭 ⇒ 键不乘尺寸因子。
//                      键只【排序】不筛人——topk 恒取满 min(13,|S3|)；
//   S5 冲突归属     : :444（"order" 缺省：序号小的 GT 先到先得、已占跳过）⇒ |sel|≤|S4|；
//   S6 贪心兜底     : :762-787  该 GT 正常选择后零正样本（gt_pos_count==0，:497-502）
//                      且 greedy_fallback(默认 true) ⇒ 全图取 IoU 最大未占锚补 1（soft=iou、
//                      w=1，不过 S3 的 min_pos_iou、不过选样键）。
//   【重要勘误】任务书里「阶段A=置信度 Top-K + CIoU 中心距门控」中的
//   「中心距门控 w_geo」（:185-197，消费于 :573/:606 与阶段B :661）是【权重】
//   （t=soft×w_geo 的乘子），不是候选池筛选步骤——它不改变任何池的成员资格；
//   align（:360-365，(score+eps)^α·(iou+eps)^β）同理：阶段B 的选样键成分与
//   权重成分（:661 align/best_align），也不是成员资格过滤。
//   ⇒ 成员资格（S1-S3）与阶段无关、与选样键无关：若模型在小 GT 锚心处产出了
//      面积比合理的 pred 且 IoU>0，它必然在 S3 里；能否被选上只取决于 S4 排序——
//      这正是 size_select_gamma 能作用的唯一环节。
//
// ── pred 来源【合成 pred：结论是机制性上界/下界而非真实数据】──
//   未找到廉价真实前向通路：build 下无既有 pred 捕获产物（_te_diff/_t_monitor 等
//   目录均不存在）；真实 pred 需 onnx 加载 + 数据集预处理 + Yolov8Loss 内部解码
//   挂钩（probe_capture），30 分钟预算内不可达 ⇒ 按任务书合成三臂：
//     pathological（当前病态代理）：owner 锚 pred 按 MONITOR 分桶比缩放
//        （diag>150→0.7×、50-150→4×、<50→12×，面积比口径）以锚心居中 +
//        非 GT 区按 stride 尺度背景大框（80/160/320px）+ 8 个 500×500「大框包全部」；
//     mixed（敏感性上界）：同上，但 owner 锚 70% 换成 ratio∈[0.5,4] 的合理尺寸
//        ——检验「模型只要在小 GT 池里产出任意少量合理 pred，池本身是否放行」；
//     ideal（理想下界）：owner 锚 pred=GT 内缩 IoU0.95（ratio≈0.95）；
//   各臂均含 8400 个真实 YOLOv8 stride 8/16/32 网格锚心（对齐 yolov8_loss 的
//   (w+0.5)*stride 构造），分数=逐锚互异 logit（mod 65521 双射保证无平局）。
//
// ── 断言范围（红线）──
//   只断言【探针自身逻辑】：f 值域/γ=0≡1/单调性、池嵌套 S1≥S2≥S3≥S4≥S5、
//   复刻实现 vs 真实 assign() 的逐锚 owner 位级交叉核对（阶段A/阶段B 各一次）、
//   数据清单自检（25 GT、8400 锚、小框恰 5 个）。
//   真实数据结论只打印（POOL/SUMMARY/VERDICT 行），不断言。

#include "debug/test.hpp"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/core/ciou_geometry.h"
// P4 r1 W3②：half round-trip ON 臂（合成 pred/scores 经 RNE 舍入）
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
using namespace AI::neural_network::registry;

class candpool_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 每个测试前清空注册表，避免测试间干扰（对齐邻测夹具）
        AssignerRegistry::get_registry().clear();
    }
    void tear_down() override {}
};

namespace {

// ==============================================================================
// 输入数据（任务书提取：apple-forked 密集图 image id=155，640×640，25 GT，类 3）
// ==============================================================================

constexpr int kNumGt = 25;
constexpr int kClassId = 3;
constexpr int kTopk = 13;                    // 两分配器缺省 topk（官方值）
constexpr float kMinPosIou = 0.0f;           // 缺省（关闭）——探针按缺省配置统计
constexpr double kSmallAreaTh = 2800.0;      // 面积 <2800 ⇒ 恰为任务书 5 个小框
                                              // （755/2028~2031/1431/2622/2660；
                                              //  2812 的 [520.9,362.5,50.4,55.8] 不入）

// COCO bbox [x,y,w,h] 绝对像素（640 画布）
const float kCoco[kNumGt][4] = {
    {51.6f, 353.6f, 74.7f, 128.7f},  {251.0f, 366.7f, 81.9f, 147.1f},
    {128.1f, 325.1f, 64.1f, 96.7f},  {331.1f, 296.0f, 94.9f, 160.2f},
    {129.9f, 518.0f, 86.0f, 118.0f}, {341.1f, 440.8f, 80.7f, 145.3f},
    {220.1f, 531.0f, 59.9f, 100.8f}, {151.9f, 0.0f, 87.2f, 72.9f},
    {248.6f, 0.0f, 72.4f, 68.2f},    {398.1f, 38.6f, 67.0f, 112.7f},
    {256.9f, 115.7f, 82.4f, 141.2f}, {247.4f, 244.4f, 93.7f, 122.2f},
    {224.3f, 276.5f, 54.6f, 90.8f},  {205.3f, 388.0f, 59.3f, 122.8f},
    {487.1f, 10.1f, 76.5f, 141.8f},  {468.7f, 146.5f, 61.7f, 68.2f},
    {383.3f, 181.6f, 67.0f, 119.8f}, {578.5f, 173.8f, 61.5f, 140.6f},
    {491.2f, 331.6f, 21.9f, 34.4f},  {520.9f, 362.5f, 50.4f, 55.8f},
    {545.8f, 411.7f, 42.1f, 62.3f},  {421.3f, 510.8f, 36.8f, 55.2f},
    {414.7f, 433.7f, 42.7f, 62.3f},  {421.7f, 8.7f, 37.8f, 37.8f},
    {402.8f, 127.3f, 63.0f, 96.9f},
};

std::vector<Target> make_gts() {
    std::vector<Target> gts;
    gts.reserve(kNumGt);
    for (const auto& b : kCoco)
        gts.push_back(Target{kClassId, b[0], b[1], b[0] + b[2], b[1] + b[3]});
    return gts;
}

double area_of(const Target& g) {
    return double(g.r - g.l) * double(g.b - g.t);
}

double diag_of(const Target& g) {
    const double dx = double(g.r - g.l), dy = double(g.b - g.t);
    return std::sqrt(dx * dx + dy * dy);
}

// 任务书「小 GT（5 个）」判定：面积 <2800（恰为清单 761/764/766/763/765 五框）
bool is_small_gt(const Target& g) { return area_of(g) < kSmallAreaTh; }

// MONITOR 尺度三桶（diag px，与分配器诊断分桶同界）：<50 小 / 50-150 中 / >150 大
char bucket_of(const Target& g) {
    const double d = diag_of(g);
    return d < 50.0 ? 's' : (d <= 150.0 ? 'm' : 'l');
}

// 病态臂的分桶面积比（MONITOR 实测口径：大<1 取 0.7、中 3-5 取 4、小 ≥10 取 12）
double bucket_ratio(const Target& g) {
    const char b = bucket_of(g);
    return b == 's' ? 12.0 : (b == 'm' ? 4.0 : 0.7);
}

// ==============================================================================
// 三 stride anchor 网格（对齐 test_assigner_multigt_dose / yolov8_loss 的
// (k+0.5)*stride 构造；640 画布 → 80²+40²+20² = 8400 锚，stride8 段 [0,6400)、
// stride16 段 [6400,8000)、stride32 段 [8000,8400)）
// ==============================================================================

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

// ==============================================================================
// 几何小工具（IoU/sigmoid 与 assign() 位级同式——复刻选样排序用；统计用 double 版另列）
// ==============================================================================

// 逐字复制 assigner::compute_iou 的 float 语义（复刻排序键依赖的 iou 须位级一致）
float iou_f(float al, float at, float ar, float ab,
            float bl, float bt, float br, float bb) {
    const float ix1 = std::max(al, bl), iy1 = std::max(at, bt);
    const float ix2 = std::min(ar, br), iy2 = std::min(ab, bb);
    const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
    const float area_a = std::max((ar - al) * (ab - at), 1e-9f);
    const float area_b = std::max((br - bl) * (bb - bt), 1e-9f);
    const float union_a = area_a + area_b - inter;
    return (union_a > 1e-9f) ? (inter / union_a) : 0.0f;
}

float iou_f(const std::array<float, 4>& a, const Target& b) {
    return iou_f(a[0], a[1], a[2], a[3], b.l, b.t, b.r, b.b);
}

// 逐字复制 assigner::sigmoid_（float 语义一致）
float sigmoid_f(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

// double 统计版 IoU（打印明细用，不参与排序复刻）
double iou_d(const std::array<float, 4>& a, const Target& b) {
    const double ix1 = std::max(double(a[0]), double(b.l));
    const double iy1 = std::max(double(a[1]), double(b.t));
    const double ix2 = std::min(double(a[2]), double(b.r));
    const double iy2 = std::min(double(a[3]), double(b.b));
    const double inter = std::max(0.0, ix2 - ix1) * std::max(0.0, iy2 - iy1);
    const double aa = std::max(0.0, double(a[2] - a[0]) * double(a[3] - a[1]));
    const double ba = double(b.r - b.l) * double(b.b - b.t);
    const double uni = aa + ba - inter;
    return uni > 1e-12 ? inter / uni : 0.0;
}

double pred_area(const std::array<float, 4>& p) {
    return std::max(0.0, double(p[2] - p[0])) * std::max(0.0, double(p[3] - p[1]));
}

// 锚心归属首个含它的 GT（合成 pred 的 owner 口径；与 S1 的逐 GT 判定相互独立）
int owner_gt(const std::pair<float, float>& c, const std::vector<Target>& gts) {
    for (size_t j = 0; j < gts.size(); ++j) {
        const Target& g = gts[j];
        if (c.first >= g.l && c.first <= g.r && c.second >= g.t && c.second <= g.b)
            return static_cast<int>(j);
    }
    return -1;
}

// 以 (cx,cy) 为中心、w×h 尺寸的 ltrb 框
std::array<float, 4> box_at(float cx, float cy, float w, float h) {
    return {cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f};
}

// GT 居中按 IoU 内缩（ideal 臂：IoU=0.95 ⇒ ratio=0.95）
std::array<float, 4> shrink_centered(const Target& gt, double iou) {
    const double sw = double(gt.r - gt.l) * std::sqrt(iou);
    const double sh = double(gt.b - gt.t) * std::sqrt(iou);
    const double cx = (gt.l + gt.r) * 0.5, cy = (gt.t + gt.b) * 0.5;
    return {float(cx - sw * 0.5), float(cy - sh * 0.5),
            float(cx + sw * 0.5), float(cy + sh * 0.5)};
}

// 全负 dummy：与任何 GT IoU==0（ideal 臂非 owner 锚，不入池不夺兜底）
const std::array<float, 4> kDummyPred = {-1000.f, -1000.f, -900.f, -900.f};

// 确定性 32 位混合（合成臂的逐锚伪随机，零熵源、可复现）
uint32_t mix32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// ==============================================================================
// 合成 pred 三臂（【合成】结论为机制性上/下界，非真实数据——见文件头）
// ==============================================================================

enum class Arm { Pathological, Mixed, Ideal };

const char* arm_name(Arm a) {
    switch (a) {
        case Arm::Pathological: return "pathological";
        case Arm::Mixed:        return "mixed";
        default:                return "ideal";
    }
}

// 分数：逐锚互异 logit（i·c mod 65521 双射 ⇒ 严格无平局，排序复刻确定）
std::vector<std::vector<float>> make_scores(int n) {
    std::vector<std::vector<float>> s(n, std::vector<float>(4, 0.0f));
    for (int i = 0; i < n; ++i) {
        const uint32_t v = (uint32_t((uint64_t(uint32_t(i)) * 2654435761u)) % 65521u);
        s[i][kClassId] = float(double(v) / 65521.0 * 8.0 - 4.0);   // logit ∈ [-4,4]
    }
    return s;
}

std::vector<std::array<float, 4>> build_preds(
        Arm arm, const std::vector<std::pair<float, float>>& anchors,
        const std::vector<Target>& gts) {
    const size_t n = anchors.size();
    std::vector<std::array<float, 4>> preds(n, kDummyPred);

    if (arm == Arm::Ideal) {
        // 理想：owner 内缩 IoU0.95（ratio≈1、IoU 高）；非 owner dummy
        for (size_t i = 0; i < n; ++i) {
            const int o = owner_gt(anchors[i], gts);
            if (o >= 0) preds[i] = shrink_centered(gts[size_t(o)], 0.95);
        }
        return preds;
    }

    // pathological / mixed 共享的背景与巨人层
    for (size_t i = 0; i < n; ++i) {
        const int stride = (i < 6400) ? 8 : (i < 8000 ? 16 : 32);
        // 非 GT 区背景：按 stride 尺度的大框（10×stride = 80/160/320px 边长）
        preds[i] = box_at(anchors[i].first, anchors[i].second,
                          float(10 * stride), float(10 * stride));
    }
    // owner 锚：pathological = 分桶比缩放；mixed = 30% 病态 + 70% ratio∈[0.5,4]
    for (size_t i = 0; i < n; ++i) {
        const int o = owner_gt(anchors[i], gts);
        if (o < 0) continue;
        const Target& g = gts[size_t(o)];
        const float gw = g.r - g.l, gh = g.b - g.t;
        double ratio = bucket_ratio(g);
        if (arm == Arm::Mixed) {
            const uint32_t h = mix32(uint32_t(i) * 0x9e3779b9u + 12345u);
            const bool patho = ((h >> 8) % 10u) < 3u;          // 30% 病态
            ratio = patho ? bucket_ratio(g)
                          : 0.5 + double((h >> 4) % 36u) / 10.0; // [0.5,4.0] 合理
        }
        const float lin = float(std::sqrt(ratio));
        preds[i] = box_at(anchors[i].first, anchors[i].second, gw * lin, gh * lin);
    }
    // 8 个「大框包全部」巨人：stride32 段非 owner 锚均匀取（病态/混合臂）
    std::vector<size_t> giant_cand;
    for (size_t i = 8000; i < n; ++i)
        if (owner_gt(anchors[i], gts) < 0) giant_cand.push_back(i);
    const size_t step = std::max<size_t>(1, giant_cand.size() / 8);
    for (size_t k = 0, taken = 0; k < giant_cand.size() && taken < 8; k += step, ++taken) {
        const size_t i = giant_cand[k];
        preds[i] = box_at(anchors[i].first, anchors[i].second, 500.f, 500.f);
    }
    return preds;
}

// ==============================================================================
// f_γ = min(1, (gt_area/pred_area)^γ)（R1 size_select_gamma 的尺寸因子）
// ==============================================================================

double f_gamma(double gt_area, double pred_area, double g) {
    if (g <= 0.0) return 1.0;                                   // γ=0 ⇒ f≡1（缺省保旧）
    if (!(gt_area > 0.0) || !(pred_area > 0.0)) return 0.0;     // 退化框判不可合理
    const double v = std::pow(gt_area / pred_area, g);
    return std::min(1.0, std::max(0.0, v));
}

// 合理锚判据（任务书）：f_0.5 ≥ 0.5 ⟺ ratio ≤ 4（容差吸收 pow 舍入）
bool reasonable_f05(double gt_area, double pred_area) {
    if (!(pred_area > 0.0)) return false;
    const double ratio = pred_area / gt_area;
    return ratio <= 4.0 * (1.0 + 1e-6);
}
bool reasonable_f10(double gt_area, double pred_area) {
    if (!(pred_area > 0.0)) return false;
    const double ratio = pred_area / gt_area;
    return ratio <= 2.0 * (1.0 + 1e-6);   // f_1.0 ≥ 0.5 ⟺ ratio ≤ 2
}

// ==============================================================================
// 候选数据（S1-S3；成员资格与阶段/选样键无关——分配器 :330-434 与 :464 同式复刻）
// ==============================================================================

struct CandData {
    size_t n_pred = 0, n_gt = 0;
    std::vector<std::vector<char>> is_cand;     // S2
    std::vector<std::vector<float>> iou_m;      // S2 的 IoU（float 同式）
    std::vector<std::vector<float>> score;      // sigmoid(logit[class])，仅候选有效
    std::vector<std::vector<float>> align;      // (s+eps)^α·(iou+eps)^β（阶段B 键成分）
    std::vector<std::vector<int>> s1, s2, s3;   // per-GT 锚索引池
    std::vector<float> rep_align;               // per-anchor 代表 align（q_align 输入）
};

CandData build_cand(const std::vector<std::pair<float, float>>& anchors,
                    const std::vector<std::array<float, 4>>& preds,
                    const std::vector<std::vector<float>>& scores,
                    const std::vector<Target>& gts) {
    CandData d;
    d.n_pred = preds.size();
    d.n_gt = gts.size();
    d.is_cand.assign(d.n_pred, std::vector<char>(d.n_gt, 0));
    d.iou_m.assign(d.n_pred, std::vector<float>(d.n_gt, 0.0f));
    d.score.assign(d.n_pred, std::vector<float>(d.n_gt, 0.0f));
    d.align.assign(d.n_pred, std::vector<float>(d.n_gt, 0.0f));
    d.s1.assign(d.n_gt, {});
    d.s2.assign(d.n_gt, {});
    d.s3.assign(d.n_gt, {});
    d.rep_align.assign(d.n_pred, 0.0f);

    const float eps = 1e-9f, alpha = 0.5f, beta = 6.0f;   // 分配器缺省
    for (size_t j = 0; j < d.n_gt; ++j) {
        const Target& gt = gts[j];
        for (size_t i = 0; i < d.n_pred; ++i) {
            // S1：锚心 ∈ GT（闭区间，与 :342 同式；缺省回退 pred 中心——本探针
            // anchor_centers 与 pred 等长，恒走锚心分支）
            const float cx = anchors[i].first, cy = anchors[i].second;
            if (cx < gt.l || cx > gt.r || cy < gt.t || cy > gt.b) continue;
            d.s1[j].push_back(int(i));

            // S2：IoU>0
            const float iou = iou_f(preds[i], gt);
            if (iou <= 0.0f) continue;
            d.is_cand[i][j] = 1;
            d.iou_m[i][j] = iou;
            d.s2[j].push_back(int(i));

            // score / align（:353-365）
            const float s = sigmoid_f(scores[i][kClassId]);
            d.score[i][j] = s;
            const float a = std::pow(s + eps, alpha) * std::pow(iou + eps, beta);
            d.align[i][j] = a;
            if (a > d.rep_align[i]) d.rep_align[i] = a;   // 代表 align（:378-388）

            // S3：min_pos_iou 过滤（:434 同式；缺省 0 ⇒ 恒不滤）
            if (iou < kMinPosIou) continue;
            d.s3[j].push_back(int(i));
        }
    }
    return d;
}

// ==============================================================================
// 选样复刻（S4/S5/S6；阶段A 键=score、阶段B 键=fresh q_align=(1-0.9)×rep_align）
// ==============================================================================

struct PhaseRep {
    std::vector<int> owner;                        // 逐锚最终归属（-1=负），含兜底
    std::vector<char> is_pos;
    std::vector<std::vector<int>> topk;            // S4：键降序前 min(13,|S3|)
    std::vector<std::vector<int>> sel;             // S5：order 规则实际选中
    std::vector<char> fb;                          // S6：该 GT 是否兜底补入
};

PhaseRep replicate(const CandData& d, bool phase_b,
                   const std::vector<std::array<float, 4>>& preds,
                   const std::vector<Target>& gts) {
    PhaseRep r;
    r.owner.assign(d.n_pred, -1);
    r.is_pos.assign(d.n_pred, 0);
    r.topk.assign(d.n_gt, {});
    r.sel.assign(d.n_gt, {});
    r.fb.assign(d.n_gt, 0);

    // R-Geo 选样键 w_geo 乘子（select_w_geo_gamma 默认 1.0=线性乘）：
    // clamp(1 − ρ²/gt_diag², 0, 1)，ρ² 走 core::ciou_center_dist2 单源（同 assigner）。
    auto geo_weight = [](const std::array<float, 4>& pb, const Target& gt) -> float {
        const float pcx = (pb[0] + pb[2]) * 0.5f, pcy = (pb[1] + pb[3]) * 0.5f;
        const float gcx = (gt.l + gt.r) * 0.5f, gcy = (gt.t + gt.b) * 0.5f;
        const float rho2 = core::ciou_center_dist2(pcx, pcy, gcx, gcy);
        const float gdx = gt.r - gt.l, gdy = gt.b - gt.t;
        const float gt_diag2 = gdx * gdx + gdy * gdy;
        if (gt_diag2 <= 1e-9f) return 1.0f;
        return std::min(1.0f, std::max(0.0f, 1.0f - rho2 / gt_diag2));
    };

    // 阶段B 选样键：fresh 实例 q_align_ 全 0 → 更新 = (1-λ)·rep_align，λ=0.9f
    // （表达式与 :386 位级同式，保证与 assign() 排序位级一致）
    std::vector<float> q_align(d.n_pred, 0.0f);
    if (phase_b) {
        const float lam = 0.9f;
        for (size_t i = 0; i < d.n_pred; ++i) {
            if (d.rep_align[i] > 0.0f)
                q_align[i] = lam * q_align[i] + (1.0f - lam) * d.rep_align[i];
            else
                q_align[i] = lam * q_align[i];
        }
    }

    // S4+S5：'order' 分支（:426-451）——GT 升序、键降序、已占跳过、取满 topk
    // R-Geo：键再 × w_geo^1.0（默认 select_w_geo_gamma=1.0；size_select_gamma 默认 0 不乘）
    std::vector<int> gt_pos(d.n_gt, 0);
    for (size_t j = 0; j < d.n_gt; ++j) {
        std::vector<std::pair<float, size_t>> cand;
        cand.reserve(d.s3[j].size());
        for (int i : d.s3[j]) {
            float key = phase_b ? q_align[size_t(i)] : d.score[size_t(i)][j];
            key *= geo_weight(preds[size_t(i)], gts[j]);  // select_w_geo_gamma 默认 1.0
            cand.emplace_back(key, size_t(i));
        }
        std::sort(cand.begin(), cand.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });

        const size_t take_n = std::min(size_t(kTopk), cand.size());
        r.topk[j].reserve(take_n);
        int taken = 0;
        for (size_t t = 0; t < cand.size(); ++t) {
            const size_t i = cand[t].second;
            if (t < take_n) r.topk[j].push_back(int(i));
            if (taken >= kTopk) break;
            if (r.is_pos[i]) continue;             // 已分配给更优 GT（:444）
            r.is_pos[i] = 1;
            r.owner[i] = int(j);
            r.sel[j].push_back(int(i));
            ++taken;
            ++gt_pos[j];
        }
    }

    // S6：贪心兜底（:762-836 同式：零正样本 GT → 全图 IoU 最大未占锚，需 >0）
    for (size_t j = 0; j < d.n_gt; ++j) {
        if (gt_pos[j] > 0) continue;
        const Target& gt = gts[j];
        size_t best_i = d.n_pred;
        float best_iou = 0.0f;
        for (size_t i = 0; i < d.n_pred; ++i) {
            if (r.is_pos[i]) continue;
            const float iou = iou_f(preds[i], gt);
            if (iou > best_iou) { best_iou = iou; best_i = i; }
        }
        if (best_i == d.n_pred) continue;          // 全 IoU==0 → 补不进
        r.is_pos[best_i] = 1;
        r.owner[best_i] = int(j);
        r.sel[j].push_back(int(best_i));
        r.fb[j] = 1;
    }
    return r;
}

// 真实 assign() 直调（fresh 实例；phase_b 经 top_boost_negmax=1.01 使 ema 初值 1.0
// 首轮即门开——对齐 test_cqglw_taa_targeted 的读数通道写法）
AssignerResult run_assign(bool phase_b,
                          const std::vector<std::pair<float, float>>& anchors,
                          const std::vector<std::array<float, 4>>& preds,
                          const std::vector<std::vector<float>>& scores,
                          const std::vector<Target>& gts,
                          bool* out_in_phase_b) {
    CqglwTaaAssigner a;
    if (phase_b) {
        std::map<std::string, std::any> p;
        p["top_boost_negmax"] = 1.01;   // ema 初值 1.0 < 1.01 ⇒ 首轮即阶段B
        a.configure(p);
    }
    auto r = a.assign(anchors, preds, scores, gts);
    if (!r.ok()) {
        std::printf("FATAL: assign() 失败 phase_b=%d\n", int(phase_b));
        *out_in_phase_b = a.in_phase_b();
        return AssignerResult{};
    }
    *out_in_phase_b = a.in_phase_b();
    return r.value();
}

// ==============================================================================
// 统计与打印（只打印不断言真实结论）
// ==============================================================================

struct PoolStat {
    int n = 0;
    int f05 = 0, f10 = 0;          // 合理锚计数
    double r_min = 0, r_med = 0, r_max = 0;
    double mean_f05 = 0, mean_f10 = 0;
};

PoolStat stat_pool(const std::vector<int>& idxs, const Target& gt,
                   const std::vector<std::array<float, 4>>& preds) {
    PoolStat st;
    st.n = int(idxs.size());
    if (idxs.empty()) return st;
    const double ga = area_of(gt);
    std::vector<double> rs;
    rs.reserve(idxs.size());
    double sf05 = 0, sf10 = 0;
    for (int i : idxs) {
        const double pa = pred_area(preds[size_t(i)]);
        const double ratio = ga > 0 && pa > 0 ? pa / ga : 1e30;
        rs.push_back(ratio);
        if (reasonable_f05(ga, pa)) ++st.f05;
        if (reasonable_f10(ga, pa)) ++st.f10;
        sf05 += f_gamma(ga, pa, 0.5);
        sf10 += f_gamma(ga, pa, 1.0);
    }
    std::sort(rs.begin(), rs.end());
    st.r_min = rs.front();
    st.r_max = rs.back();
    st.r_med = rs[rs.size() / 2];
    st.mean_f05 = sf05 / double(rs.size());
    st.mean_f10 = sf10 / double(rs.size());
    return st;
}

void print_gt_row(const char* arm, size_t j, const Target& gt,
                  const CandData& d, const PhaseRep& pa, const PhaseRep& pb,
                  const std::vector<std::array<float, 4>>& preds) {
    const PoolStat s1 = stat_pool(d.s1[j], gt, preds);
    const PoolStat s3 = stat_pool(d.s3[j], gt, preds);
    const PoolStat selA = stat_pool(pa.sel[j], gt, preds);
    std::printf(
        "POOL arm=%s gt=%02zu b=%c diag=%5.1f area=%6.0f | "
        "S1=%3d S2=%3d S3=%3d | S3ratio(min/med/max)=%6.2f/%6.2f/%6.2f "
        "S3f05=%d/%d S3f10=%d/%d meanF05=%.3f meanF10=%.3f | "
        "A:topk=%2d sel=%2d fb=%d selF05=%d | B:topk=%2d sel=%2d fb=%d\n",
        arm, j, bucket_of(gt), diag_of(gt), area_of(gt),
        s1.n, int(d.s2[j].size()), s3.n,
        s3.r_min, s3.r_med, s3.r_max,
        s3.f05, s3.n, s3.f10, s3.n, s3.mean_f05, s3.mean_f10,
        int(pa.topk[j].size()), int(pa.sel[j].size()), int(pa.fb[j]), selA.f05,
        int(pb.topk[j].size()), int(pb.sel[j].size()), int(pb.fb[j]));
    // 小 GT 附逐锚 ratio 明细（证据行）
    if (is_small_gt(gt)) {
        std::printf("  DETAIL arm=%s gt=%02zu S3 ratios=[", arm, j);
        const double ga = area_of(gt);
        for (size_t k = 0; k < d.s3[j].size(); ++k) {
            const int i = d.s3[j][k];
            std::printf("%s%.1f", k ? " " : "",
                        pred_area(preds[size_t(i)]) / ga);
        }
        std::printf("]\n");
    }
}

} // namespace

// ==============================================================================
// 测试 1：f_γ 数学域自检（探针自身逻辑，与真实数据无关）
// ==============================================================================

DEBUG_TEST_F(candpool_fixture, candpool_f_gamma_math) {
    // γ=0 ⇒ f≡1（R1 缺省保旧语义）
    for (double ratio : {0.1, 0.5, 1.0, 4.0, 12.0, 1000.0}) {
        DEBUG_EXPECT_FLOAT_EQ(float(f_gamma(100.0, 100.0 * ratio, 0.0)), 1.0f, 0.0f);
    }
    // f ∈ [0,1]（γ=0.5/1.0，含 pred 更小的 base>1 情形被 clamp 到 1）
    for (double ratio : {0.05, 0.5, 1.0, 2.0, 4.0, 12.0, 500.0}) {
        for (double g : {0.5, 1.0}) {
            const double f = f_gamma(100.0, 100.0 * ratio, g);
            DEBUG_EXPECT_TRUE(f >= 0.0 && f <= 1.0);
        }
    }
    // 单调不增：ratio 越大 f 越小（同 γ）
    DEBUG_EXPECT_TRUE(f_gamma(1, 2, 0.5) > f_gamma(1, 4, 0.5));
    DEBUG_EXPECT_TRUE(f_gamma(1, 4, 0.5) > f_gamma(1, 16, 0.5));
    // 判据等价：f_0.5≥0.5 ⟺ ratio≤4；f_1.0≥0.5 ⟺ ratio≤2（容差内）
    DEBUG_EXPECT_TRUE(reasonable_f05(100, 400));
    DEBUG_EXPECT_TRUE(!reasonable_f05(100, 401));
    DEBUG_EXPECT_TRUE(reasonable_f10(100, 200));
    DEBUG_EXPECT_TRUE(!reasonable_f10(100, 201));
    DEBUG_EXPECT_TRUE(f_gamma(100, 400, 0.5) >= 0.5 - 1e-5);
    DEBUG_EXPECT_TRUE(f_gamma(100, 401, 0.5) < 0.5);
}

// ==============================================================================
// 测试 2：主探针——三臂候选池统计 + 复刻 vs assign() 交叉核对 + VERDICT 打印
// ==============================================================================

DEBUG_TEST_F(candpool_fixture, candpool_probe_report) {
    const std::vector<Target> gts = make_gts();
    const auto anchors = make_grid(640, 640);
    const auto scores = make_scores(int(anchors.size()));

    // ── 数据清单自检 ──
    DEBUG_EXPECT_EQ(int(gts.size()), kNumGt);
    DEBUG_EXPECT_EQ(int(anchors.size()), 8400);
    int n_small = 0;
    for (const auto& g : gts) if (is_small_gt(g)) ++n_small;
    DEBUG_EXPECT_EQ(n_small, 5);   // 任务书 5 小框清单（面积<2800）自检

    // ── 结构性事实（模型无关）：各小 GT 的 S1 锚心数（只依赖网格+GT 几何）──
    {
        const auto cand0 = build_cand(anchors, build_preds(Arm::Ideal, anchors, gts),
                                      scores, gts);
        std::printf("STRUCT S1 anchor counts (模型无关, 仅网格+GT):");
        for (size_t j = 0; j < gts.size(); ++j)
            if (is_small_gt(gts[j]))
                std::printf(" gt%02zu=%d", j, int(cand0.s1[j].size()));
        std::printf("\n");
    }

    // ── 三臂主循环 ──
    for (Arm arm : {Arm::Pathological, Arm::Mixed, Arm::Ideal}) {
        const char* name = arm_name(arm);
        const auto preds = build_preds(arm, anchors, gts);
        const CandData d = build_cand(anchors, preds, scores, gts);

        // 池嵌套自检：S1 ≥ S2 ≥ S3
        for (size_t j = 0; j < gts.size(); ++j) {
            DEBUG_EXPECT_TRUE(d.s1[j].size() >= d.s2[j].size());
            DEBUG_EXPECT_TRUE(d.s2[j].size() >= d.s3[j].size());
        }

        // ── 复刻 vs 真实 assign() 逐锚交叉核对（阶段A / 阶段B 各一次）──
        const PhaseRep repA = replicate(d, false, preds, gts);
        bool in_b_A = true;
        const AssignerResult resA = run_assign(false, anchors, preds, scores, gts, &in_b_A);
        DEBUG_EXPECT_TRUE(!in_b_A);   // 首轮 fresh：ema 初值 1.0 ⇒ 阶段A
        int mismatchA = 0;
        for (size_t i = 0; i < repA.owner.size(); ++i) {
            if (repA.owner[i] != resA.target_gt_inds[i]) ++mismatchA;
        }
        if (mismatchA != 0 || resA.num_pos != [&] {
                int s = 0; for (auto v : repA.is_pos) s += v ? 1 : 0; return s; }()) {
            std::printf("XCHK arm=%s phase=A mismatch=%d rep_pos=%d assign_pos=%d\n",
                        name, mismatchA,
                        [&] { int s = 0; for (auto v : repA.is_pos) s += v ? 1 : 0; return s; }(),
                        resA.num_pos);
        }
        DEBUG_EXPECT_EQ(mismatchA, 0);            // 复刻与 assign() 逐锚一致
        DEBUG_EXPECT_EQ(resA.num_pos, int(std::count(repA.is_pos.begin(),
                                                     repA.is_pos.end(), char(1))));
        const PhaseRep repB = replicate(d, true, preds, gts);
        bool in_b_B = false;
        const AssignerResult resB = run_assign(true, anchors, preds, scores, gts, &in_b_B);
        DEBUG_EXPECT_TRUE(in_b_B);                // top_boost_negmax=1.01 ⇒ 阶段B
        int mismatchB = 0;
        for (size_t i = 0; i < repB.owner.size(); ++i)
            if (repB.owner[i] != resB.target_gt_inds[i]) ++mismatchB;
        if (mismatchB != 0)
            std::printf("XCHK arm=%s phase=B mismatch=%d rep_pos=%d assign_pos=%d\n",
                        name, mismatchB,
                        [&] { int s = 0; for (auto v : repB.is_pos) s += v ? 1 : 0; return s; }(),
                        resB.num_pos);
        DEBUG_EXPECT_EQ(mismatchB, 0);
        DEBUG_EXPECT_EQ(resB.num_pos, int(std::count(repB.is_pos.begin(),
                                                     repB.is_pos.end(), char(1))));

        // ── per-GT 明细表（含小 GT 逐锚 ratio 证据行）──
        std::printf("== TABLE arm=%s (SYNTHETIC pred) ==\n", name);
        for (size_t j = 0; j < gts.size(); ++j)
            print_gt_row(name, j, gts[j], d, repA, repB, preds);

        // ── 汇总：全图 S3 合理锚占比 + 小 5 桶逐 GT ──
        int pool_all = 0, ok05_all = 0, ok10_all = 0;
        for (size_t j = 0; j < gts.size(); ++j) {
            const PoolStat st = stat_pool(d.s3[j], gts[j], preds);
            pool_all += st.n; ok05_all += st.f05; ok10_all += st.f10;
        }
        std::printf("SUMMARY arm=%s: S3 pool=%d reasonable(f05)=%d (%.1f%%) "
                    "reasonable(f10)=%d (%.1f%%)\n",
                    name, pool_all, ok05_all,
                    pool_all ? 100.0 * ok05_all / pool_all : 0.0,
                    ok10_all, pool_all ? 100.0 * ok10_all / pool_all : 0.0);

        // 小 5 逐 GT 合理锚数（S3 成员资格池 = size_select_gamma 可作用面）
        int with05 = 0, with10 = 0;
        std::printf("SMALL5 arm=%s:", name);
        for (size_t j = 0; j < gts.size(); ++j) {
            if (!is_small_gt(gts[j])) continue;
            const PoolStat st = stat_pool(d.s3[j], gts[j], preds);
            std::printf(" gt%02zu:S3=%d,f05ok=%d,f10ok=%d,selA=%d,fb=%d;",
                        j, st.n, st.f05, st.f10,
                        int(repA.sel[j].size()), int(repA.fb[j]));
            if (st.f05 >= 1) ++with05;
            if (st.f10 >= 1) ++with10;
        }
        std::printf(" with>=1: f05=%d/5 f10=%d/5\n", with05, with10);

        // ── VERDICT（判据：小 5 各 ≥1 个 f_γ≥0.5 合理候选 → yes；部分 → partial；
        //    全 0 → no；只打印不断言）──
        const char* v05 = (with05 == 5) ? "yes" : (with05 == 0 ? "no" : "partial");
        const char* v10 = (with10 == 5) ? "yes" : (with10 == 0 ? "no" : "partial");
        if (arm == Arm::Pathological) {
            // 主判定行（当前病态 pred 代理臂，任务书指定格式）
            std::printf("VERDICT: TAA_FEASIBLE=%s (arm=primary/pathological, "
                        "stage=S3, metric=f0.5>=0.5(ratio<=4), small5=%d/5, "
                        "pred=SYNTHETIC)\n", v05, with05);
            std::printf("VERDICT (arm=pathological, gamma=1.0): TAA_FEASIBLE=%s "
                        "(metric=f1.0>=0.5(ratio<=2), small5=%d/5, pred=SYNTHETIC)\n",
                        v10, with10);
        } else {
            std::printf("VERDICT (arm=%s, gamma=0.5): TAA_FEASIBLE=%s "
                        "(small5=%d/5, pred=SYNTHETIC)\n", name, v05, with05);
        }
    }

    std::printf("NOTE: 全部 pred 为【合成】（三臂：pathological/mixed/ideal），"
                "结论为机制性上/下界而非真实数据；S1-S3 成员资格与选样键/阶段无关。\n");
}

// ==============================================================================
// 测试 3（P4 r1 W3②，追加）：half round-trip ON 臂——三臂合成 × 阶段A/B 交叉核对
// ==============================================================================
//
// 动机（plan §3.3②）：分配器全 CPU fp32，fp16 影响候选池的唯一通道 = 合成
// pred/scores 输入值舍入（float→half→float，core/fp16.h 单源 RNE）。
// 断言（只读探针性质保持，零 src/include 改动；质量门 P1-1/P1-2 修复后口径）：
//   (a) VERDICT：**ON 与 OFF 逐臂 with05/with10 相等**（非恒真式；OFF 基线
//       patho=4/0、mixed=5、ideal=5 一并钉死——任一漂移即红）；
//   (b) 逐锚 S3 成员资格与 OFF 臂差 = 0（贴线样本翻转出现即逐锚归因，
//       本合成场景坐标多为整数/half 恰好可表示 ⇒ 预期 0 翻转）；
//   (c) 面积分桶计数：**打印对照 + 分臂归因 + ratio 证据行，不做 =0 硬断言**。
//       归因（质量门独立确认）：合成臂构造上恰含 ratio=4.0/2.0 原子、
//       reasonable_* 仅 1e-6 贴线容差，half 舍入必然击穿（实测 patho=9 +
//       mixed=20 共 29 GT 漂移；gt06 121→0 全灭即全为 4.0 原子）；
//       结论稳定性由 (a) ON==OFF + (b) 成员资格 + POOL_RT_RATIO 证据行把关。
//       方案偏差已登记 plan §附「方案偏差回报」表。
//
// half ulp 注记：画布坐标 0..640 在 [256,512) 段 half ulp = 1.0、[512,1024) 段
// ulp = 2.0；GT/锚心多为 8/16/32 倍数或 0.5 偏移 ⇒ 大量坐标 half 恰好可表示
// （round-trip 位级不变），少数非对齐坐标（如 51.6/353.6）才会被舍入。
DEBUG_TEST_F(candpool_fixture, candpool_half_roundtrip_on_arm) {
    const std::vector<Target> gts = make_gts();
    const auto anchors = make_grid(640, 640);
    const auto scores_off = make_scores(int(anchors.size()));

    // half round-trip 工具（单源 RNE）
    auto rt = [](float v) {
        return core::half_bits_to_float(core::float_to_half_bits(v));
    };
    auto rt_pred = [&](const std::array<float, 4>& b) {
        return std::array<float, 4>{rt(b[0]), rt(b[1]), rt(b[2]), rt(b[3])};
    };

    // 三臂 VERDICT 与分桶计数对照收集（OFF/ON 双份，供 (a) ON==OFF 钉死）
    struct ArmVerdict {
        const char* name = "";
        int with05_off = 0, with10_off = 0;   // OFF 臂小 5 合理锚计数
        int with05 = 0, with10 = 0;           // ON 臂小 5 合理锚计数
        int s3_f05_all = 0, s3_f10_all = 0, s3_n_all = 0;
        int membership_diff = 0;     // S3 逐锚成员资格差（ON vs OFF）
        int first_flip_anchor = -1;  // 首个翻转锚（归因打印）
        int bucket_drift_gt = 0;     // 本臂分桶漂移 GT 数（逐臂计数）
    };
    std::vector<ArmVerdict> verdicts;

    int total_membership_diff = 0;
    int total_bucket_drift = 0;
    int drift_patho = 0, drift_mixed = 0, drift_ideal = 0;  // 分臂计数（NOTE 用）

    for (Arm arm : {Arm::Pathological, Arm::Mixed, Arm::Ideal}) {
        ArmVerdict v;
        v.name = arm_name(arm);

        // OFF 臂：原始合成 pred/scores
        const auto preds_off = build_preds(arm, anchors, gts);
        const CandData d_off = build_cand(anchors, preds_off, scores_off, gts);

        // ON 臂：pred/scores 全部 half round-trip
        std::vector<std::array<float, 4>> preds_on(preds_off.size());
        for (size_t i = 0; i < preds_off.size(); ++i)
            preds_on[i] = rt_pred(preds_off[i]);
        std::vector<std::vector<float>> scores_on = scores_off;
        for (auto& row : scores_on)
            for (float& x : row) x = rt(x);
        const CandData d_on = build_cand(anchors, preds_on, scores_on, gts);

        // (b) 逐锚 S3 成员资格差（per-GT 并集口径：任一 GT 的 S3 成员身份变化）
        // 简化为逐 GT 逐锚：比较 s3 集合的逐锚出现情况
        std::vector<std::vector<char>> off_in_s3(d_off.n_pred,
                                                 std::vector<char>(d_off.n_gt, 0));
        std::vector<std::vector<char>> on_in_s3(d_on.n_pred,
                                                std::vector<char>(d_on.n_gt, 0));
        for (size_t j = 0; j < d_off.n_gt; ++j) {
            for (int i : d_off.s3[j]) off_in_s3[size_t(i)][j] = 1;
            for (int i : d_on.s3[j])  on_in_s3[size_t(i)][j]  = 1;
        }
        for (size_t i = 0; i < d_off.n_pred; ++i) {
            for (size_t j = 0; j < d_off.n_gt; ++j) {
                if (off_in_s3[i][j] != on_in_s3[i][j]) {
                    if (v.membership_diff == 0)
                        v.first_flip_anchor = int(i);
                    ++v.membership_diff;
                    // 逐锚归因打印（贴线样本：|IoU_off - 0| 与 |IoU_on - 0| 跨过 0
                    // 或 IoU 本身在 half ulp 边界）
                    if (v.membership_diff <= 5) {  // 防洪泛：最多打 5 条
                        const float iou_off = iou_f(preds_off[size_t(i)], gts[j]);
                        const float iou_on  = iou_f(preds_on[size_t(i)], gts[j]);
                        std::printf("POOL_RT_FLIP arm=%s gt=%02zu anchor=%zu "
                                    "iou_off=%.9g iou_on=%.9g "
                                    "off_in=%d on_in=%d\n",
                                    v.name, j, i, iou_off, iou_on,
                                    int(off_in_s3[i][j]), int(on_in_s3[i][j]));
                    }
                }
            }
        }
        total_membership_diff += v.membership_diff;

        // (c) 面积分桶计数（S3 合理锚 f05/f10 全图汇总 + 小 5 逐 GT）
        // 漂移证据：附翻转锚的 ratio_off/ratio_on 抽样（证明均为 4.0/2.0 原子贴线）
        for (size_t j = 0; j < gts.size(); ++j) {
            const PoolStat so = stat_pool(d_off.s3[j], gts[j], preds_off);
            const PoolStat sn = stat_pool(d_on.s3[j], gts[j], preds_on);
            v.s3_n_all += so.n;
            v.s3_f05_all += so.f05;
            v.s3_f10_all += so.f10;
            // 分桶计数漂移（同一 GT 的 S3 合理锚数变化）
            if (so.n != sn.n || so.f05 != sn.f05 || so.f10 != sn.f10) {
                ++total_bucket_drift;
                ++v.bucket_drift_gt;
                std::printf("POOL_RT_BUCKET arm=%s gt=%02zu "
                            "OFF(S3=%d,f05=%d,f10=%d) ON(S3=%d,f05=%d,f10=%d)\n",
                            v.name, j, so.n, so.f05, so.f10, sn.n, sn.f05, sn.f10);
                // 证据行：抽样本 GT 中 f05 归属翻转的锚，打印 ratio_off/ratio_on
                // （构造性贴线归因：patho m 桶 ratio 原子=12.0 远离边界不漂；
                //  patho l 桶=0.7、mixed 网格构造恰含 ratio=4.0/2.0 原子，
                //  reasonable_* 仅 1e-6 贴线容差 ⇒ half 舍入必然击穿——gt06
                //  121→0 全灭即全为 4.0 原子）
                const double ga = area_of(gts[j]);
                int sampled = 0;
                for (size_t si = 0; si < d_off.s3[j].size() && sampled < 3; ++si) {
                    const int ai = d_off.s3[j][si];
                    const double ra = pred_area(preds_off[size_t(ai)]) / ga;
                    const double rb = pred_area(preds_on[size_t(ai)]) / ga;
                    const bool fo = reasonable_f05(ga, pred_area(preds_off[size_t(ai)]));
                    const bool fn = reasonable_f05(ga, pred_area(preds_on[size_t(ai)]));
                    if (fo != fn) {  // 只抽真正翻转的锚
                        std::printf("POOL_RT_RATIO arm=%s gt=%02zu anchor=%d "
                                    "ratio_off=%.6g ratio_on=%.6g "
                                    "f05_off=%d f05_on=%d\n",
                                    v.name, j, ai, ra, rb, int(fo), int(fn));
                        ++sampled;
                    }
                }
            }
        }

        // 小 5 VERDICT（与主探针同判据）：OFF 与 ON 各累计一份
        for (size_t j = 0; j < gts.size(); ++j) {
            if (!is_small_gt(gts[j])) continue;
            const PoolStat so = stat_pool(d_off.s3[j], gts[j], preds_off);
            const PoolStat sn = stat_pool(d_on.s3[j], gts[j], preds_on);
            if (so.f05 >= 1) ++v.with05_off;
            if (so.f10 >= 1) ++v.with10_off;
            if (sn.f05 >= 1) ++v.with05;
            if (sn.f10 >= 1) ++v.with10;
        }

        std::printf("POOL_RT_SUMMARY arm=%s S3=%d f05=%d f10=%d "
                    "with05=%d/5(with_off=%d) with10=%d/5(with_off=%d) "
                    "membership_diff=%d bucket_drift_gt=%d\n",
                    v.name, v.s3_n_all, v.s3_f05_all, v.s3_f10_all,
                    v.with05, v.with05_off, v.with10, v.with10_off,
                    v.membership_diff, v.bucket_drift_gt);
        verdicts.push_back(v);
    }

    // 分臂漂移计数（NOTE 用；实测归因=9 patho + 20 mixed）
    for (const auto& v : verdicts) {
        if (v.bucket_drift_gt == 0) continue;
        if (std::string(v.name) == "pathological") drift_patho += v.bucket_drift_gt;
        else if (std::string(v.name) == "mixed")   drift_mixed  += v.bucket_drift_gt;
        else                                        drift_ideal  += v.bucket_drift_gt;
    }

    // (a) VERDICT 三元组：**ON == OFF 逐臂钉死**（P1-1 修复：原「>0」恒真式废除）
    // OFF 基线（主探针 / CONTEXT 2026-10-14）：patho with05=4(partial) with10=0(no)、
    // mixed with05=5(yes)、ideal with05=5(yes)——断 ON 与 OFF 逐臂相等，
    // 任一漂移（含 partial→yes / no→≥1）即红。
    const auto& vp = verdicts[0];  // pathological
    const auto& vm = verdicts[1];  // mixed
    const auto& vi = verdicts[2];  // ideal
    auto tri = [](int w) {
        return std::string((w == 5) ? "yes" : (w == 0 ? "no" : "partial"));
    };
    std::printf("VERDICT_RT: patho(f05)=%s(off=%d) patho(f10)=%s(off=%d) "
                "mixed=%s(off=%d) ideal=%s(off=%d)\n",
                tri(vp.with05).c_str(), vp.with05_off,
                tri(vp.with10).c_str(), vp.with10_off,
                tri(vm.with05).c_str(), vm.with05_off,
                tri(vi.with05).c_str(), vi.with05_off);
    // 断言 (a)：ON 与 OFF 逐臂 with 计数相等（非恒真式；钉死三元组语义）
    DEBUG_EXPECT_EQ(vp.with05, vp.with05_off);   // patho f05：ON==OFF
    DEBUG_EXPECT_EQ(vp.with10, vp.with10_off);   // patho f10：ON==OFF
    DEBUG_EXPECT_EQ(vm.with05, vm.with05_off);   // mixed f05：ON==OFF
    DEBUG_EXPECT_EQ(vm.with10, vm.with10_off);   // mixed f10：ON==OFF（顺带钉）
    DEBUG_EXPECT_EQ(vi.with05, vi.with05_off);   // ideal f05：ON==OFF
    DEBUG_EXPECT_EQ(vi.with10, vi.with10_off);   // ideal f10：ON==OFF（顺带钉）
    // OFF 基线钉死（防 OFF 臂本身漂移后 ON==OFF 假绿）
    DEBUG_EXPECT_EQ(vp.with05_off, 4);   // patho OFF=partial(4/5)
    DEBUG_EXPECT_EQ(vp.with10_off, 0);   // patho OFF=no(0/5)
    DEBUG_EXPECT_EQ(vm.with05_off, 5);   // mixed OFF=yes(5/5)
    DEBUG_EXPECT_EQ(vi.with05_off, 5);   // ideal OFF=yes(5/5)

    // (b) 成员资格差 = 0（贴线翻转出现即已逐锚归因打印；本场景预期 0）
    DEBUG_EXPECT_EQ(total_membership_diff, 0);

    // (c) 面积分桶计数：**打印对照 + 分臂归因，不做 =0 硬断言**。
    // 归因（质量门独立确认 + 本测试证据行）：f05/f10 是面积比 ratio 的边界判定
    // （≤4 / ≤2），reasonable_* 仅 1e-6 贴线容差。patho l 桶=0.7、mixed 网格
    // 构造恰含 ratio=4.0/2.0 **原子**——half 舍入改变 pred 面积必然击穿这些
    // 原子贴线样本（gt06 121→0 全灭即全为 4.0 原子）；而 **S3 成员资格
    // （IoU>0）不变**（已由 (b) 钉死）。结论稳定性由 (a) ON==OFF VERDICT 承担。
    if (total_bucket_drift > 0) {
        std::printf("POOL_RT_BUCKET_NOTE: %d 个 GT 分桶漂移"
                    "（patho=%d mixed=%d ideal=%d；ratio 原子贴线翻转，"
                    "证据行见 POOL_RT_RATIO；VERDICT 由 (a) ON==OFF 把关）\n",
                    total_bucket_drift, drift_patho, drift_mixed, drift_ideal);
    }

    std::printf("POOL_RT_VERDICT: membership_diff=%d bucket_drift=%d "
                "（membership 0 = 候选池结构一致；bucket 漂移见 NOTE+RATIO）\n",
                total_membership_diff, total_bucket_drift);
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

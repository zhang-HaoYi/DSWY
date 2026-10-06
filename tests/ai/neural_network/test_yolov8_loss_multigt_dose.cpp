// test_yolov8_loss_multigt_dose.cpp - Yolov8Loss 多 GT 梯度剂量单元测试（解析梯度归一分母定位）
//
// ─── 背景 ───
// apple 全量训练（batch16/DX12/100ep）：模型效果随每图 GT 数单调恶化——
// nGT=1 IoU 均 0.764、nGT=2-4 → 0.222、nGT≥5 → 0.048 全灭（框数独立杀伤，尺寸只是放大器）。
// 分配器层已排除（test_assigner_multigt_dose：两分配器剂量曲线全平、无旋转饥饿、
// 14 金标 + 四类突变复审通过）。本测试切下一刀：**隔离 Yolov8Loss 解析梯度**，
// 量「每 GT 的 box/cls/dfl 梯度量级随 nGT 的剂量曲线」，对头文件算法规格手推金标，
// 定位归一分母（wsum=Σw、÷na、÷max(num_pos,1)、neg_cls_denom 等）中随 nGT 缩放的那一个
// ——若每锚梯度 ∝1/nGT 而规格/官方口径要求别的缩放 ⇒ loss 归一定罪。
//
// ─── 输入构造（全合成确定性，严禁读图）───
// 640 画布，Yolov8Loss 同款锚网格 scale_sizes={{80,80},{40,40},{20,20}}（stride 8/16/32，
//   na=8400、pred 总长 8400×(2+64)=554400），block_order=cls_first，nc=2（对齐 apple densify），
//   reg_max=16。锚中心 (w+0.5)*stride，与 yolov8_loss.cpp 解析循环逐位同构。
// pred：cls 全锚全通道同 logit z0=ln3 ⇒ σ(z0)=0.75（σ 可控、逐锚同值 ⇒ align 排序纯由 IoU 决）；
//   reg 每坐标单峰 bin = 96/stride（12/6/3）、其余 bin=-60 ⇒ DFL softmax 解码 dec=96px 精确
//   ⇒ **所有锚 pred 框恒为以锚中心为心的 192×192 方框**（单峰 one-hot 解码误差 <1e-25）。
// GT 主场景：192px 分离等尺寸方框，格位 {0,224,448}²（间距 32，行主序取前 n 个，n=1/2/3/5/7）。
//   192=6×32 且格位全 ≡0 (mod 32) ⇒ 三档 stride 的锚相对几何逐 GT 全等、pred/IoU/soft/CIoU
//   分子跨 GT 严格相等 ⇒ 每图总质量守恒金标可精确手推（200px 同相位在 640 内最多 2×2=4 格
//   放不下 7 个，故主场景取 192px——保持「等尺寸分离」意图且拿到跨 GT 严格相等）。
// target [n,5] 画布归一化 ltrb，cid=j%2。副场景=变尺寸 {192,160,96}px（仍全 32 相位、分离）。
// 分配探口：loss.last_train_assign()（R2a：compute 写缓存、紧随其后的 gradient 消费前读出拷贝）；
//   另以测试内独立 TaskAlignedAssigner 同输入对拍全部字段（确定性一致性）。
//   检出力边界：分离场景 center-in-GT 天然不重叠 ⇒ 几何分组与 target_gt_inds 恒等；
//   本测试直接消费探口（soft/w/gt_inds 为分配器语义，分配器侧已有金标，此处只锁 loss 消费链）。
//
// ─── 度量与三权重隔离 ───
// box 与 DFL 梯度写入同一批 reg 通道 ⇒ 每 (arm,nGT) 跑三次 compute→gradient：
//   box 臂 box_weight=1/cls=0/dfl=0、cls 臂 cls_weight=1/其余 0、dfl 臂 dfl_weight=1/其余 0。
// 分配不依赖 loss 权重 ⇒ 三臂探口逐位同（measure 内互检）。权重只缩放被隔离的那条链。
// per-GT 行（gt=j）：|grad|_box / |grad|_dfl = 该组锚 64 个 reg 通道 |grad| 均值；
//   |grad|_cls_pos = 该组锚 gt 类通道 |grad| 均值；|grad|_cls_neg = 全负锚组（两通道
//   |grad| 之和的逐锚均值，图级共享）；wsum/num_pos 图级。
// gt=all 行：三分项图级全锚 sum（cls_pos=正锚 gt 通道 sum，cls_neg=负锚全通道 sum）。
//
// ─── 配置 A/B 轴（定罪关键）───
//   ① cqglw        —— 默认（缺 assigner_type → cqglw_taa）
//   ② task_aligned —— 无状态、w≡1 ⇒ 金标全部落此臂
//   ③ taa_noneg    —— cls_loss_on_negatives=false
//   ④ taa_neg0     —— neg_cls_denom=0（÷na=8400）vs ②缺省（÷max(num_pos,1)=13nGT）
// 注：cqglw 阶段A 选样键=score、本场景全锚同分 ⇒ 等键平局由 std::sort 实现定义选择，
//   跨 GT 求和不守恒 ⇒ cqglw 臂只打 DOSE 行 + 结构断言（num_pos=13nGT），不做比值硬断。
//
// ─── 金标（独立手推，见各用例头注释）───
//   ① wsum=num_pos=13×nGT（分离满候选 topk=13，两分配器）
//   ② 正锚 cls 梯度链单例：t=soft×w、∂BCE/∂z=(σ(z0)−t)/max(num_pos,1)，σ(z0)=0.75 可控
//   ③ 负锚 cls 梯度单例两档：缺省 0.75/13（nGT=1）；neg_cls_denom=0 → 0.75/8400
//   ④ soft 分层金标：pred=192 方框偏移(±4,±4) ⇒ 手算 IoU=188²/(2·192²−188²)=35344/38384，
//      best 锚 soft≈该值（分配器对 loss 消费值的独立锁）
//   ⑤ box 单锚比值金标：GT0 锚(100,100) nGT=1/nGT=5 |grad| 比 = wsum 比 = 65/13 = 5
//   ⑥ dfl 单锚比值金标：同 ⑤ = 5（分子跨场景逐位同、分母 ÷wsum）
//   ⑦ 负锚比值：neg0 臂 nGT 1→5 恒等（÷na 不随 nGT 变）比=1；缺省臂比=5（÷13nGT）
//   ⑧ 每图总质量：规格=守恒 ⇒ box/cls_pos/cls_neg(缺省)… 由规格推出预期再断言：
//      box/dfl/cls_pos nGT1/nGT5 = 1（跨 GT 分子全等 + 分母/分子同缩 nGT）；
//      cls_neg 缺省 = [(8400−13)/13]/[(8400−65)/65] = 5.031194（∝1/nGT 略带 neg 数收缩）；
//      cls_neg neg0 = (8400−13)/(8400−65) = 1.006239 ≈ 守恒
//   ⑨ noneg 臂负锚梯度恒 0
//   ⑩ cls_loss_on_negatives 开关不动正锚梯度（pos_cls_denom 缺省=max(num_pos,1) 不随开关，
//      2026-10-04 用户决策）—— taa vs noneg 正锚逐元素相等
//   ⑪ 混批平坦性（核心金标）：同 D 下 nGT=1 与 nGT=7 样本每锚 box/cls_pos 重标梯度相等
//      —— g'_a=(num_a/d_i)×(d_i/D)=num_a/D，d_i 完全消去；32 相位 ⇒ 同几何锚分子
//      跨样本逐位全等 ⇒ 比 = 1（容差 1e-5 相对；推导见 batch_arm_renorm_analysis 头注释）
//   ⑫ 混批负锚压制相等（分子同构）：重构分子 = cls_neg_mean×d_priv 手算 2σ(z0)=1.5
//      （每锚两通道和、w_neg=1）⇒ ÷共享 D 后各样本 g'_neg 相等
//   ⑬ D_w 手算 = Σwsum = 13×(1+2+5+7) = 195
//   ⑭ D_t 手算 = 15×S_gt，S_gt=[4·iouA^6+4·iouD^6+5·iouB^6]/iouA^5 —— 每 GT top13 正锚
//      IoU 排序多重集：rank1 s8(±4,±4)×4 (iouA)、rank2 s16(±8,±8)×4 (iouD=184²/(2·192²−184²)
//      =0.849117)、rank3 s8(±4,±12) 八锚受 topk=13 截断只取 5 (iouB=188×180/(2·192²−188×180))；
//      soft(iou)=iou^6/iouA^5（score^α 因子与 eps≈1e-9 在归一化中相消；金标④ 已验证）
//   ⑮ 重标前后图级总质量比 = d_i/D 手算（D_w 档 13n/195、D_t 档 13n/D_t；per-GT 分解
//      独立重标求和 / 图级原总质量对拍）
//   ⑯ 反向金标（区分力）：私有分母臂（现状）混批不平 —— per-anchor box/cls_pos/cls_neg
//      比(nGT1/nGT7) = nGT 比 = 91/13 = 7（±5%）
//   ⑰ 官方共享分母结构：总梯度贡献比 box_total'(nGT7)/box_total'(nGT1) = 手算 7
//      （图级分子守恒⑧ × d 比 91/13；分子∝正锚数、分母共享 ⇒ 贡献向多 GT 样本倾斜）
//
// ─── 硬断言 vs 软判读 ───
//   单点金标：DEBUG_EXPECT_FLOAT_EQ 容差 1e-5 级；剂量曲线方向（平坦/∝1/nGT）用
//   DOSE_LOSS 打印 + 两条宽松硬断（nGT=1/nGT=5 比值 ∈ 预期 ±5%，阈值常量见下）。
//   实测与规格预期冲突 ⇒ 停止上报「loss 归一与规格不符」，不改断言凑绿、不改 src。
//
// 框架：debug::test；夹具与邻测 test_yolov8_loss_targeted 一致（空 set_up，main 里
// ensure_built_in_registered）。不修改 src/include；不读任何图片文件。
//
// ─── 批臂（batch）分析性重标：阶段③（batch_arm_renorm_analysis）→ 阶段①（denom_scope 真两遍）路径 ───
// 【置顶硬约束（原文）】任何「只读预跑收集 Σ」方案都是错的——CQGLW 状态（ema/last_neg_max_/q_ema）随 assign 顺序推进，浅拷贝预跑会让全批样本面对批前状态 ⇒ 魔改分配器语义被破坏。唯一合法路径 = 两遍真实 assign（pass1 compute 收集 Σ + pass2 gradient 消费多槽缓存）。分析用例（batch_arm_renorm_analysis）**不实现**该机制，只做**分析性概念验证**：用现有单样本实测梯度按批分母公式重标，定量证明「批级共享分母消灭批内相对剥夺」并给出阶段①的验收金标；阶段① src 落地后由真臂（batch_arm_real，文件尾）走新 API 两遍协议复测对拍。
// 裁决背景：官方 ultralytics v8DetectionLoss 对 cls/box/dfl 共用批级共享分母
//   target_scores_sum（全 batch 正样本软目标 soft×w 之和）；本仓现为每样本私有分母
//   （box/dfl÷wsum=13nGT、cls_pos÷num_pos=13nGT、cls_neg 缺省÷max(num_pos,1)）
//   ⇒ 同批 nGT=7 样本每锚梯度被压到 nGT=1 的 1/7（批内相对剥夺；T8 已实测私有分母
//   曲线 9/9 绿、质量门 6/6 过）。
// 路径：用户裁决 ③（本任务，纯测试侧分析性概念验证）→ ①（denom_scope 开关 + A 实现，
//   后续另轮）串行，不选全批化。本测试金标（⑪–⑰）= 阶段① denom_scope=batch 的
//   验收目标：阶段①落地后以同款混批构造复测，逐条对照。
// D 候选选型依据（官方 target_scores_sum 等价物论证）：yolov8_loss.h 规格确认正锚
//   消费口径 t=soft×w（正锚 ÷max(num_pos,1)、负锚 neg_cls_denom 三态）⇒ 每样本正锚
//   软目标和 soft_sum_i=Σ(soft×w)_i；阶段①两遍真实 assign 的 pass1 逐样本收集求和
//   即批级 D_t=Σsoft_sum_i，与官方 target_scores_sum（cls/box/dfl 共用同一分母）
//   逐项等价。D_w=Σwsum_i 为 box/dfl 的批级 Σwsum 结构候选；D_neg 验证官方 cls
//   分子含全负锚 ÷ 同一 D_t 的结构（vs 缺省÷num_pos、÷na 两档）。
// 混批构造：批 = dose_axis 既有场景 nGT=1/2/5/7 各一（make_scene 同款几何、32 相位
//   保证跨样本分子全等），逐样本经现有 DOSE_LOSS 管线（run_pass/measure，fresh 实例）
//   取实测私有分母梯度，再纯算术重标 g'=g×(d_i/D)——不改生产路径、不改 src/include。
// 检出力边界：只证「批级共享分母算术上消灭批内相对剥夺」；阶段①实现正确性由其自身
//   验收（本测试金标即对照清单）。

#include "debug/test.hpp"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/core/tensor.h"

#include <string>
#include <vector>
#include <map>
#include <any>
#include <array>
#include <utility>
#include <memory>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>

using namespace AI::neural_network;
using namespace AI::neural_network::loss;
using AI::neural_network::training::CqglwTaaAssigner;
using AI::neural_network::training::TaskAlignedAssigner;
using AI::neural_network::training::AssignerResult;
using AI::neural_network::training::Target;

class yolov8_loss_mgd_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

namespace {

// ==============================================================================
// 常量与网格块表（与 yolov8_loss.cpp 解析循环同构）
// ==============================================================================

constexpr int    kNc       = 2;                 // 类别数（apple densify）
constexpr int    kRegMax   = 16;                // DFL reg_max
constexpr int    kTopk     = 13;                // 两分配器缺省 topk（官方值）
constexpr int    kNa       = 8400;              // 640 画布三尺度锚总数 6400+1600+400
constexpr int    kPredSize = kNa * (kNc + kRegMax * 4);   // 554400
constexpr float  kLogitZ0  = 1.09861229f;       // float(ln3)，跨实例逐位同的可控 logit
// 金标②③ 的可控概率：σ(z0)（double 精确重算，避免 float(log3) 手算常量漂移）
inline double sigma_z0() { return 1.0 / (1.0 + std::exp(-static_cast<double>(kLogitZ0))); }
constexpr int    kBoxPx    = 192;               // 主场景 GT 边长（=6×32，32 相位对齐）
constexpr float  kPredHalf = 96.0f;             // 所有锚 pred 框半边（dec=96px）
constexpr float  kRegOther = -60.0f;            // 单峰 one-hot 非峰值 logit

// 手算金标常量（推导见各用例注释）
constexpr double kHandBestIou    = 35344.0 / 38384.0;   // ④ 188²/(2·192²−188²)=0.9208003
constexpr double kHandNegTotInvN = ((double)kNa - 13) / 13.0 / (((double)kNa - 65) / 65.0); // ⑧ 5.031194
constexpr double kHandNegTotNa   = ((double)kNa - 13) / ((double)kNa - 65);                 // ⑧ 1.006239

// 曲线方向判读阈值（软判读 + 宽松硬断共用；依据：规格推导期望比恰为 1 与 5，
// 5% 容差把「构造性精确（浮点噪声 <1e-4）」与「反向/异形曲线」分开）
constexpr double kFlatTol = 0.05;   // |r−1| ≤ 5% → FLAT
constexpr double kInvTol  = 0.25;   // |r−5| ≤ 0.25（5±5%）→ 1/nGT

// 批臂（batch）重标金标⑪–⑰ 阈值（推导见 batch_arm_renorm_analysis 用例头注释）
constexpr double kBatchFlatTol = 1e-5;   // ⑪⑫ 共享 D 平坦性：比≈1 的绝对容差（≈1e-5 相对；构造性精确）
constexpr double kBatchRevTol  = 0.35;   // ⑯⑰ 反向/共享结构比 7±5%（0.35=7×5%，与 kInvTol 同款风格）
// 金标⑭ 次级手算 IoU（192 方框、锚相对偏移，双精度独立重算；iouA=kHandBestIou）
constexpr double kHandIouB = 33840.0 / 39888.0;   // s8 |Δx|=4,|Δy|=12 八锚（topk 截断只取 5）：188×180/(2·192²−188×180)
constexpr double kHandIouD = 33856.0 / 39872.0;   // s16 |Δx|=|Δy|=8 四锚（rank2 全取）：184²/(2·192²−184²)

// 三尺度块表（cls_first：块内 cls 块在前 reg 块在后）
struct ScaleBlk {
    int H, W, stride;
    size_t off;       // 块在 pred 中的起始
    size_t cls_sz;    // nc×H×W
    size_t hw;        // H×W
    size_t cum;       // 该尺度之前累计锚数
};

const std::array<ScaleBlk, 3>& blks() {
    static const std::array<ScaleBlk, 3> b = [] {
        std::array<ScaleBlk, 3> x{};
        const int dims[3] = {80, 40, 20};
        size_t off = 0, cum = 0;
        for (int s = 0; s < 3; ++s) {
            x[s].H = dims[s];
            x[s].W = dims[s];
            x[s].stride = 640 / dims[s];          // 与 loss 内 round(S_px/H) 同值
            x[s].hw = static_cast<size_t>(dims[s]) * dims[s];
            x[s].cls_sz = static_cast<size_t>(kNc) * x[s].hw;
            x[s].off = off;
            x[s].cum = cum;
            off += x[s].cls_sz + static_cast<size_t>(kRegMax * 4) * x[s].hw;
            cum += x[s].hw;
        }
        return x;
    }();
    return b;
}

// cls 通道下标（cls_first：cls_off = off + h*W + w，再 +c*H*W —— 与 loss 逐位同构）
size_t cls_idx(int s, int h, int w, int c) {
    const auto& b = blks()[s];
    return b.off + static_cast<size_t>(c) * b.hw + static_cast<size_t>(h) * b.W + w;
}
// reg 通道下标（reg_off = off + cls_sz + h*W + w，再 +r*H*W；r = coord*16+bin）
size_t reg_idx(int s, int h, int w, int r) {
    const auto& b = blks()[s];
    return b.off + b.cls_sz + static_cast<size_t>(r) * b.hw + static_cast<size_t>(h) * b.W + w;
}
// 全局锚序号 → (scale,h,w)：scale-major 行主序（loss 推入顺序 = 分配器下标 i）
void anchor_coords(size_t a, int& s, int& h, int& w) {
    if (a < 6400) { s = 0; h = static_cast<int>(a) / 80; w = static_cast<int>(a) % 80; }
    else if (a < 8000) { const size_t x = a - 6400; s = 1; h = static_cast<int>(x) / 40; w = static_cast<int>(x) % 40; }
    else { const size_t x = a - 8000; s = 2; h = static_cast<int>(x) / 20; w = static_cast<int>(x) % 20; }
}

// ==============================================================================
// pred / target 构造
// ==============================================================================

// 确定性 pred：全锚 pred 框 = 192×192 方（单峰解码精确），cls 同 logit
const Tensor& base_pred() {
    static const Tensor t = [] {
        std::vector<float> d(static_cast<size_t>(kPredSize), 0.0f);
        for (int s = 0; s < 3; ++s) {
            const auto& b = blks()[s];
            const int peak = 96 / b.stride;                 // 12 / 6 / 3 —— dec=96px
            for (int h = 0; h < b.H; ++h) {
                for (int w = 0; w < b.W; ++w) {
                    for (int c = 0; c < kNc; ++c) d[cls_idx(s, h, w, c)] = kLogitZ0;
                    for (int r = 0; r < kRegMax * 4; ++r) {
                        d[reg_idx(s, h, w, r)] = (r % kRegMax == peak) ? 0.0f : kRegOther;
                    }
                }
            }
        }
        return Tensor({kPredSize}, d);
    }();
    return t;
}

// 场景：gts 行 = {cid, l, t, r, b}（像素系）
struct Scene {
    int n = 0;
    std::vector<std::array<float, 5>> gts;
    std::vector<float> rows;   // [n,5] 归一化（cid, l/640, ...）
};

// 主场景：192px 等尺寸分离，格位 {0,224,448}² 行主序取前 n 个（全 32 相位）
Scene make_scene(int n) {
    static const int cells[9][2] = {
        {0, 0}, {0, 224}, {0, 448}, {224, 0}, {224, 224},
        {224, 448}, {448, 0}, {448, 224}, {448, 448}};
    Scene sc;
    sc.n = n;
    for (int i = 0; i < n; ++i) {
        const float l = static_cast<float>(cells[i][0]);
        const float t = static_cast<float>(cells[i][1]);
        sc.gts.push_back({static_cast<float>(i % 2), l, t, l + kBoxPx, t + kBoxPx});
    }
    for (const auto& g : sc.gts) {
        sc.rows.push_back(g[0]);
        sc.rows.push_back(g[1] / 640.0f);
        sc.rows.push_back(g[2] / 640.0f);
        sc.rows.push_back(g[3] / 640.0f);
        sc.rows.push_back(g[4] / 640.0f);
    }
    return sc;
}

// 副场景：变尺寸 {192,160,96}px（32 相位、分离不重叠）
Scene make_var_scene() {
    Scene sc;
    sc.n = 3;
    sc.gts = {{0,   0,   0, 192, 192},
              {1, 224,   0, 384, 160},
              {0, 416,   0, 512,  96}};
    for (const auto& g : sc.gts) {
        sc.rows.push_back(g[0]);
        sc.rows.push_back(g[1] / 640.0f);
        sc.rows.push_back(g[2] / 640.0f);
        sc.rows.push_back(g[3] / 640.0f);
        sc.rows.push_back(g[4] / 640.0f);
    }
    return sc;
}

Tensor make_target(const Scene& sc) {
    return Tensor({static_cast<size_t>(sc.n), 5}, sc.rows);
}

// ==============================================================================
// 配置臂与运行
// ==============================================================================

struct Arm {
    const char* name;         // DOSE/VERDICT 行标签
    const char* assigner;     // nullptr = 缺省（setup_assigner_type_="cqglw_taa"）
    bool neg_on;              // cls_loss_on_negatives
    bool neg0;                // neg_cls_denom=0（÷na）
};

const Arm kArmCqglw  {"cqglw",         nullptr,         true,  false};
const Arm kArmTaa    {"task_aligned",  "task_aligned",  true,  false};
const Arm kArmNoneg  {"taa_noneg",     "task_aligned",  false, false};
const Arm kArmNeg0   {"taa_neg0",      "task_aligned",  true,  true };

enum class Pass { Box, Cls, Dfl };

std::map<std::string, std::any> make_params(const Arm& a, Pass pass) {
    float bw = 0, cw = 0, dw = 0;
    if (pass == Pass::Box) bw = 1.0f;
    else if (pass == Pass::Cls) cw = 1.0f;
    else dw = 1.0f;
    std::map<std::string, std::any> p;
    p["box_weight"] = bw;
    p["cls_weight"] = cw;
    p["dfl_weight"] = dw;
    p["num_classes"] = kNc;
    p["reg_max"] = kRegMax;
    p["scale_sizes"] = std::vector<std::pair<int, int>>{{80, 80}, {40, 40}, {20, 20}};
    p["block_order"] = std::string("cls_first");
    if (a.assigner) p["assigner_type"] = std::string(a.assigner);
    p["cls_loss_on_negatives"] = a.neg_on;
    if (a.neg0) p["neg_cls_denom"] = 0;   // 白名单三态键：0=回退旧行为 ÷na
    return p;
}

struct RunOut {
    bool ok = false;
    bool has_probe = false;
    AssignerResult probe;   // compute 后、gradient 消费缓存前的拷贝
    Tensor grad;
};

// 单权重隔离 pass：fresh 实例（分配器状态机首调确定性）→ compute → 拷探口 → gradient
RunOut run_pass(const Arm& arm, const Scene& sc, Pass pass) {
    RunOut out;
    Yolov8Loss loss;
    auto sr = loss.setup(make_params(arm, pass));
    if (!sr.ok()) return out;
    const Tensor& pred = base_pred();
    Tensor tgt = make_target(sc);
    auto cr = loss.compute(pred, tgt);
    if (!cr.ok()) return out;
    const AssignerResult* pp = loss.last_train_assign();
    out.has_probe = (pp != nullptr);
    if (pp) out.probe = *pp;
    auto gr = loss.gradient(pred, tgt);
    if (!gr.ok()) return out;
    out.grad = gr.value();
    out.ok = true;
    return out;
}

// ==============================================================================
// 剂量度量
// ==============================================================================

struct Dose {
    bool ok = false;
    int ngt = 0;
    int num_pos = 0;
    int neg_count = 0;
    float wsum = 0.0f;
    std::vector<double> gt_box, gt_cls_pos, gt_dfl;   // per-GT 锚均值
    std::vector<int> gt_cnt;
    double box_total = 0, dfl_total = 0;              // 图级全锚 sum
    double cls_pos_total = 0, cls_neg_total = 0;
    double cls_neg_mean = 0;                          // 负锚组均值（两通道和）
};

// 三权重隔离跑一轮，聚合 per-GT 与图级剂量（分配从 box 臂探口读，三臂互检一致）
Dose measure(const Arm& arm, const Scene& sc) {
    Dose d;
    d.ngt = sc.n;
    RunOut rb = run_pass(arm, sc, Pass::Box);
    RunOut rc = run_pass(arm, sc, Pass::Cls);
    RunOut rd = run_pass(arm, sc, Pass::Dfl);
    DEBUG_EXPECT_TRUE(rb.ok && rc.ok && rd.ok);
    DEBUG_EXPECT_TRUE(rb.has_probe && rc.has_probe && rd.has_probe);
    if (!rb.ok || !rc.ok || !rd.ok || !rb.has_probe) return d;
    // 分配不依赖 loss 权重：三臂探口逐位同（gt_inds/classes/scores）
    DEBUG_EXPECT_EQ(rb.probe.num_pos, rc.probe.num_pos);
    DEBUG_EXPECT_EQ(rb.probe.num_pos, rd.probe.num_pos);
    DEBUG_EXPECT_TRUE(rb.probe.target_gt_inds == rc.probe.target_gt_inds);
    DEBUG_EXPECT_TRUE(rb.probe.target_gt_inds == rd.probe.target_gt_inds);

    const AssignerResult& P = rb.probe;
    d.gt_box.assign(sc.n, 0.0);
    d.gt_cls_pos.assign(sc.n, 0.0);
    d.gt_dfl.assign(sc.n, 0.0);
    d.gt_cnt.assign(sc.n, 0);
    double wsum = 0.0;
    int npos = 0, nneg = 0;
    for (size_t i = 0; i < static_cast<size_t>(kNa); ++i) {
        const int ct = (i < P.target_classes.size()) ? P.target_classes[i] : -1;
        const int gi = (i < P.target_gt_inds.size()) ? P.target_gt_inds[i] : -1;
        int s, h, w;
        anchor_coords(i, s, h, w);
        if (ct >= 0) {
            ++npos;
            const float wi = P.target_weights.empty() ? 1.0f : P.target_weights[i];
            wsum += wi;
            double bs = 0.0, ds = 0.0;
            for (int r = 0; r < kRegMax * 4; ++r) {
                bs += std::fabs(rb.grad.data()[reg_idx(s, h, w, r)]);
                ds += std::fabs(rd.grad.data()[reg_idx(s, h, w, r)]);
            }
            const double cp = std::fabs(rc.grad.data()[cls_idx(s, h, w, ct)]);
            d.box_total += bs;
            d.dfl_total += ds;
            d.cls_pos_total += cp;
            if (gi >= 0 && gi < sc.n) {
                d.gt_box[gi] += bs;
                d.gt_cls_pos[gi] += cp;
                d.gt_dfl[gi] += ds;
                d.gt_cnt[gi] += 1;
            }
        } else {
            ++nneg;
            double cs = 0.0;
            for (int c = 0; c < kNc; ++c) cs += std::fabs(rc.grad.data()[cls_idx(s, h, w, c)]);
            d.cls_neg_total += cs;
        }
    }
    d.num_pos = npos;
    d.neg_count = nneg;
    d.wsum = static_cast<float>(std::max(wsum, 1e-6));
    DEBUG_EXPECT_EQ(npos, P.num_pos);
    for (int j = 0; j < sc.n; ++j) {
        if (d.gt_cnt[j] > 0) {
            d.gt_box[j] /= d.gt_cnt[j];
            d.gt_cls_pos[j] /= d.gt_cnt[j];
            d.gt_dfl[j] /= d.gt_cnt[j];
        }
    }
    d.cls_neg_mean = nneg > 0 ? d.cls_neg_total / nneg : 0.0;
    d.ok = true;
    return d;
}

// DOSE_LOSS 行（per-GT 均值行 + gt=all 图级总质量行）
void print_dose(const char* arm, const Dose& d) {
    for (int j = 0; j < d.ngt; ++j) {
        std::printf("DOSE_LOSS arm=%s nGT=%d gt=%d |grad|_box=%.6e |grad|_cls_pos=%.6e "
                    "|grad|_cls_neg=%.6e |grad|_dfl=%.6e wsum=%.3f num_pos=%d\n",
                    arm, d.ngt, j, d.gt_box[j], d.gt_cls_pos[j], d.cls_neg_mean,
                    d.gt_dfl[j], d.wsum, d.num_pos);
    }
    std::printf("DOSE_LOSS arm=%s nGT=%d gt=all |grad|_box=%.6e |grad|_cls_pos=%.6e "
                "|grad|_cls_neg=%.6e |grad|_dfl=%.6e wsum=%.3f num_pos=%d\n",
                arm, d.ngt, d.box_total, d.cls_pos_total, d.cls_neg_total,
                d.dfl_total, d.wsum, d.num_pos);
}

// 曲线方向分类：r = 剂量(nGT=1)/剂量(nGT=5)；1/nGT 曲线 → r≈5，平坦 → r≈1
const char* classify_dose(double r) {
    if (std::fabs(r - 1.0) <= kFlatTol) return "FLAT";
    if (std::fabs(r - 5.0) <= kInvTol) return "1/nGT";
    return "OTHER";
}

double safe_ratio(double a, double b) { return (std::fabs(b) > 1e-30) ? a / b : 0.0; }

// 正锚探口下的样本权重（task_aligned 空 weights ⇒ 1.0，与 loss resize 语义同）
float probe_w(const AssignerResult& P, size_t i) {
    return P.target_weights.empty() ? 1.0f : P.target_weights[i];
}

// 测试内独立分配器输入（与 loss 传参逐位同构：锚中心 / 192 方框 / ln3 logits / 像素 GT）
void build_assign_inputs(const Scene& sc,
                         std::vector<std::pair<float, float>>& centers,
                         std::vector<std::array<float, 4>>& boxes,
                         std::vector<std::vector<float>>& scores,
                         std::vector<Target>& gts) {
    centers.clear(); boxes.clear();
    for (int s = 0; s < 3; ++s) {
        const auto& b = blks()[s];
        for (int h = 0; h < b.H; ++h) {
            for (int w = 0; w < b.W; ++w) {
                const float cx = (w + 0.5f) * b.stride;
                const float cy = (h + 0.5f) * b.stride;
                centers.emplace_back(cx, cy);
                boxes.push_back({cx - kPredHalf, cy - kPredHalf,
                                 cx + kPredHalf, cy + kPredHalf});
            }
        }
    }
    scores.assign(static_cast<size_t>(kNa), std::vector<float>(kNc, kLogitZ0));
    gts.clear();
    for (const auto& g : sc.gts) {
        gts.push_back(Target{static_cast<int>(g[0]), g[1], g[2], g[3], g[4]});
    }
}

// 手动注册 cqglw（builtin 已内置；先判后注册防 already_exists 噪声）
void ensure_cqglw_registered() {
    if (!registry::AssignerRegistry::has_assigner("cqglw_taa")) {
        auto rr = registry::AssignerRegistry::register_assigner("cqglw_taa",
            []() { return std::make_unique<CqglwTaaAssigner>(); });
        (void)rr;
    }
}

} // namespace

// ==============================================================================
// 金标① + 探口一致性：wsum=num_pos=13×nGT、GT0 正锚集跨 nGT 不变、独立分配器全字段对拍
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, probe_wsum_poscount_and_assign_consistency) {
    // 块表自检（6400+1600+400=8400，运行期校验——blks() 非 constexpr）
    DEBUG_EXPECT_EQ(static_cast<int>(blks()[0].hw + blks()[1].hw + blks()[2].hw), kNa);
    std::vector<int> ref_gt0;   // nGT=1 时 GT0 的正锚集（参考）
    for (int n : {1, 2, 3, 5, 7}) {
        Scene sc = make_scene(n);
        RunOut r = run_pass(kArmTaa, sc, Pass::Cls);
        DEBUG_EXPECT_TRUE(r.ok);
        DEBUG_EXPECT_TRUE(r.has_probe);
        if (!r.ok || !r.has_probe) continue;
        // 金标①：每 GT 恰好 topk=13（分离 192px 框 stride8 候选 576 个 ≥13）
        DEBUG_EXPECT_EQ(r.probe.num_pos, 13 * n);
        // 金标①（wsum 侧）：task_aligned 空 weights ⇒ Σw = num_pos = 13n
        double wsum = 0.0;
        int cnt = 0;
        for (size_t i = 0; i < static_cast<size_t>(kNa); ++i) {
            if (r.probe.target_classes[i] >= 0) { wsum += probe_w(r.probe, i); ++cnt; }
        }
        DEBUG_EXPECT_EQ(cnt, 13 * n);
        DEBUG_EXPECT_FLOAT_EQ(wsum, 13.0 * n, 1e-4);
        // 远端锚 (636,636)（8400 锚中 idx 6399）在全部主场景恒为负
        DEBUG_EXPECT_EQ(r.probe.target_gt_inds[6399], -1);
        DEBUG_EXPECT_EQ(r.probe.target_classes[6399], -1);
        // GT0 正锚集跨 nGT 不变（GT0 恒在格位0、分离场景无跨 GT 抢占）
        std::vector<int> gt0;
        for (size_t i = 0; i < static_cast<size_t>(kNa); ++i)
            if (r.probe.target_gt_inds[i] == 0) gt0.push_back(static_cast<int>(i));
        if (n == 1) ref_gt0 = gt0;
        DEBUG_EXPECT_TRUE(gt0 == ref_gt0);
        // 独立 TaskAlignedAssigner 同输入全字段对拍（确定性一致性；n=7 全量）
        if (n == 7) {
            std::vector<std::pair<float, float>> centers;
            std::vector<std::array<float, 4>> boxes;
            std::vector<std::vector<float>> scores;
            std::vector<Target> gts;
            build_assign_inputs(sc, centers, boxes, scores, gts);
            TaskAlignedAssigner taa;
            auto rr = taa.assign(centers, boxes, scores, gts);
            DEBUG_EXPECT_TRUE(rr.ok());
            if (rr.ok()) {
                const AssignerResult& V = rr.value();
                DEBUG_EXPECT_EQ(V.num_pos, r.probe.num_pos);
                DEBUG_EXPECT_TRUE(V.target_gt_inds == r.probe.target_gt_inds);
                DEBUG_EXPECT_TRUE(V.target_classes == r.probe.target_classes);
                for (size_t i = 0; i < V.target_scores.size(); ++i)
                    DEBUG_EXPECT_FLOAT_EQ(V.target_scores[i], r.probe.target_scores[i], 1e-6);
            }
        }
    }
    // cqglw 臂：num_pos 同样 =13×nGT（阶段A 满候选 topk，分配器侧同结论）
    for (int n : {1, 5, 7}) {
        RunOut r = run_pass(kArmCqglw, make_scene(n), Pass::Cls);
        DEBUG_EXPECT_TRUE(r.ok && r.has_probe);
        if (r.ok && r.has_probe) DEBUG_EXPECT_EQ(r.probe.num_pos, 13 * n);
    }
    // R2a 单次分配节拍：一次 compute→gradient 配对 assign_invoke_count==1，异常计数 0
    {
        Yolov8Loss loss;
        DEBUG_EXPECT_TRUE(loss.setup(make_params(kArmTaa, Pass::Cls)).ok());
        Tensor tgt = make_target(make_scene(3));
        DEBUG_EXPECT_TRUE(loss.compute(base_pred(), tgt).ok());
        DEBUG_EXPECT_TRUE(loss.gradient(base_pred(), tgt).ok());
        DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_invoke_count()), 1);
        DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_anomaly_total()), 0);
    }
}

// ==============================================================================
// 金标②④：正锚 cls 梯度链单例 + soft 分层（best 锚手算 IoU）
//   pred=192 方框、GT0=[0,192]² 中心 (96,96)；锚(100,100)=stride8 网格 (h=12,w=12,idx 972)
//   偏移 (4,4) ⇒ inter=(192−4)²=188²=35344，union=2·192²−188²=38384 ⇒ IoU=35344/38384。
//   等分下 align 单调于 IoU ⇒ best 锚 soft = best·max_iou/(best+eps) ≈ max_iou（eps 项 ~2e-9）。
//   loss 消费：d_cls = (σ(z0) − soft×w)/max(num_pos,1)，cls_weight=1（Cls 臂）。
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, golden_pos_cls_chain_and_soft_best) {
    for (int n : {1, 5}) {
        Scene sc = make_scene(n);
        RunOut r = run_pass(kArmTaa, sc, Pass::Cls);
        DEBUG_EXPECT_TRUE(r.ok && r.has_probe);
        if (!r.ok || !r.has_probe) continue;
        const AssignerResult& P = r.probe;
        const size_t a = 972;   // 锚 (100,100)：scale0 h=12 w=12
        DEBUG_EXPECT_EQ(P.target_gt_inds[a], 0);
        DEBUG_EXPECT_EQ(P.target_classes[a], 0);
        // 金标④：best 锚 soft ≈ 手算 IoU
        const double soft = P.target_scores[a];
        DEBUG_EXPECT_FLOAT_EQ(soft, kHandBestIou, 1e-4);
        // best 锚 soft 即全图最大（四锚同 IoU 并列）
        float smax = 0.0f;
        for (size_t i = 0; i < P.target_scores.size(); ++i)
            if (P.target_gt_inds[i] == 0) smax = std::max(smax, P.target_scores[i]);
        DEBUG_EXPECT_FLOAT_EQ(soft, smax, 1e-6);
        // 金标②：gt 类通道 t=soft×w ⇒ 期望 = (0.75 − soft×1)/13n
        const double denom = 13.0 * n;
        const double exp_gt = (sigma_z0() - soft * 1.0) / denom;
        const double act_gt = r.grad.data()[cls_idx(0, 12, 12, 0)];
        DEBUG_EXPECT_FLOAT_EQ(act_gt, exp_gt, 1e-5);
        // 非 gt 类通道 t=0 ⇒ 期望 = 0.75/13n（正类外全通道同值）
        const double exp_oth = sigma_z0() / denom;
        const double act_oth = r.grad.data()[cls_idx(0, 12, 12, 1)];
        DEBUG_EXPECT_FLOAT_EQ(act_oth, exp_oth, 1e-5);
        std::printf("GOLD2 arm=task_aligned nGT=%d soft=%.7f hand_iou=%.7f "
                    "grad_gt=%.6e(exp %.6e) grad_oth=%.6e(exp %.6e)\n",
                    n, soft, kHandBestIou, act_gt, exp_gt, act_oth, exp_oth);
    }
}

// ==============================================================================
// 金标③⑦：负锚 cls 梯度两档分母 + 跨 nGT 比值
//   远端负锚 idx=6399 (636,636)：两通道 t=0、w=1 ⇒ |grad| = σ(z0)/denom 逐通道。
//   缺省臂 denom=max(num_pos,1)=13nGT ⇒ nGT1=0.75/13、比值(1/5)=65/13=5；
//   neg0 臂 denom=na=8400 ⇒ 0.75/8400 恒等、比值=1（÷na 不随 nGT 变）。
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, golden_neg_cls_denom_two_states) {
    const size_t a = 6399;   // 远端负锚（全部主场景恒负，见金标①用例）
    // 缺省臂（÷max(num_pos,1)）
    RunOut d1 = run_pass(kArmTaa, make_scene(1), Pass::Cls);
    RunOut d5 = run_pass(kArmTaa, make_scene(5), Pass::Cls);
    DEBUG_EXPECT_TRUE(d1.ok && d5.ok && d1.has_probe && d5.has_probe);
    if (d1.ok && d5.ok) {
        DEBUG_EXPECT_EQ(d1.probe.target_classes[a], -1);
        DEBUG_EXPECT_EQ(d5.probe.target_classes[a], -1);
        const double g1 = d1.grad.data()[cls_idx(0, 79, 79, 0)];
        const double g5 = d5.grad.data()[cls_idx(0, 79, 79, 0)];
        DEBUG_EXPECT_FLOAT_EQ(g1, sigma_z0() / 13.0, 1e-6);          // σ/13
        DEBUG_EXPECT_FLOAT_EQ(g5, sigma_z0() / 65.0, 1e-6);          // σ/65
        const double ratio = safe_ratio(g1, g5);
        DEBUG_EXPECT_FLOAT_EQ(ratio, 5.0, 0.25);                    // 金标⑦：缺省臂比=5
        std::printf("GOLD3 arm=task_aligned neg_grad nGT1=%.6e nGT5=%.6e ratio=%.4f\n",
                    g1, g5, ratio);
    }
    // neg0 臂（÷na=8400）
    RunOut z1 = run_pass(kArmNeg0, make_scene(1), Pass::Cls);
    RunOut z5 = run_pass(kArmNeg0, make_scene(5), Pass::Cls);
    DEBUG_EXPECT_TRUE(z1.ok && z5.ok && z1.has_probe && z5.has_probe);
    if (z1.ok && z5.ok) {
        const double g1 = z1.grad.data()[cls_idx(0, 79, 79, 0)];
        const double g5 = z5.grad.data()[cls_idx(0, 79, 79, 0)];
        DEBUG_EXPECT_FLOAT_EQ(g1, sigma_z0() / kNa, 1e-7);            // σ/8400
        DEBUG_EXPECT_FLOAT_EQ(g5, sigma_z0() / kNa, 1e-7);            // 恒等
        DEBUG_EXPECT_FLOAT_EQ(safe_ratio(g1, g5), 1.0, 1e-4);       // 金标⑦：÷na 比=1
        std::printf("GOLD7 arm=taa_neg0 neg_grad nGT1=%.6e nGT5=%.6e ratio=%.6f\n",
                    g1, g5, safe_ratio(g1, g5));
    }
}

// ==============================================================================
// 金标⑤⑥⑧(box/dfl 侧)：GT0 单锚比值=5、每图 box/dfl 总质量守恒=1、跨 GT 等质量
//   分子（CIoU 链 / DFL CE 链）只依赖 pred 与 GT0 几何 ⇒ nGT=1 与 5 逐位同；
//   分母 ÷wsum：13 vs 65 ⇒ 单锚比恰 = 65/13 = 5。图级 total = Σ分子/wsum：
//   跨 GT 几何全等（32 相位）⇒ Σ分子 ∝ nGT ⇒ total 与 nGT 无关 ⇒ 比=1。
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, golden_box_dfl_ratio_and_total_conservation) {
    Dose d1 = measure(kArmTaa, make_scene(1));
    Dose d5 = measure(kArmTaa, make_scene(5));
    Dose d7 = measure(kArmTaa, make_scene(7));
    DEBUG_EXPECT_TRUE(d1.ok && d5.ok && d7.ok);
    if (!(d1.ok && d5.ok && d7.ok)) return;
    print_dose("task_aligned", d1);
    print_dose("task_aligned", d5);
    // 单锚（GT0 锚 972）box/dfl 比值金标
    RunOut b1 = run_pass(kArmTaa, make_scene(1), Pass::Box);
    RunOut b5 = run_pass(kArmTaa, make_scene(5), Pass::Box);
    RunOut f1 = run_pass(kArmTaa, make_scene(1), Pass::Dfl);
    RunOut f5 = run_pass(kArmTaa, make_scene(5), Pass::Dfl);
    DEBUG_EXPECT_TRUE(b1.ok && b5.ok && f1.ok && f5.ok);
    if (b1.ok && b5.ok && f1.ok && f5.ok) {
        auto anchor_mass = [](const RunOut& r, size_t ai) {
            int s, h, w;
            anchor_coords(ai, s, h, w);
            double m = 0.0;
            for (int rr = 0; rr < kRegMax * 4; ++rr)
                m += std::fabs(r.grad.data()[reg_idx(s, h, w, rr)]);
            return m;
        };
        const double bx1 = anchor_mass(b1, 972);
        const double bx5 = anchor_mass(b5, 972);
        const double df1 = anchor_mass(f1, 972);
        const double df5 = anchor_mass(f5, 972);
        DEBUG_EXPECT_TRUE(bx1 > 0.0);   // 金标⑤ 前置：非零（pred≠GT ⇒ CIoU 链非驻点）
        DEBUG_EXPECT_TRUE(df1 > 0.0);
        DEBUG_EXPECT_FLOAT_EQ(safe_ratio(bx1, bx5), 5.0, 0.25);   // 金标⑤ 比=5
        DEBUG_EXPECT_FLOAT_EQ(safe_ratio(df1, df5), 5.0, 0.25);   // 金标⑥ 比=5
        std::printf("GOLD56 box_anchor nGT1=%.6e nGT5=%.6e ratio=%.4f | "
                    "dfl_anchor nGT1=%.6e nGT5=%.6e ratio=%.4f\n",
                    bx1, bx5, safe_ratio(bx1, bx5), df1, df5, safe_ratio(df1, df5));
    }
    // 金标⑧(box/dfl)：每图总质量守恒（规格=守恒 ⇒ 比≈1 ±5%）
    const double box_tot_ratio = safe_ratio(d1.box_total, d5.box_total);
    const double dfl_tot_ratio = safe_ratio(d1.dfl_total, d5.dfl_total);
    DEBUG_EXPECT_FLOAT_EQ(box_tot_ratio, 1.0, kFlatTol);
    DEBUG_EXPECT_FLOAT_EQ(dfl_tot_ratio, 1.0, kFlatTol);
    // 跨 GT 等质量（32 相位设计的直接检验）：per-GT box 均值离散 ≤2%
    double lo = d7.gt_box[0], hi = d7.gt_box[0], mean = 0.0;
    for (double v : d7.gt_box) { lo = std::min(lo, v); hi = std::max(hi, v); mean += v; }
    mean /= std::max(1, d7.ngt);
    DEBUG_EXPECT_TRUE(mean > 0.0);
    DEBUG_EXPECT_TRUE((hi - lo) <= 0.02 * mean);
    std::printf("GOLD8 box_total_ratio=%.4f dfl_total_ratio=%.4f gt_spread=%.2e\n",
                box_tot_ratio, dfl_tot_ratio, (hi - lo) / std::max(mean, 1e-30));
}

// ==============================================================================
// 剂量轴（臂② task_aligned 全轴）：nGT=1/2/3/5/7 DOSE 打印 + 曲线方向硬断
//   规格推导（先于测量写死）：
//     per-anchor box/dfl/cls_pos ∝ 1/wsum=1/(13nGT) ⇒ 比(1/5)=5（÷num_pos 是规格行为）；
//     per-image box/dfl/cls_pos total = Σ分子/wsum ⇒ 守恒 比=1；
//     per-image cls_neg total(缺省) = (8400−13n)·2σ/13n ⇒ 比 = 5.031194（金标⑧）。
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, dose_axis_task_aligned) {
    std::map<int, Dose> M;
    for (int n : {1, 2, 3, 5, 7}) {
        Dose d = measure(kArmTaa, make_scene(n));
        DEBUG_EXPECT_TRUE(d.ok);
        if (!d.ok) continue;
        M[n] = d;
        print_dose("task_aligned", d);
        // 金标① 全轴复核
        DEBUG_EXPECT_EQ(d.num_pos, 13 * n);
        DEBUG_EXPECT_FLOAT_EQ(d.wsum, 13.0 * n, 1e-3);
    }
    if (M.count(1) && M.count(5)) {
        const Dose& a = M[1];
        const Dose& b = M[5];
        // per-anchor 剂量（图级 total / 计数）
        const double pa_box1 = a.box_total / a.num_pos, pa_box5 = b.box_total / b.num_pos;
        const double pa_cls1 = a.cls_pos_total / a.num_pos, pa_cls5 = b.cls_pos_total / b.num_pos;
        const double pa_neg1 = a.cls_neg_mean, pa_neg5 = b.cls_neg_mean;
        // 图级总质量
        const double im_box = safe_ratio(a.box_total, b.box_total);
        const double im_cls_pos = safe_ratio(a.cls_pos_total, b.cls_pos_total);
        const double im_cls_neg = safe_ratio(a.cls_neg_total, b.cls_neg_total);
        // 宽松硬断（预期由规格推导写死：per-anchor 比=5、total 比=1）
        DEBUG_EXPECT_FLOAT_EQ(safe_ratio(pa_box1, pa_box5), 5.0, 0.25);
        DEBUG_EXPECT_FLOAT_EQ(safe_ratio(pa_cls1, pa_cls5), 5.0, 0.25);
        DEBUG_EXPECT_FLOAT_EQ(safe_ratio(pa_neg1, pa_neg5), 5.0, 0.25);
        DEBUG_EXPECT_FLOAT_EQ(im_box, 1.0, kFlatTol);
        DEBUG_EXPECT_FLOAT_EQ(im_cls_pos, 1.0, kFlatTol);
        // 金标⑧：cls_neg 图级总质量比 = 5.031194（±2%）
        DEBUG_EXPECT_FLOAT_EQ(im_cls_neg, kHandNegTotInvN, 0.02 * kHandNegTotInvN);
        std::printf("RATIO_LOSS arm=task_aligned per_anchor box=%.4f cls_pos=%.4f cls_neg=%.4f "
                    "per_image box=%.4f cls_pos=%.4f cls_neg=%.4f(hand %.6f)\n",
                    safe_ratio(pa_box1, pa_box5), safe_ratio(pa_cls1, pa_cls5),
                    safe_ratio(pa_neg1, pa_neg5), im_box, im_cls_pos, im_cls_neg,
                    kHandNegTotInvN);
        std::printf("VERDICT_LOSS arm=task_aligned metric=box per_anchor_dose=%s "
                    "per_image_total=%s culprit_key=wsum note=spec-consistent\n",
                    classify_dose(safe_ratio(pa_box1, pa_box5)), classify_dose(im_box));
        std::printf("VERDICT_LOSS arm=task_aligned metric=cls_pos per_anchor_dose=%s "
                    "per_image_total=%s culprit_key=pos_cls_denom(default=max(num_pos,1)) "
                    "note=spec-consistent\n",
                    classify_dose(safe_ratio(pa_cls1, pa_cls5)), classify_dose(im_cls_pos));
        std::printf("VERDICT_LOSS arm=task_aligned metric=cls_neg per_anchor_dose=%s "
                    "per_image_total=%s culprit_key=neg_cls_denom(dynamic=max(num_pos,1)) "
                    "note=spec-consistent\n",
                    classify_dose(safe_ratio(pa_neg1, pa_neg5)), classify_dose(im_cls_neg));
    }
}

// ==============================================================================
// 剂量轴（臂① 默认 cqglw_taa）：DOSE 打印 + 结构断言（无状态等键平局 ⇒ 不做比值硬断）
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, dose_axis_default_cqglw) {
    for (int n : {1, 2, 3, 5, 7}) {
        Dose d = measure(kArmCqglw, make_scene(n));
        DEBUG_EXPECT_TRUE(d.ok);
        if (!d.ok) continue;
        print_dose("cqglw", d);
        DEBUG_EXPECT_EQ(d.num_pos, 13 * n);      // 阶段A 满候选 topk
        DEBUG_EXPECT_TRUE(d.wsum > 0.0f && d.wsum <= 13.0f * n + 1e-3f);  // w_geo ∈ (0,1]
        DEBUG_EXPECT_TRUE(d.box_total > 0.0);
    }
}

// ==============================================================================
// 配置 A/B：臂③ cls_loss_on_negatives=false（负锚恒 0 + 正锚不受开关影响）
//        臂④ neg_cls_denom=0（per-anchor 负锚剂量 FLAT + 图级守恒 ≈1.006239）
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, dose_ab_noneg_and_neg0) {
    // —— 臂③ noneg ——
    Scene s3 = make_scene(3);
    RunOut rn = run_pass(kArmNoneg, s3, Pass::Cls);
    RunOut rt = run_pass(kArmTaa, s3, Pass::Cls);
    DEBUG_EXPECT_TRUE(rn.ok && rt.ok && rn.has_probe && rt.has_probe);
    if (rn.ok && rt.ok && rn.has_probe && rt.has_probe) {
        // 金标⑨：负锚梯度恒 0（全负锚全通道扫描）
        double neg_max = 0.0;
        double pos_maxdiff = 0.0;
        for (size_t i = 0; i < static_cast<size_t>(kNa); ++i) {
            int s, h, w;
            anchor_coords(i, s, h, w);
            if (rn.probe.target_classes[i] < 0) {
                for (int c = 0; c < kNc; ++c)
                    neg_max = std::max(neg_max, std::fabs((double)rn.grad.data()[cls_idx(s, h, w, c)]));
            } else {
                // 金标⑩：正锚梯度与默认臂逐元素等（pos_cls_denom 缺省不随 neg 开关）
                for (int c = 0; c < kNc; ++c)
                    pos_maxdiff = std::max(pos_maxdiff,
                        std::fabs((double)rn.grad.data()[cls_idx(s, h, w, c)]
                                  - (double)rt.grad.data()[cls_idx(s, h, w, c)]));
            }
        }
        DEBUG_EXPECT_TRUE(neg_max == 0.0);   // 金标⑨：严格 0（零写入）
        DEBUG_EXPECT_FLOAT_EQ(pos_maxdiff, 0.0, 1e-6);
        std::printf("GOLD910 noneg neg_max=%.3e pos_maxdiff=%.3e\n", neg_max, pos_maxdiff);
    }
    // —— 臂③ noneg 剂量行（cls_neg 全轴恒 0 —— 负项关断的曲线形态）——
    Dose e1 = measure(kArmNoneg, make_scene(1));
    Dose e5 = measure(kArmNoneg, make_scene(5));
    DEBUG_EXPECT_TRUE(e1.ok && e5.ok);
    if (e1.ok && e5.ok) {
        print_dose("taa_noneg", e1);
        print_dose("taa_noneg", e5);
        DEBUG_EXPECT_TRUE(e1.cls_neg_total == 0.0 && e5.cls_neg_total == 0.0);
    }
    // —— 臂④ neg0 剂量曲线 ——
    Dose z1 = measure(kArmNeg0, make_scene(1));
    Dose z5 = measure(kArmNeg0, make_scene(5));
    DEBUG_EXPECT_TRUE(z1.ok && z5.ok);
    if (z1.ok && z5.ok) {
        print_dose("taa_neg0", z1);
        print_dose("taa_neg0", z5);
        // per-anchor 负锚剂量 FLAT（÷na 不随 nGT 变）—— 比=1 ±5%
        const double pa_neg = safe_ratio(z1.cls_neg_mean, z5.cls_neg_mean);
        DEBUG_EXPECT_FLOAT_EQ(pa_neg, 1.0, kFlatTol);
        // 图级负锚总质量 ≈ 守恒：金标⑧ (8400−13)/(8400−65)=1.006239（±0.5%）
        const double im_neg = safe_ratio(z1.cls_neg_total, z5.cls_neg_total);
        DEBUG_EXPECT_FLOAT_EQ(im_neg, kHandNegTotNa, 0.005);
        // box 侧不受 neg 键影响：per-anchor 仍 ∝1/nGT（分母 wsum）
        const double pa_box = safe_ratio(z1.box_total / z1.num_pos,
                                         z5.box_total / z5.num_pos);
        DEBUG_EXPECT_FLOAT_EQ(pa_box, 5.0, 0.25);
        std::printf("RATIO_LOSS arm=taa_neg0 per_anchor cls_neg=%.4f box=%.4f "
                    "per_image cls_neg=%.4f(hand %.6f)\n",
                    pa_neg, pa_box, im_neg, kHandNegTotNa);
        std::printf("VERDICT_LOSS arm=taa_neg0 metric=cls_neg per_anchor_dose=%s "
                    "per_image_total=%s culprit_key=neg_cls_denom(0=÷na=8400) "
                    "note=spec-consistent\n",
                    classify_dose(pa_neg), classify_dose(im_neg));
    }
}

// ==============================================================================
// 副场景：变尺寸 {192,160,96}px 剂量打印 + 结构断言
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, dose_varsize_scene) {
    Scene sc = make_var_scene();
    Dose d = measure(kArmTaa, sc);
    DEBUG_EXPECT_TRUE(d.ok);
    if (!d.ok) return;
    print_dose("task_aligned", d);
    // 三 GT 各 topk=13（96px 框 stride8 候选 144 ≥13）
    DEBUG_EXPECT_EQ(d.num_pos, 39);
    for (int j = 0; j < d.ngt; ++j) DEBUG_EXPECT_EQ(d.gt_cnt[j], 13);
    DEBUG_EXPECT_TRUE(d.box_total > 0.0);
}

// ==============================================================================
// VERDICT 汇总：A/B 对比定位随 nGT 缩放的分母（culprit 由实测曲线方向数据驱动得出）
//   必读格式：VERDICT_LOSS per_anchor_dose=.. per_image_total=.. culprit_key=..
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, verdict_culprit_key) {
    Dose t1 = measure(kArmTaa, make_scene(1));
    Dose t5 = measure(kArmTaa, make_scene(5));
    Dose n1 = measure(kArmNeg0, make_scene(1));
    Dose n5 = measure(kArmNeg0, make_scene(5));
    DEBUG_EXPECT_TRUE(t1.ok && t5.ok && n1.ok && n5.ok);
    if (!(t1.ok && t5.ok && n1.ok && n5.ok)) return;
    // 曲线方向（r = 剂量(nGT1)/剂量(nGT5)）
    const double r_box_pa  = safe_ratio(t1.box_total / t1.num_pos,  t5.box_total / t5.num_pos);
    const double r_box_im  = safe_ratio(t1.box_total, t5.box_total);
    const double r_cpos_pa = safe_ratio(t1.cls_pos_total / t1.num_pos,
                                        t5.cls_pos_total / t5.num_pos);
    const double r_cpos_im = safe_ratio(t1.cls_pos_total, t5.cls_pos_total);
    const double r_cneg_pa = safe_ratio(t1.cls_neg_mean, t5.cls_neg_mean);
    const double r_cneg_im = safe_ratio(t1.cls_neg_total, t5.cls_neg_total);
    const double r_cneg0_pa = safe_ratio(n1.cls_neg_mean, n5.cls_neg_mean);
    const double r_cneg0_im = safe_ratio(n1.cls_neg_total, n5.cls_neg_total);
    // 两条宽松硬断（简报口径：per-anchor 均值比 ∈ 预期 ±5%）
    DEBUG_EXPECT_FLOAT_EQ(r_cneg_pa, 5.0, 0.25);    // 缺省 ÷max(num_pos,1) → 1/nGT
    DEBUG_EXPECT_FLOAT_EQ(r_cneg0_pa, 1.0, kFlatTol); // ÷na → FLAT
    // culprit 定位（数据驱动）：唯一在 A/B 间翻转曲线方向的键
    const bool flip = (std::string(classify_dose(r_cneg_pa)) == "1/nGT" &&
                       std::string(classify_dose(r_cneg0_pa)) == "FLAT");
    const char* culprit_neg = flip ? "neg_cls_denom" : "undetermined(见各行曲线)";
    std::printf("VERDICT_LOSS arm=task_aligned metric=box per_anchor_dose=%s "
                "per_image_total=%s culprit_key=wsum r_pa=%.4f r_im=%.4f\n",
                classify_dose(r_box_pa), classify_dose(r_box_im), r_box_pa, r_box_im);
    std::printf("VERDICT_LOSS arm=task_aligned metric=cls_pos per_anchor_dose=%s "
                "per_image_total=%s culprit_key=pos_cls_denom r_pa=%.4f r_im=%.4f\n",
                classify_dose(r_cpos_pa), classify_dose(r_cpos_im), r_cpos_pa, r_cpos_im);
    std::printf("VERDICT_LOSS arm=task_aligned metric=cls_neg per_anchor_dose=%s "
                "per_image_total=%s culprit_key=neg_cls_denom(dynamic) r_pa=%.4f r_im=%.4f\n",
                classify_dose(r_cneg_pa), classify_dose(r_cneg_im), r_cneg_pa, r_cneg_im);
    std::printf("VERDICT_LOSS arm=taa_neg0 metric=cls_neg per_anchor_dose=%s "
                "per_image_total=%s culprit_key=%s r_pa=%.4f r_im=%.4f\n",
                classify_dose(r_cneg0_pa), classify_dose(r_cneg0_im), culprit_neg,
                r_cneg0_pa, r_cneg0_im);
    // 规格一致性结论行（测量=规格预期 ⇒ 无「loss 归一与规格不符」）
    std::printf("VERDICT_LOSS summary spec_consistent=%s scaling_denoms=wsum,pos_cls_denom,"
                "neg_cls_denom(dynamic) flat_key=neg_cls_denom(0=÷na)\n",
                (flip && std::fabs(r_box_pa - 5.0) <= kInvTol &&
                 std::fabs(r_box_im - 1.0) <= kFlatTol) ? "yes" : "NO(见上,需停报)");
    DEBUG_EXPECT_TRUE(flip);   // A/B 定罪键必须成立，否则上方 NO 触发上报
}

// ==============================================================================
// 批臂（batch）分析性重标：混批 nGT=1/2/5/7 + 三档批分母候选 → 金标⑪–⑰
// 【置顶硬约束（原文）】任何「只读预跑收集 Σ」方案都是错的——CQGLW 状态（ema/last_neg_max_/q_ema）随 assign 顺序推进，浅拷贝预跑会让全批样本面对批前状态 ⇒ 魔改分配器语义被破坏。唯一合法路径 = 两遍真实 assign（pass1 compute 收集 Σ + pass2 gradient 消费多槽缓存）。本测试**不实现**该机制（多槽缓存是阶段①的 src 改动），只做**分析性概念验证**：用现有单样本实测梯度按批分母公式重标，定量证明「批级共享分母消灭批内相对剥夺」并给出阶段①的验收金标。
//
// 手算推导（金标⑪核心，先于测量写死）：
//   实测私有分母每锚梯度 g_a = num_a/d_i（分子 num_a 只依赖 pred×GT 相对几何，
//   分母 d_i=13nGT_i 是样本私有的）；重标 g'_a = g_a×(d_i/D) = num_a/D —— d_i 完全
//   消去、结果与样本 i 无关。make_scene 全 32 相位 ⇒ 同几何锚 num_a 跨样本逐位全等
//   （GT0 正锚集跨 nGT 不变，金标①已锁）⇒ 同 D 下 nGT=1 与 nGT=7 样本每锚
//   box/cls_pos 重标梯度（均值口径）严格相等，比 = 1（容差 1e-5 相对）。
//   反向（金标⑯）：私有分母臂现状均值 ḡ = m̄/13n ⇒ 比(nGT1/nGT7) = 91/13 = 7。
//   官方共享（金标⑰）：图级分子守恒（金标⑧）× d 比(91/13) ⇒ 总贡献比 = 7。
//
// D 候选选型（官方 target_scores_sum 等价物，详见文件头「批臂」节）：
//   D_w=Σwsum_i（box/dfl 批级 Σwsum 结构候选）、D_t=Σ(soft×w)（官方
//   target_scores_sum 等价物，cls_pos/官方 cls 共用）、D_neg（官方 cls 分子含
//   全负锚 ÷ 同一 D_t，与缺省÷num_pos、÷na 两档对比）。
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, batch_arm_renorm_analysis) {
    // ─── 1. 混批构造：dose_axis 既有场景 nGT=1/2/5/7 各一（几何/输入逐位同构可比）───
    //     逐样本走现有 DOSE_LOSS 管线（measure=三 pass fresh 实例）拿实测私有分母梯度
    const int batch_n[4] = {1, 2, 5, 7};
    struct BSmp {
        int n = 0;
        Dose dose;                 // 实测私有分母剂量（kArmTaa，现有 measure 复用）
        double d_priv = 0.0;       // 私有分母 = wsum = num_pos = neg_denom = 13n（w≡1 三者同值）
        double soft_sum = 0.0;     // Σ(soft×w) 正锚和（D_t 的样本分项，探口读出）
        double box_pa = 0.0;       // 实测私有 per-anchor box 均值（图级 total/num_pos）
        double cls_pa = 0.0;       // 实测私有 per-anchor cls_pos 均值
        double neg_mean = 0.0;     // 缺省臂负锚每锚两通道和均值（÷13n）
        double neg_mean_na = 0.0;  // neg0 臂负锚均值（÷na=8400，对照档）
        double neg_num = 0.0;      // 负锚分子重构 = neg_mean×d_priv（金标⑫手算 2σ(z0)）
    };
    std::vector<BSmp> S(4);
    for (int k = 0; k < 4; ++k) {
        BSmp& s = S[k];
        s.n = batch_n[k];
        const Scene sc = make_scene(s.n);
        s.dose = measure(kArmTaa, sc);            // 三 pass（Box/Cls/Dfl）fresh 实例
        const Dose dn = measure(kArmNeg0, sc);    // ÷na 档对照
        const RunOut rp = run_pass(kArmTaa, sc, Pass::Cls);   // 探口取 soft_sum
        DEBUG_EXPECT_TRUE(s.dose.ok && dn.ok && rp.ok && rp.has_probe);
        if (!s.dose.ok || !dn.ok || !rp.ok || !rp.has_probe) return;
        s.d_priv = s.dose.wsum;
        s.box_pa = s.dose.box_total / s.dose.num_pos;
        s.cls_pa = s.dose.cls_pos_total / s.dose.num_pos;
        s.neg_mean = s.dose.cls_neg_mean;
        s.neg_mean_na = dn.cls_neg_mean;
        s.neg_num = s.neg_mean * s.d_priv;         // 分子重构（私有分母还原）
        for (size_t i = 0; i < rp.probe.target_scores.size(); ++i)
            if (rp.probe.target_classes[i] >= 0)
                s.soft_sum += rp.probe.target_scores[i] * probe_w(rp.probe, i); // t=soft×w
        // 金标① 复核（批内每样本 topk=13 ⇒ d_priv=13n；与既有曲线同构造）
        DEBUG_EXPECT_EQ(s.dose.num_pos, 13 * s.n);
        DEBUG_EXPECT_FLOAT_EQ(s.d_priv, 13.0 * s.n, 1e-4);
    }

    // ─── 2. 三档批分母候选（手算先于测量写死）───
    // 金标⑬：D_w = Σwsum = 13×(1+2+5+7) = 195
    double D_w = 0.0;
    for (const auto& s : S) D_w += s.d_priv;
    DEBUG_EXPECT_FLOAT_EQ(D_w, 195.0, 1e-3);
    // 金标⑭：D_t = Σ soft_sum = 15×S_gt；S_gt 手算（每 GT top13 IoU 多重集）：
    //   rank1 s8(±4,±4)×4 (iouA) + rank2 s16(±8,±8)×4 (iouD=0.849117) +
    //   rank3 s8(±4,±12)/(±12,±4) 八锚只占余 5 席 (iouB，topk=13 截断)；
    //   soft(iou)=iou^6/iouA^5（score^α 与 eps≈1e-9 相消，iouA=max 即金标④ 已验证的
    //   best 锚 soft=iouA）；15 = 1+2+5+7 个 GT 全等
    const double s_gt_hand =
        (4.0 * std::pow(kHandBestIou, 6.0) +
         4.0 * std::pow(kHandIouD, 6.0) +
         5.0 * std::pow(kHandIouB, 6.0)) / std::pow(kHandBestIou, 5.0);
    const double D_t_hand = 15.0 * s_gt_hand;
    double D_t = 0.0;
    for (const auto& s : S) D_t += s.soft_sum;
    DEBUG_EXPECT_FLOAT_EQ(D_t, D_t_hand, 1e-3 * D_t_hand);
    for (const auto& s : S)   // 分样本复核 soft_sum = n×S_gt
        DEBUG_EXPECT_FLOAT_EQ(s.soft_sum, s.n * s_gt_hand, 1e-3 * s.n * s_gt_hand);

    // ─── 3. 批分母候选重标（纯算术，逐样本逐分项）+ DOSE_BATCH 打印 ───
    //   g'_i = g_i×(d_i/D)：每锚同因子 ⇒ 均值与总质量吃同一因子（线性）
    const double cands[2] = {D_w, D_t};
    for (int ci = 0; ci < 2; ++ci) {
        const double D = cands[ci];
        for (int k = 0; k < 4; ++k) {
            const BSmp& s = S[k];
            const double f = s.d_priv / D;
            const double box_ren = s.box_pa * f;
            const double cls_ren = s.cls_pa * f;
            const double neg_ren = s.neg_mean * f;
            std::printf("DOSE_BATCH sample=%d nGT=%d d_priv=%.3f D=%.6f "
                        "|grad|_box_orig=%.6e |grad|_box_renorm=%.6e "
                        "|grad|_cls_pos_renorm=%.6e |grad|_cls_neg_renorm=%.6e\n",
                        k, s.n, s.d_priv, D, s.box_pa, box_ren, cls_ren, neg_ren);
            // 金标⑮：图级总质量比 = d_i/D —— per-GT 分解独立重标求和 / 图级原总质量，
            //   手算 D_w 档 = 13n/195、D_t 档 = 13n/D_t_hand（独立于测量的 D）
            const Dose& d = s.dose;
            double gt_box_sum = 0.0, gt_cls_sum = 0.0;
            for (int j = 0; j < d.ngt; ++j) {
                gt_box_sum += d.gt_box[j] * d.gt_cnt[j];
                gt_cls_sum += d.gt_cls_pos[j] * d.gt_cnt[j];
            }
            const double r_box = (gt_box_sum * f) / d.box_total;
            const double r_cls = (gt_cls_sum * f) / d.cls_pos_total;
            const double hand_w = (13.0 * s.n) / 195.0;
            const double hand_t = (13.0 * s.n) / D_t_hand;
            if (ci == 0) {
                DEBUG_EXPECT_FLOAT_EQ(r_box, hand_w, 1e-5 * hand_w);
                DEBUG_EXPECT_FLOAT_EQ(r_cls, hand_w, 1e-5 * hand_w);
            } else {
                DEBUG_EXPECT_FLOAT_EQ(r_box, hand_t, 1e-3 * hand_t);
                DEBUG_EXPECT_FLOAT_EQ(r_cls, hand_t, 1e-3 * hand_t);
            }
        }
    }

    // 重标查询：每样本 [box, cls_pos, cls_neg] 的 per-anchor 均值 × (d_i/D)
    auto renorm = [](const BSmp& s, double D) {
        const double f = s.d_priv / D;
        return std::array<double, 3>{s.box_pa * f, s.cls_pa * f, s.neg_mean * f};
    };

    // ─── 4. 金标⑪⑫：混批平坦性（核心）+ 负锚压制分子手算 ───
    //   推导见用例头：g'_a = num_a/D 与样本无关 ⇒ 比 = 1 ± 1e-5（相对）
    for (int ci = 0; ci < 2; ++ci) {
        const double D = cands[ci];
        const auto r1 = renorm(S[0], D);
        const auto r7 = renorm(S[3], D);
        const double rb = safe_ratio(r1[0], r7[0]);
        const double rc = safe_ratio(r1[1], r7[1]);
        const double rn = safe_ratio(r1[2], r7[2]);
        DEBUG_EXPECT_FLOAT_EQ(rb, 1.0, kBatchFlatTol);   // 金标⑪ box 平坦
        DEBUG_EXPECT_FLOAT_EQ(rc, 1.0, kBatchFlatTol);   // 金标⑪ cls_pos 平坦
        DEBUG_EXPECT_FLOAT_EQ(rn, 1.0, kBatchFlatTol);   // 金标⑫ 负锚压制相等（分子同构）
        std::printf("GOLD1112 cand=%s r_box_1v7=%.8f r_cls_1v7=%.8f r_neg_1v7=%.8f\n",
                    ci == 0 ? "D_w" : "D_t", rb, rc, rn);
    }
    for (const auto& s : S)   // 金标⑫ 分子手算：两通道和 = 2σ(z0)（w_neg=1）
        DEBUG_EXPECT_FLOAT_EQ(s.neg_num, 2.0 * sigma_z0(), 1e-5);

    // ─── 5. 金标⑯：反向区分力 —— 私有分母臂（现状）混批不平，比 = nGT 比 = 7 ───
    {
        const double r_box = safe_ratio(S[0].box_pa, S[3].box_pa);
        const double r_cls = safe_ratio(S[0].cls_pa, S[3].cls_pa);
        const double r_neg = safe_ratio(S[0].neg_mean, S[3].neg_mean);
        DEBUG_EXPECT_FLOAT_EQ(r_box, 7.0, kBatchRevTol);   // 91/13（分母 13 vs 91）
        DEBUG_EXPECT_FLOAT_EQ(r_cls, 7.0, kBatchRevTol);
        DEBUG_EXPECT_FLOAT_EQ(r_neg, 7.0, kBatchRevTol);
        std::printf("GOLD16 private_mixed r_box_1v7=%.4f r_cls_1v7=%.4f "
                    "r_neg_1v7=%.4f(exp 7)\n", r_box, r_cls, r_neg);
    }

    // ─── 6. 金标⑰：官方共享分母结构 —— 总梯度贡献比 = 7（分子∝正锚数、分母共享）───
    //   box 图级分子守恒（金标⑧）⇒ 总'比 = (tot7/tot1)×(d7/d1) ≈ 91/13 = 7
    {
        const double m1 = S[0].dose.box_total * (S[0].d_priv / D_t);
        const double m7 = S[3].dose.box_total * (S[3].d_priv / D_t);
        DEBUG_EXPECT_TRUE(m7 > m1);
        DEBUG_EXPECT_FLOAT_EQ(safe_ratio(m7, m1), 7.0, kBatchRevTol);
        std::printf("GOLD17 sharedD_box_total nGT1=%.6e nGT7=%.6e ratio=%.4f(exp 7)\n",
                    m1, m7, safe_ratio(m7, m1));
    }

    // ─── 7. VERDICT_BATCH 三档候选（阈值 = kBatchFlatTol / kBatchRevTol，常量处有注释）───
    //   culprit_confirmed = 共享 D 平坦(FLAT) 且私有分母不平(NOT)
    //   ⇒「批级共享分母消灭批内相对剥夺」成立（阶段① denom_scope=batch 验收目标）
    const double priv_box = safe_ratio(S[0].box_pa, S[3].box_pa);
    const bool priv_not_flat =
        std::fabs(priv_box - 1.0) > kBatchFlatTol &&
        std::fabs(priv_box - 7.0) <= kBatchRevTol;
    for (int ci = 0; ci < 2; ++ci) {
        const double D = cands[ci];
        const auto r1 = renorm(S[0], D);
        const auto r7 = renorm(S[3], D);
        const double rb = safe_ratio(r1[0], r7[0]);
        const double rc = safe_ratio(r1[1], r7[1]);
        const double rn = safe_ratio(r1[2], r7[2]);
        const bool flat = std::fabs(rb - 1.0) <= kBatchFlatTol &&
                          std::fabs(rc - 1.0) <= kBatchFlatTol;
        const bool neg_flat = std::fabs(rn - 1.0) <= kBatchFlatTol;
        const bool culprit = flat && neg_flat && priv_not_flat;
        DEBUG_EXPECT_TRUE(culprit);   // VERDICT 必须 yes，否则停报
        std::printf("VERDICT_BATCH cand=%s per_anchor_mixed=%s per_image_neg=%s "
                    "culprit_confirmed=%s r_box_1v7=%.6f r_cls_1v7=%.6f "
                    "r_neg_1v7=%.6f private_ratio=%.4f\n",
                    ci == 0 ? "D_w" : "D_t",
                    flat ? "FLAT" : "NOT", neg_flat ? "FLAT" : "NOT",
                    culprit ? "yes" : "no", rb, rc, rn, priv_box);
    }
    // D_neg：官方 cls 分子结构（全负锚 ÷ 同一 D_t）vs 缺省÷num_pos、÷na 两档对比
    {
        const double rn = safe_ratio(S[0].neg_mean * (S[0].d_priv / D_t),
                                     S[3].neg_mean * (S[3].d_priv / D_t));
        const bool neg_flat = std::fabs(rn - 1.0) <= kBatchFlatTol;
        const bool num_ok = std::fabs(S[0].neg_num - 2.0 * sigma_z0()) <= 1e-5;
        const bool culprit = neg_flat && num_ok;
        DEBUG_EXPECT_TRUE(culprit);
        std::printf("VERDICT_BATCH cand=D_neg per_anchor_mixed=%s per_image_neg=%s "
                    "culprit_confirmed=%s neg_official=%.6e neg_default_n1=%.6e "
                    "neg_default_n7=%.6e neg_na=%.6e num_hand=%.6f\n",
                    neg_flat ? "FLAT" : "NOT", neg_flat ? "FLAT" : "NOT",
                    culprit ? "yes" : "no",
                    S[0].neg_mean * (S[0].d_priv / D_t), S[0].neg_mean,
                    S[3].neg_mean, S[0].neg_mean_na, 2.0 * sigma_z0());
    }
}

// ==============================================================================
// 批臂真两遍（batch_arm_real）：denom_scope="batch" 新 API 端到端 —— 对拍阶段③分析金标
// 【置顶硬约束（原文）】任何「只读预跑收集 Σ」方案都是错的——CQGLW 状态（ema/last_neg_max_/q_ema）
// 随 assign 顺序推进，浅拷贝预跑会让全批样本面对批前状态 ⇒ 魔改分配器语义被破坏。唯一合法
// 路径 = 两遍真实 assign：pass1 compute 收集 Σ + pass2 gradient 消费多槽缓存。
// 构造与 batch_arm_renorm_analysis 同混批 nGT=1/2/5/7；走新 API 真两遍：
//   begin_batch_denoms → pass1 逐样本 compute（真实 assign 写槽 + 自动累加 Σ）
//   → set_batch_denom_ready → pass2 逐样本 gradient（键匹配消费槽 + 消费批分母）。
// 三权重隔离（Box/Cls/Dfl 各 fresh 实例）与 measure 同款。实现消费的批分母 =
//   box/dfl ÷ Σwsum、cls 缺省 ÷ Σmax(num_pos,1)（本构造 w≡1 ⇒ 两 Σ 同值 195）；
//   官方 Σsoft×w（D_t）为校准候选不消费，仅对拍金标⑭。
// 金标对拍（全部来自阶段③分析金标，先于测量写死）：
//   ⑪ 共享 D ⇒ per-anchor box/cls_pos 跨样本比 = 1（±kBatchFlatTol）
//   ⑫ 负锚压制相等比 = 1 + 远端负锚绝对值 = σ(z0)/195
//   ⑬ D_w = Σwsum = 13×(1+2+5+7) = 195（= 实现消费的 box/dfl 批分母；cls Σnpos 同值）
//   ⑭ D_t = 15×S_gt（Σsoft×w 探口重算，与分析侧同式）
//   ⑯ 私有对照（sample 口径 measure 复测）= 7.0（±kBatchRevTol）
//   assign 节拍：pass1 后 = nb = 4、pass2 后仍 = 4（每样本恰 1 次，pass2 零新增）
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_mgd_fixture, batch_arm_real) {
    const int batch_n[4] = {1, 2, 5, 7};

    // ─── 真两遍运行（kArmTaa + denom_scope="batch"，三权重隔离逐 pass fresh 实例）───
    struct BatchReal {
        bool ok = false;
        std::vector<Tensor> grads;            // 按批内样本序（pass2 消费槽后的批分母梯度）
        std::vector<AssignerResult> probes;   // pass1 各 compute 后探口拷贝（last_train_assign）
        int assigns_pass1 = 0;                // pass1 结束时 assign_invoke_count
        int assigns_done = 0;                 // pass2 结束时 assign_invoke_count
        float d_w = 0.0f;                     // batch_wsum_sum（金标⑬ 消费口径）
        float d_np = 0.0f;                    // batch_num_pos_sum（cls 批分母）
    };
    auto run_batch_real = [&](Pass pass) {
        BatchReal out;
        Yolov8Loss loss;
        auto pm = make_params(kArmTaa, pass);
        pm["denom_scope"] = std::string("batch");   // 新白名单键（非法值拒收保 sample 不触发）
        if (!loss.setup(pm).ok()) return out;
        const Tensor& pred = base_pred();
        std::vector<Tensor> tgts;
        for (int n : batch_n) tgts.push_back(make_target(make_scene(n)));
        loss.begin_batch_denoms();
        for (size_t s = 0; s < tgts.size(); ++s) {
            auto cr = loss.compute(pred, tgts[s]);
            if (!cr.ok()) return out;
            const AssignerResult* pp = loss.last_train_assign();
            if (!pp) return out;
            out.probes.push_back(*pp);
        }
        out.assigns_pass1 = static_cast<int>(loss.assign_invoke_count());
        out.d_w = loss.batch_wsum_sum();
        out.d_np = loss.batch_num_pos_sum();
        loss.set_batch_denom_ready();
        for (size_t s = 0; s < tgts.size(); ++s) {
            auto gr = loss.gradient(pred, tgts[s]);
            if (!gr.ok()) return out;
            out.grads.push_back(gr.value());
        }
        out.assigns_done = static_cast<int>(loss.assign_invoke_count());
        out.ok = true;
        return out;
    };

    BatchReal rb = run_batch_real(Pass::Box);
    BatchReal rc = run_batch_real(Pass::Cls);
    BatchReal rd = run_batch_real(Pass::Dfl);
    DEBUG_EXPECT_TRUE(rb.ok && rc.ok && rd.ok);
    if (!(rb.ok && rc.ok && rd.ok)) return;

    // ─── 分配跨三 pass 一致 + 金标① 复核（权重不进分配器，与 measure 互检同款）───
    for (int s = 0; s < 4; ++s) {
        DEBUG_EXPECT_EQ(rb.probes[s].num_pos, 13 * batch_n[s]);
        DEBUG_EXPECT_TRUE(rb.probes[s].target_gt_inds == rc.probes[s].target_gt_inds);
        DEBUG_EXPECT_TRUE(rb.probes[s].target_gt_inds == rd.probes[s].target_gt_inds);
        DEBUG_EXPECT_TRUE(rb.probes[s].target_classes == rc.probes[s].target_classes);
    }

    // ─── assign 节拍：pass1 每样本恰 1 次（写槽），pass2 键消费零新增 ───
    DEBUG_EXPECT_EQ(rb.assigns_pass1, 4);
    DEBUG_EXPECT_EQ(rb.assigns_done, 4);
    DEBUG_EXPECT_EQ(rc.assigns_pass1, 4);
    DEBUG_EXPECT_EQ(rc.assigns_done, 4);
    DEBUG_EXPECT_EQ(rd.assigns_pass1, 4);
    DEBUG_EXPECT_EQ(rd.assigns_done, 4);

    // ─── 金标⑬：D_w = Σwsum = 195（实现消费的 box/dfl 批分母）───
    DEBUG_EXPECT_FLOAT_EQ(rb.d_w, 195.0f, 1e-3);
    // cls 批分母 Σmax(num_pos,1) = 195（w≡1 ⇒ Σwsum 与 Σnpos 同值；消费口径对拍）
    DEBUG_EXPECT_FLOAT_EQ(rc.d_np, 195.0f, 1e-3);
    DEBUG_EXPECT_FLOAT_EQ(rd.d_np, 195.0f, 1e-3);

    // ─── 金标⑭：D_t = Σ soft×w = 15×S_gt（官方 target_scores_sum 等价物，校准候选不消费；
    //     与 batch_arm_renorm_analysis 同式重算，探口 = pass1 分配结果）───
    const double s_gt_hand =
        (4.0 * std::pow(kHandBestIou, 6.0) +
         4.0 * std::pow(kHandIouD, 6.0) +
         5.0 * std::pow(kHandIouB, 6.0)) / std::pow(kHandBestIou, 5.0);
    double D_t = 0.0;
    for (int s = 0; s < 4; ++s) {
        const AssignerResult& P = rc.probes[s];
        for (size_t i = 0; i < P.target_scores.size(); ++i)
            if (P.target_classes[i] >= 0)
                D_t += P.target_scores[i] * probe_w(P, i);
    }
    DEBUG_EXPECT_FLOAT_EQ(D_t, 15.0 * s_gt_hand, 1e-3 * 15.0 * s_gt_hand);

    // ─── 批臂剂量计量（与 Dose 同口径：正锚三链 per-anchor 均值 + 负锚两通道和均值）───
    struct BatchDose {
        double box_pa = 0, cls_pa = 0, neg_mean = 0;
        double box_972 = 0;      // GT0 best 锚（单锚跨样本对拍）
        double cls_972 = 0;      // 同锚 gt 类通道
        double neg_6399 = 0;     // 远端负锚通道0（绝对值金标 σ/D）
    };
    auto measure_batch = [&](const BatchReal& b_box, const BatchReal& b_cls,
                             const AssignerResult& P, size_t sample_idx) {
        // sample_idx = 批内样本下标：梯度张量按 pass2 样本序取（勿混用——探口 P 与
        // 梯度必须同一样本，否则把 nGT7 探口套在 nGT0 梯度上读会得到 91/13 零填充假比）
        BatchDose d;
        double box_sum = 0, cls_sum = 0, neg_sum = 0;
        int np = 0, nn = 0;
        for (size_t i = 0; i < static_cast<size_t>(kNa); ++i) {
            const int ct = (i < P.target_classes.size()) ? P.target_classes[i] : -1;
            int s, h, w;
            anchor_coords(i, s, h, w);
            if (ct >= 0) {
                double m = 0.0;
                for (int rr = 0; rr < kRegMax * 4; ++rr)
                    m += std::fabs(b_box.grads[sample_idx].data()[reg_idx(s, h, w, rr)]);
                box_sum += m;
                cls_sum += std::fabs(b_cls.grads[sample_idx].data()[cls_idx(s, h, w, ct)]);
                ++np;
            } else {
                double cs = 0.0;
                for (int c = 0; c < kNc; ++c)
                    cs += std::fabs(b_cls.grads[sample_idx].data()[cls_idx(s, h, w, c)]);
                neg_sum += cs;
                ++nn;
            }
        }
        d.box_pa = np > 0 ? box_sum / np : 0.0;
        d.cls_pa = np > 0 ? cls_sum / np : 0.0;
        d.neg_mean = nn > 0 ? neg_sum / nn : 0.0;
        {   // 单锚 spot：GT0 best（972）在全部主场景存在且为正（金标①）
            int s, h, w;
            anchor_coords(972, s, h, w);
            for (int rr = 0; rr < kRegMax * 4; ++rr)
                d.box_972 += std::fabs(b_box.grads[sample_idx].data()[reg_idx(s, h, w, rr)]);
            d.cls_972 = std::fabs(b_cls.grads[sample_idx].data()[cls_idx(s, h, w, 0)]);
        }
        {   // 远端负锚 6399 通道0（全部主场景恒负）
            int s, h, w;
            anchor_coords(6399, s, h, w);
            d.neg_6399 = std::fabs(b_cls.grads[sample_idx].data()[cls_idx(s, h, w, 0)]);
        }
        return d;
    };
    const BatchDose br1 = measure_batch(rb, rc, rb.probes[0], 0);   // nGT=1 样本
    const BatchDose br7 = measure_batch(rb, rc, rb.probes[3], 3);   // nGT=7 样本
    const BatchDose bc1 = br1;   // cls/neg 侧同测（b_cls = rc），box 侧只看 br*
    const BatchDose bc7 = br7;

    // ─── 金标⑪：共享 D ⇒ per-anchor box/cls_pos 跨样本比 = 1（±kBatchFlatTol）───
    const double r_box_flat = safe_ratio(br1.box_pa, br7.box_pa);
    const double r_cls_flat = safe_ratio(bc1.cls_pa, bc7.cls_pa);
    DEBUG_EXPECT_FLOAT_EQ(r_box_flat, 1.0, kBatchFlatTol);
    DEBUG_EXPECT_FLOAT_EQ(r_cls_flat, 1.0, kBatchFlatTol);
    // 单锚 spot 同平坦（GT0 锚分子跨样本逐位同、分母同批共享）
    DEBUG_EXPECT_FLOAT_EQ(safe_ratio(br1.box_972, br7.box_972), 1.0, kBatchFlatTol);
    DEBUG_EXPECT_FLOAT_EQ(safe_ratio(bc1.cls_972, bc7.cls_972), 1.0, kBatchFlatTol);

    // ─── 金标⑫：负锚压制相等 + 远端负锚绝对值 = σ(z0)/D = σ(z0)/195 ───
    const double r_neg_flat = safe_ratio(bc1.neg_mean, bc7.neg_mean);
    DEBUG_EXPECT_FLOAT_EQ(r_neg_flat, 1.0, kBatchFlatTol);
    DEBUG_EXPECT_FLOAT_EQ(bc1.neg_6399, sigma_z0() / 195.0, 1e-6);
    DEBUG_EXPECT_FLOAT_EQ(bc7.neg_6399, sigma_z0() / 195.0, 1e-6);

    // ─── 金标⑯：私有对照（sample 口径 measure 复测，与分析侧同构造）= 7.0 ───
    const Dose p1 = measure(kArmTaa, make_scene(1));
    const Dose p7 = measure(kArmTaa, make_scene(7));
    DEBUG_EXPECT_TRUE(p1.ok && p7.ok);
    if (p1.ok && p7.ok) {
        const double r_priv_box = safe_ratio(p1.box_total / p1.num_pos,
                                             p7.box_total / p7.num_pos);
        const double r_priv_cls = safe_ratio(p1.cls_pos_total / p1.num_pos,
                                             p7.cls_pos_total / p7.num_pos);
        const double r_priv_neg = safe_ratio(p1.cls_neg_mean, p7.cls_neg_mean);
        DEBUG_EXPECT_FLOAT_EQ(r_priv_box, 7.0, kBatchRevTol);
        DEBUG_EXPECT_FLOAT_EQ(r_priv_cls, 7.0, kBatchRevTol);
        DEBUG_EXPECT_FLOAT_EQ(r_priv_neg, 7.0, kBatchRevTol);
        // ── 与分析重标恒等式对拍（⑮/⑪ 的实现侧交叉验证）：
        //    batch 分量 == 私有分量 ×(d_i/D)，d_i=13n、D=195 ──
        for (const Dose* pd : {&p1, &p7}) {
            const double f = (13.0 * pd->ngt) / 195.0;
            const double exp_box = (pd->box_total / pd->num_pos) * f;
            const double exp_cls = (pd->cls_pos_total / pd->num_pos) * f;
            const double exp_neg = pd->cls_neg_mean * f;
            const double act_box = (pd->ngt == 1) ? br1.box_pa : br7.box_pa;
            const double act_cls = (pd->ngt == 1) ? bc1.cls_pa : bc7.cls_pa;
            const double act_neg = (pd->ngt == 1) ? bc1.neg_mean : bc7.neg_mean;
            DEBUG_EXPECT_FLOAT_EQ(act_box, exp_box, 1e-5 * std::fabs(exp_box));
            DEBUG_EXPECT_FLOAT_EQ(act_cls, exp_cls, 1e-5 * std::fabs(exp_cls));
            DEBUG_EXPECT_FLOAT_EQ(act_neg, exp_neg, 1e-5 * std::fabs(exp_neg));
        }
        std::printf("REAL_BATCH flat box=%.8f cls=%.8f neg=%.8f | "
                    "spot box972=%.8f cls972=%.8f neg6399=%.6e(exp %.6e) | "
                    "private_1v7 box=%.4f cls=%.4f neg=%.4f(exp 7)\n",
                    r_box_flat, r_cls_flat, r_neg_flat,
                    safe_ratio(br1.box_972, br7.box_972),
                    safe_ratio(bc1.cls_972, bc7.cls_972),
                    bc1.neg_6399, sigma_z0() / 195.0,
                    safe_ratio(p1.box_total / p1.num_pos, p7.box_total / p7.num_pos),
                    safe_ratio(p1.cls_pos_total / p1.num_pos, p7.cls_pos_total / p7.num_pos),
                    safe_ratio(p1.cls_neg_mean, p7.cls_neg_mean));
    }
    std::printf("REAL_BATCH denoms D_w=%.3f D_np=%.3f D_t=%.6f(hand %.6f) "
                "assign pass1=%d done=%d\n",
                rb.d_w, rc.d_np, D_t, 15.0 * s_gt_hand,
                rb.assigns_pass1, rb.assigns_done);
    // VERDICT：批臂 FLAT 且私有臂 NOT ⇒ 「批级共享分母消灭批内相对剥夺」在真实两遍下成立
    std::printf("VERDICT_BATCH_REAL api=two_pass scope=batch per_anchor_mixed=%s "
                "private=%s culprit_confirmed=%s r_box=%.6f r_cls=%.6f r_neg=%.6f\n",
                (std::fabs(r_box_flat - 1.0) <= kBatchFlatTol &&
                 std::fabs(r_cls_flat - 1.0) <= kBatchFlatTol) ? "FLAT" : "NOT",
                "7.0±tol", (std::fabs(r_box_flat - 1.0) <= kBatchFlatTol) ? "yes" : "no",
                r_box_flat, r_cls_flat, r_neg_flat);
    DEBUG_EXPECT_TRUE(std::fabs(r_box_flat - 1.0) <= kBatchFlatTol &&
                      std::fabs(r_cls_flat - 1.0) <= kBatchFlatTol &&
                      std::fabs(r_neg_flat - 1.0) <= kBatchFlatTol);
}

// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    ensure_cqglw_registered();
    return debug::test::run_all_tests();
}

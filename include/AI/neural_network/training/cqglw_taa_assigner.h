// cqglw_taa_assigner.h - CQGLW_TAA 两阶段状态机目标分配器
// 在官方 Task-Aligned 候选/选择骨架上引入两阶段状态机：
//   阶段A（门关）：CIoU 中心距几何门控拦废框，按 GT 类置信度选 topk；
//   阶段B（门开）：negMax EMA 降下来后引入对齐得分 align 做 Top-K 选择与损失加权，
//                  并对质量达标 GT 的最佳锚点做置信度顶升。
//
// ─── 状态机（assign() 为 const，mutable 成员沿用旧 top_boost 的一步滞后语义）───
//   成员：ema_ = 1.0、last_neg_max_ = 1.0（初值 1.0 = 门关，保护前期训练）。
//   assign() 开头：ema_ = α·ema_ + (1-α)·last_neg_max_（α = top_boost_ema）；
//                  phase_b = (ema_ < top_boost_negmax)。
//   assign() 结尾：last_neg_max_ = 所有未分配（负）anchor 的 max_c sigmoid(pred_logit)；
//                  无负样本时 = 0.0。
//
// ─── 候选（两阶段相同，对齐官方 select_candidates_in_gts）───
//   anchor 网格中心（anchor_centers[i]，缺省回退 pred_box 中心）∈ GT 且 IoU>0。
//   对每个候选：
//     score = sigmoid(pred_scores[i][gt_class])
//     align = (score+eps)^α · (iou+eps)^β        （α=0.5, β=6.0, eps=1e-9）
//   per-GT 统计 best_score_gt（候选中最大 score）、best_align_gt（候选中最大 align）；
//   仅 in_gt 候选参与 best 统计。
//
// ─── 选择（每 GT 按分降序取 topk，已分配跳过；不加 tiebreak）───
//   阶段A：按 score（GT 类置信度）降序，topk 默认 13。
//   阶段B：按 align 降序。
//
// ─── soft 与权重（写入 result.target_scores / result.target_weights）───
//   阶段A：soft_i = score_i / best_score_gt     （per-GT 相对置信度，∈(0,1]）
//          w_i    = w_geo
//   阶段B：soft_i = min(1, best_align_gt / gtmin)（per-GT 质量标量，同 GT 所有正样本相同；
//                                                  gtmin=0.5 时 align_max≥0.5 → soft=1）
//          w_i    = w_geo · (align_i / best_align_gt)
//
// ─── 几何门控 w_geo（GT 对角线归一，两阶段相同）───
//   ρ² = (pred_cx−gt_cx)² + (pred_cy−gt_cy)²（pred 中心取 pred_boxes[i] 的 ltrb 中点），
//        经 core/ciou_geometry.h::ciou_center_dist2 计算 —— CIoU ρ² 单一事实源，
//        与 loss 侧 ciou_forward/ciou_grad 同一纯函数（非运行时取回，考古定为同源纯函数方案：
//        assign() 先于 loss CIoU 执行，无反向通道）
//   gt_diag² = (gt.r−gt.l)² + (gt.b−gt.t)²（**GT 自身**对角线平方，与 pred 无关）
//   w_geo = clamp(1 − ρ²/gt_diag², 0, 1)；gt_diag² ≤ eps（退化 GT）时 w_geo = 1。
//
// ─── stop-gradient（必须）───
//   w_geo 依赖预测框，但反向传播时当常量：loss 公式里 w 就是标量系数，
//   现有解析梯度（t = soft×w、box/DFL×w 均按常量系数处理）天然如此，无需额外处理。
//
// ─── 数学后果（新公式：分母为 GT 对角线，非两框最小外接矩形）───
//   • pred 中心在 GT 内 ⇒ ρ ≤ gt_diag/2 ⇒ w_geo ≥ 0.75（下界）；
//   • pred 中心**偏出 GT 可深压至 0** —— 大框边角重叠 / 预测中心漂远的偏心框正是要拦的
//     废框（旧式分母含 pred 的外接矩形 ⇒ IoU>0 候选必 ρ² < c²/4 ⇒ w>0.75 恒成立，
//     「压废框」不可达，故改为 GT 归一）；
//   阶段A：中心漂远的高置信废框 → w_geo 下压 → t = soft×w、box/DFL×w 同步衰减，
//          剩余梯度主要来自负样本式 BCE 把置信度压下去（自然退化）。
//   阶段B：质量达标 GT 的最佳 anchor → t = 1 × w_geo × 1（顶升；恰好完美居中且
//          ρ=0 时 = 1；中心偏出时随 w_geo 同步封顶）。
//
// ─── 贪心兜底（替代曾删掉的 loss 侧兜底）───
//   阶段选择后若 num_pos==0 且有 GT 且 greedy_fallback 开：
//   对每个 GT 在全部 anchor 里取 IoU 最大者（需 IoU>0 且未被占用），
//   置 classes/boxes/gt_inds、target_scores=1.0、target_weights=1.0，之后重算正负样本。
//
// ─── 负样本 ──
//   target_weights[i] = 1.0（loss 只对正样本读 w，填 1 仅为数组完整）。
//
// 参数（configure 键）：
//   topk(13) alpha(0.5) beta(6.0) eps(1e-9)
//   top_boost_negmax(0.5) top_boost_ema(0.9) top_boost_gtmin(0.5) greedy_fallback(true)
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 跨平台，仅依赖 C++17/20 标准库

#pragma once

#include <vector>
#include <array>
#include <utility>
#include <string>
#include <map>
#include <any>

#include "AI/neural_network/training/assigner.h"

namespace AI::neural_network::training {

class CqglwTaaAssigner : public AssignerBase {
public:
    // 构造函数（默认参数对齐规格：topk=13, α=0.5, β=6.0, negmax 门 0.5, EMA 0.9, gtmin 0.5）
    CqglwTaaAssigner() = default;

    // ─── AssignerBase 接口 ───
    // 注意：assign() 是 const，但通过 mutable 状态机（ema_/last_neg_max_）在调用间
    // 携带负样本收敛进度——沿用旧 top_boost 的一步滞后语义。
    mylib::result<AssignerResult> assign(
        const std::vector<std::pair<float, float>>& anchor_centers,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<Target>& gt_targets) const override;

    void configure(const std::map<std::string, std::any>& params) override;

    std::string type() const override;

    // ─── 参数访问（供测试断言）───
    int topk() const { return topk_; }
    float alpha() const { return alpha_; }
    float beta() const { return beta_; }
    float eps() const { return eps_; }
    float negmax_threshold() const { return negmax_threshold_; }  // top_boost_negmax
    float ema_alpha() const { return ema_alpha_; }                // top_boost_ema
    float gtmin() const { return gtmin_; }                        // top_boost_gtmin
    bool greedy_fallback() const { return greedy_fallback_; }
    // A→B 阶段切换累计次数（诊断插桩用；每次 ema_ 由「门关」跨到「门开」+1）
    int phase_switch_count() const { return phase_switch_count_; }

private:
    // ─── 选择阶段参数 ───
    int topk_ = 13;             // 每 GT 选取的 top-k 正样本数
    float alpha_ = 0.5f;        // 分类分数指数（align = score^α · iou^β）
    float beta_ = 6.0f;         // IoU 指数
    float eps_ = 1e-9f;         // 数值稳定常量（亦作 gt_diag² 退化阈值）

    // ─── 状态机参数 ───
    float negmax_threshold_ = 0.5f;  // 开门阈值：ema_ < 此值 → 阶段B
    float ema_alpha_ = 0.9f;         // EMA 惯性系数 α（防多图反弹/诈0误开门）
    float gtmin_ = 0.5f;             // 阶段B per-GT 匹配质量门槛（soft = min(1, best_align/gtmin)）
    bool greedy_fallback_ = true;    // num_pos==0 时的每 GT 最佳 IoU 贪心兜底

    // ─── 状态机（mutable：assign() 为 const）───
    mutable float ema_ = 1.0f;           // negMax 的 EMA；初值 1.0 = 门关，保护前期
    mutable float last_neg_max_ = 1.0f;  // 上一次 assign 的负样本最高 sigmoid；初值 1.0 = 门关

    // ─── 诊断插桩状态（仅日志用，不参与任何选择/权重/状态机计算）───
    // 前缀统一 [CQGLW-TAA]；首次事件打 _inf/_war 详版，之后按计数打 _log 心跳。
    mutable bool logged_phase_b_ = false;      // A→B 首次详版日志是否已打
    mutable int phase_switch_count_ = 0;       // A→B 切换累计次数（含首次）
    mutable bool in_phase_b_ = false;          // 上一次 assign 所处阶段（检测 false→true 沿）
    mutable int phase_b_calls_ = 0;            // 阶段B 内 assign 累计次数（整百心跳）
    mutable bool fallback_logged_ = false;     // 贪心兜底首次详版日志是否已打
    mutable int fallback_calls_ = 0;           // 贪心兜底累计触发次数
    mutable bool boost_logged_ = false;        // 阶段B 顶升观察详版日志是否已打（只打一次）

    // 计算两个 ltrb 框的 IoU
    static float compute_iou(float al, float at, float ar, float ab,
                             float bl, float bt, float br, float bb);

    // 几何门控 w_geo = clamp(1 − ρ²/gt_diag², 0, 1)（ρ² 走 CIoU 单一事实源；
    // 分母为 GT 自身对角线，gt_diag² ≤ eps 时退化为 1）
    float geo_weight(const std::array<float, 4>& pred_ltrb, const Target& gt) const;

    // 内部 sigmoid（数值稳定）
    static float sigmoid_(float x);
};

} // namespace AI::neural_network::training

// cqglw_taa_assigner.cpp - CQGLW_TAA 两阶段状态机目标分配器实现
//
// 分配流程（两阶段状态机）：
// 0. assign() 开头更新 negMax 的 EMA（用上一次的 last_neg_max_）→ phase_b 判定
// 1. 候选：anchor 网格中心 ∈ GT 且 IoU>0；对齐官方 select_candidates_in_gts
//    per-GT 记 best_score_gt / best_align_gt（仅候选参与统计）
// 2. 选择：阶段A 按 score 降序、阶段B 按 align 降序，每 GT 取 topk（已分配跳过）
// 3. soft 与权重：
//    阶段A soft = score/best_score_gt，w = w_geo
//    阶段B soft = min(1, best_align_gt/gtmin)，w = w_geo × align/best_align_gt
//    w_geo = GT 对角线归一 clamp(1 − ρ²/gt_diag², 0, 1)（stop-gradient，反向当常量）
// 4. 贪心兜底：num_pos==0 且有 GT 且开关开 → 每 GT 取 IoU 最大未占用 anchor
// 5. assign() 结尾：last_neg_max_ = 负样本 max_c sigmoid(logit)（无负样本 = 0）

#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/core/ciou_geometry.h"

#include "message/print.hpp"

#include <algorithm>
#include <cmath>

namespace AI::neural_network::training {

// ─── configure：从参数 map 读取配置 ───
//
// 【可调常量审计（配置驱动完备性，逐项结论）】
// 用户可调数值（下列 8 键）全部经 configure + yolov8_loss 白名单 assigner_keys 下发：
//   topk / alpha / beta / eps / top_boost_negmax / top_boost_ema / top_boost_gtmin / greedy_fallback
// 源码内其余字面量逐一判定为**不开放**（理由如下，勿改）：
//   • geo_weight 的 gt_diag² ≤ eps_ 退化判断 —— 复用可配置成员 eps_（非字面量）✓
//   • compute_iou 的 1e-9f（area/union 下限）—— 数学退化保护（零面积/零并集不除零），
//     与官方 IoU 实现同款护栏，开放会改变 IoU 语义本身；
//   • sigmoid_ 的 ±100 截断 —— 浮点指数溢出保护，非调参；
//   • 阶段B 心跳/兜底心跳的「整百」(%100) —— 诊断插桩日志节流周期，不参与任何
//     选择/权重/状态机计算，开放无行为收益；
//   • soft_b == 1.0f 顶升判定 —— 诊断插桩的精确相等比较，非阈值；
//   • w_geo 的 clamp(0,1)、EMA 初值 1.0（门关语义）—— 数学/状态机定义本身。
void CqglwTaaAssigner::configure(const std::map<std::string, std::any>& params) {
    auto read_int = [&](const std::string& key, int& out) {
        auto it = params.find(key);
        if (it != params.end()) {
            try {
                if (auto p = std::any_cast<int>(&it->second)) out = *p;
                else if (auto p = std::any_cast<double>(&it->second)) out = (int)*p;  // JSON number
            } catch (...) {}
        }
    };
    auto read_float = [&](const std::string& key, float& out) {
        auto it = params.find(key);
        if (it != params.end()) {
            // 兼容 double（config_parser 存 JSON number 为 double）与 float（代码路径）
            try { out = (float)std::any_cast<double>(it->second); } catch (...) {
                try { out = std::any_cast<float>(it->second); } catch (...) {}
            }
        }
    };
    auto read_bool = [&](const std::string& key, bool& out) {
        auto it = params.find(key);
        if (it != params.end()) {
            try {
                if (auto p = std::any_cast<bool>(&it->second)) out = *p;
                else if (auto p = std::any_cast<int>(&it->second)) out = (*p != 0);
                else if (auto p = std::any_cast<double>(&it->second)) out = (*p != 0.0);
            } catch (...) {}
        }
    };
    read_int("topk", topk_);
    read_float("alpha", alpha_);
    read_float("beta", beta_);
    read_float("eps", eps_);
    read_float("top_boost_negmax", negmax_threshold_);
    read_float("top_boost_ema", ema_alpha_);
    read_float("top_boost_gtmin", gtmin_);
    read_bool("greedy_fallback", greedy_fallback_);
}

// ─── 内部 sigmoid（数值稳定）───

float CqglwTaaAssigner::sigmoid_(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

// ─── 计算两个 ltrb 框的 IoU ───

float CqglwTaaAssigner::compute_iou(float al, float at, float ar, float ab,
                                    float bl, float bt, float br, float bb) {
    const float ix1 = std::max(al, bl), iy1 = std::max(at, bt);
    const float ix2 = std::min(ar, br), iy2 = std::min(ab, bb);
    const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
    const float area_a = std::max((ar - al) * (ab - at), 1e-9f);
    const float area_b = std::max((br - bl) * (bb - bt), 1e-9f);
    const float union_a = area_a + area_b - inter;
    return (union_a > 1e-9f) ? (inter / union_a) : 0.0f;
}

// ─── 几何门控 w_geo（GT 对角线归一；stop-gradient：反向当常量）───
// ρ² = (pred_cx−gt_cx)²+(pred_cy−gt_cy)²（pred 中心 = ltrb 中点；走 ciou_geometry.h
//     的 CIoU ρ² 单一事实源，与 loss 侧 ciou_forward/ciou_grad 同一纯函数）
// gt_diag² = (gt.r−gt.l)² + (gt.b−gt.t)²（**GT 自身**对角线，不是两框外接矩形）
// w = clamp(1 − ρ²/gt_diag², 0, 1)；gt_diag² ≤ eps（退化 GT）时 w = 1。
//
// 数学性质（改法2 的存在意义）：pred 中心在 GT 内 ⇒ ρ ≤ gt_diag/2 ⇒ w ≥ 0.75；
// pred 中心偏出 GT 可深压至 0 —— 大框边角重叠/偏心框正是要拦的废框。
// 旧式分母取两框最小外接矩形对角线 c²，导致 IoU>0 候选必 ρ²<c²/4 ⇒ w>0.75 恒成立，
// 「压废框」不可达，故弃用。

float CqglwTaaAssigner::geo_weight(const std::array<float, 4>& pb, const Target& gt) const {
    const float pl = pb[0], pt = pb[1], pr = pb[2], pbot = pb[3];
    const float pcx = (pl + pr) * 0.5f, pcy = (pt + pbot) * 0.5f;
    const float gcx = (gt.l + gt.r) * 0.5f, gcy = (gt.t + gt.b) * 0.5f;
    // ρ²：CIoU 中心距单一事实源（与 loss 共用，避免两处各写一份）
    const float rho2 = core::ciou_center_dist2(pcx, pcy, gcx, gcy);
    // 分母 = GT 自身对角线平方（与 pred 无关）
    const float gdx = gt.r - gt.l, gdy = gt.b - gt.t;
    const float gt_diag2 = gdx * gdx + gdy * gdy;
    if (gt_diag2 <= eps_) return 1.0f;         // 退化 GT（零尺寸）→ 不门控
    const float w = 1.0f - rho2 / gt_diag2;
    return std::min(1.0f, std::max(0.0f, w));
}

// ─── 分配主流程 ───

mylib::result<AssignerResult> CqglwTaaAssigner::assign(
    const std::vector<std::pair<float, float>>& anchor_centers,
    const std::vector<std::array<float, 4>>& pred_boxes,
    const std::vector<std::vector<float>>& pred_scores,
    const std::vector<Target>& gt_targets) const {

    // ── 0. 状态机开头：用上一次的 negMax 更新 EMA → 判定阶段 ──
    // （一步滞后语义，沿用旧 top_boost；初值 ema_=last_neg_max_=1.0 = 门关）
    ema_ = ema_alpha_ * ema_ + (1.0f - ema_alpha_) * last_neg_max_;
    const bool phase_b = (ema_ < negmax_threshold_);

    AssignerResult result;
    const size_t num_pred = pred_boxes.size();
    const size_t num_gt = gt_targets.size();
    const size_t num_classes = pred_scores.empty() || pred_scores[0].empty()
                               ? 0 : pred_scores[0].size();

    // ── 诊断插桩 ①：阶段切换 A→B（仅日志，不参与任何计算）──
    // 用 in_phase_b_ 检测 false→true 沿：首次打 _inf 详版，其后每次切换打 _log 计数。
    if (phase_b && !in_phase_b_) {
        ++phase_switch_count_;
        if (!logged_phase_b_) {
            logged_phase_b_ = true;
            print(MES::_inf,
                  "[CQGLW-TAA] 阶段切换 A→B（首次）: ema={} 阈值={} num_gt={} num_pred={} 切换序号={}",
                  ema_, negmax_threshold_, num_gt, num_pred, phase_switch_count_);
        } else {
            print(MES::_log,
                  "[CQGLW-TAA] 阶段切换 A→B: ema={} 阈值={} 切换序号={}",
                  ema_, negmax_threshold_, phase_switch_count_);
        }
    }
    in_phase_b_ = phase_b;   // 记录本次所处阶段，供下次沿检测

    // ── 诊断插桩 ②：阶段B 心跳（阶段A 不打，避免前期刷屏）──
    if (phase_b) {
        ++phase_b_calls_;
        if (phase_b_calls_ % 100 == 0) {   // 整百心跳
            print(MES::_log,
                  "[CQGLW-TAA] 阶段B 心跳: 第{}次 assign, ema={}, 切换序号={}",
                  phase_b_calls_, ema_, phase_switch_count_);
        }
    }

    result.target_gt_inds.assign(num_pred, -1);
    result.target_classes.assign(num_pred, -1);
    result.target_boxes.assign(num_pred, Target{-1, 0, 0, 0, 0});
    result.target_scores.assign(num_pred, 0.0f);
    // 权重数组从一开始就全 1.0：负样本恒 1（loss 只对正样本读 w，填 1 仅为数组完整）
    result.target_weights.assign(num_pred, 1.0f);

    // 计算「未分配（负）anchor 的 max_c sigmoid(logit)」并写回状态机结尾
    auto update_neg_max = [&](const std::vector<char>& is_pos) {
        float neg_max = 0.0f;   // 无负样本时保持 0.0
        for (size_t i = 0; i < num_pred; ++i) {
            if (is_pos[i]) continue;
            for (size_t c = 0; c < pred_scores[i].size(); ++c) {
                neg_max = std::max(neg_max, sigmoid_(pred_scores[i][c]));
            }
        }
        last_neg_max_ = neg_max;
    };

    // 空 GT 或空预测：全部为负样本（状态机结尾照常更新）
    if (num_gt == 0 || num_pred == 0 || num_classes == 0) {
        result.num_pos = 0;
        result.num_neg = static_cast<int>(num_pred);
        if (num_pred > 0 && num_classes > 0) {
            std::vector<char> none_pos(num_pred, 0);
            update_neg_max(none_pos);
        } else {
            last_neg_max_ = 0.0f;
        }
        return mylib::result<AssignerResult>::success(std::move(result));
    }

    // ── 1. 对各 (anchor, GT) 计算 center-in-GT 掩码、IoU、score 与 align ──
    // best_score_gt / best_align_gt 仅由候选（in_gt 且 IoU>0）参与统计
    std::vector<std::vector<char>> is_cand(num_pred, std::vector<char>(num_gt, 0));
    std::vector<std::vector<float>> score(num_pred, std::vector<float>(num_gt, 0.0f));
    std::vector<std::vector<float>> align(num_pred, std::vector<float>(num_gt, 0.0f));
    std::vector<float> best_score_gt(num_gt, 0.0f);
    std::vector<float> best_align_gt(num_gt, 0.0f);

    for (size_t j = 0; j < num_gt; ++j) {
        const Target& gt = gt_targets[j];
        for (size_t i = 0; i < num_pred; ++i) {
            // center-in-GT：优先 anchor 网格中心，缺省回退 pred_box 中心
            float cx, cy;
            if (i < anchor_centers.size()) {
                cx = anchor_centers[i].first;
                cy = anchor_centers[i].second;
            } else {
                cx = (pred_boxes[i][0] + pred_boxes[i][2]) * 0.5f;
                cy = (pred_boxes[i][1] + pred_boxes[i][3]) * 0.5f;
            }
            if (cx < gt.l || cx > gt.r || cy < gt.t || cy > gt.b) continue;  // 不在 GT 内

            const float iou = compute_iou(pred_boxes[i][0], pred_boxes[i][1],
                                          pred_boxes[i][2], pred_boxes[i][3],
                                          gt.l, gt.t, gt.r, gt.b);
            if (iou <= 0.0f) continue;   // 无交叠不参与

            is_cand[i][j] = 1;

            // 分类得分（对该 GT 类别 sigmoid 后的概率）
            float s = 0.0f;
            if (gt.class_id >= 0 && static_cast<size_t>(gt.class_id) < pred_scores[i].size()) {
                s = sigmoid_(pred_scores[i][static_cast<size_t>(gt.class_id)]);
            }
            score[i][j] = s;

            // 对齐度 = (score+eps)^α × (iou+eps)^β（阶段B 选择与加权共用；阶段A 也算作
            // per-GT best_align 统计，两阶段候选口径一致）
            const float a = std::pow(s + eps_, alpha_) * std::pow(iou + eps_, beta_);
            align[i][j] = a;

            if (s > best_score_gt[j]) best_score_gt[j] = s;
            if (a > best_align_gt[j]) best_align_gt[j] = a;
        }
    }

    // ── 2. 每 GT 按选择键降序取 topk（已分配跳过；不加 tiebreak）──
    // 阶段A 键 = score（GT 类置信度）；阶段B 键 = align（对齐得分）
    std::vector<char> is_pos(num_pred, 0);
    for (size_t j = 0; j < num_gt; ++j) {
        std::vector<std::pair<float, size_t>> cand;
        cand.reserve(num_pred);
        for (size_t i = 0; i < num_pred; ++i) {
            if (!is_cand[i][j]) continue;
            cand.emplace_back(phase_b ? align[i][j] : score[i][j], i);
        }
        std::sort(cand.begin(), cand.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });

        int taken = 0;
        for (const auto& kv : cand) {   // kv.first = 阶段选择键，仅选择用；soft/权重按阶段公式重算
            const size_t i = kv.second;
            if (taken >= topk_) break;
            if (is_pos[i]) continue;   // 已分配给更优 GT
            is_pos[i] = 1;
            result.target_gt_inds[i] = static_cast<int>(j);
            result.target_classes[i] = gt_targets[j].class_id;
            result.target_boxes[i] = gt_targets[j];
            ++taken;
        }
    }

    // ── 3. soft 与权重（w_geo 两阶段相同；stop-gradient 反向当常量）──
    for (size_t i = 0; i < num_pred; ++i) {
        if (!is_pos[i]) continue;
        const size_t j = static_cast<size_t>(result.target_gt_inds[i]);
        const float w_geo = geo_weight(pred_boxes[i], gt_targets[j]);   // CIoU 中心距门控

        if (!phase_b) {
            // 阶段A：soft = 相对置信度（∈(0,1]），w = w_geo
            const float denom = std::max(best_score_gt[j], eps_);
            result.target_scores[i] = std::min(1.0f, score[i][j] / denom);
            result.target_weights[i] = w_geo;
        } else {
            // 阶段B：soft = per-GT 质量标量 min(1, best_align/gtmin)（同 GT 全部正样本相同）
            float soft_b = 1.0f;
            if (gtmin_ > eps_) soft_b = std::min(1.0f, best_align_gt[j] / gtmin_);
            result.target_scores[i] = soft_b;
            // w = w_geo × (align_i / best_align_gt)（最佳 anchor 因子 = 1）
            const float denom = std::max(best_align_gt[j], eps_);
            result.target_weights[i] = w_geo * std::min(1.0f, align[i][j] / denom);
        }
    }

    // ── 诊断插桩 ④：阶段B 顶升观察（仅日志；每 GT soft_B==1.0 即 best_align≥gtmin 触发顶升）──
    // 首次出现顶升的阶段B assign 打一条 _inf 列出各 GT 的 best_align/gtmin/soft，之后不再打。
    // [P2-6] detail 字符串只在**将要打印**时才拼：未顶升的 phase-B 轮次（占绝大多数）
    // 只做标量判定就退出，避免每轮都白拼一次 detail。
    if (phase_b && !boost_logged_) {
        bool any_boost = false;
        for (size_t j = 0; j < num_gt && !any_boost; ++j) {
            float soft_b = 1.0f;
            if (gtmin_ > eps_) soft_b = std::min(1.0f, best_align_gt[j] / gtmin_);
            if (soft_b == 1.0f) any_boost = true;
        }
        if (any_boost) {
            std::string detail;   // 确认要打印了才拼
            for (size_t j = 0; j < num_gt; ++j) {
                float soft_b = 1.0f;
                if (gtmin_ > eps_) soft_b = std::min(1.0f, best_align_gt[j] / gtmin_);
                detail += " gt" + std::to_string(j) + "(best_align=" +
                          std::to_string(best_align_gt[j]) + " gtmin=" +
                          std::to_string(gtmin_) + " soft=" + std::to_string(soft_b) + ")";
            }
            boost_logged_ = true;
            print(MES::_inf, "[CQGLW-TAA] 阶段B 顶升观察（首次）: ema={}{}", ema_, detail);
        }
    }

    // ── 4. 贪心兜底：正常选择零正样本且有 GT 时，每 GT 取 IoU 最大未占用 anchor ──
    int num_pos = 0;
    for (size_t i = 0; i < num_pred; ++i) if (is_pos[i]) ++num_pos;
    if (num_pos == 0 && !gt_targets.empty() && greedy_fallback_) {
        int fallback_added = 0;   // 诊断插桩③：本次实际补入的正样本数
        for (size_t j = 0; j < num_gt; ++j) {
            const Target& gt = gt_targets[j];
            size_t best_i = num_pred;
            float best_iou = 0.0f;
            for (size_t i = 0; i < num_pred; ++i) {
                if (is_pos[i]) continue;   // 已被本迭代前面的 GT 占用
                const float iou = compute_iou(pred_boxes[i][0], pred_boxes[i][1],
                                              pred_boxes[i][2], pred_boxes[i][3],
                                              gt.l, gt.t, gt.r, gt.b);
                if (iou > best_iou) {
                    best_iou = iou;
                    best_i = i;
                }
            }
            if (best_i == num_pred) continue;   // 该 GT 无任何 IoU>0 的 anchor
            is_pos[best_i] = 1;
            result.target_gt_inds[best_i] = static_cast<int>(j);
            result.target_classes[best_i] = gt.class_id;
            result.target_boxes[best_i] = gt;
            result.target_scores[best_i] = 1.0f;    // 贪心兜底固定 soft=1
            result.target_weights[best_i] = 1.0f;   // 固定 w=1
            ++fallback_added;                       // 仅诊断计数，不改语义
            // 首次详版：逐 GT 记录补入 anchor 的 IoU（量级 = GT 数，可接受）
            if (!fallback_logged_) {
                print(MES::_log,
                      "[CQGLW-TAA] 贪心兜底补入明细: gt={} anchor={} iou={:.6f}",
                      j, best_i, best_iou);
            }
        }
        // ── 诊断插桩 ③：兜底实际补了正样本才打；首次 _war 详版，之后整百心跳 _log ──
        if (fallback_added > 0) {
            ++fallback_calls_;
            if (!fallback_logged_) {
                fallback_logged_ = true;
                print(MES::_war,
                      "[CQGLW-TAA] 贪心兜底触发（首次）: num_pos=0 → 补入={} gt数={} ema={} 计数={}",
                      fallback_added, num_gt, ema_, fallback_calls_);
            } else if (fallback_calls_ % 100 == 0) {
                print(MES::_log,
                      "[CQGLW-TAA] 贪心兜底触发: 补入={} gt数={} ema={} 计数={}",
                      fallback_added, num_gt, ema_, fallback_calls_);
            }
        }
    }

    // ── 5. 统计正负样本 ──
    result.num_pos = 0;
    result.num_neg = 0;
    for (size_t i = 0; i < num_pred; ++i) {
        if (is_pos[i]) ++result.num_pos;
        else ++result.num_neg;
    }

    // ── 6. 状态机结尾：负样本最高 sigmoid（无负样本 = 0.0）──
    update_neg_max(is_pos);

    return mylib::result<AssignerResult>::success(std::move(result));
}

// ─── 类型标识 ───

std::string CqglwTaaAssigner::type() const {
    return "cqglw_taa";
}

} // namespace AI::neural_network::training

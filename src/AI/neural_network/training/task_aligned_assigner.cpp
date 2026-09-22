// task_aligned_assigner.cpp - Task-Aligned 目标分配器实现
// 语义对齐 ultralytics v8.3.0 ultralytics/utils/tal.py TaskAlignedAssigner：
// 1. 对齐度 align = sigmoid(score)^α × CIoU^β（官方 iou_calculation 用 CIoU 并 clamp≥0）
// 2. anchor 网格中心落在 GT 内的候选才参与（select_candidates_in_gts）
// 3. 每个 GT 独立按对齐度降序选 topk；多 GT 争用同一 anchor 时按最高 overlap 保留
//    （select_highest_overlaps）
// 4. soft 标签 = align × pos_overlaps / (pos_align_metrics + eps)（官方归一化，非 /max_align）
// 5. 未分配者为负样本（class_id = -1，score = 0）

#include "AI/neural_network/training/task_aligned_assigner.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace AI::neural_network::training {

// ─── 构造函数 ───

TaskAlignedAssigner::TaskAlignedAssigner(int topk, float alpha, float beta)
    : topk_(topk), alpha_(alpha), beta_(beta) {}

// ─── configure：从参数 map 读取配置 ───

void TaskAlignedAssigner::configure(const std::map<std::string, std::any>& params) {
    auto read_int = [&](const std::string& key, int& out) {
        auto it = params.find(key);
        if (it != params.end()) {
            try {
                if (auto p = std::any_cast<int>(&it->second)) out = *p;
            } catch (...) {}
        }
    };
    auto read_float = [&](const std::string& key, float& out) {
        auto it = params.find(key);
        if (it != params.end()) {
            try { out = std::any_cast<float>(it->second); } catch (...) {}
        }
    };
    read_int("topk", topk_);
    read_float("alpha", alpha_);
    read_float("beta", beta_);
    read_float("eps", eps_);
    if (topk_ < 1) topk_ = 1;
}

// ─── 内部 sigmoid（数值稳定）───

float TaskAlignedAssigner::sigmoid_(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

// ─── 普通 IoU（ltrb）───

float TaskAlignedAssigner::compute_iou(float al, float at, float ar, float ab,
                                       float bl, float bt, float br, float bb) {
    const float ix1 = std::max(al, bl), iy1 = std::max(at, bt);
    const float ix2 = std::min(ar, br), iy2 = std::min(ab, bb);
    const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
    const float area_a = std::max((ar - al) * (ab - at), 1e-9f);
    const float area_b = std::max((br - bl) * (bb - bt), 1e-9f);
    const float union_a = area_a + area_b - inter;
    return (union_a > 1e-9f) ? (inter / union_a) : 0.0f;
}

// ─── CIoU 相似度（对齐官方 bbox_iou(..., CIoU=True)，再 clamp≥0 供 align 使用）───

float TaskAlignedAssigner::compute_ciou(float al, float at, float ar, float ab,
                                        float bl, float bt, float br, float bb) {
    const float eps = 1e-7f;
    // ltrb → 角点
    // area 与官方 xywh=False 分支一致（h 侧 +eps 在官方；此处用相同量级 eps 稳定）
    const float aw = std::max(ar - al, 0.0f), ah = std::max(ab - at, 0.0f);
    const float bw = std::max(br - bl, 0.0f), bh = std::max(bb - bt, 0.0f);
    const float ix1 = std::max(al, bl), iy1 = std::max(at, bt);
    const float ix2 = std::min(ar, br), iy2 = std::min(ab, bb);
    const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
    const float union_a = aw * ah + bw * bh - inter + eps;
    const float iou = inter / union_a;

    const float cw = std::max(ar, br) - std::min(al, bl);
    const float ch = std::max(ab, bb) - std::min(at, bt);
    const float c2 = cw * cw + ch * ch + eps;
    const float acx = (al + ar) * 0.5f, acy = (at + ab) * 0.5f;
    const float bcx = (bl + br) * 0.5f, bcy = (bt + bb) * 0.5f;
    const float rho2 = (bcx - acx) * (bcx - acx) + (bcy - acy) * (bcy - acy);

    const float w1 = std::max(aw, eps), h1 = std::max(ah, eps);
    const float w2 = std::max(bw, eps), h2 = std::max(bh, eps);
    const float v = (4.0f / (3.14159265f * 3.14159265f)) *
                    std::pow(std::atan(w2 / h2) - std::atan(w1 / h1), 2.0f);
    const float alpha = v / (v - iou + 1.0f + eps);
    const float ciou = iou - (rho2 / c2 + v * alpha);
    return std::max(ciou, 0.0f);
}

// ─── 分配主流程 ───

mylib::result<AssignerResult> TaskAlignedAssigner::assign(
    const std::vector<std::pair<float, float>>& anchor_centers,
    const std::vector<std::array<float, 4>>& pred_boxes,
    const std::vector<std::vector<float>>& pred_scores,
    const std::vector<Target>& gt_targets) const {

    AssignerResult result;
    const size_t num_pred = pred_boxes.size();
    const size_t num_gt = gt_targets.size();
    const size_t num_classes = pred_scores.empty() || pred_scores[0].empty()
                               ? 0 : pred_scores[0].size();

    result.target_gt_inds.assign(num_pred, -1);
    result.target_classes.assign(num_pred, -1);
    result.target_boxes.assign(num_pred, Target{-1, 0, 0, 0, 0});
    result.target_scores.assign(num_pred, 0.0f);

    if (num_gt == 0 || num_pred == 0 || num_classes == 0) {
        result.num_pos = 0;
        result.num_neg = static_cast<int>(num_pred);
        return mylib::result<AssignerResult>::success(std::move(result));
    }

    // ── 1. center-in-GT + align（score^α × CIoU^β）+ overlap（CIoU）──
    // in_gt[i][j], align[i][j], overlap[i][j]
    std::vector<std::vector<bool>> in_gt(num_pred, std::vector<bool>(num_gt, false));
    std::vector<std::vector<float>> align(num_pred, std::vector<float>(num_gt, 0.0f));
    std::vector<std::vector<float>> overlap(num_pred, std::vector<float>(num_gt, 0.0f));

    for (size_t j = 0; j < num_gt; ++j) {
        const Target& gt = gt_targets[j];
        const float gx1 = gt.l, gy1 = gt.t, gx2 = gt.r, gy2 = gt.b;

        for (size_t i = 0; i < num_pred; ++i) {
            float cx, cy;
            if (i < anchor_centers.size()) {
                cx = anchor_centers[i].first;
                cy = anchor_centers[i].second;
            } else {
                const float& pl = pred_boxes[i][0], pt = pred_boxes[i][1];
                const float pr = pred_boxes[i][2], pb = pred_boxes[i][3];
                cx = (pl + pr) * 0.5f;
                cy = (pt + pb) * 0.5f;
            }
            if (cx >= gx1 && cx <= gx2 && cy >= gy1 && cy <= gy2) {
                in_gt[i][j] = true;
            }

            // 官方 align 用 CIoU（iou_calculation），非 plain IoU
            const float ciou = compute_ciou(
                pred_boxes[i][0], pred_boxes[i][1], pred_boxes[i][2], pred_boxes[i][3],
                gt.l, gt.t, gt.r, gt.b);
            overlap[i][j] = ciou;
            if (ciou <= 0.0f) {
                align[i][j] = 0.0f;
                continue;
            }

            float score = 0.0f;
            if (gt.class_id >= 0 && static_cast<size_t>(gt.class_id) < pred_scores[i].size()) {
                score = sigmoid_(pred_scores[i][static_cast<size_t>(gt.class_id)]);
            }
            align[i][j] = std::pow(score + eps_, alpha_) * std::pow(ciou + eps_, beta_);
        }
    }

    // ── 2. 每 GT 独立 topk（允许跨 GT 重叠标记）──
    // multi_gt[i] = 参与的 GT 列表（后续按最高 overlap 消解）
    std::vector<std::vector<size_t>> multi_gt(num_pred);
    for (size_t j = 0; j < num_gt; ++j) {
        std::vector<std::pair<float, size_t>> cand;
        cand.reserve(num_pred);
        for (size_t i = 0; i < num_pred; ++i) {
            if (in_gt[i][j] && align[i][j] > 0.0f) {
                cand.emplace_back(align[i][j], i);
            }
        }
        std::sort(cand.begin(), cand.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });
        int taken = 0;
        for (const auto& [a, i] : cand) {
            if (taken >= topk_) break;
            multi_gt[i].push_back(j);
            ++taken;
        }
    }

    // ── 3. 多 GT 争用：保留 overlap（CIoU）最高的 GT ───
    // （对齐官方 select_highest_overlaps；替代「先到先得」）
    for (size_t i = 0; i < num_pred; ++i) {
        if (multi_gt[i].empty()) continue;
        size_t best_j = multi_gt[i][0];
        float best_ov = overlap[i][best_j];
        for (size_t k = 1; k < multi_gt[i].size(); ++k) {
            const size_t j = multi_gt[i][k];
            if (overlap[i][j] > best_ov) {
                best_ov = overlap[i][j];
                best_j = j;
            }
        }
        result.target_gt_inds[i] = static_cast<int>(best_j);
        result.target_classes[i] = gt_targets[best_j].class_id;
        result.target_boxes[i] = gt_targets[best_j];
        // soft 先存 align，步骤 4 再按官方公式归一化
        result.target_scores[i] = align[i][best_j];
    }

    // ── 4. 统计 + 官方 soft 归一化 ───
    // pos_align_metrics[j] = 该 GT 正样本上 max align
    // pos_overlaps[j]      = 该 GT 正样本上 max overlap(CIoU)
    // soft_i = align_i * pos_overlaps[j] / (pos_align_metrics[j] + eps)
    result.num_pos = 0;
    result.num_neg = 0;
    std::vector<float> pos_align_metrics(num_gt, 0.0f);
    std::vector<float> pos_overlaps(num_gt, 0.0f);
    for (size_t i = 0; i < num_pred; ++i) {
        const int gi = result.target_gt_inds[i];
        if (gi < 0) {
            ++result.num_neg;
            continue;
        }
        ++result.num_pos;
        const size_t j = static_cast<size_t>(gi);
        pos_align_metrics[j] = std::max(pos_align_metrics[j], result.target_scores[i]);
        pos_overlaps[j] = std::max(pos_overlaps[j], overlap[i][j]);
    }
    if (result.num_pos > 0) {
        for (size_t i = 0; i < num_pred; ++i) {
            const int gi = result.target_gt_inds[i];
            if (gi < 0) continue;
            const size_t j = static_cast<size_t>(gi);
            const float denom = pos_align_metrics[j] + eps_;
            float soft = result.target_scores[i] * pos_overlaps[j] / denom;
            if (!std::isfinite(soft) || soft < 0.0f) soft = 0.0f;
            result.target_scores[i] = std::min(1.0f, soft);
        }
    }

    return mylib::result<AssignerResult>::success(std::move(result));
}

// ─── 从 [N, 5] Tensor 解析 Target 列表 ───

std::vector<Target> TaskAlignedAssigner::parse_tensor_targets(const Tensor& target_tensor) {
    std::vector<Target> targets;
    if (target_tensor.ndim() != 2 || target_tensor.dim(1) != 5) {
        return targets;
    }
    size_t n = target_tensor.dim(0);
    if (n == 0 || target_tensor.size() == 0) {
        return targets;
    }
    const float* data = target_tensor.data();
    targets.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        Target t;
        t.class_id = static_cast<int>(data[i * 5 + 0]);
        t.l = data[i * 5 + 1];
        t.t = data[i * 5 + 2];
        t.r = data[i * 5 + 3];
        t.b = data[i * 5 + 4];
        targets.push_back(t);
    }
    return targets;
}

// ─── 类型标识 ───

std::string TaskAlignedAssigner::type() const {
    return "task_aligned";
}

} // namespace AI::neural_network::training

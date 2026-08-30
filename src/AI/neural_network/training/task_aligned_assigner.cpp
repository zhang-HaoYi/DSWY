// task_aligned_assigner.cpp - Task-Aligned 目标分配器实现
// 语义对齐旧分支 AI::network::compatible::yolov8::task_aligned_assigner（生产验证）
//
// 分配流程：
// 1. 对每个 (anchor, GT) 计算 IoU：align = sigmoid(score)^α × IoU^β
// 2. anchor 网格中心落在 GT 内的候选才参与分配（select_candidates_in_gts）
// 3. 每个 GT 按对齐度降序选取 topk 个正样本（先到先得，高对齐优先）
// 4. 正样本 soft 标签按该 GT 的最大对齐度归一化到 [0,1]
// 5. 未被分配者标记负样本（class_id = -1，score = 0）

#include "AI/neural_network/training/task_aligned_assigner.h"

#include <algorithm>
#include <cmath>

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
}

// ─── 内部 sigmoid（数值稳定）───

float TaskAlignedAssigner::sigmoid_(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

// ─── 计算两个 xcycwh 框的 IoU ───

float TaskAlignedAssigner::compute_iou(float axc, float ayc, float aw, float ah,
                                       float bxc, float byc, float bw, float bh) {
    float ax1 = axc - aw * 0.5f, ay1 = ayc - ah * 0.5f, ax2 = axc + aw * 0.5f, ay2 = ayc + ah * 0.5f;
    float bx1 = bxc - bw * 0.5f, by1 = byc - bh * 0.5f, bx2 = bxc + bw * 0.5f, by2 = byc + bh * 0.5f;

    float ix1 = std::max(ax1, bx1), iy1 = std::max(ay1, by1);
    float ix2 = std::min(ax2, bx2), iy2 = std::min(ay2, by2);
    float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
    float area_a = std::max(aw * ah, 1e-9f), area_b = std::max(bw * bh, 1e-9f);
    float union_a = area_a + area_b - inter;
    return (union_a > 1e-9f) ? (inter / union_a) : 0.0f;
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

    // 空 GT 或空预测：全部为负样本
    if (num_gt == 0 || num_pred == 0 || num_classes == 0) {
        result.num_pos = 0;
        result.num_neg = static_cast<int>(num_pred);
        return mylib::result<AssignerResult>::success(std::move(result));
    }

    // ── 1. 对各 (anchor, GT) 计算 IoU、center-in-GT 掩码与对齐度 ──
    std::vector<std::vector<bool>> in_gt(num_pred, std::vector<bool>(num_gt, false));
    std::vector<std::vector<float>> align(num_pred, std::vector<float>(num_gt, 0.0f));
    std::vector<float> best_align_per_gt(num_gt, 0.0f);

    for (size_t j = 0; j < num_gt; ++j) {
        const Target& gt = gt_targets[j];
        const float gx1 = gt.xc - gt.w * 0.5f, gy1 = gt.yc - gt.h * 0.5f;
        const float gx2 = gt.xc + gt.w * 0.5f, gy2 = gt.yc + gt.h * 0.5f;

        for (size_t i = 0; i < num_pred; ++i) {
            // center-in-GT：优先用 anchor 网格中心（固定几何位置，对齐官方），
            // anchor_centers 为空时回退到预测框中心
            float cx, cy;
            if (i < anchor_centers.size()) {
                cx = anchor_centers[i].first;
                cy = anchor_centers[i].second;
            } else {
                cx = pred_boxes[i][0];
                cy = pred_boxes[i][1];
            }
            if (cx >= gx1 && cx <= gx2 && cy >= gy1 && cy <= gy2) {
                in_gt[i][j] = true;
            }

            const float pw = pred_boxes[i][2], ph = pred_boxes[i][3];
            float iou = compute_iou(pred_boxes[i][0], pred_boxes[i][1], pw, ph, gt.xc, gt.yc, gt.w, gt.h);
            if (iou <= 0.0f) continue;   // 无交叠不参与

            // 分类得分（对该 GT 类别 sigmoid 后的概率）
            float score = 0.0f;
            if (gt.class_id >= 0 && static_cast<size_t>(gt.class_id) < pred_scores[i].size()) {
                score = sigmoid_(pred_scores[i][static_cast<size_t>(gt.class_id)]);
            }

            // 对齐度 = score^α × IoU^β
            float a = std::pow(score + eps_, alpha_) * std::pow(iou + eps_, beta_);
            align[i][j] = a;
            if (a > best_align_per_gt[j]) best_align_per_gt[j] = a;
        }
    }

    // ── 2. 每个 GT 按对齐度降序选取 topk 个（仅限 center-in-GT）──
    std::vector<bool> is_assigned(num_pred, false);
    for (size_t j = 0; j < num_gt; ++j) {
        std::vector<std::pair<float, size_t>> cand;
        cand.reserve(num_pred);
        for (size_t i = 0; i < num_pred; ++i) {
            if (in_gt[i][j] && align[i][j] > 0.0f) {
                cand.emplace_back(align[i][j], i);
            }
        }
        // 对齐度降序
        std::sort(cand.begin(), cand.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });

        int taken = 0;
        for (const auto& [a, i] : cand) {
            if (taken >= topk_) break;
            if (is_assigned[i]) continue;   // 已分配给更高对齐度的 GT
            is_assigned[i] = true;
            result.target_gt_inds[i] = static_cast<int>(j);
            result.target_classes[i] = gt_targets[j].class_id;
            result.target_boxes[i] = gt_targets[j];
            result.target_scores[i] = a;
            ++taken;
        }
    }

    // ── 3. 统计正负样本 + 按该 GT 最大对齐度归一化 soft 标签到 [0,1] ──
    result.num_pos = 0;
    for (size_t i = 0; i < num_pred; ++i) {
        if (is_assigned[i]) {
            ++result.num_pos;
        } else {
            ++result.num_neg;
        }
    }
    if (result.num_pos > 0) {
        for (size_t i = 0; i < num_pred; ++i) {
            int gi = result.target_gt_inds[i];
            if (gi < 0) continue;
            // 该 GT 最大对齐度非零才归一化（最佳 anchor → 1.0）
            float best = best_align_per_gt[static_cast<size_t>(gi)];
            if (best > eps_ && result.target_scores[i] > 0.0f) {
                result.target_scores[i] = std::min(1.0f, result.target_scores[i] / best);
            }
        }
    }

    return mylib::result<AssignerResult>::success(std::move(result));
}

// ─── 从 [N, 5] Tensor 解析 Target 列表 ───

std::vector<Target> TaskAlignedAssigner::parse_tensor_targets(const Tensor& target_tensor) {
    std::vector<Target> targets;
    // 期望形状 [N, 5]，每行 [class_id, xc, yc, w, h]
    if (target_tensor.ndim() != 2 || target_tensor.dim(1) != 5) {
        return targets;  // 形状不匹配，返回空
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
        t.xc = data[i * 5 + 1];
        t.yc = data[i * 5 + 2];
        t.w  = data[i * 5 + 3];
        t.h  = data[i * 5 + 4];
        targets.push_back(t);
    }
    return targets;
}

// ─── 类型标识 ───

std::string TaskAlignedAssigner::type() const {
    return "task_aligned";
}

} // namespace AI::neural_network::training
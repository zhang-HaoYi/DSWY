// validation_metrics.cpp - T6：v3 检测评估指标实现
//
// 口径见 validation_metrics.h 文件头。本 TU 只做纯计算：不读模型、不解码、
// 不写盘、不打日志；所有输入由调用方（Artifacts 验证轮）按图喂入。
// 逐类结果与 all 行自洽：all 的四个指标取逐类算术均值，images 取验证集图片数，
// instances 取全部 GT 框数。空数据恒返回全 0，不产生 NaN/Inf。

#include "AI/neural_network/v3/train/validation_metrics.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace AI::neural_network::v3::train {

namespace {

constexpr std::size_t kInterpolationPoints = 101;
constexpr int kIouSteps = 10;
constexpr float kIouStart = 0.5f;
constexpr float kIouStep = 0.05f;

struct UnitBox {
    float l = 0.0f;
    float t = 0.0f;
    float r = 0.0f;
    float b = 0.0f;
};

float clamp01(float v) noexcept {
    return std::max(0.0f, std::min(1.0f, v));
}

UnitBox to_unit(float l, float t, float r, float b) noexcept {
    return {clamp01(l), clamp01(t), clamp01(r), clamp01(b)};
}

float box_iou(const UnitBox& a, const UnitBox& b) noexcept {
    const float iw = std::max(0.0f, std::min(a.r, b.r) - std::max(a.l, b.l));
    const float ih = std::max(0.0f, std::min(a.b, b.b) - std::max(a.t, b.t));
    const float inter = iw * ih;
    if (inter <= 0.0f) return 0.0f;
    const float area_a = std::max(0.0f, a.r - a.l) * std::max(0.0f, a.b - a.t);
    const float area_b = std::max(0.0f, b.r - b.l) * std::max(0.0f, b.b - b.t);
    const float uni = area_a + area_b - inter;
    if (uni <= 0.0f) return 0.0f;
    return inter / uni;
}

// 一条检测的排序条目：置信度降序、同分按图号与框号升序（确定性 tie-break）
struct RankEntry {
    float confidence = 0.0f;
    std::size_t image = 0;
    std::size_t index = 0;
};

// 按 IoU 阈值对某类的全部检测做逐图贪心匹配，返回按置信度降序的 TP 标记序列。
// 同图同类内：每条检测在未匹配的 GT 中取 IoU 最大者且 >= 阈值，命中即 TP 并占用该 GT。
std::vector<bool> greedy_matches(
    const std::vector<std::vector<ValDetection>>& detections,
    const std::vector<std::vector<ValGroundTruth>>& grounds,
    const std::vector<std::size_t>& image_ids,
    int class_id, float iou_threshold) {
    std::vector<RankEntry> ranked;
    for (std::size_t img : image_ids) {
        if (img >= detections.size()) continue;
        const auto& dets = detections[img];
        for (std::size_t k = 0; k < dets.size(); ++k) {
            if (dets[k].class_id != class_id) continue;
            if (dets[k].confidence < 0.001f) continue;
            ranked.push_back({dets[k].confidence, img, k});
        }
    }
    std::sort(ranked.begin(), ranked.end(), [](const RankEntry& a, const RankEntry& b) {
        if (a.confidence != b.confidence) return a.confidence > b.confidence;
        if (a.image != b.image) return a.image < b.image;
        return a.index < b.index;
    });

    // used[image][gt_index] 仅对当前类 GT 建表
    std::vector<std::vector<bool>> used(image_ids.size());
    for (std::size_t s = 0; s < image_ids.size(); ++s) {
        const std::size_t img = image_ids[s];
        if (img >= grounds.size()) {
            used[s].clear();
            continue;
        }
        std::size_t count = 0;
        for (const auto& g : grounds[img]) {
            if (g.class_id == class_id) ++count;
        }
        used[s].assign(count, false);
    }

    std::vector<bool> tp(ranked.size(), false);
    for (std::size_t r = 0; r < ranked.size(); ++r) {
        const RankEntry& e = ranked[r];
        const std::size_t img = e.image;
        std::size_t slot = 0;
        for (std::size_t s = 0; s < image_ids.size(); ++s) {
            if (image_ids[s] == img) { slot = s; break; }
        }
        if (slot >= used.size() || img >= grounds.size()) continue;

        const auto& det_box = detections[img][e.index];
        const UnitBox du = to_unit(det_box.l, det_box.t, det_box.r, det_box.b);
        float best_iou = iou_threshold;
        std::size_t best_gt = used[slot].size();
        std::size_t gi = 0;
        for (const auto& g : grounds[img]) {
            if (g.class_id != class_id) continue;
            // 同分并列时取 GT 下标更小者，保证确定性
            if (gi < used[slot].size() && !used[slot][gi]) {
                const UnitBox gu = to_unit(g.l, g.t, g.r, g.b);
                const float iou = box_iou(du, gu);
                if (iou >= best_iou) {
                    best_iou = iou;
                    best_gt = gi;
                }
            }
            ++gi;
        }
        if (best_gt < used[slot].size()) {
            used[slot][best_gt] = true;
            tp[r] = true;
        }
    }
    return tp;
}

// 101 点插值 AP：recall 0..1 共 101 点，每点取 recall 不小于该点的最大 precision。
float interpolated_ap(const std::vector<float>& precision,
                      const std::vector<float>& recall) noexcept {
    if (precision.empty()) return 0.0f;
    float sum = 0.0f;
    for (std::size_t i = 0; i < kInterpolationPoints; ++i) {
        const float r = static_cast<float>(i) / static_cast<float>(kInterpolationPoints - 1);
        float best = 0.0f;
        for (std::size_t k = 0; k < precision.size(); ++k) {
            if (recall[k] >= r && precision[k] > best) best = precision[k];
        }
        sum += best;
    }
    return sum / static_cast<float>(kInterpolationPoints);
}

// 某类在某 IoU 阈值下的 AP；tp 序列与 ranked 同序（置信度降序）。
float average_precision(const std::vector<bool>& tp, int total_gt) {
    std::vector<float> precision(tp.size(), 0.0f);
    std::vector<float> recall(tp.size(), 0.0f);
    int hits = 0;
    for (std::size_t r = 0; r < tp.size(); ++r) {
        if (tp[r]) ++hits;
        precision[r] = static_cast<float>(hits) / static_cast<float>(r + 1);
        recall[r] = total_gt > 0 ? static_cast<float>(hits) / static_cast<float>(total_gt) : 0.0f;
    }
    if (total_gt <= 0) return 0.0f;
    return interpolated_ap(precision, recall);
}

// 最大 F1 处的 P/R：与 AP@0.5 同一条 TP 序列上扫描阈值，逐秩累计 TP/FP。
void precision_recall_at_max_f1(const std::vector<bool>& tp, int total_gt,
                                float& precision, float& recall) noexcept {
    precision = 0.0f;
    recall = 0.0f;
    if (tp.empty() || total_gt <= 0) return;
    int hits = 0;
    float best_f1 = -1.0f;
    for (std::size_t r = 0; r < tp.size(); ++r) {
        if (tp[r]) ++hits;
        const float p = static_cast<float>(hits) / static_cast<float>(r + 1);
        const float rc = static_cast<float>(hits) / static_cast<float>(total_gt);
        const float denom = p + rc;
        const float f1 = denom > 0.0f ? 2.0f * p * rc / denom : 0.0f;
        if (f1 > best_f1) {
            best_f1 = f1;
            precision = p;
            recall = rc;
        }
    }
}

}  // namespace

ValMetricsResult compute_validation_metrics(
    const std::vector<std::vector<ValDetection>>& detections,
    const std::vector<std::vector<ValGroundTruth>>& grounds,
    const std::vector<std::string>& class_names) {
    ValMetricsResult result;

    // 本模块不修改任何输入；图片数取两份输入的最大长度（单边缺图也能给确定结果）。
    const std::size_t image_count = std::max(detections.size(), grounds.size());
    std::vector<std::size_t> all_images(image_count);
    for (std::size_t i = 0; i < image_count; ++i) all_images[i] = i;

    const std::size_t num_classes = std::min(
        class_names.size(), static_cast<std::size_t>(128));
    result.classes.reserve(num_classes);

    for (std::size_t c = 0; c < num_classes; ++c) {
        const int class_id = static_cast<int>(c);
        ValClassMetrics m;
        m.name = class_names[c];
        m.class_id = class_id;

        for (std::size_t img = 0; img < image_count; ++img) {
            if (img >= grounds.size()) continue;
            for (const auto& g : grounds[img]) {
                if (g.class_id == class_id) { ++m.instances; ++m.images; }
            }
        }
        // 图片中没有 GT 时仍须扫描检测（它们全是 FP，会影响 P），故用全图集合。
        const std::vector<std::size_t>& scan_images = all_images;

        const std::vector<bool> tp05 = greedy_matches(
            detections, grounds, scan_images, class_id, kIouStart);
        precision_recall_at_max_f1(tp05, m.instances, m.precision, m.recall);
        m.map50 = average_precision(tp05, m.instances);

        float ap_sum = 0.0f;
        for (int s = 0; s < kIouSteps; ++s) {
            const float threshold = kIouStart + kIouStep * static_cast<float>(s);
            const std::vector<bool> tp = greedy_matches(
                detections, grounds, scan_images, class_id, threshold);
            ap_sum += average_precision(tp, m.instances);
        }
        m.map50_95 = ap_sum / static_cast<float>(kIouSteps);

        result.classes.push_back(m);
    }

    result.all.name = "all";
    result.all.class_id = -1;
    result.all.images = static_cast<int>(image_count);
    for (const auto& m : result.classes) result.all.instances += m.instances;
    if (!result.classes.empty()) {
        float p = 0.0f, r = 0.0f, a50 = 0.0f, a5095 = 0.0f;
        for (const auto& m : result.classes) {
            p += m.precision;
            r += m.recall;
            a50 += m.map50;
            a5095 += m.map50_95;
        }
        const float n = static_cast<float>(result.classes.size());
        result.all.precision = p / n;
        result.all.recall = r / n;
        result.all.map50 = a50 / n;
        result.all.map50_95 = a5095 / n;
    }
    return result;
}

}  // namespace AI::neural_network::v3::train

// ============================================================================
// @file assist_apply.cpp
// @brief 数据集标注 · 模型辅助标注结果合并规则实现
// ============================================================================

#include "assist_apply.h"

#include <algorithm>

namespace anno {

double assist_box_iou(const bbox& manual_box, const assist_box& model_box) {
    const double ax1 = manual_box.x;
    const double ay1 = manual_box.y;
    const double ax2 = manual_box.x + manual_box.w;
    const double ay2 = manual_box.y + manual_box.h;
    const double bx1 = model_box.x;
    const double by1 = model_box.y;
    const double bx2 = model_box.x + model_box.w;
    const double by2 = model_box.y + model_box.h;

    const double ix1 = (std::max)(ax1, bx1);
    const double iy1 = (std::max)(ay1, by1);
    const double ix2 = (std::min)(ax2, bx2);
    const double iy2 = (std::min)(ay2, by2);
    const double iw = (std::max)(0.0, ix2 - ix1);
    const double ih = (std::max)(0.0, iy2 - iy1);
    const double inter = iw * ih;
    const double area_a = (std::max)(0.0, manual_box.w) * (std::max)(0.0, manual_box.h);
    const double area_b = (std::max)(0.0, model_box.w) * (std::max)(0.0, model_box.h);
    const double uni = area_a + area_b - inter;
    return uni > 0.0 ? inter / uni : 0.0;
}

assist_apply_stats apply_assist_boxes(project& proj, image_record& rec,
                                      const std::vector<assist_box>& boxes,
                                      double iou_threshold) {
    assist_apply_stats st;
    // 仅把合并前的既有框视作人工标注框，避免同一轮模型输出互相匹配
    const size_t manual_n = rec.boxes.size();
    std::vector<bool> matched(manual_n, false);

    for (const auto& mb_in : boxes) {
        assist_box mb = mb_in;
        if (mb.w <= 0.0 || mb.h <= 0.0) continue;

        int best = -1;
        double best_iou = 0.0;
        for (size_t i = 0; i < manual_n; ++i) {
            if (matched[i]) continue;
            double iou = assist_box_iou(rec.boxes[i], mb);
            if (best < 0 || iou > best_iou) {
                best = static_cast<int>(i);
                best_iou = iou;
            }
        }
        if (best >= 0 && best_iou >= iou_threshold) {
            // 近似重合：调整人工框坐标，标签/框类型/关键点保持不变
            bbox& target = rec.boxes[static_cast<size_t>(best)];
            target.x = mb.x;
            target.y = mb.y;
            target.w = mb.w;
            target.h = mb.h;
            matched[static_cast<size_t>(best)] = true;
            st.adjusted++;
            continue;
        }

        // 否则直接显示：按模型类名匹配标签，缺失时自动创建
        std::string name = mb.class_name;
        if (name.empty()) name = "类别" + std::to_string(mb.class_id + 1);
        int label_id = -1;
        for (const auto& l : proj.labels) {
            if (l.name == name) {
                label_id = l.id;
                break;
            }
        }
        if (label_id < 0) {
            label_id = proj.add_label(name);
            st.labels_created++;
        }

        bbox nb;
        nb.label_id = label_id;
        nb.x = mb.x;
        nb.y = mb.y;
        nb.w = mb.w;
        nb.h = mb.h;
        nb.kind = mb.protected_flag ? box_kind::protected_box : box_kind::normal;
        rec.boxes.push_back(std::move(nb));
        st.added++;
    }
    return st;
}

} // namespace anno

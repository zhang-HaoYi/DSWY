// batch_visualizer.cpp - 训练批可视化实现

#include "AI/neural_network/data/batch_visualizer.h"

#include <cmath>
#include <algorithm>

#ifdef USE_OPENCV
#include <opencv2/imgproc.hpp>
#endif

namespace AI::neural_network::data {

// ── 格式转换 ──

std::vector<std::vector<float>> to_batch_inputs(
    const std::vector<Tensor>& inputs)
{
    std::vector<std::vector<float>> result;
    result.reserve(inputs.size());
    for (const auto& t : inputs) {
        result.emplace_back(t.data(), t.data() + t.size());
    }
    return result;
}

std::vector<std::vector<float>> to_batch_targets(
    const std::vector<Tensor>& targets)
{
    std::vector<std::vector<float>> result;
    result.reserve(targets.size());
    for (const auto& t : targets) {
        // target [N,5] → 展开为 flat：cls0,cx0,cy0,w0,h0, cls1,cx1,...
        // 旧分支接口期望 flat，draw_batch_preview 按 5 一组读取
        if (t.ndim() == 2 && t.dim(1) == 5 && t.dim(0) > 0) {
            result.emplace_back(t.data(), t.data() + t.size());
        } else {
            result.emplace_back();
        }
    }
    return result;
}

#ifdef USE_OPENCV

namespace {

// ── 共享：动态网格拼图 ──
// 将多张已绘制好的 BGR 图片排列到 canvas_size×canvas_size 画布
cv::Mat compose_grid(const std::vector<cv::Mat>& images, int canvas_size) {
    size_t count = images.size();
    if (count == 0) return cv::Mat();

    int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
    int rows = static_cast<int>(std::ceil(static_cast<double>(count) / cols));
    int cell_w = canvas_size / cols;
    int cell_h = canvas_size / rows;

    cv::Mat canvas(canvas_size, canvas_size, CV_8UC3, cv::Scalar(114, 114, 114));

    for (size_t i = 0; i < count; ++i) {
        if (images[i].empty()) continue;

        int row = static_cast<int>(i / cols);
        int col = static_cast<int>(i % cols);
        int offset_x = col * cell_w;
        int offset_y = row * cell_h;

        cv::Mat resized;
        cv::resize(images[i], resized, cv::Size(cell_w, cell_h));
        int paste_w = std::min(cell_w, canvas_size - offset_x);
        int paste_h = std::min(cell_h, canvas_size - offset_y);
        resized(cv::Rect(0, 0, paste_w, paste_h))
            .copyTo(canvas(cv::Rect(offset_x, offset_y, paste_w, paste_h)));
    }

    return canvas;
}

// ── CHW float [0,1] → BGR uint8 ──
cv::Mat chw_to_bgr(const std::vector<float>& chw, int img_size) {
    if (static_cast<int>(chw.size()) < 3 * img_size * img_size) return cv::Mat();
    cv::Mat bgr(img_size, img_size, CV_8UC3);
    for (int y = 0; y < img_size; ++y) {
        for (int x = 0; x < img_size; ++x) {
            float r = chw[0 * img_size * img_size + y * img_size + x];
            float g = chw[1 * img_size * img_size + y * img_size + x];
            float b = chw[2 * img_size * img_size + y * img_size + x];
            bgr.at<cv::Vec3b>(y, x) = cv::Vec3b(
                static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f)),
                static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f)),
                static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f))
            );
        }
    }
    return bgr;
}

// ── 在图上画 GT 框（绿）──
void draw_gt_boxes(cv::Mat& img, const std::vector<float>& tgt, int img_size) {
    size_t num_boxes = tgt.size() / 5;
    for (size_t b = 0; b < num_boxes; ++b) {
        int cls_id = static_cast<int>(tgt[b * 5 + 0]);
        // target [N,5] 为画布系归一化 ltrb：[cls,l,t,r,b]
        int x1 = std::max(0, static_cast<int>(tgt[b * 5 + 1] * img_size));
        int y1 = std::max(0, static_cast<int>(tgt[b * 5 + 2] * img_size));
        int x2 = std::min(img_size - 1, static_cast<int>(tgt[b * 5 + 3] * img_size));
        int y2 = std::min(img_size - 1, static_cast<int>(tgt[b * 5 + 4] * img_size));
        cv::rectangle(img, cv::Point(x1, y1), cv::Point(x2, y2),
                      cv::Scalar(0, 255, 0), 2);
        cv::putText(img, "cls=" + std::to_string(cls_id),
                    cv::Point(x1, std::max(0, y1 - 5)),
                    cv::FONT_HERSHEY_SIMPLEX, 0.6,
                    cv::Scalar(0, 255, 0), 2);
    }
}

// ── 在图上画预测框（红）──
// detections 格式：xc,yc,w,h 归一化（0~1），class_id, confidence
void draw_pred_boxes(cv::Mat& img,
                     const std::vector<std::array<float, 6>>& dets,
                     int img_size) {
    for (const auto& d : dets) {
        int cls_id = static_cast<int>(d[4]);
        float conf = d[5];
        // detections 格式：画布系归一化 ltrb [l,t,r,b,class_id,confidence]
        int x1 = std::max(0, static_cast<int>(d[0] * img_size));
        int y1 = std::max(0, static_cast<int>(d[1] * img_size));
        int x2 = std::min(img_size - 1, static_cast<int>(d[2] * img_size));
        int y2 = std::min(img_size - 1, static_cast<int>(d[3] * img_size));
        cv::rectangle(img, cv::Point(x1, y1), cv::Point(x2, y2),
                      cv::Scalar(0, 0, 255), 2);
        char label[64];
        std::snprintf(label, sizeof(label), "cls=%d %.0f%%", cls_id, conf * 100.0f);
        cv::putText(img, label,
                    cv::Point(x1, std::max(0, y1 - 5)),
                    cv::FONT_HERSHEY_SIMPLEX, 0.5,
                    cv::Scalar(0, 0, 255), 1);
    }
}

} // anonymous namespace

// ── 公开接口：仅画 GT 框 ──

cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int canvas_size)
{
    std::vector<cv::Mat> images;
    images.reserve(batch_inputs.size());

    for (size_t i = 0; i < batch_inputs.size(); ++i) {
        cv::Mat bgr = chw_to_bgr(batch_inputs[i], img_size);
        if (bgr.empty()) continue;
        if (i < batch_targets.size()) {
            draw_gt_boxes(bgr, batch_targets[i], img_size);
        }
        images.push_back(std::move(bgr));
    }

    return compose_grid(images, canvas_size);
}

// ── 公开接口：GT 框（绿）+ 预测框（红）逐样本原尺寸格子 ──
// 即 draw_inference_preview 的前半段：只做 CHW→BGR + 画框，不做拼图。

std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size)
{
    std::vector<cv::Mat> images;
    images.reserve(batch_inputs.size());

    for (size_t i = 0; i < batch_inputs.size(); ++i) {
        cv::Mat bgr = chw_to_bgr(batch_inputs[i], img_size);
        if (bgr.empty()) continue;
        if (i < batch_targets.size()) {
            draw_gt_boxes(bgr, batch_targets[i], img_size);
        }
        if (i < batch_detections.size()) {
            draw_pred_boxes(bgr, batch_detections[i], img_size);
        }
        images.push_back(std::move(bgr));
    }

    return images;
}

// ── 公开接口：GT 框（绿）+ 预测框（红）──
// 重构为 render_inference_cells + compose_grid 两段，输出与旧实现逐位一致。

cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int canvas_size)
{
    return compose_grid(
        render_inference_cells(batch_inputs, batch_targets, batch_detections, img_size),
        canvas_size);
}

#else

cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>&,
    const std::vector<std::vector<float>>&,
    int, int)
{
    return cv::Mat();
}

#endif

} // namespace AI::neural_network::data

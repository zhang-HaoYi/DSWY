// batch_visualizer.cpp - 训练批可视化实现

#include "AI/neural_network/data/batch_visualizer.h"
#include "AI/neural_network/models/class_palette.h"

#include <cmath>
#include <algorithm>

#ifdef USE_OPENCV
#include <cstdio>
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

using ::AI::neural_network::ClassColor;
using ::AI::neural_network::class_color_at;
using ::AI::neural_network::kClassPaletteBase;
using ::AI::neural_network::make_class_palette;

// 调色板规模上限：防止异常标注里的巨大 class_id 触发超长派生；越界仍按
// class_color_at 在 1024 以内兜底，超过上限回退首色（绘制不失败）。
constexpr std::size_t kMaxPreviewPaletteClasses = 1024;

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
    if (img_size <= 0 || static_cast<int>(chw.size()) < 3 * img_size * img_size) return cv::Mat();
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

// ClassColor 为 RGB，OpenCV 的 cv::Scalar 为 BGR 序
cv::Scalar to_bgr_scalar(const ClassColor& c) {
    return cv::Scalar(static_cast<double>(c.b), static_cast<double>(c.g),
                      static_cast<double>(c.r));
}

// 类别数：显式传入优先（num_classes<=0 时由 targets 及可选 detections 的最大
// class_id + 1 派生，兼容旧签名冻结调用方）。结果截到调色板上限。
std::size_t resolve_class_count(
    int num_classes,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>* batch_detections) {
    if (num_classes > 0) {
        return std::min(static_cast<std::size_t>(num_classes), kMaxPreviewPaletteClasses);
    }
    int max_cls = -1;
    for (const auto& target : batch_targets) {
        const std::size_t n = target.size() / 5;
        for (std::size_t b = 0; b < n; ++b) {
            const float raw = target[b * 5];
            if (!std::isfinite(raw)) continue;
            const int cls = static_cast<int>(raw);
            if (cls > max_cls) max_cls = cls;
        }
    }
    if (batch_detections != nullptr) {
        for (const auto& dets : *batch_detections) {
            for (const auto& d : dets) {
                if (!std::isfinite(d[4])) continue;
                const int cls = static_cast<int>(d[4]);
                if (cls > max_cls) max_cls = cls;
            }
        }
    }
    if (max_cls < 0) return 0;
    return std::min(static_cast<std::size_t>(max_cls) + 1, kMaxPreviewPaletteClasses);
}

// 按 class_id 取框色：负 id 归 0；调色板内直接取，越界交给 class_color_at 兜底，
// 超过上限回退首色，保证任何标注都能画完。
cv::Scalar color_for_class(const std::vector<ClassColor>& palette,
                           std::size_t class_count, int cls_id) {
    const std::size_t idx = (cls_id < 0) ? 0u : static_cast<std::size_t>(cls_id);
    if (idx < palette.size()) return to_bgr_scalar(palette[idx]);
    if (idx < kMaxPreviewPaletteClasses) {
        return to_bgr_scalar(class_color_at(idx, class_count));
    }
    if (palette.empty()) return to_bgr_scalar(kClassPaletteBase[0]);
    return to_bgr_scalar(palette.front());
}

// ── 在图上画 GT 框（按类别着色，2px 实线，标签 GT cls=N）──
void draw_gt_boxes(cv::Mat& img, const std::vector<float>& tgt, int img_size,
                   const std::vector<ClassColor>& palette, std::size_t class_count) {
    size_t num_boxes = tgt.size() / 5;
    for (size_t b = 0; b < num_boxes; ++b) {
        if (!std::isfinite(tgt[b * 5 + 0])) continue;
        int cls_id = static_cast<int>(tgt[b * 5 + 0]);
        // target [N,5] 为画布系归一化 ltrb：[cls,l,t,r,b]
        int x1 = std::max(0, static_cast<int>(tgt[b * 5 + 1] * img_size));
        int y1 = std::max(0, static_cast<int>(tgt[b * 5 + 2] * img_size));
        int x2 = std::min(img_size - 1, static_cast<int>(tgt[b * 5 + 3] * img_size));
        int y2 = std::min(img_size - 1, static_cast<int>(tgt[b * 5 + 4] * img_size));
        const cv::Scalar color = color_for_class(palette, class_count, cls_id);
        cv::rectangle(img, cv::Point(x1, y1), cv::Point(x2, y2), color, 2);
        cv::putText(img, "GT cls=" + std::to_string(cls_id),
                    cv::Point(x1, std::max(0, y1 - 5)),
                    cv::FONT_HERSHEY_SIMPLEX, 0.6, color, 2);
    }
}

// ── 在图上画预测框（按类别着色，1px 实线，标签 pred cls=N xx%）──
// detections 格式：画布系归一化 ltrb [l,t,r,b,class_id,confidence]
void draw_pred_boxes(cv::Mat& img,
                     const std::vector<std::array<float, 6>>& dets,
                     int img_size,
                     const std::vector<ClassColor>& palette, std::size_t class_count) {
    for (const auto& d : dets) {
        int cls_id = static_cast<int>(d[4]);
        float conf = d[5];
        int x1 = std::max(0, static_cast<int>(d[0] * img_size));
        int y1 = std::max(0, static_cast<int>(d[1] * img_size));
        int x2 = std::min(img_size - 1, static_cast<int>(d[2] * img_size));
        int y2 = std::min(img_size - 1, static_cast<int>(d[3] * img_size));
        const cv::Scalar color = color_for_class(palette, class_count, cls_id);
        // 预测线与 GT 同为类色时以 1px 细线区分（GT 为 2px 粗线）
        cv::rectangle(img, cv::Point(x1, y1), cv::Point(x2, y2), color, 1);
        char label[64];
        std::snprintf(label, sizeof(label), "pred cls=%d %.0f%%", cls_id, conf * 100.0f);
        cv::putText(img, label,
                    cv::Point(x1, std::max(0, y1 - 5)),
                    cv::FONT_HERSHEY_SIMPLEX, 0.5, color, 1);
    }
}

// ── 在图上画 GT 关键点（按所属框类别着色；深色描边 + 类色实心圆）──
// 门禁：valid、visibility>0、x/y 在 0..1、class_id>=0、slot>=0；其余跳过。
void draw_keypoints(cv::Mat& img,
                    const std::vector<PreviewKeypoint>& keypoints,
                    int img_size,
                    const std::vector<ClassColor>& palette, std::size_t class_count) {
    if (keypoints.empty() || img_size <= 0) return;
    const int radius = std::max(3, img_size / 80);
    for (const auto& kp : keypoints) {
        if (!kp.valid) continue;
        if (kp.class_id < 0 || kp.slot < 0) continue;
        if (!(kp.visibility > 0.0f)) continue;
        if (!std::isfinite(kp.x) || !std::isfinite(kp.y)) continue;
        if (kp.x < 0.0f || kp.x > 1.0f || kp.y < 0.0f || kp.y > 1.0f) continue;
        const int cx = std::clamp(
            static_cast<int>(std::lround(kp.x * static_cast<float>(img_size))), 0, img_size - 1);
        const int cy = std::clamp(
            static_cast<int>(std::lround(kp.y * static_cast<float>(img_size))), 0, img_size - 1);
        const cv::Scalar color = color_for_class(palette, class_count, kp.class_id);
        cv::circle(img, cv::Point(cx, cy), radius + 1, cv::Scalar(24, 24, 24), -1, cv::LINE_AA);
        cv::circle(img, cv::Point(cx, cy), radius, color, -1, cv::LINE_AA);
    }
}

// 共享绘图主体：仅画 GT 框（训练批次预览）
cv::Mat draw_batch_preview_impl(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints,
    int canvas_size) {
    const std::size_t class_count = resolve_class_count(num_classes, batch_targets, nullptr);
    const std::vector<ClassColor> palette = make_class_palette(class_count);

    std::vector<cv::Mat> images;
    images.reserve(batch_inputs.size());

    for (size_t i = 0; i < batch_inputs.size(); ++i) {
        cv::Mat bgr = chw_to_bgr(batch_inputs[i], img_size);
        if (bgr.empty()) continue;
        if (i < batch_targets.size()) {
            draw_gt_boxes(bgr, batch_targets[i], img_size, palette, class_count);
        }
        if (i < batch_keypoints.size()) {
            draw_keypoints(bgr, batch_keypoints[i], img_size, palette, class_count);
        }
        images.push_back(std::move(bgr));
    }

    return compose_grid(images, canvas_size);
}

// 共享绘图主体：GT 框 + 预测框 + GT 关键点逐样本原尺寸格子
std::vector<cv::Mat> render_inference_cells_impl(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints) {
    const std::size_t class_count =
        resolve_class_count(num_classes, batch_targets, &batch_detections);
    const std::vector<ClassColor> palette = make_class_palette(class_count);

    std::vector<cv::Mat> images;
    images.reserve(batch_inputs.size());

    for (size_t i = 0; i < batch_inputs.size(); ++i) {
        cv::Mat bgr = chw_to_bgr(batch_inputs[i], img_size);
        if (bgr.empty()) continue;
        if (i < batch_targets.size()) {
            draw_gt_boxes(bgr, batch_targets[i], img_size, palette, class_count);
        }
        if (i < batch_detections.size()) {
            draw_pred_boxes(bgr, batch_detections[i], img_size, palette, class_count);
        }
        if (i < batch_keypoints.size()) {
            // 关键点最后画：压在框线上也保持可见
            draw_keypoints(bgr, batch_keypoints[i], img_size, palette, class_count);
        }
        images.push_back(std::move(bgr));
    }

    return images;
}

} // anonymous namespace

// ── 公开接口：仅画 GT 框（旧签名，类别数由 targets 派生）──

cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int canvas_size)
{
    return draw_batch_preview_impl(batch_inputs, batch_targets, img_size, 0, {},
                                   canvas_size);
}

// ── 公开接口：GT 框 + GT 关键点（显式类别数）──

cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints,
    int canvas_size)
{
    return draw_batch_preview_impl(batch_inputs, batch_targets, img_size, num_classes,
                                   batch_keypoints, canvas_size);
}

// ── 公开接口：GT 框 + 预测框逐样本原尺寸格子（旧签名）──

std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size)
{
    return render_inference_cells_impl(batch_inputs, batch_targets, batch_detections,
                                       img_size, 0, {});
}

// ── 公开接口：GT 框 + 预测框 + GT 关键点逐样本原尺寸格子（显式类别数）──

std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints)
{
    return render_inference_cells_impl(batch_inputs, batch_targets, batch_detections,
                                       img_size, num_classes, batch_keypoints);
}

// ── 公开接口：GT 框 + 预测框拼图（旧签名）──

cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int canvas_size)
{
    return compose_grid(
        render_inference_cells_impl(batch_inputs, batch_targets, batch_detections,
                                    img_size, 0, {}),
        canvas_size);
}

// ── 公开接口：GT 框 + 预测框 + GT 关键点拼图（显式类别数）──

cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints,
    int canvas_size)
{
    return compose_grid(
        render_inference_cells_impl(batch_inputs, batch_targets, batch_detections,
                                    img_size, num_classes, batch_keypoints),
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

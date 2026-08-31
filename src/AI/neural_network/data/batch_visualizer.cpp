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

cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int window_size)
{
    size_t count = batch_inputs.size();
    if (count == 0) return cv::Mat();

    int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
    int rows = static_cast<int>(std::ceil(static_cast<double>(count) / cols));
    int cell_w = window_size / cols;
    int cell_h = window_size / rows;

    cv::Mat canvas(window_size, window_size, CV_8UC3, cv::Scalar(114, 114, 114));

    for (size_t i = 0; i < count; ++i) {
        const auto& img = batch_inputs[i];
        if (static_cast<int>(img.size()) < 3 * img_size * img_size) continue;

        int row = static_cast<int>(i / cols);
        int col = static_cast<int>(i % cols);
        int offset_x = col * cell_w;
        int offset_y = row * cell_h;

        // CHW float [0,1] → BGR uint8
        cv::Mat single(img_size, img_size, CV_8UC3);
        for (int y = 0; y < img_size; ++y) {
            for (int x = 0; x < img_size; ++x) {
                float r = img[0 * img_size * img_size + y * img_size + x];
                float g = img[1 * img_size * img_size + y * img_size + x];
                float b = img[2 * img_size * img_size + y * img_size + x];
                single.at<cv::Vec3b>(y, x) = cv::Vec3b(
                    static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f)),
                    static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f)),
                    static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f))
                );
            }
        }

        // 绘制所有 GT 框（flat 格式：cls,cx,cy,w,h, cls,cx,cy,w,h, ...）
        if (i < batch_targets.size()) {
            const auto& tgt = batch_targets[i];
            size_t num_boxes = tgt.size() / 5;
            for (size_t b = 0; b < num_boxes; ++b) {
                int cls_id = static_cast<int>(tgt[b * 5 + 0]);
                float cx = tgt[b * 5 + 1] * img_size;
                float cy = tgt[b * 5 + 2] * img_size;
                float bw = tgt[b * 5 + 3] * img_size;
                float bh = tgt[b * 5 + 4] * img_size;
                int x1 = std::max(0, static_cast<int>(cx - bw / 2));
                int y1 = std::max(0, static_cast<int>(cy - bh / 2));
                int x2 = std::min(img_size - 1, static_cast<int>(cx + bw / 2));
                int y2 = std::min(img_size - 1, static_cast<int>(cy + bh / 2));
                cv::rectangle(single, cv::Point(x1, y1), cv::Point(x2, y2),
                              cv::Scalar(0, 255, 0), 2);
                cv::putText(single, "cls=" + std::to_string(cls_id),
                            cv::Point(x1, std::max(0, y1 - 5)),
                            cv::FONT_HERSHEY_SIMPLEX, 0.6,
                            cv::Scalar(0, 255, 0), 2);
            }
        }

        cv::Mat resized;
        cv::resize(single, resized, cv::Size(cell_w, cell_h));
        int paste_w = std::min(cell_w, window_size - offset_x);
        int paste_h = std::min(cell_h, window_size - offset_y);
        resized(cv::Rect(0, 0, paste_w, paste_h))
            .copyTo(canvas(cv::Rect(offset_x, offset_y, paste_w, paste_h)));
    }

    return canvas;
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

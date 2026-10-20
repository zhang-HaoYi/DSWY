// letterbox.cpp - YOLOv8 letterbox 前向/逆向变换实现
//
// 正向算法与 detect_dataset.cpp 原 load_and_letterbox 逐位一致：
// - scale = img_size / max(w, h)（等比缩放）
// - new_w/new_h 与 pad 均按 int 截断（画布系）
// - padding 预填 114/255（YOLOv8 灰底），最近邻采样回填有效区域
// - 通道顺序 BGR → RGB，输出 NCHW float [0,1]

#include "AI/neural_network/data/letterbox.h"

#include <algorithm>

namespace AI::neural_network::data {

letterbox_meta compute_letterbox_meta(int width, int height, size_t img_size) {
    letterbox_meta meta;
    if (width <= 0 || height <= 0 || img_size == 0) return meta;  // 非法输入返回占位 0

    // letterbox：等比缩放后居中，四周灰色 padding（与 detect_dataset 旧实现逐位一致）
    float lb_scale = static_cast<float>(img_size) / static_cast<float>(std::max(width, height));
    int new_w = static_cast<int>(width * lb_scale);
    int new_h = static_cast<int>(height * lb_scale);
    int pad_x = static_cast<int>((static_cast<int>(img_size) - new_w) / 2);
    int pad_y = static_cast<int>((static_cast<int>(img_size) - new_h) / 2);

    meta.scale = lb_scale;
    meta.pad_x = static_cast<float>(pad_x);
    meta.pad_y = static_cast<float>(pad_y);
    meta.orig_w = width;
    meta.orig_h = height;
    meta.canvas_size = static_cast<int>(img_size);
    return meta;
}

mylib::result<core::aligned_vector<float>> letterbox_bgr_to_nchw(
    const uint8_t* bgr,
    int width,
    int height,
    size_t img_size,
    letterbox_meta& meta)
{
    if (bgr == nullptr || width <= 0 || height <= 0 || img_size == 0) {
        return mylib::result<core::aligned_vector<float>>::failure(
            mylib::error_code::invalid_argument,
            "letterbox_bgr_to_nchw: 非法输入（空指针或宽高/目标尺寸 <= 0）");
    }

    // letterbox 几何元数据统一由 compute_letterbox_meta 推导（单一事实源，位级一致契约）
    meta = compute_letterbox_meta(width, height, img_size);
    const int new_w = static_cast<int>(meta.scale * static_cast<float>(width));
    const int new_h = static_cast<int>(meta.scale * static_cast<float>(height));
    const int pad_x = static_cast<int>(meta.pad_x);
    const int pad_y = static_cast<int>(meta.pad_y);

    size_t flat_size = 3u * img_size * img_size;
    core::aligned_vector<float> out(flat_size, 114.0f / 255.0f);  // 灰色 padding

    // 采样区可能为 0（极端宽高比）：仅保留 padding（数值行为与原实现一致）
    if (new_w <= 0 || new_h <= 0) {
        return mylib::result<core::aligned_vector<float>>::success(std::move(out));
    }

    for (int c = 0; c < 3; ++c) {
        for (int nh = 0; nh < new_h; ++nh) {
            int sh = nh * height / new_h;  // 最近邻采样源行
            for (int nw = 0; nw < new_w; ++nw) {
                int sw = nw * width / new_w;  // 最近邻采样源列
                // OpenCV BGR → RGB 通道交换
                int src_c = 2 - c;
                int src_idx = (sh * width + sw) * 3 + src_c;
                size_t dst_idx = static_cast<size_t>(c) * img_size * img_size
                               + static_cast<size_t>(nh + pad_y) * img_size
                               + static_cast<size_t>(nw + pad_x);
                if (src_idx < width * height * 3) {
                    out[dst_idx] = bgr[src_idx] / 255.0f;
                }
            }
        }
    }
    return mylib::result<core::aligned_vector<float>>::success(std::move(out));
}

pixel_box unletterbox(const letterbox_meta& meta,
                      float l, float t, float r, float b)
{
    pixel_box pb;
    const float canvas = static_cast<float>(meta.canvas_size);
    const float scale = (meta.scale > 0.0f) ? meta.scale : 1.0f;

    // 画布归一化坐标 → 画布像素 → 减 padding → 除 scale 还原原图坐标
    pb.l = (l * canvas - meta.pad_x) / scale;
    pb.t = (t * canvas - meta.pad_y) / scale;
    pb.r = (r * canvas - meta.pad_x) / scale;
    pb.b = (b * canvas - meta.pad_y) / scale;

    // 越界钳制到原图边界
    const float w_max = static_cast<float>(meta.orig_w);
    const float h_max = static_cast<float>(meta.orig_h);
    pb.l = std::min(std::max(pb.l, 0.0f), w_max);
    pb.t = std::min(std::max(pb.t, 0.0f), h_max);
    pb.r = std::min(std::max(pb.r, 0.0f), w_max);
    pb.b = std::min(std::max(pb.b, 0.0f), h_max);
    return pb;
}

void map_box_back(const letterbox_meta& meta,
                  float l, float t, float r, float b,
                  int& x1, int& y1, int& x2, int& y2)
{
    pixel_box pb = unletterbox(meta, l, t, r, b);
    x1 = static_cast<int>(pb.l + 0.5f);
    y1 = static_cast<int>(pb.t + 0.5f);
    x2 = static_cast<int>(pb.r + 0.5f);
    y2 = static_cast<int>(pb.b + 0.5f);
}

} // namespace AI::neural_network::data

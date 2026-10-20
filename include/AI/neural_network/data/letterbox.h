// letterbox.h - YOLOv8 letterbox 前向/逆向变换（训练与推理共用的公共实现）
//
// 功能：
// - 正向 letterbox：HWC uint8 BGR 图 → NCHW float [0,1]（RGB 通道、等比缩放、灰 114 居中 padding），
//   并回填 letterbox_meta（scale / pad_x / pad_y / orig_w / orig_h）
// - 逆变换：画布系归一化检测框（l,t,r,b 各 0~1）→ 原图像素框（越界钳制）
//
// 数值语义：与 detect_dataset.cpp 原 load_and_letterbox 逐位一致
//（scale = img_size / max(w,h)，new_w/new_h 取整截断，pad 居中取整，padding 值 114/255）
// 单一事实源：letterbox 几何元数据（scale/pad/orig/canvas）统一由
// compute_letterbox_meta 推导，letterbox_bgr_to_nchw 内部调用该助手回填 meta——
// 两者对同一输入的 meta 必须逐字段位级一致（见 compute_letterbox_meta 契约）。
//
// 设计约束：
// - 不依赖 OpenCV（裸指针输入），USE_OPENCV 未启用时也可编译
// - 全程 mylib::result，不抛异常

#pragma once

#include <cstddef>
#include <cstdint>

#include "mylib/result.hpp"
#include "AI/neural_network/core/aligned_allocator.h"

namespace AI::neural_network::data {

// letterbox 元数据（正向变换时回填，供逆变换还原原图坐标）
struct letterbox_meta {
    float scale = 1.0f;   // 等比缩放系数（画布像素 / 原图像素）
    float pad_x = 0.0f;   // 水平 padding（像素，画布系）
    float pad_y = 0.0f;   // 垂直 padding（像素，画布系）
    int   orig_w = 0;     // 原图宽（像素）
    int   orig_h = 0;     // 原图高（像素）
    int   canvas_size = 0; // letterbox 画布边长（像素，即 img_size）
};

// 逆变换结果：原图像素坐标框（已钳制到原图边界内）
struct pixel_box {
    float l = 0.0f;
    float t = 0.0f;
    float r = 0.0f;
    float b = 0.0f;
};

// 纯算术推导 letterbox 元数据（不接触像素，供无像素持有方——如异步推理的主线程
// 提交侧——在 worker 侧做变换前先算出画布→原图映射供绘制，避免重复持帧）。
// @param width    原图宽（像素）
// @param height   原图高（像素）
// @param img_size letterbox 目标尺寸（正方形画布边长）
// @return 元数据；非法输入（宽高/目标尺寸 <= 0）返回填 0 的占位 meta
// 契约：letterbox_bgr_to_nchw 回填的 meta 必须与本函数对同一 (width,height,img_size)
// 的返回值逐字段位级一致（实现侧单一事实源：letterbox 内部调用本助手）。
letterbox_meta compute_letterbox_meta(int width, int height, size_t img_size);

// 正向 letterbox：HWC uint8 BGR 图 → NCHW float [0,1]（RGB、等比缩放、灰 114 居中 padding）
// @param bgr      HWC 布局的 uint8 BGR 像素数据（行优先，长度 width*height*3）
// @param width    原图宽（像素）
// @param height   原图高（像素）
// @param img_size letterbox 目标尺寸（正方形画布边长，如 640）
// @param meta     输出：letterbox 元数据（供 unletterbox 逆变换）
// @return NCHW float 数组，容量 3*img_size*img_size，值域 [0,1]
mylib::result<core::aligned_vector<float>> letterbox_bgr_to_nchw(
    const uint8_t* bgr,
    int width,
    int height,
    size_t img_size,
    letterbox_meta& meta);

// 逆变换：画布系归一化检测框（l,t,r,b 各 0~1）→ 原图像素框（越界钳制到 [0,orig_w]×[0,orig_h]）
pixel_box unletterbox(const letterbox_meta& meta,
                      float l, float t, float r, float b);

// 逆变换辅助（int 输出版）：画布系归一化框 → 原图像素整数框（四舍五入并钳制）
void map_box_back(const letterbox_meta& meta,
                  float l, float t, float r, float b,
                  int& x1, int& y1, int& x2, int& y2);

} // namespace AI::neural_network::data

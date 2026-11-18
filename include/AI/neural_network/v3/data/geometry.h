// geometry.h - V3 T8 数据层（P2）：点级几何变换（与框同源、可逆）
//
// 口径（与真源 ultralytics letterbox / 本项目 FLIP_IDX 对齐）：
//   - letterbox = 等比缩放 + 居中 padding：ratio = min(dst/src)，pad = (dst - src*ratio)/2；
//     返回 ratio / pad / forward / inverse 两套仿射，供反算与检查；
//   - 水平翻转：**像素域** x' = (W - 1) - x（真源 flip_idx=(0,1,2) 恒等 ⇒ 槽位索引不变，
//     本模块不交换 slot，只镜像坐标）；
//   - 框与点必须走同一变换函数族：box 的四个角由 map_point() 逐点映射，不使用单独的
//     框中心/宽高公式（否则点与框会出现不同源误差）；
//   - 归一化 ⇄ 像素：x_px = x_norm × W，x_norm = x_px / W（真源 §5.5 的 cx=(x1+x2)/2/W 口径）。
//
// 可逆性口径（写在用例与本文件里，不是口头声明）：
//   - **像素域整数坐标**：flip 两次 == 原值（位级相等 ==）；letterbox 正逆变换在
//     ratio 为二进制精确值（如 0.5）时误差 0；一般 ratio 下误差 ≤ 1 ulp（double 乘除各一次），
//     用例打印实测 max|err| 并断言 ≤ 1e-9（像素域）。
//   - **归一化域**：往返误差 ≤ 1e-12（含除以 W 的两次 double 舍入；无法位级相等，理由如上）。
//   - vis==0 的 slot 坐标是 schema 要求的字面量 0（真源 §4.3），变换后**保持 (0,0)**，
//     不参与映射 —— 否则变换自身会造出「vis=0 但坐标非 0」的非法样本。该规则对正逆变换
//     对称，故不影响可逆性断言。
//
// 错误码：V3D3012 几何参数非法（src/dst/scale 非正、非有限）。

#pragma once

#include <cstdint>

#include "AI/neural_network/v3/data/dataset.h"
#include "AI/neural_network/v3/data/schema.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::data {

struct PointD {
    double x = 0.0;
    double y = 0.0;
};

struct BoxD {
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
};

// 像素域仿射：x' = sx*x + tx，y' = sy*y + ty
struct Affine {
    double sx = 1.0;
    double sy = 1.0;
    double tx = 0.0;
    double ty = 0.0;
};

PointD map_point(const Affine& a, const PointD& p);
PointD map_point_inverse(const Affine& a, const PointD& p);
// 四角都走 map_point（同源）
BoxD map_box(const Affine& a, const BoxD& b);
BoxD map_box_inverse(const Affine& a, const BoxD& b);

// letterbox：等比缩放 + 居中 padding
struct Letterbox {
    std::int64_t src_w = 0;
    std::int64_t src_h = 0;
    std::int64_t dst_w = 0;
    std::int64_t dst_h = 0;
    double ratio = 1.0;   // 等比缩放系数（供反算）
    std::int64_t new_w = 0;
    std::int64_t new_h = 0;
    double pad_x = 0.0;   // 左 padding（供反算）
    double pad_y = 0.0;   // 上 padding
    Affine forward;       // 源像素 → 目标像素
    Affine inverse;       // 目标像素 → 源像素
};

mylib::result<Letterbox> make_letterbox(std::int64_t src_w, std::int64_t src_h,
                                        std::int64_t dst_w, std::int64_t dst_h);
// 显式等比缩放（不带 padding）；scale<=0 或非有限 ⇒ V3D3012
mylib::result<Affine> make_scale_affine(double scale_x, double scale_y);

// 水平翻转（像素域，W = 图像宽）：x' = (W - 1) - x
PointD flip_point_h(const PointD& p, double width);
BoxD flip_box_h(const BoxD& b, double width);

// 样本级变换：归一化 → 像素（用样本 width/height）→ 变换 → 归一化（用 dst_w/dst_h）。
// vis==0 的 slot 保持 (0,0)。返回的新样本 image 名不变、width/height = dst。
mylib::result<Sample> apply_affine(const Sample& sample, const Affine& a,
                                   std::int64_t dst_w, std::int64_t dst_h);
mylib::result<Sample> apply_letterbox(const Sample& sample, const Letterbox& lb);
mylib::result<Sample> unletterbox(const Sample& sample, const Letterbox& lb);
mylib::result<Sample> apply_flip_h(const Sample& sample);

}  // namespace AI::neural_network::v3::data

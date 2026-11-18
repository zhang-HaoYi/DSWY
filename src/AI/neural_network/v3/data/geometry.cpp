// geometry.cpp - V3 T8 数据层：letterbox / 缩放 / 水平翻转（框与点同源、可逆）（P2）

#include "AI/neural_network/v3/data/geometry.h"

#include <algorithm>
#include <cmath>

namespace AI::neural_network::v3::data {

namespace {

bool finite_positive(double v) { return std::isfinite(v) && v > 0.0; }

mylib::result<void> geometry_error(const std::string& detail) {
    return mylib::result<void>::failure(
        mylib::error_code::invalid_argument,
        data_error_code(DataError::geometry_invalid) + " " + detail);
}

}  // namespace

PointD map_point(const Affine& a, const PointD& p) {
    return PointD{a.sx * p.x + a.tx, a.sy * p.y + a.ty};
}

PointD map_point_inverse(const Affine& a, const PointD& p) {
    return PointD{(p.x - a.tx) / a.sx, (p.y - a.ty) / a.sy};
}

BoxD map_box(const Affine& a, const BoxD& b) {
    // 四角都走 map_point ⇒ 与关键点同一个变换函数族（不是单独的框中心/宽高公式）
    const PointD p1 = map_point(a, PointD{b.x1, b.y1});
    const PointD p2 = map_point(a, PointD{b.x2, b.y2});
    return BoxD{std::min(p1.x, p2.x), std::min(p1.y, p2.y), std::max(p1.x, p2.x),
                std::max(p1.y, p2.y)};
}

BoxD map_box_inverse(const Affine& a, const BoxD& b) {
    const PointD p1 = map_point_inverse(a, PointD{b.x1, b.y1});
    const PointD p2 = map_point_inverse(a, PointD{b.x2, b.y2});
    return BoxD{std::min(p1.x, p2.x), std::min(p1.y, p2.y), std::max(p1.x, p2.x),
                std::max(p1.y, p2.y)};
}

mylib::result<Letterbox> make_letterbox(std::int64_t src_w, std::int64_t src_h,
                                        std::int64_t dst_w, std::int64_t dst_h) {
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return mylib::result<Letterbox>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::geometry_invalid) + " letterbox 尺寸必须 > 0：src=" +
                std::to_string(src_w) + "x" + std::to_string(src_h) + " dst=" +
                std::to_string(dst_w) + "x" + std::to_string(dst_h));
    }
    Letterbox lb;
    lb.src_w = src_w;
    lb.src_h = src_h;
    lb.dst_w = dst_w;
    lb.dst_h = dst_h;
    const double rx = static_cast<double>(dst_w) / static_cast<double>(src_w);
    const double ry = static_cast<double>(dst_h) / static_cast<double>(src_h);
    lb.ratio = std::min(rx, ry);
    if (!finite_positive(lb.ratio)) {
        return mylib::result<Letterbox>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::geometry_invalid) + " letterbox ratio 非法");
    }
    lb.new_w = static_cast<std::int64_t>(std::llround(static_cast<double>(src_w) * lb.ratio));
    lb.new_h = static_cast<std::int64_t>(std::llround(static_cast<double>(src_h) * lb.ratio));
    lb.pad_x = (static_cast<double>(dst_w) - static_cast<double>(lb.new_w)) / 2.0;
    lb.pad_y = (static_cast<double>(dst_h) - static_cast<double>(lb.new_h)) / 2.0;
    lb.forward = Affine{lb.ratio, lb.ratio, lb.pad_x, lb.pad_y};
    lb.inverse = Affine{1.0 / lb.ratio, 1.0 / lb.ratio, -lb.pad_x / lb.ratio,
                        -lb.pad_y / lb.ratio};
    return mylib::result<Letterbox>::success(lb);
}

mylib::result<Affine> make_scale_affine(double scale_x, double scale_y) {
    if (!finite_positive(scale_x) || !finite_positive(scale_y)) {
        return mylib::result<Affine>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::geometry_invalid) + " scale 必须是有限正数，收到 " +
                std::to_string(scale_x) + ", " + std::to_string(scale_y));
    }
    Affine a;
    a.sx = scale_x;
    a.sy = scale_y;
    a.tx = 0.0;
    a.ty = 0.0;
    return mylib::result<Affine>::success(a);
}

PointD flip_point_h(const PointD& p, double width) {
    // 像素域 x' = (W - 1) - x；槽位索引不变（真源 FLIP_IDX=(0,1,2) 恒等，不交换 slot）
    return PointD{(width - 1.0) - p.x, p.y};
}

BoxD flip_box_h(const BoxD& b, double width) {
    const PointD p1 = flip_point_h(PointD{b.x1, b.y1}, width);
    const PointD p2 = flip_point_h(PointD{b.x2, b.y2}, width);
    return BoxD{std::min(p1.x, p2.x), std::min(p1.y, p2.y), std::max(p1.x, p2.x),
                std::max(p1.y, p2.y)};
}

mylib::result<Sample> apply_affine(const Sample& sample, const Affine& a,
                                   std::int64_t dst_w, std::int64_t dst_h) {
    if (sample.width <= 0 || sample.height <= 0 || dst_w <= 0 || dst_h <= 0) {
        return mylib::result<Sample>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::geometry_invalid) + " 变换的源/目标尺寸必须 > 0");
    }
    if (!finite_positive(a.sx) || !finite_positive(a.sy)) {
        return mylib::result<Sample>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::geometry_invalid) + " 仿射缩放必须有限正数");
    }
    const double sw = static_cast<double>(sample.width);
    const double sh = static_cast<double>(sample.height);
    const double dw = static_cast<double>(dst_w);
    const double dh = static_cast<double>(dst_h);
    Sample out;
    out.image = sample.image;
    out.width = dst_w;
    out.height = dst_h;
    out.instances.reserve(sample.instances.size());
    for (const auto& inst : sample.instances) {
        Instance o;
        o.class_id = inst.class_id;
        // 框：归一化 → 像素四角 → 同一个 map_box → 归一化
        const BoxD px{(inst.box.cx - inst.box.w / 2.0) * sw,
                      (inst.box.cy - inst.box.h / 2.0) * sh,
                      (inst.box.cx + inst.box.w / 2.0) * sw,
                      (inst.box.cy + inst.box.h / 2.0) * sh};
        const BoxD mapped = map_box(a, px);
        o.box.cx = (mapped.x1 + mapped.x2) / 2.0 / dw;
        o.box.cy = (mapped.y1 + mapped.y2) / 2.0 / dh;
        o.box.w = (mapped.x2 - mapped.x1) / dw;
        o.box.h = (mapped.y2 - mapped.y1) / dh;
        o.kpts.reserve(inst.kpts.size());
        for (const auto& p : inst.kpts) {
            if (p.vis == 0) {
                o.kpts.push_back(Point{0.0, 0.0, 0});  // schema：vis=0 坐标写字面量 0
                continue;
            }
            const PointD mapped_p = map_point(a, PointD{p.x * sw, p.y * sh});
            o.kpts.push_back(Point{mapped_p.x / dw, mapped_p.y / dh, p.vis});
        }
        out.instances.push_back(std::move(o));
    }
    return mylib::result<Sample>::success(std::move(out));
}

mylib::result<Sample> apply_letterbox(const Sample& sample, const Letterbox& lb) {
    return apply_affine(sample, lb.forward, lb.dst_w, lb.dst_h);
}

mylib::result<Sample> unletterbox(const Sample& sample, const Letterbox& lb) {
    return apply_affine(sample, lb.inverse, lb.src_w, lb.src_h);
}

mylib::result<Sample> apply_flip_h(const Sample& sample) {
    if (sample.width <= 0 || sample.height <= 0) {
        return mylib::result<Sample>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::geometry_invalid) + " 翻转需要 width/height > 0");
    }
    const double w = static_cast<double>(sample.width);
    const double h = static_cast<double>(sample.height);
    Sample out;
    out.image = sample.image;
    out.width = sample.width;
    out.height = sample.height;
    out.instances.reserve(sample.instances.size());
    for (const auto& inst : sample.instances) {
        Instance o;
        o.class_id = inst.class_id;
        const BoxD px{(inst.box.cx - inst.box.w / 2.0) * w,
                      (inst.box.cy - inst.box.h / 2.0) * h,
                      (inst.box.cx + inst.box.w / 2.0) * w,
                      (inst.box.cy + inst.box.h / 2.0) * h};
        const BoxD mapped = flip_box_h(px, w);
        o.box.cx = (mapped.x1 + mapped.x2) / 2.0 / w;
        o.box.cy = (mapped.y1 + mapped.y2) / 2.0 / h;
        o.box.w = (mapped.x2 - mapped.x1) / w;
        o.box.h = (mapped.y2 - mapped.y1) / h;
        o.kpts.reserve(inst.kpts.size());
        for (const auto& p : inst.kpts) {
            if (p.vis == 0) {
                o.kpts.push_back(Point{0.0, 0.0, 0});
                continue;
            }
            const PointD mapped_p = flip_point_h(PointD{p.x * w, p.y * h}, w);
            o.kpts.push_back(Point{mapped_p.x / w, mapped_p.y / h, p.vis});
        }
        out.instances.push_back(std::move(o));
    }
    return mylib::result<Sample>::success(std::move(out));
}

}  // namespace AI::neural_network::v3::data

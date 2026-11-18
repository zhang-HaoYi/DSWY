// safety_zone.cpp - V3 T6 安全区几何 / 最近保护区作物 / u 映射 / allowed_offset
//
// 逐字对齐 E:\...\python\除草机-框选-关键点模型\src\safety.py 的实现与不变量：
// - 框内点短路（rect/ellipse 都必须返回 0，D2 修复点）；
// - 椭圆横向半轴 max(框半宽, (框半宽+margin)×ratio)（D2 第二层修复点）；
// - d = min(d_box)、in_zone = (min(d_zone) <= eps)，两个 argmin 分开记（D1 修复点）；
// - allowed_offset 下限**不**截断（负值有意义）；
// - u 分段线性 + 越界钳制，恒 > 0。
// ★ mm_per_px 是占位值：本文件的毫米量不得当安全结论。

#include "AI/neural_network/v3/run/processors/safety_zone.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace AI::neural_network::v3::run::processors {

namespace {
constexpr double kEps = 1e-9;
constexpr double kTwoPi = 6.283185307179586476925286766559;

double sq_dist_to_ellipse_point(double px, double py, double cx, double cy,
                                double a, double b, double theta) {
    const double dx = px - cx - a * std::cos(theta);
    const double dy = py - cy - b * std::sin(theta);
    return dx * dx + dy * dy;
}
}  // namespace

double rect_distance(double px, double py, const std::array<double, 4>& box) noexcept {
    const double dx = std::max({box[0] - px, 0.0, px - box[2]});
    const double dy = std::max({box[1] - py, 0.0, py - box[3]});
    return std::hypot(dx, dy);
}

double ellipse_distance(double px, double py, double cx, double cy, double a,
                        double b) noexcept {
    if (a <= kEps || b <= kEps) {
        // 退化椭圆：按矩形距离处理，避免除零
        return rect_distance(px, py, {cx - a, cy - b, cx + a, cy + b});
    }
    // 椭圆内（归一化半径 <= 1）直接 0
    const double nx = (px - cx) / a;
    const double ny = (py - cy) / b;
    if (nx * nx + ny * ny <= 1.0) return 0.0;

    // 角度粗扫：找最小值所在区间（固定样本数 ⇒ 确定性）
    const double step = kTwoPi / static_cast<double>(kEllipseScan);
    int best_i = 0;
    double best_v = sq_dist_to_ellipse_point(px, py, cx, cy, a, b, 0.0);
    for (int i = 1; i < kEllipseScan; ++i) {
        const double v = sq_dist_to_ellipse_point(
            px, py, cx, cy, a, b, static_cast<double>(i) * step);
        if (v < best_v) {
            best_v = v;
            best_i = i;
        }
    }
    double lo = static_cast<double>(best_i - 1) * step;
    double hi = static_cast<double>(best_i + 1) * step;
    // 三分细化（固定迭代次数 ⇒ 确定性）
    for (int it = 0; it < kEllipseRefine; ++it) {
        const double m1 = lo + (hi - lo) / 3.0;
        const double m2 = hi - (hi - lo) / 3.0;
        if (sq_dist_to_ellipse_point(px, py, cx, cy, a, b, m1) <=
            sq_dist_to_ellipse_point(px, py, cx, cy, a, b, m2)) {
            hi = m2;
        } else {
            lo = m1;
        }
    }
    const double theta = 0.5 * (lo + hi);
    const double sq = sq_dist_to_ellipse_point(px, py, cx, cy, a, b, theta);
    return std::sqrt(std::max(0.0, sq));
}

double zone_distance(double px, double py, const std::array<double, 4>& box,
                     double margin_px, ZoneGeometry geometry,
                     double ellipse_axis_ratio) noexcept {
    const double x1 = box[0], y1 = box[1], x2 = box[2], y2 = box[3];
    const double m = std::max(0.0, margin_px);
    // ★ 不变量第 1 层（D2）：框内点（含边界）短路返回 0 —— rect 本来满足，
    //   这里对两种几何统一处理，避免以后改 rect 分支把不变量弄丢。
    if (rect_distance(px, py, box) <= kEps) return 0.0;

    if (geometry == ZoneGeometry::ellipse) {
        const double cx = 0.5 * (x1 + x2);
        const double cy = 0.5 * (y1 + y2);
        const double half_w = 0.5 * (x2 - x1);
        const double half_h = 0.5 * (y2 - y1);
        // ★ 不变量第 2 层（D2）：横向半轴不得小于框半宽（否则框外紧邻 1 px 的距离
        //   会从 0 跳到「框半宽 − 半轴」，形成非单调空隙）。
        const double a = std::max(half_w, (half_w + m) * ellipse_axis_ratio);
        const double b = half_h + m;
        return ellipse_distance(px, py, cx, cy, a, b);
    }
    return rect_distance(px, py, {x1 - m, y1 - m, x2 + m, y2 + m});
}

std::array<double, 2> protected_stem_base(const std::array<double, 4>& box) noexcept {
    // 芦笋的茎基点估计：框底边中点。**估计**而非测量，只作交叉核对量记录，
    // 不参与安全判定（否则等于偷偷给芦笋造了一个关键点）。
    return {0.5 * (box[0] + box[2]), box[3]};
}

NearestProtected nearest_protected(const std::array<double, 2>& kp_xy,
                                   const std::vector<std::array<double, 4>>& boxes,
                                   const PostprocessConfig& cfg) {
    NearestProtected out;
    const double px = kp_xy[0], py = kp_xy[1];
    if (boxes.empty()) {
        // 本帧没有任何保护区作物框：不存在距离约束（不是「一个很大的距离」）。
        return out;
    }
    const double margin = margin_px(cfg);
    const ZoneGeometry geom = cfg.safety_zone.geometry;
    const double ratio = cfg.safety_zone.ellipse_axis_ratio;

    double best_box = std::numeric_limits<double>::infinity();
    double best_zone = std::numeric_limits<double>::infinity();
    double best_stem = std::numeric_limits<double>::infinity();
    out.zone_distances.reserve(boxes.size());
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& box = boxes[i];
        const double d_zone = zone_distance(px, py, box, margin, geom, ratio);
        const double d_box = zone_distance(px, py, box, 0.0, geom, ratio);
        out.zone_distances.push_back(d_zone);
        // ★ 两个量各自比较、各自记录下标；不许用其中一个的下标去取另一个的值（D1）。
        if (d_box < best_box) {
            best_box = d_box;
            out.index = static_cast<int>(i);
            const auto stem = protected_stem_base(box);
            best_stem = std::hypot(px - stem[0], py - stem[1]);
        }
        if (d_zone < best_zone) {
            best_zone = d_zone;
            out.zone_index = static_cast<int>(i);
        }
    }
    out.d_box_px = best_box;
    out.d_zone_px = best_zone;
    out.d_stem_px = best_stem;
    out.in_zone = best_zone <= kEps;
    return out;
}

double uncertainty_from_conf(double kp_conf, const std::vector<double>& anchors,
                             const std::vector<double>& u_values) {
    // 长度/单调性由 validate_postprocess_config 保证；这里仍防御性返回端点值。
    if (anchors.size() < 2 || anchors.size() != u_values.size()) {
        return u_values.empty() ? 0.0 : u_values.back();
    }
    const double conf = kp_conf;
    if (conf <= anchors.front()) return u_values.front();
    if (conf >= anchors.back()) return u_values.back();
    for (std::size_t i = 1; i < anchors.size(); ++i) {
        if (conf <= anchors[i]) {
            const double x0 = anchors[i - 1], x1 = anchors[i];
            const double u0 = u_values[i - 1], u1 = u_values[i];
            const double span = x1 - x0;
            if (span <= kEps) return u1;
            const double t = (conf - x0) / span;
            return u0 + t * (u1 - u0);
        }
    }
    return u_values.back();
}

OffsetResult allowed_offset_from_distance(std::optional<double> d_mm, double kp_conf,
                                          const PostprocessConfig& cfg) {
    OffsetResult r;
    r.d_mm = d_mm;
    r.r_spot_mm = cfg.offset.r_spot_mm;
    r.margin_mm = cfg.safety_zone.margin_mm;
    r.u_mm = uncertainty_from_conf(kp_conf, cfg.offset.u_conf_anchors,
                                   cfg.offset.u_mm_at_anchors);
    r.action = cfg.offset.below_min_tol_action;
    double raw = 0.0;
    if (!d_mm.has_value()) {
        // 本帧无保护区作物框：不存在距离约束 ⇒ 取上限。这不等于「安全」。
        raw = cfg.offset.max_offset_mm;
        r.unbounded = true;
    } else {
        raw = std::min(cfg.offset.max_offset_mm,
                       *d_mm - cfg.offset.r_spot_mm - cfg.safety_zone.margin_mm -
                           r.u_mm);
    }
    r.allowed_offset = raw;
    r.below_min_tol = raw < cfg.offset.min_tol_mm;
    // 下限**不**截断：截断会让「allowed_offset < min_tol」永假（§5.3）。
    // clamped 只给需要「可用数值」的下游，记录里始终写未截断值。
    r.allowed_offset_clamped = std::max(raw, cfg.offset.min_tol_mm);
    return r;
}

}  // namespace AI::neural_network::v3::run::processors

// decode.cpp - V3 T6 无状态解码实现（NMS / 类别条件 gather / 框滤基础算子）
//
// 逐字对齐 Python src/postprocess.py 的 nms_per_class / 第 2 步 gather / 第 3 步框滤：
// - conf 用**严格大于**（score > conf_thr）；
// - NMS 贪心：按分数降序保留，抑制与已保留框 IoU > iou_thr 的候选；
// - 同分 tie-break 取 anchor 下标升序 ⇒ 同输入同输出（确定性）。
// - gather 只取**本类那一个 slot** 的第一个关键点；作物类结构上无通道 ⇒ 恒 nullopt。

#include "AI/neural_network/v3/run/processors/decode.h"

#include <algorithm>
#include <cmath>

namespace AI::neural_network::v3::run::processors {

namespace {

mylib::result<void> bad(const char* code, const std::string& msg) {
    return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                        std::string(code) + " " + msg);
}

}  // namespace

std::int64_t HeadBinding::crop_class_count() const noexcept {
    std::int64_t n = 0;
    for (const auto& c : classes) {
        if (c.crop) ++n;
    }
    return n;
}

mylib::result<HeadBinding> make_head_binding(const HeadLayout& layout,
                                             const std::vector<std::string>& class_names,
                                             const std::vector<bool>& crop_flags) {
    auto fail = [](const std::string& msg) {
        return mylib::result<HeadBinding>::failure(mylib::error_code::invalid_argument,
                                                   "V3P1003 " + msg);
    };
    const std::size_t nc = static_cast<std::size_t>(layout.num_classes);
    if (layout.class_kpt_channels.size() != nc ||
        layout.class_kpt_offset.size() != nc) {
        return fail("HeadLayout 的类别通道列表长度与 num_classes 不一致");
    }
    if (class_names.size() != nc) return fail("class_names 数量与 num_classes 不一致");
    if (crop_flags.size() != nc) return fail("crop_flags 数量与 num_classes 不一致");

    HeadBinding out;
    out.num_classes = layout.num_classes;
    out.kpt_channels = layout.kpt_channels;
    out.classes.resize(nc);
    for (std::size_t c = 0; c < nc; ++c) {
        ClassKptBinding b;
        b.class_id = static_cast<std::int64_t>(c);
        b.name = class_names[c];
        b.crop = crop_flags[c];
        b.kpt_channels = layout.class_kpt_channels[c];
        if (b.crop) {
            // 一级作物：结构上无关键点通道。声明了通道 ⇒ 结构冲突（V3P1003）。
            if (b.kpt_channels != 0) {
                return fail("一级作物类声明了关键点通道（结构冲突）: " + b.name);
            }
            b.has_keypoints = false;
            b.slot = -1;
            b.kpt_channel = -1;
        } else if (b.kpt_channels > 0) {
            b.has_keypoints = true;
            b.kpt_channel = layout.class_kpt_offset[c];
            if (b.kpt_channel < 0) {
                return fail("杂草类缺少关键点通道起点: " + b.name);
            }
            b.keypoints = b.kpt_channels / 3;
            if (b.keypoints < 1) {
                return fail("杂草类的关键点通道数不是 3 的整数倍: " + b.name);
            }
            // 稀疏槽位口径：类占用哪个全局 slot 由通道起点决定（offset = 3*slot），
            // 不再按类别遍历顺序重新编号（否则 class 1/2 会读 slot0）。
            b.slot = b.kpt_channel / 3;
        } else {
            // 无关键点且非作物（例如 class_species == -1 的映射）：按证据记录处理
            b.has_keypoints = false;
            b.slot = -1;
            b.kpt_channel = -1;
        }
        out.classes[c] = std::move(b);
    }
    return mylib::result<HeadBinding>::success(std::move(out));
}

mylib::result<HeadBinding> make_head_binding(const HeadSpec& spec,
                                             const std::vector<std::string>& class_names) {
    auto layout = derive_head_layout(spec);
    if (!layout.ok()) {
        return mylib::result<HeadBinding>::failure(layout.error(), layout.message());
    }
    const std::size_t nc = static_cast<std::size_t>(layout.value().num_classes);
    std::vector<std::string> names = class_names;
    std::vector<bool> crops(nc, false);
    if (names.empty()) {
        names.resize(nc);
        for (std::size_t c = 0; c < nc; ++c) {
            const std::int64_t sp = c < spec.class_species.size()
                                        ? spec.class_species[c]
                                        : -1;
            if (sp >= 0 && static_cast<std::size_t>(sp) < spec.species.size()) {
                names[c] = spec.species[static_cast<std::size_t>(sp)].name;
            } else {
                names[c] = "class_" + std::to_string(c);
            }
        }
    }
    if (names.size() != nc) {
        return mylib::result<HeadBinding>::failure(
            mylib::error_code::invalid_argument,
            "V3P1003 class_names 数量与 num_classes 不一致");
    }
    for (std::size_t c = 0; c < nc; ++c) {
        const std::int64_t sp = c < spec.class_species.size() ? spec.class_species[c] : -1;
        if (sp >= 0 && static_cast<std::size_t>(sp) < spec.species.size()) {
            crops[c] = spec.species[static_cast<std::size_t>(sp)].crop;
        }
    }
    return make_head_binding(layout.value(), names, crops);
}

mylib::result<void> check_raw_prediction(const RawPrediction& raw,
                                         const HeadBinding& head) {
    if (raw.nc != head.num_classes) {
        return bad("V3P1001", "raw.nc=" + std::to_string(raw.nc) +
                                  " 与 head.num_classes=" +
                                  std::to_string(head.num_classes) + " 不一致");
    }
    if (raw.kpt_channels != head.kpt_channels) {
        return bad("V3P1001", "raw.kpt_channels=" + std::to_string(raw.kpt_channels) +
                                  " 与 head.kpt_channels=" +
                                  std::to_string(head.kpt_channels) + " 不一致");
    }
    if (raw.anchors <= 0) return bad("V3P1001", "raw.anchors 必须 > 0");
    if (!(raw.letterbox_ratio > 0.0)) {
        return bad("V3P1001", "raw.letterbox_ratio 必须 > 0");
    }
    if (raw.image_hw[0] <= 0 || raw.image_hw[1] <= 0) {
        return bad("V3P1001", "raw.image_hw 必须 > 0");
    }
    const std::size_t want = static_cast<std::size_t>(raw.rows() * raw.anchors);
    if (raw.values.size() != want) {
        return bad("V3P1001", "raw.values 尺寸=" + std::to_string(raw.values.size()) +
                                  " 与 rows×anchors=" + std::to_string(want) + " 不符");
    }
    for (double v : raw.values) {
        if (!std::isfinite(v)) return bad("V3P1001", "raw.values 含非有限浮点数");
    }
    return mylib::result<void>::success();
}

double to_origin_coord(const RawPrediction& raw, double v, std::int64_t axis,
                       std::int64_t limit) noexcept {
    const double pad = raw.letterbox_pad[axis == 0 ? 0 : 1];
    const double ox = (v - pad) / raw.letterbox_ratio;
    if (ox < 0.0) return 0.0;
    if (ox > static_cast<double>(limit)) return static_cast<double>(limit);
    return ox;
}

std::array<double, 4> to_origin_box(const RawPrediction& raw,
                                    const std::array<double, 4>& lb_box) noexcept {
    // image_hw = (高, 宽)：x 轴用宽、y 轴用高
    const double x1 = to_origin_coord(raw, lb_box[0], 0, raw.image_hw[1]);
    const double y1 = to_origin_coord(raw, lb_box[1], 1, raw.image_hw[0]);
    const double x2 = to_origin_coord(raw, lb_box[2], 0, raw.image_hw[1]);
    const double y2 = to_origin_coord(raw, lb_box[3], 1, raw.image_hw[0]);
    return {std::min(x1, x2), std::min(y1, y2), std::max(x1, x2), std::max(y1, y2)};
}

std::array<double, 4> xyxy_from_cxcywh(double cx, double cy, double w, double h) noexcept {
    const double hw = 0.5 * w;
    const double hh = 0.5 * h;
    return {cx - hw, cy - hh, cx + hw, cy + hh};
}

double box_iou_xyxy(const std::array<double, 4>& a,
                    const std::array<double, 4>& b) noexcept {
    const double iw = std::min(a[2], b[2]) - std::max(a[0], b[0]);
    const double ih = std::min(a[3], b[3]) - std::max(a[1], b[1]);
    if (iw <= 0.0 || ih <= 0.0) return 0.0;
    const double inter = iw * ih;
    const double area_a = std::max(0.0, a[2] - a[0]) * std::max(0.0, a[3] - a[1]);
    const double area_b = std::max(0.0, b[2] - b[0]) * std::max(0.0, b[3] - b[1]);
    const double uni = area_a + area_b - inter;
    if (uni <= 0.0) return 0.0;
    return inter / uni;
}

bool point_in_box(double x, double y, const std::array<double, 4>& box,
                  double tol) noexcept {
    const double t = std::max(0.0, tol);
    return (box[0] - t) <= x && x <= (box[2] + t) && (box[1] - t) <= y &&
           y <= (box[3] + t);
}

mylib::result<void> check_decode_op(const RawPrediction& raw, DecodeOp op) {
    if (!raw.decode_folded) return mylib::result<void>::success();
    const char* what = (op == DecodeOp::dfl_decode)
                           ? "dfl_decode（8 行 DFL → bbox / dist2bbox × stride）"
                           : "sigmoid(vis)";
    return bad("V3P1001",
               std::string("decode_folded=true 的原始预测禁止再次执行 ") + what +
                   "：pose 图内已完成解码（坐标=letterbox 像素、vis 已 sigmoid），"
                   "二次解码是静默数值错误（C7）");
}

mylib::result<void> check_vis_not_resigmoided(const RawPrediction& raw,
                                              const HeadBinding& head,
                                              std::int64_t class_id,
                                              std::int64_t anchor) {
    if (!raw.decode_folded) {
        return bad("V3P1001",
                   "vis 二次 sigmoid 自检只适用于 decode_folded=true 的原始预测"
                   "（未折叠口径的 vis 语义由合成路径自行保证）");
    }
    const ClassKptBinding* b = head.class_of(class_id);
    if (b == nullptr || !b->has_keypoints || b->kpt_channel < 0) {
        return bad("V3P1001", "vis 自检的类别没有关键点通道（作物类结构性无 vis）");
    }
    if (anchor < 0 || anchor >= raw.anchors) {
        return bad("V3P1001", "vis 自检的 anchor 越界");
    }
    const std::int64_t row = 4 + raw.nc + b->kpt_channel + 2;
    if (row >= raw.rows()) {
        return bad("V3P1001", "vis 自检的行号越界（kpt 段通道不足）");
    }
    const double stored = raw.at(row, anchor);
    const auto kp = gather_keypoint(raw, head, class_id, anchor);
    if (!kp.has_value()) {
        return bad("V3P1001", "vis 自检取不到关键点（gather 返回 nullopt）");
    }
    // ① 逐位相等：gather 没有对 vis 做任何变换（含 clamp / 阈值 / sigmoid）
    if (kp->conf != stored) {
        return bad("V3P1001", "vis 自检失败：gather 返回的 conf 与存储值不逐位相等"
                              "（存在额外变换）");
    }
    // ② 二次 sigmoid 是可检测的变换：sigmoid(v) != v（值域 (0,1) 内无不动点）
    const double sig = 1.0 / (1.0 + std::exp(-stored));
    if (sig == stored) {
        return bad("V3P1001", "vis 自检失败：存储值在 sigmoid 下是不动点，"
                              "无法区分「已 sigmoid」与「未 sigmoid」");
    }
    return mylib::result<void>::success();
}

std::vector<Survivor> nms_per_class(const RawPrediction& raw, const HeadBinding& head,
                                    const NmsConfig& cfg) {
    std::vector<Survivor> out;
    if (raw.anchors <= 0) return out;
    const std::int64_t nc = head.num_classes;
    const std::int64_t n = raw.anchors;

    // 全部 anchor 的 letterbox 像素 xyxy（NMS 只比较相对形状，与坐标域无关）
    std::vector<std::array<double, 4>> boxes(static_cast<std::size_t>(n));
    for (std::int64_t a = 0; a < n; ++a) {
        boxes[static_cast<std::size_t>(a)] =
            xyxy_from_cxcywh(raw.at(0, a), raw.at(1, a), raw.at(2, a), raw.at(3, a));
    }

    // 分数降序、同分 anchor 升序（确定性 tie-break）
    auto make_order = [&raw](std::int64_t cls) {
        std::vector<std::int64_t> idx;
        for (std::int64_t a = 0; a < raw.anchors; ++a) idx.push_back(a);
        std::stable_sort(idx.begin(), idx.end(),
                         [&raw, cls](std::int64_t x, std::int64_t y) {
                             const double sx = raw.at(4 + cls, x);
                             const double sy = raw.at(4 + cls, y);
                             if (sx != sy) return sx > sy;
                             return x < y;
                         });
        return idx;
    };

    if (cfg.class_agnostic) {
        // 每 anchor 取最优类（并列取最小类别下标，与 np.argmax 一致）
        std::vector<std::int64_t> best_cls(static_cast<std::size_t>(n), 0);
        std::vector<double> best_score(static_cast<std::size_t>(n), 0.0);
        for (std::int64_t a = 0; a < n; ++a) {
            double bs = raw.at(4, a);
            std::int64_t bc = 0;
            for (std::int64_t c = 1; c < nc; ++c) {
                const double s = raw.at(4 + c, a);
                if (s > bs) {
                    bs = s;
                    bc = c;
                }
            }
            best_cls[static_cast<std::size_t>(a)] = bc;
            best_score[static_cast<std::size_t>(a)] = bs;
        }
        std::vector<std::int64_t> order;
        for (std::int64_t a = 0; a < n; ++a) order.push_back(a);
        std::stable_sort(order.begin(), order.end(),
                         [&best_score](std::int64_t x, std::int64_t y) {
                             const double sx = best_score[static_cast<std::size_t>(x)];
                             const double sy = best_score[static_cast<std::size_t>(y)];
                             if (sx != sy) return sx > sy;
                             return x < y;
                         });
        std::vector<std::int64_t> kept;
        for (std::int64_t a : order) {
            const double s = best_score[static_cast<std::size_t>(a)];
            if (!(s > cfg.conf_threshold)) continue;  // 严格大于（低分连候选都不算）
            if (cfg.max_det > 0 &&
                static_cast<std::int64_t>(kept.size()) >= cfg.max_det) {
                break;
            }
            bool suppressed = false;
            for (std::int64_t k : kept) {
                if (box_iou_xyxy(boxes[static_cast<std::size_t>(a)],
                                 boxes[static_cast<std::size_t>(k)]) > cfg.iou_threshold) {
                    suppressed = true;
                    break;
                }
            }
            if (suppressed) continue;
            kept.push_back(a);
            out.push_back(Survivor{best_cls[static_cast<std::size_t>(a)], a, s});
        }
        return out;
    }

    // 按类独立抑制（class_agnostic=false）：不同类的框不互相抑制
    for (std::int64_t cls = 0; cls < nc; ++cls) {
        const auto order = make_order(cls);
        std::vector<std::int64_t> kept;
        for (std::int64_t a : order) {
            const double s = raw.at(4 + cls, a);
            if (!(s > cfg.conf_threshold)) continue;
            if (cfg.max_det > 0 &&
                static_cast<std::int64_t>(kept.size()) >= cfg.max_det) {
                break;
            }
            bool suppressed = false;
            for (std::int64_t k : kept) {
                if (box_iou_xyxy(boxes[static_cast<std::size_t>(a)],
                                 boxes[static_cast<std::size_t>(k)]) > cfg.iou_threshold) {
                    suppressed = true;
                    break;
                }
            }
            if (suppressed) continue;
            kept.push_back(a);
            out.push_back(Survivor{cls, a, s});
        }
    }
    return out;
}

std::vector<Detection> decode_detections(const RawPrediction& raw,
                                         const HeadBinding& head, const NmsConfig& cfg) {
    std::vector<Detection> dets;
    const auto survivors = nms_per_class(raw, head, cfg);
    dets.reserve(survivors.size());
    for (const auto& s : survivors) {
        Detection d;
        d.anchor_index = s.anchor;
        d.class_id = s.class_id;
        d.class_conf = s.class_conf;
        const std::array<double, 4> lb =
            xyxy_from_cxcywh(raw.at(0, s.anchor), raw.at(1, s.anchor),
                             raw.at(2, s.anchor), raw.at(3, s.anchor));
        d.bbox = to_origin_box(raw, lb);
        d.class_scores.resize(static_cast<std::size_t>(head.num_classes));
        for (std::int64_t c = 0; c < head.num_classes; ++c) {
            d.class_scores[static_cast<std::size_t>(c)] = raw.at(4 + c, s.anchor);
        }
        dets.push_back(std::move(d));
    }
    return dets;
}

std::optional<GatheredKeypoint> gather_keypoint(const RawPrediction& raw,
                                                const HeadBinding& head,
                                                std::int64_t class_id,
                                                std::int64_t anchor) {
    const ClassKptBinding* b = head.class_of(class_id);
    // ★ 一级作物：class_kpt_channels == 0 ⇒ 结构上没有通道，永不产出关键点
    //   （不是阈值过滤，不受任何 vis/置信度影响）。
    if (b == nullptr || !b->has_keypoints || b->kpt_channel < 0) return std::nullopt;
    if (anchor < 0 || anchor >= raw.anchors) return std::nullopt;
    // ★ 已解码通道的「直接取本类 slot」实现（C7）：
    //   行 = 4 + nc + class_kpt_channel，列 = anchor。本函数**不做**空间张量 gather：
    //   4D [1,C,H,W] 的逐像素映射由 v3/run/raw_merge.h 的公共适配层在合并时完成；
    //   3D [N,3K,A] 已解码布局在合并时按 anchor 列直接落表。两条布局到本函数时
    //   都已经是「行布局」。
    const std::int64_t base = 4 + raw.nc + b->kpt_channel;
    if (base + 2 >= raw.rows()) return std::nullopt;
    GatheredKeypoint kp;
    // ★ 坐标：letterbox 像素原样；只经 to_origin_coord 做**一次**逆映射（C7）。
    kp.x = to_origin_coord(raw, raw.at(base + 0, anchor), 0, raw.image_hw[1]);
    kp.y = to_origin_coord(raw, raw.at(base + 1, anchor), 1, raw.image_hw[0]);
    // ★ vis：原样读表（图内已 sigmoid），**不再次 sigmoid、不做阈值处理**（C7）。
    //   负向自检：check_vis_not_resigmoided 断言此处返回的 conf 与存储值逐位相等。
    kp.conf = raw.at(base + 2, anchor);
    return kp;
}

}  // namespace AI::neural_network::v3::run::processors

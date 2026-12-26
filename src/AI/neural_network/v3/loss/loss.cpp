// loss.cpp - T7 多输出损失编排实现（det cls/box/dfl + kpt 类条件 + vis）
//
// 红线：本文件不出现任何类别索引 / 草种数常量；类别布局全部来自 LossSpec
// （class_kpt_offset / class_kpt_channels，由 IR task head spec 派生）。
//
// 数值口径（train.md §3 同源）：
// - det.cls：BCE-with-logits，全部 anchor 参与（负样本目标全 0）
// - det.dfl：每正样本每边 reg_max 个 bin 的 softmax 交叉熵（软标签来自 target）
// - det.box：DFL 期望值 e = Σ p_b·b 与目标距离的平滑 L1（beta=1）
// - kpt.pose：类条件 gather 后逐点 (x,y) 平滑 L1，按 vis 加权
// - kpt.vis ：存在性 BCE（权重 loss_vis），两种 vis 口径：
//     kpt_vis_is_probability=false：预测第 3 通道是 vis logit，损失内 sigmoid 一次，
//       梯度 (p-v)；
//     kpt_vis_is_probability=true：预测是 pose_head decode_folded 的概率 p，损失值用
//       p 的 BCE（夹紧防 log(0)），梯度按 logit 空间给出 p-v（与 pose_head 的
//       kpt_vis_grad_logit_space 直通配对 ⇒ 复合梯度恒 p-v，无 clamp/除零失真）。
// - det 三项按 max(1, positives) 归一（与 v8 的按正样本数归一同口径）
// - total = Σ w_i · part_i；d_outputs = ∂total/∂(每个输出 value)，形状与预测一致

#include "AI/neural_network/v3/loss/loss.h"

#include <algorithm>
#include <cmath>

namespace AI::neural_network::v3::loss {

namespace {

constexpr double kEps = 1e-12;

// 读取 params 中的 double（接受 double；int64 也接受，便于配置写整数）
bool get_f64(const Params& p, const char* key, double& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    if (const auto* v = std::get_if<double>(&it->second)) {
        out = *v;
        return true;
    }
    if (const auto* v = std::get_if<std::int64_t>(&it->second)) {
        out = static_cast<double>(*v);
        return true;
    }
    return false;
}

bool get_i64_list(const Params& p, const char* key, std::vector<std::int64_t>& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    if (const auto* v = std::get_if<std::vector<std::int64_t>>(&it->second)) {
        out = *v;
        return true;
    }
    return false;
}

double sigmoid(double z) { return 1.0 / (1.0 + std::exp(-z)); }

// 平滑 L1（beta = 1）：返回 loss，grad 写入 g（dL/dd）
double smooth_l1(double d, double& g) {
    if (std::fabs(d) < 1.0) {
        g = d;
        return 0.5 * d * d;
    }
    g = (d > 0.0) ? 1.0 : -1.0;
    return std::fabs(d) - 0.5;
}

void softmax_inplace(const float* logits, int n, double* p) {
    double m = logits[0];
    for (int i = 1; i < n; ++i) m = std::max(m, static_cast<double>(logits[i]));
    double s = 0.0;
    for (int i = 0; i < n; ++i) {
        p[i] = std::exp(static_cast<double>(logits[i]) - m);
        s += p[i];
    }
    if (s <= 0.0) s = 1.0;
    for (int i = 0; i < n; ++i) p[i] /= s;
}

}  // namespace

bool DetTarget::ok() const noexcept {
    if (anchors <= 0 || nc <= 0 || reg_max <= 0) return false;
    const std::size_t a = static_cast<std::size_t>(anchors);
    return obj.size() == a &&
           cls.size() == a * static_cast<std::size_t>(nc) &&
           dist.size() == a * 4u &&
           dfl.size() == a * 4u * static_cast<std::size_t>(reg_max);
}

bool KptTarget::ok() const noexcept {
    if (anchors < 0 || max_k < 0) return false;
    const std::size_t a = static_cast<std::size_t>(anchors);
    return cls.size() == a && has.size() == a &&
           xy.size() == a * 2u * static_cast<std::size_t>(max_k) &&
           vis.size() == a * static_cast<std::size_t>(max_k);
}

int LossSpec::kpt_channels() const noexcept {
    // 预测张量的 raw 关键点通道跨度 = max(class_kpt_offset[c] + class_kpt_channels[c])。
    // 不能对 class_kpt_channels 求和：多个类别可共享同一物种（同一段通道），求和会把
    // 重叠通道重复计数（如两个类映射同一 K=3 物种 ⇒ 求和 18、实际 raw 通道 9）。
    std::int64_t end = 0;
    for (std::size_t c = 0; c < class_kpt_channels.size(); ++c) {
        if (c >= class_kpt_offset.size()) break;
        if (class_kpt_channels[c] <= 0 || class_kpt_offset[c] < 0) continue;
        end = std::max(end, class_kpt_offset[c] + class_kpt_channels[c]);
    }
    return static_cast<int>(end);
}

std::vector<std::int64_t> LossSpec::kpt_mask_shape() const noexcept {
    return {static_cast<std::int64_t>(nc),
            3 * static_cast<std::int64_t>(max_k)};
}

std::vector<float> LossSpec::kpt_class_mask() const noexcept {
    const std::size_t width = static_cast<std::size_t>(3 * max_k);
    std::vector<float> mask(static_cast<std::size_t>(nc) * width, 0.0f);
    for (std::size_t c = 0; c < class_kpt_channels.size() && c < static_cast<std::size_t>(nc);
         ++c) {
        const std::int64_t ch = class_kpt_channels[c];
        if (ch <= 0 || class_kpt_offset[c] < 0) continue;  // 作物类：结构上无通道 ⇒ 全 0
        const std::size_t pts = static_cast<std::size_t>(ch / 3);
        for (std::size_t j = 0; j < pts && 3 * j + 2 < width; ++j) {
            mask[c * width + 3 * j + 0] = 1.0f;
            mask[c * width + 3 * j + 1] = 1.0f;
            mask[c * width + 3 * j + 2] = 1.0f;
        }
    }
    return mask;
}

bool apply_loss_params(const Params& params, LossSpec& spec) {
    std::int64_t iv = 0;
    if (auto it = params.find("nc"); it != params.end()) {
        if (const auto* v = std::get_if<std::int64_t>(&it->second)) iv = *v;
        if (iv > 0) spec.nc = static_cast<int>(iv);
    }
    if (auto it = params.find("reg_max"); it != params.end()) {
        if (const auto* v = std::get_if<std::int64_t>(&it->second)) iv = *v;
        if (iv > 0) spec.reg_max = static_cast<int>(iv);
    }
    if (auto it = params.find("max_k"); it != params.end()) {
        if (const auto* v = std::get_if<std::int64_t>(&it->second)) iv = *v;
        if (iv >= 0) spec.max_k = static_cast<int>(iv);
    }
    std::vector<std::int64_t> offsets, channels;
    if (get_i64_list(params, "class_kpt_offset", offsets)) spec.class_kpt_offset = offsets;
    if (get_i64_list(params, "class_kpt_channels", channels)) spec.class_kpt_channels = channels;
    if (spec.class_kpt_offset.size() != static_cast<std::size_t>(spec.nc)) return false;
    if (spec.class_kpt_channels.size() != static_cast<std::size_t>(spec.nc)) return false;

    double d = 0.0;
    if (get_f64(params, "loss_cls", d)) spec.weights.cls = d;
    if (get_f64(params, "loss_box", d)) spec.weights.box = d;
    if (get_f64(params, "loss_dfl", d)) spec.weights.dfl = d;
    if (get_f64(params, "loss_pose", d)) spec.weights.pose = d;
    if (get_f64(params, "loss_vis", d)) spec.weights.vis = d;
    if (auto it = params.find("kpt_vis_is_probability");
        it != params.end()) {
        if (const auto* v = std::get_if<std::int64_t>(&it->second)) {
            spec.kpt_vis_is_probability = (*v != 0);
        }
    }
    return true;
}

mylib::result<LossResult> compute_loss(const LossSpec& spec,
                                       const std::vector<float>& det_pred,
                                       const std::vector<float>& kpt_pred,
                                       const DetTarget& det,
                                       const KptTarget& kpt) {
    LossResult r;

    // ── 形状闸门（确定性错误码 V3L2002）────────────────────────────────────
    const bool use_det = spec.has_det();
    const bool use_kpt = spec.has_kpt();
    if (use_det) {
        if (det.anchors <= 0 || det.nc != spec.nc || det.reg_max != spec.reg_max ||
            !det.ok()) {
            return mylib::result<LossResult>::failure(
                mylib::error_code::invalid_argument,
                "V3L2001 det 目标/布局非法（anchors/nc/reg_max 与 LossSpec 不符或尺寸错误）");
        }
        if (det_pred.size() != static_cast<std::size_t>(det.anchors) *
                                   static_cast<std::size_t>(spec.det_channels())) {
            return mylib::result<LossResult>::failure(
                mylib::error_code::invalid_argument,
                "V3L2002 det 预测尺寸 " + std::to_string(det_pred.size()) + " != " +
                    std::to_string(det.anchors * spec.det_channels()));
        }
    }
    if (use_kpt) {
        const int kc = spec.kpt_channels();
        if (kc <= 0 || kpt.max_k != spec.max_k || !kpt.ok()) {
            return mylib::result<LossResult>::failure(
                mylib::error_code::invalid_argument,
                "V3L2001 kpt 目标/布局非法（max_k 与 LossSpec 不符或尺寸错误）");
        }
        // 只有 det 与 kpt 同时参与时才要求两边 anchor 数一致（kpt 独立损失节点没有 det 目标）。
        if (use_det && kpt.anchors != 0 && kpt.anchors != det.anchors) {
            return mylib::result<LossResult>::failure(
                mylib::error_code::invalid_argument,
                "V3L2001 kpt 目标 anchor 数 " + std::to_string(kpt.anchors) +
                    " 与 det " + std::to_string(det.anchors) + " 不一致");
        }
        if (kpt_pred.size() !=
            static_cast<std::size_t>(kpt.anchors) * static_cast<std::size_t>(kc)) {
            return mylib::result<LossResult>::failure(
                mylib::error_code::invalid_argument,
                "V3L2002 kpt 预测尺寸 " + std::to_string(kpt_pred.size()) + " != " +
                    std::to_string(kpt.anchors * kc));
        }
    }

    const double w_cls = spec.weights.cls;
    const double w_box = spec.weights.box;
    const double w_dfl = spec.weights.dfl;
    const double w_pose = spec.weights.pose;
    const double w_vis = spec.weights.vis;

    double l_cls = 0.0, l_box = 0.0, l_dfl = 0.0, l_pose = 0.0, l_vis = 0.0;
    std::vector<float> g_det;
    std::vector<float> g_kpt;
    if (use_det) g_det.assign(det_pred.size(), 0.0f);
    if (use_kpt) g_kpt.assign(kpt_pred.size(), 0.0f);

    const int A = use_det ? det.anchors : (use_kpt ? kpt.anchors : 0);
    const int reg_max = spec.reg_max;
    const int dc = spec.det_channels();
    const int kc = use_kpt ? spec.kpt_channels() : 0;
    std::vector<double> p_buf(static_cast<std::size_t>(std::max(reg_max, 1)));

    for (int a = 0; a < A; ++a) {
        const bool pos = use_det ? (det.obj[static_cast<std::size_t>(a)] > 0.5f)
                                 : (kpt.has[static_cast<std::size_t>(a)] > 0.5f);
        if (pos) ++r.positives;

        if (use_det) {
            // cls：全部 anchor（负样本目标全 0）
            for (int k = 0; k < spec.nc; ++k) {
                const std::size_t idx = static_cast<std::size_t>(a) * dc + k;
                const double z = det_pred[idx];
                const double t = det.cls[static_cast<std::size_t>(a) * spec.nc + k];
                const double p = sigmoid(z);
                l_cls += -(t * std::log(p + kEps) + (1.0 - t) * std::log(1.0 - p + kEps));
                // 梯度先按未归一累积，归一步在最后统一做
                g_det[idx] = static_cast<float>((p - t) * w_cls);
            }
            if (!pos) continue;

            // dfl + box：每边 reg_max bin
            for (int s = 0; s < 4; ++s) {
                const std::size_t base =
                    static_cast<std::size_t>(a) * dc + spec.nc + s * reg_max;
                softmax_inplace(det_pred.data() + base, reg_max, p_buf.data());
                const std::size_t tq =
                    (static_cast<std::size_t>(a) * 4 + s) * reg_max;
                double ce = 0.0;
                double e = 0.0;
                for (int b = 0; b < reg_max; ++b) {
                    ce += -static_cast<double>(det.dfl[tq + b]) * std::log(p_buf[b] + kEps);
                    e += p_buf[b] * b;
                }
                l_dfl += ce;
                double dbox_g = 0.0;
                const double td = det.dist[static_cast<std::size_t>(a) * 4 + s];
                l_box += smooth_l1(e - td, dbox_g);
                for (int b = 0; b < reg_max; ++b) {
                    const double g = (p_buf[b] - det.dfl[tq + b]) * w_dfl +
                                     p_buf[b] * (b - e) * dbox_g * w_box;
                    g_det[base + b] =
                        static_cast<float>(g_det[base + b] + g);
                }
            }
        }

        if (!use_kpt) continue;
        // kpt：类条件 gather；作物类（无通道）/ 无标注实例 ⇒ 不触碰 ⇒ 梯度保持 0
        if (kpt.has[static_cast<std::size_t>(a)] <= 0.5f) continue;
        int cls_idx = 0;
        if (use_det) {
            for (int k = 1; k < spec.nc; ++k) {
                if (det.cls[static_cast<std::size_t>(a) * spec.nc + k] >
                    det.cls[static_cast<std::size_t>(a) * spec.nc + cls_idx]) {
                    cls_idx = k;
                }
            }
        } else {
            // kpt 独立损失节点：实例类别来自关键点目标（同一 target spec）
            cls_idx = static_cast<int>(kpt.cls[static_cast<std::size_t>(a)]);
        }
        if (cls_idx >= static_cast<int>(spec.class_kpt_channels.size())) continue;
        const std::int64_t off = spec.class_kpt_offset[static_cast<std::size_t>(cls_idx)];
        const std::int64_t ch = spec.class_kpt_channels[static_cast<std::size_t>(cls_idx)];
        if (off < 0 || ch <= 0) continue;  // 作物/无关键点类：结构上不参与
        const std::size_t pts = static_cast<std::size_t>(ch / 3);
        for (std::size_t j = 0; j < pts; ++j) {
            const std::size_t pidx = static_cast<std::size_t>(a) * kc +
                                     static_cast<std::size_t>(off) + 3 * j;
            const std::size_t tidx = static_cast<std::size_t>(a) * 2u *
                                         static_cast<std::size_t>(kpt.max_k) +
                                     2 * j;
            const double tx = kpt.xy[tidx + 0];
            const double ty = kpt.xy[tidx + 1];
            const double v = kpt.vis[static_cast<std::size_t>(a) * kpt.max_k + j];
            double gx = 0.0, gy = 0.0;
            const double lx = smooth_l1(static_cast<double>(kpt_pred[pidx]) - tx, gx);
            const double ly = smooth_l1(static_cast<double>(kpt_pred[pidx + 1]) - ty, gy);
            l_pose += v * (lx + ly);
            g_kpt[pidx] = static_cast<float>(g_kpt[pidx] + v * gx * w_pose);
            g_kpt[pidx + 1] = static_cast<float>(g_kpt[pidx + 1] + v * gy * w_pose);
            // 存在性项：vis ∈ {0,1}
            if (spec.kpt_vis_is_probability) {
                // 预测已是 sigmoid 概率（pose_head decode_folded=true）：不得二次 sigmoid。
                // 在 logit 空间统一求导：BCE-with-logits 对预激活的梯度恒 p-v。损失值用
                // 夹紧后的概率防 log(0)/NaN（p=0/1 的极限），梯度直接用 p-v（有界、无除零），
                // 并依赖 pose_head 的 vis 直通模式（kpt_vis_grad_logit_space）把它送到
                // 原卷积输出。复合梯度恒 p-v，fp32/fp16 量化 p 下亦然。
                const double pv = static_cast<double>(kpt_pred[pidx + 2]);
                const double pc = std::min(std::max(pv, 1e-12), 1.0 - 1e-12);
                l_vis += -(v * std::log(pc + kEps) + (1.0 - v) * std::log(1.0 - pc + kEps));
                const double g_vis = pv - v;
                g_kpt[pidx + 2] = static_cast<float>(g_kpt[pidx + 2] + g_vis * w_vis);
            } else {
                const double pv = sigmoid(kpt_pred[pidx + 2]);
                l_vis += -(v * std::log(pv + kEps) + (1.0 - v) * std::log(1.0 - pv + kEps));
                g_kpt[pidx + 2] = static_cast<float>(g_kpt[pidx + 2] + (pv - v) * w_vis);
            }
        }
    }

    const double npos = static_cast<double>(std::max(1, r.positives));
    l_cls /= npos;
    l_box /= npos;
    l_dfl /= npos;
    l_pose /= npos;
    l_vis /= npos;
    if (use_det) {
        for (auto& g : g_det) g = static_cast<float>(g / npos);
    }
    if (use_kpt) {
        for (auto& g : g_kpt) g = static_cast<float>(g / npos);
    }

    r.parts["det.cls"] = l_cls;
    r.parts["det.box"] = l_box;
    r.parts["det.dfl"] = l_dfl;
    r.parts["kpt.pose"] = l_pose;
    r.parts["kpt.vis"] = l_vis;
    r.weighted["det.cls"] = w_cls * l_cls;
    r.weighted["det.box"] = w_box * l_box;
    r.weighted["det.dfl"] = w_dfl * l_dfl;
    r.weighted["kpt.pose"] = w_pose * l_pose;
    r.weighted["kpt.vis"] = w_vis * l_vis;
    r.total = r.weighted["det.cls"] + r.weighted["det.box"] + r.weighted["det.dfl"] +
              r.weighted["kpt.pose"] + r.weighted["kpt.vis"];

    if (use_det) r.d_outputs[spec.det_output] = std::move(g_det);
    if (use_kpt) r.d_outputs[spec.kpt_output] = std::move(g_kpt);
    return mylib::result<LossResult>::success(std::move(r));
}

}  // namespace AI::neural_network::v3::loss

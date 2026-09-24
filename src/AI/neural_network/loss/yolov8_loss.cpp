// yolov8_loss.cpp - YOLOv8 联合损失函数实现
// 组合 CIoU + BCE + DFL 三个子损失
//
// 核心逻辑：
// 1. 解析 detect head 1D 扁平输出为 per-anchor cls/reg
// 2. DFL 解码 reg 分布 → bbox 坐标 (l,t,r,b) → (cx,cy,w,h)
// 3. 生成 anchor 网格，IoU 匹配 GT
// 4. 正样本: CIoU + BCE(target=1) + DFL; 负样本: BCE(target=0)
// 5. 解析梯度：O(matched_anchors) 而非 O(output_size)
//
// 设计约束：
// - 配置驱动：通过元数据 (num_classes, reg_max, scale_sizes) 理解输出布局
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "message/print.hpp"
#include "AI/neural_network/registry/loss_registry.h"

#include <cmath>
#include <sstream>
#include <algorithm>
#include <array>

namespace AI::neural_network::loss {

// ==============================================================================
// 构造 / setup
// ==============================================================================

Yolov8Loss::Yolov8Loss() {
    ciou_loss_ = std::make_shared<operators::CiouLoss>();
    bce_loss_ = std::make_shared<operators::BinaryCrossEntropyLoss>();
    dfl_loss_ = std::make_shared<operators::DflLoss>();
    // 默认分配器：Task-Aligned（配置驱动的兜底）
    assigner_ = std::make_shared<training::TaskAlignedAssigner>();
}

mylib::result<void> Yolov8Loss::setup(const std::map<std::string, std::any>& params) {
    auto read_float = [&](const std::string& key, float& out) {
        auto it = params.find(key);
        if (it != params.end()) {
            // 兼容 double（config_parser 存 JSON number 为 double）与 float（代码路径）
            try { out = (float)std::any_cast<double>(it->second); } catch (...) {
                try { out = std::any_cast<float>(it->second); } catch (...) {}
            }
        }
    };
    read_float("box_weight", box_weight_);
    read_float("cls_weight", cls_weight_);
    read_float("dfl_weight", dfl_weight_);

    auto read_bool = [&](const std::string& key, bool& out) {
        auto it = params.find(key);
        if (it != params.end()) {
            try {
                if (auto p = std::any_cast<bool>(&it->second)) out = *p;
                else if (auto p = std::any_cast<int>(&it->second)) out = (*p != 0);
                else if (auto p = std::any_cast<double>(&it->second)) out = (*p != 0.0);
            } catch (...) {}
        }
    };
    read_bool("cls_loss_on_negatives", cls_loss_on_negatives_);
    // 最佳锚点开顶（negMax 惯性 EMA 门控，默认开）
    read_bool("top_boost", top_boost_);
    read_float("top_boost_negmax", top_boost_negmax_);
    read_float("top_boost_ema", top_boost_ema_);
    read_float("top_boost_gtmin", top_boost_gtmin_);

    auto it = params.find("num_classes");
    if (it != params.end()) {
        try { num_classes_ = std::any_cast<int>(it->second); } catch (...) {}
    }
    it = params.find("reg_max");
    if (it != params.end()) {
        try { reg_max_ = std::any_cast<int>(it->second); } catch (...) {}
    }
    it = params.find("scale_sizes");
    if (it != params.end()) {
        try {
            scale_sizes_ = std::any_cast<std::vector<std::pair<int,int>>>(it->second);
        } catch (...) {}
    }
    it = params.find("block_order");
    if (it != params.end()) {
        try {
            if (auto s = std::any_cast<std::string>(&it->second)) block_order_ = *s;
        } catch (...) {}
    }
    if (block_order_ != "reg_first" && block_order_ != "cls_first") {
        block_order_ = "cls_first";  // 未知顺序回退为历史布局
    }

    // ── 配置驱动分配器：assigner_type（默认 task_aligned）+ 分配器参数 ──
    std::string assigner_type = "task_aligned";
    auto at = params.find("assigner_type");
    if (at != params.end()) {
        try {
            if (auto s = std::any_cast<std::string>(&at->second)) assigner_type = *s;
        } catch (...) {}
    }
    // 收集分配器专用参数（topk/alpha/beta/eps/中心权重 等）
    std::map<std::string, std::any> assigner_params;
    const char* assigner_keys[] = {"topk", "alpha", "beta", "eps", "min_iou",
                                   "center_weight", "center_sigma", "center_weight_min"};
    for (const char* kv : assigner_keys) {
        auto it = params.find(kv);
        if (it != params.end()) assigner_params[kv] = it->second;
    }
    if (registry::AssignerRegistry::has_assigner(assigner_type)) {
        auto created = registry::AssignerRegistry::create(assigner_type);
        if (created.ok()) {
            assigner_ = created.value();
            assigner_->configure(assigner_params);
        }
    }

    return mylib::result<void>::success();
}

// ==============================================================================
// 内部辅助
// ==============================================================================

namespace {

float sigmoid(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

float compute_iou(float ax1, float ay1, float ax2, float ay2,
                  float bx1, float by1, float bx2, float by2) {
    float ix1 = std::max(ax1, bx1), iy1 = std::max(ay1, by1);
    float ix2 = std::min(ax2, bx2), iy2 = std::min(ay2, by2);
    float inter = std::max(0.0f, ix2-ix1) * std::max(0.0f, iy2-iy1);
    float area_a = std::max(0.0f, ax2-ax1) * std::max(0.0f, ay2-ay1);
    float area_b = std::max(0.0f, bx2-bx1) * std::max(0.0f, by2-by1);
    float ua = area_a + area_b - inter;
    return (ua > 1e-7f) ? (inter / ua) : 0.0f;
}

// CIoU 前向
float ciou_forward(float px, float py, float pw, float ph,
                   float tx, float ty, float tw, float th) {
    const float eps = 1e-7f;
    float px1 = px-pw/2, py1 = py-ph/2, px2 = px+pw/2, py2 = py+ph/2;
    float tx1 = tx-tw/2, ty1 = ty-th/2, tx2 = tx+tw/2, ty2 = ty+th/2;
    float ix1 = std::max(px1,tx1), iy1 = std::max(py1,ty1);
    float ix2 = std::min(px2,tx2), iy2 = std::min(py2,ty2);
    float inter = std::max(0.0f,ix2-ix1)*std::max(0.0f,iy2-iy1);
    float ap = std::max(pw*ph,eps), at = tw*th;
    float iou = inter / std::max(ap+at-inter,eps);
    float cx1 = std::min(px1,tx1), cy1 = std::min(py1,ty1);
    float cx2 = std::max(px2,tx2), cy2 = std::max(py2,ty2);
    float cd = (cx2-cx1)*(cx2-cx1)+(cy2-cy1)*(cy2-cy1);
    float d2 = (px-tx)*(px-tx)+(py-ty)*(py-ty);
    float v = 4.0f/(3.14159265f*3.14159265f)*
              std::pow(std::atan(tw/std::max(th,eps))-std::atan(pw/std::max(ph,eps)),2.0f);
    float alpha = v/std::max(1.0f-iou+v,eps);
    return 1.0f-(iou-d2/std::max(cd,eps)-alpha*v);
}

// CIoU 完整解析梯度 w.r.t. (px, py, pw, ph)
// 移植自旧分支 AI::network::compatible::yolov8 detect_head::ciou_loss（生产验证）。
// 包含 IoU 项、中心距离项（含最小外接矩形对角线的全导数）与形状惩罚项 d(alpha*v)。
void ciou_grad(float px, float py, float pw, float ph,
               float tx, float ty, float tw, float th,
               float& gpx, float& gpy, float& gpw, float& gph) {
    const float eps = 1e-7f;

    float p_x1 = px - pw / 2.0f, p_y1 = py - ph / 2.0f;
    float p_x2 = px + pw / 2.0f, p_y2 = py + ph / 2.0f;
    float t_x1 = tx - tw / 2.0f, t_y1 = ty - th / 2.0f;
    float t_x2 = tx + tw / 2.0f, t_y2 = ty + th / 2.0f;

    float i_x1 = std::max(p_x1, t_x1), i_y1 = std::max(p_y1, t_y1);
    float i_x2 = std::min(p_x2, t_x2), i_y2 = std::min(p_y2, t_y2);
    float inter_w = std::max(0.0f, i_x2 - i_x1), inter_h = std::max(0.0f, i_y2 - i_y1);
    float inter = inter_w * inter_h;
    float p_area = std::max(pw * ph, eps), t_area = tw * th;
    float union_area = p_area + t_area - inter;
    float iou = inter / std::max(union_area, eps);

    float c_x1 = std::min(p_x1, t_x1), c_y1 = std::min(p_y1, t_y1);
    float c_x2 = std::max(p_x2, t_x2), c_y2 = std::max(p_y2, t_y2);
    float c_w = std::max(c_x2 - c_x1, eps), c_h = std::max(c_y2 - c_y1, eps);
    float c_diag = c_w * c_w + c_h * c_h;
    float d2 = (px - tx) * (px - tx) + (py - ty) * (py - ty);
    float v = 4.0f / (3.14159265f * 3.14159265f) *
              std::pow(std::atan(tw / std::max(th, eps)) - std::atan(pw / std::max(ph, eps)), 2.0f);
    float alpha = v / std::max(1.0f - iou + v, eps);

    // ── IoU 项梯度 ──
    float inv_union = 1.0f / std::max(union_area, eps);
    float iou_grad_factor = inv_union * inv_union;
    float diou_dpx1 = (p_x1 < t_x1) ? -inter_h : 0.0f;
    float diou_dpx2 = (p_x2 > t_x2) ?  inter_h : 0.0f;
    float diou_dpy1 = (p_y1 < t_y1) ? -inter_w : 0.0f;
    float diou_dpy2 = (p_y2 > t_y2) ?  inter_w : 0.0f;
    float diou_dcx = diou_dpx1 + diou_dpx2;
    float diou_dcy = diou_dpy1 + diou_dpy2;
    float diou_dw = (diou_dpx2 - diou_dpx1) * 0.5f;
    float diou_dh = (diou_dpy2 - diou_dpy1) * 0.5f;
    float giou_dcx = -diou_dcx * iou_grad_factor;
    float giou_dcy = -diou_dcy * iou_grad_factor;
    float giou_dw  = -diou_dw  * iou_grad_factor;
    float giou_dh  = -diou_dh  * iou_grad_factor;

    // ── 中心距离项 d(-d2/c_diag) 的全导数（对 cx/cy/w/h）──
    float dcw_dpx1 = (p_x1 < t_x1) ? -1.0f : 0.0f;
    float dcw_dpx2 = (p_x2 > t_x2) ? 1.0f : 0.0f;
    float dch_dpy1 = (p_y1 < t_y1) ? -1.0f : 0.0f;
    float dch_dpy2 = (p_y2 > t_y2) ? 1.0f : 0.0f;
    float dc2_dpx1 = 2.0f * c_w * dcw_dpx1;
    float dc2_dpx2 = 2.0f * c_w * dcw_dpx2;
    float dc2_dpy1 = 2.0f * c_h * dch_dpy1;
    float dc2_dpy2 = 2.0f * c_h * dch_dpy2;
    float dc2_dcx = dc2_dpx1 + dc2_dpx2;
    float dc2_dcy = dc2_dpy1 + dc2_dpy2;
    float dc2_dw = (dc2_dpx2 - dc2_dpx1) * 0.5f;
    float dc2_dh = (dc2_dpy2 - dc2_dpy1) * 0.5f;

    float dd2_dcx = 2.0f * (px - tx);
    float dd2_dcy = 2.0f * (py - ty);
    float inv_c2 = 1.0f / std::max(c_diag, eps);
    float d2_over_c4 = d2 * inv_c2 * inv_c2;
    float dd2c2_dcx = dd2_dcx * inv_c2 - d2_over_c4 * dc2_dcx;
    float dd2c2_dcy = dd2_dcy * inv_c2 - d2_over_c4 * dc2_dcy;
    float dd2c2_dw = -d2_over_c4 * dc2_dw;
    float dd2c2_dh = -d2_over_c4 * dc2_dh;

    // ── 形状惩罚项 d(alpha*v) 对 (pw, ph) ──
    float atan_t = std::atan2(tw, th);
    float atan_p = std::atan2(pw, ph);
    float theta_diff = atan_p - atan_t;
    float two_div_pi2 = 2.0f / (3.14159265f * 3.14159265f);
    float div_w2h2 = 1.0f / std::max(pw * pw + ph * ph, eps);
    float dv_dw = 2.0f * two_div_pi2 * theta_diff * ph * div_w2h2;
    float dv_dh = -2.0f * two_div_pi2 * theta_diff * pw * div_w2h2;
    float one_m_iou = std::max(1.0f - iou, 0.0f);
    float alpha_denom = std::max(one_m_iou + v, eps);
    float alpha_denom2 = alpha_denom * alpha_denom;
    float dalpha_dw = dv_dw * one_m_iou / alpha_denom2;
    float dalpha_dh = dv_dh * one_m_iou / alpha_denom2;
    float dav_dw = alpha * dv_dw + v * dalpha_dw;
    float dav_dh = alpha * dv_dh + v * dalpha_dh;

    // ── 汇总（loss = 1 - CIoU，符号已在变量名中含负）──
    gpx = giou_dcx + dd2c2_dcx;
    gpy = giou_dcy + dd2c2_dcy;
    gpw = giou_dw + dd2c2_dw + dav_dw;
    gph = giou_dh + dd2c2_dh + dav_dh;

    gpx = std::max(-100.0f, std::min(100.0f, gpx));
    gpy = std::max(-100.0f, std::min(100.0f, gpy));
    gpw = std::max(-100.0f, std::min(100.0f, gpw));
    gph = std::max(-100.0f, std::min(100.0f, gph));
    if (!std::isfinite(gpx)) gpx = 0.0f;
    if (!std::isfinite(gpy)) gpy = 0.0f;
    if (!std::isfinite(gpw)) gpw = 0.0f;
    if (!std::isfinite(gph)) gph = 0.0f;
}

// DFL 反向：给定 d_decoded（对 decoded value 的梯度），计算 d_reg（对 reg 分布的梯度）
void dfl_backward(const float* reg, int reg_max, float d_decoded, float* d_reg) {
    // forward: decoded = sum(j * softmax(reg[j]))
    // backward: d_reg[j] = d_decoded * (j - decoded) * softmax(reg[j])
    float max_val = reg[0];
    for (int j = 1; j < reg_max; ++j)
        if (reg[j] > max_val) max_val = reg[j];
    float sum_exp = 0.0f;
    float probs[64]; // 最大 reg_max=64
    for (int j = 0; j < reg_max; ++j) {
        probs[j] = std::exp(reg[j] - max_val);
        sum_exp += probs[j];
    }
    for (int j = 0; j < reg_max; ++j) probs[j] /= sum_exp;

    float decoded = 0.0f;
    for (int j = 0; j < reg_max; ++j) decoded += j * probs[j];

    for (int j = 0; j < reg_max; ++j) {
        d_reg[j] = d_decoded * (static_cast<float>(j) - decoded) * probs[j];
        if (!std::isfinite(d_reg[j])) d_reg[j] = 0.0f;
    }
}

// DFL 真值损失（对回归分布施加到目标连续位置 target 的 Cross-Entropy）
// 返回损失并填充 out_grad（CE 解析梯度 = softmax 概率 - 目标分布）
float dfl_true_grad(const float* pred, int reg_max, float target, float* out_grad) {
    float max_val = pred[0];
    for (int i = 1; i < reg_max; ++i) if (pred[i] > max_val) max_val = pred[i];
    float sum = 0.0f;
    float probs[64];
    for (int i = 0; i < reg_max; ++i) { probs[i] = std::exp(pred[i] - max_val); sum += probs[i]; }
    for (int i = 0; i < reg_max; ++i) probs[i] /= std::max(sum, 1e-10f);

    int tl = static_cast<int>(std::floor(target));
    int tr = std::min(tl + 1, reg_max - 1);
    tl = std::max(0, std::min(tl, reg_max - 1));
    float r = target - tl;

    float loss = -((1.0f - r) * std::log(std::max(probs[tl], 1e-10f)) +
                   r * std::log(std::max(probs[tr], 1e-10f)));
    for (int i = 0; i < reg_max; ++i) {
        float tp = 0.0f;
        if (i == tl) tp += (1.0f - r);
        if (i == tr) tp += r;
        out_grad[i] = probs[i] - tp;
        if (!std::isfinite(out_grad[i])) out_grad[i] = 0.0f;
    }
    if (!std::isfinite(loss)) loss = 0.0f;
    return loss;
}

// 从 (l,t,r,b) 转 (cx,cy,w,h) 的雅可比
// cx = anchor_cx + (r-l)/2 - l + l → cx = anchor_cx + (r-l)/2
// 实际: x1 = cx_a - l, y1 = cy_a - t, x2 = cx_a + r, y2 = cy_a + b
// cx = (x1+x2)/2, cy = (y1+y2)/2, w = x2-x1, h = y2-y1
// d(cx)/d(l)=-0.5, d(cx)/d(r)=0.5, d(cx)/d(t)=0, d(cx)/d(b)=0
// d(cy)/d(l)=0, d(cy)/d(r)=0, d(cy)/d(t)=-0.5, d(cy)/d(b)=0.5
// d(w)/d(l)=-1, d(w)/d(r)=1, d(w)/d(t)=0, d(w)/d(b)=0
// d(h)/d(l)=0, d(h)/d(r)=0, d(h)/d(t)=-1, d(h)/d(b)=1

void bbox_ltrb_to_cxcywh_backward(
    float d_cx, float d_cy, float d_w, float d_h,
    float& d_l, float& d_t, float& d_r, float& d_b) {
    d_l = -0.5f*d_cx + -1.0f*d_w;
    d_t = -0.5f*d_cy + -1.0f*d_h;
    d_r =  0.5f*d_cx +  1.0f*d_w;
    d_b =  0.5f*d_cy +  1.0f*d_h;
}

} // anonymous namespace

// ==============================================================================
// 内部辅助：解析 detect head 1D 输出，计算损失
// ==============================================================================

// per-anchor 数据结构
struct AnchorData {
    // 每个 anchor 的 raw 输出位置
    size_t cls_offset;   // cls_scores[anchor_idx] 在 raw output 中的起始偏移
    size_t reg_offset;   // reg_dists[anchor_idx] 在 raw output 中的起始偏移
    int scale_idx;
    float anchor_cx, anchor_cy;
};

float Yolov8Loss::compute_loss_impl(
    const float* pred_data, size_t pred_size,
    const float* target_data, size_t target_size) const
{
    // ── 1. 解析 pred 1D → per-anchor cls + reg ──
    struct RawAnchor {
        float cx, cy;
        float bbox[4]; // (l, t, r, b) decoded，绝对像素
        size_t cls_off, reg_off;
        int scale_idx;
        int stride;  // 当前尺度的stride
    };
    std::vector<RawAnchor> anchors;
    std::vector<std::vector<float>> cls_scores;
    const bool reg_first = (block_order_ == "reg_first");
    size_t offset = 0;

    // 输入像素边长 S：由最粗尺度（stride=32）推得，替代硬编码 640，保证与 GT 同坐标系
    const float S_px = [&]() {
        if (scale_sizes_.empty()) return 640.0f;
        return static_cast<float>(scale_sizes_.back().first * 32);
    }();

    for (size_t si = 0; si < scale_sizes_.size(); ++si) {
        int H = scale_sizes_[si].first;
        int W = scale_sizes_[si].second;
        int stride = (H > 0) ? static_cast<int>(std::round(S_px / H)) : 8;

        size_t cls_size = static_cast<size_t>(num_classes_) * H * W;
        size_t reg_size = static_cast<size_t>(reg_max_ * 4) * H * W;
        if (offset + cls_size + reg_size > pred_size) break;

        for (int h = 0; h < H; ++h) {
            for (int w = 0; w < W; ++w) {
                RawAnchor a;
                a.cx = (w + 0.5f) * stride;
                a.cy = (h + 0.5f) * stride;
                a.scale_idx = static_cast<int>(si);
                a.stride = stride;
                a.cls_off = offset + (reg_first ? reg_size : 0) + static_cast<size_t>(h) * W + w;
                a.reg_off = offset + (reg_first ? 0 : cls_size) + static_cast<size_t>(h) * W + w;

                // 提取 cls
                std::vector<float> cls(num_classes_);
                for (int c = 0; c < num_classes_; ++c) {
                    size_t idx = a.cls_off + static_cast<size_t>(c) * H * W;
                    cls[c] = (idx < pred_size) ? pred_data[idx] : 0.0f;
                }
                cls_scores.push_back(std::move(cls));

                // DFL decode reg
                core::aligned_vector<float> reg_dist(static_cast<size_t>(reg_max_ * 4));
                for (int r = 0; r < reg_max_ * 4; ++r) {
                    size_t idx = a.reg_off + static_cast<size_t>(r) * H * W;
                    reg_dist[r] = (idx < pred_size) ? pred_data[idx] : 0.0f;
                }
                auto decoded = operators::DetectHeadOperator::dfl_decode(reg_dist, reg_max_);
                // DFL 输出为格单位 [0, reg_max-1]，需要乘以 stride 转换为像素
                const float stride_f = static_cast<float>(a.stride);
                const float l_px = decoded[0] * stride_f, t_px = decoded[1] * stride_f;
                const float r_px = decoded[2] * stride_f, b_px = decoded[3] * stride_f;
                a.bbox[0] = a.cx - l_px;   // 左
                a.bbox[1] = a.cy - t_px;   // 上
                a.bbox[2] = a.cx + r_px;   // 右
                a.bbox[3] = a.cy + b_px;   // 下

                anchors.push_back(a);
            }
        }
        offset += cls_size + reg_size;
    }

    if (anchors.empty()) return 0.0f;

    // ── 2. 解析 target → GT boxes（画布系归一化 ltrb [cls,l,t,r,b]）──
    // 目标框统一缩放到像素 [0,S_px]，与 anchor 同坐标系
    struct GtBox { int cid; float l,t,r,b; };
    std::vector<GtBox> gts;
    size_t num_gts = target_size / 5;
    for (size_t i = 0; i < num_gts; ++i) {
        // 类别 id 越界防护：cid 超出 num_classes 会使 target_classes 索引越界（读堆垃圾），
        // 且 BCE 中 c==cls_t 永不命中 → 所有正样本被当负样本压向 0（表现为置信度阴跌至全灭）
        const float cid_f = target_data[i*5];
        if (!std::isfinite(cid_f) || cid_f < 0.0f || cid_f >= static_cast<float>(num_classes_)) {
            if (!warned_cid_mismatch_) {
                warned_cid_mismatch_ = true;
                print(MES::_war, "[yolov8_loss] GT类别id越界: " + std::to_string(cid_f) +
                      "（num_classes=" + std::to_string(num_classes_) + "），越界GT将被跳过。" +
                      "请检查数据集标签的类别id是否与网络cls通道数(num_classes)配置一致——" +
                      "不一致时所有正样本无正类监督，置信度会持续衰减至全灭");
            }
            continue;
        }
        GtBox g;
        g.cid = static_cast<int>(cid_f);
        g.l = target_data[i*5+1] * S_px;
        g.t = target_data[i*5+2] * S_px;
        g.r = target_data[i*5+3] * S_px;
        g.b = target_data[i*5+4] * S_px;
        gts.push_back(g);
    }

    // ── 3. GT 分配：经目标分配器（默认 Task-Aligned）──
    size_t na = anchors.size();
    std::vector<std::pair<float,float>> anchor_centers;
    anchor_centers.reserve(na);
    std::vector<std::array<float,4>> pred_boxes;
    pred_boxes.reserve(na);
    for (const auto& a : anchors) {
        anchor_centers.emplace_back(a.cx, a.cy);
        pred_boxes.push_back({a.bbox[0], a.bbox[1], a.bbox[2], a.bbox[3]});  // 绝对像素 ltrb
    }
    std::vector<training::Target> gt_targets;
    gt_targets.reserve(gts.size());
    for (const auto& g : gts) gt_targets.push_back({g.cid, g.l, g.t, g.r, g.b});

    training::AssignerResult res;
    if (assigner_) {
        auto ar = assigner_->assign(anchor_centers, pred_boxes, cls_scores, gt_targets);
        if (ar.ok()) res = std::move(ar.value());
    }
    // 防御：分配器失败/为空时确保数组尺寸与 anchor 数一致（视为全负样本）
    res.target_gt_inds.resize(na, -1);
    res.target_classes.resize(na, -1);
    res.target_boxes.resize(na);
    res.target_scores.resize(na, 0.0f);
    // 中心权重：分配器未启用时为空 → 全 1.0（行为不变）
    res.target_weights.resize(na, 1.0f);
    // 兜底：TAA 未产生正样本但有 GT 时，按每 GT 最佳 IoU 贪心分配，确保 box/DFL 可学习
    if (res.num_pos == 0 && !gts.empty()) {
        std::vector<bool> used(na, false);
        for (size_t gi = 0; gi < gts.size(); ++gi) {
            int best = -1; float best_iou = 0.0f;
            for (size_t ai = 0; ai < na; ++ai) {
                const auto& a = anchors[ai];
                float iou = compute_iou(a.bbox[0], a.bbox[1], a.bbox[2], a.bbox[3],
                                        gts[gi].l, gts[gi].t, gts[gi].r, gts[gi].b);
                if (iou > best_iou) { best_iou = iou; best = static_cast<int>(ai); }
            }
            if (best >= 0 && !used[static_cast<size_t>(best)]) {
                used[static_cast<size_t>(best)] = true;
                res.target_gt_inds[static_cast<size_t>(best)] = static_cast<int>(gi);
                res.target_classes[static_cast<size_t>(best)] = gts[gi].cid;
                res.target_boxes[static_cast<size_t>(best)] =
                    {gts[gi].cid, gts[gi].l, gts[gi].t, gts[gi].r, gts[gi].b};
                res.target_scores[static_cast<size_t>(best)] = 1.0f;
                res.num_pos++;
            }
        }
        res.num_neg = static_cast<int>(na) - res.num_pos;
    }

    // ── 4. 计算损失 ──
    // 预统计正样本数（梯度/显示同源；避免循环内流式计数随推进漂移）
    int num_pos = 0;
    for (size_t ai = 0; ai < na; ++ai) {
        if (res.target_classes[ai] >= 0) ++num_pos;
    }
    // 中心权重总和：box/DFL 归一化分母（关闭时全 1.0 → Σw == num_pos，行为不变）
    float wsum = 0.0f;
    for (size_t ai = 0; ai < na; ++ai) {
        if (res.target_classes[ai] >= 0) wsum += res.target_weights[ai];
    }
    wsum = std::max(wsum, 1e-6f);
    // top_boost 惯性门控：negMax 的 EMA（软滞回，见头文件说明）。
    // EMA 用上一次调用的原始 negMax 更新；EMA < 阈值 = 废框持续压下去 → 开顶。
    negmax_ema_ = top_boost_ema_ * negmax_ema_ + (1.0f - top_boost_ema_) * last_neg_max_p_;
    const bool top_boost_active = top_boost_ && (negmax_ema_ < top_boost_negmax_);
    std::vector<size_t> gt_best_anchor;   // 每 GT soft 最大的 anchor（仅用于诊断日志）
    std::vector<float> gt_soft_max;       // 每 GT 正样本的最大 soft（per-GT 归一化分母）
    if (top_boost_active) {
        int max_gt = -1;
        for (int g : res.target_gt_inds) max_gt = std::max(max_gt, g);
        if (max_gt >= 0) {
            const size_t ngt = static_cast<size_t>(max_gt) + 1;
            gt_best_anchor.assign(ngt, SIZE_MAX);
            gt_soft_max.assign(ngt, 0.0f);
            for (size_t ai2 = 0; ai2 < na; ++ai2) {
                const int g = res.target_gt_inds[ai2];
                if (g < 0) continue;
                const size_t gi = static_cast<size_t>(g);
                if (res.target_scores[ai2] > gt_soft_max[gi]) {
                    gt_soft_max[gi] = res.target_scores[ai2];
                    gt_best_anchor[gi] = ai2;
                }
            }
        }
        // 开顶诊断日志（与 backward 共用标志：只打一次首条，心跳计数合并）
        if (!top_boost_logged_ || ++top_boost_calls_) {
            std::string summary;
            for (size_t g2 = 0; g2 < gt_best_anchor.size(); ++g2) {
                if (gt_best_anchor[g2] == SIZE_MAX) continue;
                const size_t bi = gt_best_anchor[g2];
                const auto& ba = anchors[bi];
                // 被顶 anchor 的诊断：类分数 p（是否在涨）+ 解码框与 GT 的 IoU（是否就是好框）
                // logit=原始值（区分"恰好0=读到了零区/布局错位"与"真大值"），clsmax=该 anchor 全类最大原始值
                float clsmax_b = cls_scores[bi][0];
                for (int c2 = 1; c2 < num_classes_; ++c2)
                    clsmax_b = std::max(clsmax_b, cls_scores[bi][c2]);
                const float logit_b = cls_scores[bi][res.target_classes[bi]];
                const float p_b = sigmoid(logit_b);
                const float iou_b = compute_iou(ba.bbox[0], ba.bbox[1], ba.bbox[2], ba.bbox[3],
                                                res.target_boxes[bi].l, res.target_boxes[bi].t,
                                                res.target_boxes[bi].r, res.target_boxes[bi].b);
                summary += " [gt" + std::to_string(g2) + ": s" +
                           std::to_string(ba.scale_idx) + "(" +
                           std::to_string((int)ba.cx) + "," +
                           std::to_string((int)ba.cy) + ")" +
                           " p=" + std::to_string(p_b) +
                           " logit=" + std::to_string(logit_b) +
                           " clsmax=" + std::to_string(clsmax_b) +
                           " cid=" + std::to_string(res.target_classes[bi]) +
                           " nc=" + std::to_string(num_classes_) +
                           " iou=" + std::to_string(iou_b) + "]";
            }
            if (!top_boost_logged_) {
                top_boost_logged_ = true;
                print(MES::_inf, "[yolov8_loss] top_boost 开顶生效：negMax EMA=" +
                      std::to_string(negmax_ema_) + " < 阈值=" +
                      std::to_string(top_boost_negmax_) + "，开顶" +
                      (summary.empty() ? std::string("无（本批无正样本）") : summary));
            } else {
                print(MES::_inf, "[yolov8_loss] top_boost#" +
                      std::to_string(top_boost_calls_) + "：EMA=" +
                      std::to_string(negmax_ema_) + "，开顶" +
                      (summary.empty() ? std::string("无") : summary));
            }
        }
    }
    last_num_pos_ = num_pos;
    last_num_neg_high_ = 0;
    last_neg_max_p_ = 0.0f;

    float box_loss = 0.0f, cls_loss = 0.0f, dfl_loss = 0.0f;

    for (size_t ai = 0; ai < na; ++ai) {
        const auto& a = anchors[ai];
        int cls_t = res.target_classes[ai];
        if (cls_t >= 0) {
            const float w = res.target_weights[ai];   // 中心距离权重（[w_min,1]）
            // 正样本：CIoU + 软标签 BCE + DFL（统一 ltrb，DFL 为目标格单位）
            const training::Target& tb = res.target_boxes[ai];   // 绝对像素 ltrb
            float soft = res.target_scores[ai];
            // CIoU 由 ltrb 派生中心/宽高（预测框与 GT 框统一绝对像素 ltrb）
            const float pa_cx=(a.bbox[0]+a.bbox[2])*0.5f, pa_cy=(a.bbox[1]+a.bbox[3])*0.5f;
            const float pa_w=std::max(0.0f,a.bbox[2]-a.bbox[0]), pa_h=std::max(0.0f,a.bbox[3]-a.bbox[1]);
            const float t_cx=(tb.l+tb.r)*0.5f, t_cy=(tb.t+tb.b)*0.5f;
            const float t_w=std::max(0.0f,tb.r-tb.l), t_h=std::max(0.0f,tb.b-tb.t);
            box_loss += w * ciou_forward(pa_cx,pa_cy,pa_w,pa_h, t_cx,t_cy,t_w,t_h);
            for (int c = 0; c < num_classes_; ++c) {
                // 正类目标=soft×w（对齐官方 soft one-hot + 中心制衡：越近 GT 中心目标越高）。
                // 硬 1.0 会把所有被 TAA 标成正样本的 anchor 拉到 100% 置信度，
                // 匹配差的正样本也会变成 100% 废框；soft×w 随对齐质量与中心距离封顶。
                // top_boost 开顶（per-GT 相对归一化）：t_i = soft_i×w_i / 本GT最大soft，
                // 本 GT 最佳=1.0、其余等比抬升（相对衰减保留）。
                // 相比"仅 argmax=1.0"：多个并列好框时 argmax 每轮换人，1.0 攒不到单个
                // anchor 头上（实测漂移）；per-GT 归一化让所有并列好框共享 1.0 天花板，
                // 且分母取本 GT 内最大，切断全局 soft 归一化的跨 GT 挤压。
                float t = 0.0f;
                if (c == cls_t) {
                    t = soft * w;
                    if (top_boost_active && !gt_soft_max.empty()) {
                        const float sm = gt_soft_max[static_cast<size_t>(res.target_gt_inds[ai])];
                        // 仅当本 GT 最佳 soft ≥ gtmin（匹配质量门槛）才抬，烂匹配 GT 不抬
                        if (sm >= top_boost_gtmin_) t = std::min(1.0f, t / sm);
                    }
                }
                float p = sigmoid(cls_scores[ai][c]);
                p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                cls_loss += -(t*std::log(p)+(1-t)*std::log(1-p));
            }
            // ── DFL 真值损失：目标为「像素·锚点相对 ltrb」，与推理解码同约定 ──
            size_t chw = static_cast<size_t>(scale_sizes_[a.scale_idx].first) *
                         scale_sizes_[a.scale_idx].second;
            core::aligned_vector<float> reg_dist2(static_cast<size_t>(reg_max_ * 4));
            for (int r = 0; r < reg_max_ * 4; ++r) {
                size_t ridx = a.reg_off + static_cast<size_t>(r) * chw;
                reg_dist2[r] = (ridx < pred_size) ? pred_data[ridx] : 0.0f;
            }
            // DFL 目标为格单位，需要除以 stride
            const float stride_f = static_cast<float>(a.stride);
            float dfl_gt2[4] = { (a.cx - tb.l) / stride_f, (a.cy - tb.t) / stride_f,
                                 (tb.r - a.cx) / stride_f, (tb.b - a.cy) / stride_f };
            float dg2[64];
            for (int coord = 0; coord < 4; ++coord) {
                float raw_target = dfl_gt2[coord];
                float target_pos = std::max(0.0f, std::min(static_cast<float>(reg_max_ - 1),
                                                           raw_target));
                bool is_clamped = (raw_target != target_pos);
                if (!is_clamped) {
                    // 目标在有效范围内：正常 DFL loss（×中心权重）
                    dfl_loss += w * dfl_true_grad(reg_dist2.data() + coord * reg_max_, reg_max_,
                                                  target_pos, dg2);
                }
                // is_clamped 时跳过 DFL loss（目标超出 DFL 表示范围）
            }
        } else {
            // 负样本：BCE(target=0)，默认参与（对齐 ultralytics v8DetectionLoss ——
            // 分类损失在全部 anchor 上计算，只有 box/DFL 限定在正样本上）
            if (cls_loss_on_negatives_) {
                for (int c = 0; c < num_classes_; ++c) {
                    float p = sigmoid(cls_scores[ai][c]);
                    p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                    cls_loss += -std::log(1-p);
                    if (p > last_neg_max_p_) last_neg_max_p_ = p;
                    if (p >= 0.5f) ++last_num_neg_high_;
                }
            }
        }
    }

    float bl = (num_pos>0)?box_loss/wsum:0.0f;
    // cls_loss 归一化：负样本参与时除以全 anchor 数 na（实测单图 200 轮可让正样本收敛到完美框、
    // 冗余 anchor 分数降低到仅余少数高置信残框）；不参与时除以最终正样本数（非循环内流式计数）。
    // 曾试改÷tss：单图 tss≈1 时 cls 梯度放大约 8400× → 验证零框，已回退。
    float cl = cls_loss / static_cast<float>(cls_loss_on_negatives_ ? na : std::max(num_pos, 1));
    float dl = (num_pos>0)?dfl_loss/wsum:0.0f;
    last_box_ = bl; last_cls_ = cl; last_dfl_ = dl;
    last_value_ = box_weight_*bl + cls_weight_*cl + dfl_weight_*dl;
    return last_value_;
}

// ==============================================================================
// 内部辅助：解析梯度（同时计算损失和梯度）
// ==============================================================================

float Yolov8Loss::compute_loss_impl_with_grad(
    const float* pred_data, size_t pred_size,
    const float* target_data, size_t target_size,
    float* grad_out) const
{
    // 清零梯度
    std::fill(grad_out, grad_out + pred_size, 0.0f);

    // ── 1. 解析 pred ──
    struct RawAnchor {
        float cx, cy, bbox[4];
        size_t cls_off, reg_off;
        int scale_idx;
        int stride;
    };
    std::vector<RawAnchor> anchors;
    std::vector<std::vector<float>> cls_scores;
    const bool reg_first = (block_order_ == "reg_first");
    size_t offset = 0;

    // 输入像素边长 S：由最粗尺度（stride=32）推得，替代硬编码 640，保证与 GT 同坐标系
    const float S_px = [&]() {
        if (scale_sizes_.empty()) return 640.0f;
        return static_cast<float>(scale_sizes_.back().first * 32);
    }();

    for (size_t si = 0; si < scale_sizes_.size(); ++si) {
        int H = scale_sizes_[si].first;
        int W = scale_sizes_[si].second;
        int stride = (H > 0) ? static_cast<int>(std::round(S_px / H)) : 8;
        size_t cls_size = static_cast<size_t>(num_classes_) * H * W;
        size_t reg_size = static_cast<size_t>(reg_max_ * 4) * H * W;
        if (offset + cls_size + reg_size > pred_size) break;

        for (int h = 0; h < H; ++h) {
            for (int w = 0; w < W; ++w) {
                RawAnchor a;
                a.cx = (w+0.5f)*stride; a.cy = (h+0.5f)*stride;
                a.scale_idx = static_cast<int>(si);
                a.stride = stride;
                a.cls_off = offset + (reg_first ? reg_size : 0) + static_cast<size_t>(h)*W + w;
                a.reg_off = offset + (reg_first ? 0 : cls_size) + static_cast<size_t>(h)*W + w;

                std::vector<float> cls(num_classes_);
                for (int c = 0; c < num_classes_; ++c) {
                    size_t idx = a.cls_off + static_cast<size_t>(c)*H*W;
                    cls[c] = (idx < pred_size) ? pred_data[idx] : 0.0f;
                }
                cls_scores.push_back(std::move(cls));

                core::aligned_vector<float> reg_dist(static_cast<size_t>(reg_max_*4));
                for (int r = 0; r < reg_max_*4; ++r) {
                    size_t idx = a.reg_off + static_cast<size_t>(r)*H*W;
                    reg_dist[r] = (idx < pred_size) ? pred_data[idx] : 0.0f;
                }
                auto decoded = operators::DetectHeadOperator::dfl_decode(reg_dist, reg_max_);
                // DFL 输出为格单位 [0, reg_max-1]，需要乘以 stride 转换为像素
                const float stride_f = static_cast<float>(a.stride);
                const float l_px = decoded[0] * stride_f, t_px = decoded[1] * stride_f;
                const float r_px = decoded[2] * stride_f, b_px = decoded[3] * stride_f;
                a.bbox[0] = a.cx - l_px;   // 左
                a.bbox[1] = a.cy - t_px;   // 上
                a.bbox[2] = a.cx + r_px;   // 右
                a.bbox[3] = a.cy + b_px;   // 下
                anchors.push_back(a);
            }
        }
        offset += cls_size + reg_size;
    }

    if (anchors.empty()) return 0.0f;

    // ── 2. GT（画布系归一化 ltrb [cls,l,t,r,b] → 像素）──
    struct GtBox { int cid; float l,t,r,b; };
    std::vector<GtBox> gts;
    size_t num_gts = target_size / 5;
    for (size_t i = 0; i < num_gts; ++i) {
        // 类别 id 越界防护：cid 超出 num_classes 会使 target_classes 索引越界（读堆垃圾），
        // 且 BCE 中 c==cls_t 永不命中 → 所有正样本被当负样本压向 0（表现为置信度阴跌至全灭）
        const float cid_f = target_data[i*5];
        if (!std::isfinite(cid_f) || cid_f < 0.0f || cid_f >= static_cast<float>(num_classes_)) {
            if (!warned_cid_mismatch_) {
                warned_cid_mismatch_ = true;
                print(MES::_war, "[yolov8_loss] GT类别id越界: " + std::to_string(cid_f) +
                      "（num_classes=" + std::to_string(num_classes_) + "），越界GT将被跳过。" +
                      "请检查数据集标签的类别id是否与网络cls通道数(num_classes)配置一致——" +
                      "不一致时所有正样本无正类监督，置信度会持续衰减至全灭");
            }
            continue;
        }
        GtBox g;
        g.cid = static_cast<int>(cid_f);
        g.l = target_data[i*5+1] * S_px;
        g.t = target_data[i*5+2] * S_px;
        g.r = target_data[i*5+3] * S_px;
        g.b = target_data[i*5+4] * S_px;
        gts.push_back(g);
    }

    // ── 3. GT 分配：经目标分配器（默认 Task-Aligned）──
    size_t na = anchors.size();
    std::vector<std::pair<float,float>> anchor_centers;
    anchor_centers.reserve(na);
    std::vector<std::array<float,4>> pred_boxes;
    pred_boxes.reserve(na);
    for (const auto& a : anchors) {
        anchor_centers.emplace_back(a.cx, a.cy);
        pred_boxes.push_back({a.bbox[0], a.bbox[1], a.bbox[2], a.bbox[3]});  // 绝对像素 ltrb
    }
    std::vector<training::Target> gt_targets;
    gt_targets.reserve(gts.size());
    for (const auto& g : gts) gt_targets.push_back({g.cid, g.l, g.t, g.r, g.b});

    training::AssignerResult res;
    if (assigner_) {
        auto ar = assigner_->assign(anchor_centers, pred_boxes, cls_scores, gt_targets);
        if (ar.ok()) res = std::move(ar.value());
    }
    // 防御：分配器失败/为空时确保数组尺寸与 anchor 数一致（视为全负样本）
    res.target_gt_inds.resize(na, -1);
    res.target_classes.resize(na, -1);
    res.target_boxes.resize(na);
    res.target_scores.resize(na, 0.0f);
    // 中心权重：分配器未启用时为空 → 全 1.0（行为不变）
    res.target_weights.resize(na, 1.0f);
    // 兜底：TAA 未产生正样本但有 GT 时，按每 GT 最佳 IoU 贪心分配，确保 box/DFL 可学习
    if (res.num_pos == 0 && !gts.empty()) {
        std::vector<bool> used(na, false);
        for (size_t gi = 0; gi < gts.size(); ++gi) {
            int best = -1; float best_iou = 0.0f;
            for (size_t ai = 0; ai < na; ++ai) {
                const auto& a = anchors[ai];
                float iou = compute_iou(a.bbox[0], a.bbox[1], a.bbox[2], a.bbox[3],
                                        gts[gi].l, gts[gi].t, gts[gi].r, gts[gi].b);
                if (iou > best_iou) { best_iou = iou; best = static_cast<int>(ai); }
            }
            if (best >= 0 && !used[static_cast<size_t>(best)]) {
                used[static_cast<size_t>(best)] = true;
                res.target_gt_inds[static_cast<size_t>(best)] = static_cast<int>(gi);
                res.target_classes[static_cast<size_t>(best)] = gts[gi].cid;
                res.target_boxes[static_cast<size_t>(best)] =
                    {gts[gi].cid, gts[gi].l, gts[gi].t, gts[gi].r, gts[gi].b};
                res.target_scores[static_cast<size_t>(best)] = 1.0f;
                res.num_pos++;
            }
        }
        res.num_neg = static_cast<int>(na) - res.num_pos;
    }

    // ── 4. 损失 + 解析梯度 ──
    // 预统计正样本数（梯度与显示同源；避免流式 num_pos 让靠前的正样本梯度被放大）
    int num_pos = 0;
    for (size_t ai = 0; ai < na; ++ai) {
        if (res.target_classes[ai] >= 0) ++num_pos;
    }
    // 中心权重总和：box/DFL 梯度归一化分母（关闭时全 1.0 → Σw == num_pos，行为不变）
    float wsum = 0.0f;
    for (size_t ai = 0; ai < na; ++ai) {
        if (res.target_classes[ai] >= 0) wsum += res.target_weights[ai];
    }
    wsum = std::max(wsum, 1e-6f);
    // top_boost 惯性门控（与 forward 共用同一 EMA 成员）
    negmax_ema_ = top_boost_ema_ * negmax_ema_ + (1.0f - top_boost_ema_) * last_neg_max_p_;
    const bool top_boost_active = top_boost_ && (negmax_ema_ < top_boost_negmax_);
    std::vector<size_t> gt_best_anchor;   // 每 GT soft 最大的 anchor（仅用于诊断日志）
    std::vector<float> gt_soft_max;       // 每 GT 正样本的最大 soft（per-GT 归一化分母）
    if (top_boost_active) {
        int max_gt = -1;
        for (int g : res.target_gt_inds) max_gt = std::max(max_gt, g);
        if (max_gt >= 0) {
            const size_t ngt = static_cast<size_t>(max_gt) + 1;
            gt_best_anchor.assign(ngt, SIZE_MAX);
            gt_soft_max.assign(ngt, 0.0f);
            for (size_t ai2 = 0; ai2 < na; ++ai2) {
                const int g = res.target_gt_inds[ai2];
                if (g < 0) continue;
                const size_t gi = static_cast<size_t>(g);
                if (res.target_scores[ai2] > gt_soft_max[gi]) {
                    gt_soft_max[gi] = res.target_scores[ai2];
                    gt_best_anchor[gi] = ai2;
                }
            }
        }
        // 开顶诊断日志：首次生效打"开顶生效"，此后每轮（每次损失调用）输出一条轨迹
        if (!top_boost_logged_ || ++top_boost_calls_) {
            std::string summary;
            for (size_t g2 = 0; g2 < gt_best_anchor.size(); ++g2) {
                if (gt_best_anchor[g2] == SIZE_MAX) continue;
                const size_t bi = gt_best_anchor[g2];
                const auto& ba = anchors[bi];
                // 被顶 anchor 的诊断：类分数 p（是否在涨）+ 解码框与 GT 的 IoU（是否就是好框）
                // logit=原始值（区分"恰好0=读到了零区/布局错位"与"真大值"），clsmax=该 anchor 全类最大原始值
                float clsmax_b = cls_scores[bi][0];
                for (int c2 = 1; c2 < num_classes_; ++c2)
                    clsmax_b = std::max(clsmax_b, cls_scores[bi][c2]);
                const float logit_b = cls_scores[bi][res.target_classes[bi]];
                const float p_b = sigmoid(logit_b);
                const float iou_b = compute_iou(ba.bbox[0], ba.bbox[1], ba.bbox[2], ba.bbox[3],
                                                res.target_boxes[bi].l, res.target_boxes[bi].t,
                                                res.target_boxes[bi].r, res.target_boxes[bi].b);
                summary += " [gt" + std::to_string(g2) + ": s" +
                           std::to_string(ba.scale_idx) + "(" +
                           std::to_string((int)ba.cx) + "," +
                           std::to_string((int)ba.cy) + ")" +
                           " p=" + std::to_string(p_b) +
                           " logit=" + std::to_string(logit_b) +
                           " clsmax=" + std::to_string(clsmax_b) +
                           " cid=" + std::to_string(res.target_classes[bi]) +
                           " nc=" + std::to_string(num_classes_) +
                           " iou=" + std::to_string(iou_b) + "]";
            }
            if (!top_boost_logged_) {
                top_boost_logged_ = true;
                print(MES::_inf, "[yolov8_loss] top_boost 开顶生效：negMax EMA=" +
                      std::to_string(negmax_ema_) + " < 阈值=" +
                      std::to_string(top_boost_negmax_) + "，开顶" +
                      (summary.empty() ? std::string("无（本批无正样本）") : summary));
            } else {
                print(MES::_inf, "[yolov8_loss] top_boost#" +
                      std::to_string(top_boost_calls_) + "：EMA=" +
                      std::to_string(negmax_ema_) + "，开顶" +
                      (summary.empty() ? std::string("无") : summary));
            }
        }
    }
    const float cls_denom =
        static_cast<float>(cls_loss_on_negatives_ ? na : std::max(num_pos, 1));

    // 诊断：分配后的正样本数 + 负样本高置信计数（只读）
    last_num_pos_ = num_pos;
    last_num_neg_high_ = 0;
    last_neg_max_p_ = 0.0f;

    float box_loss = 0, cls_loss = 0, dfl_loss = 0;

    for (size_t ai = 0; ai < na; ++ai) {
        const auto& a = anchors[ai];
        size_t H_W = static_cast<size_t>(scale_sizes_[a.scale_idx].first) *
                     scale_sizes_[a.scale_idx].second;

        int cls_t = res.target_classes[ai];
        if (cls_t >= 0) {
            const float w = res.target_weights[ai];   // 中心距离权重（[w_min,1]）
            const training::Target& tb = res.target_boxes[ai];   // 绝对像素 ltrb
            float soft = res.target_scores[ai];

            // CIoU 由 ltrb 派生中心/宽高（预测框与 GT 框统一绝对像素 ltrb）
            const float pa_cx=(a.bbox[0]+a.bbox[2])*0.5f, pa_cy=(a.bbox[1]+a.bbox[3])*0.5f;
            const float pa_w=std::max(0.0f,a.bbox[2]-a.bbox[0]), pa_h=std::max(0.0f,a.bbox[3]-a.bbox[1]);
            const float t_cx=(tb.l+tb.r)*0.5f, t_cy=(tb.t+tb.b)*0.5f;
            const float t_w=std::max(0.0f,tb.r-tb.l), t_h=std::max(0.0f,tb.b-tb.t);

            // ── CIoU 损失 + 梯度（×中心权重；w 为几何常量，无需对 w 求导）──
            float ciou = ciou_forward(pa_cx,pa_cy,pa_w,pa_h, t_cx,t_cy,t_w,t_h);
            box_loss += w * ciou;

            // CIoU 梯度 w.r.t. (cx,cy,w,h)，随后统一 ×w（覆盖 CIoU 主路径与 clamp 线性路径）
            float d_cx, d_cy, d_w, d_h;
            ciou_grad(pa_cx,pa_cy,pa_w,pa_h, t_cx,t_cy,t_w,t_h,
                      d_cx, d_cy, d_w, d_h);
            d_cx *= w; d_cy *= w; d_w *= w; d_h *= w;

            // 反向: (cx,cy,w,h) → 绝对像素 ltrb 梯度
            float d_abs_l, d_abs_t, d_abs_r, d_abs_b;
            bbox_ltrb_to_cxcywh_backward(d_cx, d_cy, d_w, d_h, d_abs_l, d_abs_t, d_abs_r, d_abs_b);

            // DFL 反向：绝对 ltrb → 锚点相对（像素）→ reg 分布
            core::aligned_vector<float> reg_dist(static_cast<size_t>(reg_max_*4));
            for (int r = 0; r < reg_max_*4; ++r) {
                size_t idx = a.reg_off + static_cast<size_t>(r)*H_W;
                reg_dist[r] = (idx < pred_size) ? pred_data[idx] : 0.0f;
            }
            // abs_l = anchor_cx - dec_l * stride（像素）⇒ d_dec_l = -d_abs_l / stride；右/下为 +d_abs / stride
            const float stride_f3 = static_cast<float>(a.stride);
            const float d_dec[4] = { -d_abs_l / stride_f3, -d_abs_t / stride_f3,
                                      d_abs_r / stride_f3,  d_abs_b / stride_f3 };
            for (int coord = 0; coord < 4; ++coord) {
                float d_reg[64];
                dfl_backward(reg_dist.data() + coord*reg_max_, reg_max_, d_dec[coord], d_reg);
                for (int j = 0; j < reg_max_; ++j) {
                    size_t idx = a.reg_off + static_cast<size_t>(coord*reg_max_+j)*H_W;
                    if (idx < pred_size)
                        grad_out[idx] += box_weight_ * d_reg[j] / wsum;
                }
            }

            // ── soft one-hot BCE：正类 t=soft×w；top_boost 开顶（per-GT 相对归一化，
            // 且仅当本 GT 最佳 soft ≥ top_boost_gtmin 才抬——烂匹配 GT 维持保守低 target）──
            float sm_i = 0.0f;
            if (top_boost_active && !gt_soft_max.empty())
                sm_i = gt_soft_max[static_cast<size_t>(res.target_gt_inds[ai])];
            const bool gt_boost_ok = (sm_i >= top_boost_gtmin_);
            for (int c = 0; c < num_classes_; ++c) {
                float t = 0.0f;
                if (c == cls_t) {
                    t = soft * w;
                    if (gt_boost_ok) t = std::min(1.0f, t / sm_i);
                }
                float p = sigmoid(cls_scores[ai][c]);
                p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                cls_loss += -(t*std::log(p)+(1-t)*std::log(1-p));
                float d_cls = (p - t) / cls_denom;
                size_t idx = a.cls_off + static_cast<size_t>(c)*H_W;
                if (idx < pred_size)
                    grad_out[idx] += cls_weight_ * d_cls;
            }

            // ── DFL 真值损失 + 梯度：目标为「格单位·锚点相对 ltrb」，与推理解码同约定 ──
            // DFL 目标为格单位，需要除以 stride
            const float stride_f2 = static_cast<float>(a.stride);
            float dfl_gt[4] = { (a.cx - tb.l) / stride_f2, (a.cy - tb.t) / stride_f2,
                                (tb.r - a.cx) / stride_f2, (tb.b - a.cy) / stride_f2 };
            for (int coord = 0; coord < 4; ++coord) {
                float raw_target = dfl_gt[coord];
                float target_pos = std::max(0.0f, std::min(static_cast<float>(reg_max_ - 1),
                                                           raw_target));
                bool is_clamped = (raw_target != target_pos);
                if (!is_clamped) {
                    // 目标在有效范围内：正常 DFL loss + dfl_backward 梯度（×中心权重）
                    float d_reg2[64];
                    float dfl_v = dfl_true_grad(reg_dist.data() + coord * reg_max_, reg_max_,
                                                target_pos, d_reg2);
                    dfl_loss += w * dfl_v;
                    for (int j = 0; j < reg_max_; ++j) {
                        size_t idx = a.reg_off + static_cast<size_t>(coord * reg_max_ + j) * H_W;
                        if (idx < pred_size)
                            grad_out[idx] += w * dfl_weight_ * d_reg2[j] / wsum;
                    }
                } else {
                    // 目标被 clamp：跳过 DFL loss，CIoU 梯度走线性路径
                    // d_dec[coord] 已在上方 CIoU 段计算（绝对 ltrb → decoded 梯度，已含 ×w）
                    // 线性路径：每个 bin 的梯度 = d_dec（常数，不依赖 softmax 分布）
                    // 绕过 dfl_backward 的 softmax 瓶颈，让 CIoU 梯度直接回传
                    for (int j = 0; j < reg_max_; ++j) {
                        size_t idx = a.reg_off + static_cast<size_t>(coord * reg_max_ + j) * H_W;
                        if (idx < pred_size)
                            grad_out[idx] += dfl_weight_ * d_dec[coord] / wsum;
                    }
                }
            }
        } else {
            // 负样本：BCE(target=0)，默认参与（对齐 ultralytics v8DetectionLoss）
            if (cls_loss_on_negatives_) {
                for (int c = 0; c < num_classes_; ++c) {
                    float p = sigmoid(cls_scores[ai][c]);
                    p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                    cls_loss += -std::log(1-p);
                    float d_cls = p / cls_denom;
                    size_t idx = a.cls_off + static_cast<size_t>(c)*H_W;
                    if (idx < pred_size)
                        grad_out[idx] += cls_weight_ * d_cls;
                    if (p > last_neg_max_p_) last_neg_max_p_ = p;
                    if (p >= 0.5f) ++last_num_neg_high_;
                }
            }
        }
    }

    float bl = (num_pos>0)?box_loss/wsum:0;
    float cl = cls_loss / cls_denom;
    float dl = (num_pos>0)?dfl_loss/wsum:0;
    last_box_ = bl; last_cls_ = cl; last_dfl_ = dl;
    return box_weight_*bl + cls_weight_*cl + dfl_weight_*dl;
}

// ==============================================================================
// compute
// ==============================================================================

mylib::result<float> Yolov8Loss::compute(const Tensor& pred, const Tensor& target) {
    if (pred.size() == 0)
        return mylib::result<float>::failure(mylib::error_code::invalid_argument,
            "Yolov8Loss::compute: 空输入");

    bool multi_box = (target.ndim() == 2 && target.dim(1) == 5);
    if (multi_box && target.dim(0) == 0) {
        last_box_ = last_cls_ = last_dfl_ = last_value_ = 0.0f;
        last_num_pos_ = 0;
        last_num_neg_high_ = 0;
        last_neg_max_p_ = 0.0f;
        return mylib::result<float>::success(0.0f);
    }

    // 自动推断 scale_sizes
    if (scale_sizes_.empty()) {
        size_t per_anchor = static_cast<size_t>(num_classes_) + static_cast<size_t>(reg_max_)*4;
        size_t total_anchors = pred.size() / per_anchor;
        if (total_anchors == 0) return mylib::result<float>::success(0.0f);
        float input_f = std::sqrt(static_cast<float>(total_anchors)*1024.0f/21.0f);
        int input_size = static_cast<int>(std::round(input_f));
        if (input_size <= 0) input_size = 640;
        scale_sizes_ = {{input_size/8,input_size/8},{input_size/16,input_size/16},{input_size/32,input_size/32}};
    }

    if (multi_box) {
        float total = compute_loss_impl(pred.data(), pred.size(), target.data(), target.size());
        return mylib::result<float>::success(total);
    }

    // 非多框：MSE
    float mse = 0; size_t n = std::min(pred.size(), target.size());
    for (size_t i = 0; i < n; ++i) { float d=pred.data()[i]-target.data()[i]; mse+=d*d; }
    mse /= std::max(n, size_t(1));
    last_box_ = last_cls_ = last_dfl_ = 0; last_value_ = mse;
    last_num_pos_ = 0;
    last_num_neg_high_ = 0;
    last_neg_max_p_ = 0.0f;
    return mylib::result<float>::success(mse);
}

// ==============================================================================
// gradient（解析梯度 — O(matched_anchors) 而非 O(output_size)）
// ==============================================================================

mylib::result<Tensor> Yolov8Loss::gradient(const Tensor& pred, const Tensor& target) {
    if (pred.size() == 0)
        return mylib::result<Tensor>::failure(mylib::error_code::invalid_argument,
            "Yolov8Loss::gradient: 空输入");

    if (scale_sizes_.empty()) {
        size_t per_anchor = static_cast<size_t>(num_classes_) + static_cast<size_t>(reg_max_)*4;
        size_t total_anchors = pred.size() / per_anchor;
        if (total_anchors == 0)
            return mylib::result<Tensor>::failure(mylib::error_code::invalid_argument,
                "Yolov8Loss::gradient: 无法推断 scale_sizes");
        float input_f = std::sqrt(static_cast<float>(total_anchors)*1024.0f/21.0f);
        int input_size = static_cast<int>(std::round(input_f));
        if (input_size <= 0) input_size = 640;
        scale_sizes_ = {{input_size/8,input_size/8},{input_size/16,input_size/16},{input_size/32,input_size/32}};
    }

    bool multi_box = (target.ndim() == 2 && target.dim(1) == 5);
    if (!multi_box)
        return mylib::result<Tensor>::failure(mylib::error_code::invalid_argument,
            "Yolov8Loss::gradient: 需要 [N,5] 格式 target");

    core::aligned_vector<float> grad(pred.size(), 0.0f);
    compute_loss_impl_with_grad(pred.data(), pred.size(), target.data(), target.size(), grad.data());
    return mylib::result<Tensor>::success(Tensor(pred.shape(), grad));
}

// ==============================================================================
// format_loss / serialize_config
// ==============================================================================

std::string Yolov8Loss::format_loss() const {
    return "loss " + std::to_string(last_value_) +
           " (box=" + std::to_string(last_box_) +
           " cls=" + std::to_string(last_cls_) +
           " dfl=" + std::to_string(last_dfl_) +
           " pos=" + std::to_string(last_num_pos_) +
           " negHi=" + std::to_string(last_num_neg_high_) +
           " negMax=" + std::to_string(last_neg_max_p_) + ")";
}

mylib::result<std::string> Yolov8Loss::serialize_config() const {
    std::ostringstream oss;
    oss << R"({"type":"yolov8","box_weight":)" << box_weight_
        << R"(,"cls_weight":)" << cls_weight_
        << R"(,"dfl_weight":)" << dfl_weight_
        << R"(,"num_classes":)" << num_classes_
        << R"(,"reg_max":)" << reg_max_
        << R"(})";
    return mylib::result<std::string>::success(oss.str());
}

} // namespace AI::neural_network::loss

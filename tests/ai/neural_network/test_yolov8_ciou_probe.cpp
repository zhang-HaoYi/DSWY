// test_yolov8_ciou_probe.cpp - CIoU / clamped 分支值-梯度取证探针（只取证，不改实现）
//
// 两个独立问题分开取证（用户裁决：不许混为一谈）：
//   问题③（已于 2026-10-05 修复，本探针断言/判读同步为修复后金标）：clamped 分支
//           前后向绑定——官方 clamp-then-CE 语义：前向不再跳过 clamped DFL 项、
//           反向删除常数 d_dec 线性 else，两侧统一走 CE（改动一/改动二绑定）。
//           修复前取证结论（保留供对照）：前向 clamped 坐标无任何项 ⇒ FD=0，
//           反向追加 dfl_weight_×d_dec/wsum 每 bin 常数 ⇒ ana−FD ≡ d_dec（E5 指纹 max=0）。
//   问题二（2026-10-05 已修复：reg 梯度链四处系统性错误——①ltrb→cxcywh 反向 d_cx/d_cy
//           项反号；②d_dec 的 stride 乘除倒置（256×）；③ciou_grad IoU 分项活跃条件/
//           缺因子/缺 ∂p_area；④shape 项 2× 系数 + 漏计 alpha−iou 耦合项）：
//           复刻区 ciou_grad_parts / ltrb_to_cxcywh_bwd_r / d_dec 链已随修复同步，
//           pair 与 box-only 臂收敛到中央差分噪声底并加 max 断言作回归基线。
//
// 手法：
//   - e2e 臂走真实公开 API（Yolov8Loss::setup/compute/gradient + echo 桩 + 中央差分），
//     与 test_yolov8_loss_targeted.cpp 同款夹具（scale {4,4}/{2,2}、S_px=64、
//     stride16/32、reg_max=16、nc=1、cls_first、tg_echo_stub 把 anchor0 置正）；
//   - ciou_forward/ciou_grad 从 yolov8_loss.cpp:239-360 逐字复刻进本文件（匿名命名空间
//     无法链接），做「分项 FD vs 分项闭式」逐分支归因；复刻忠实性由 e2e 交叉印证；
//   - 全部结论以打印证据为准；断言覆盖场景前提（setup 成功 / clamp 状态符合构造预期）
//     + ③修复后金标（用例4：前向含 clamped CE 手算对拍、反向 FD-ana 收敛噪声底）。
//
// 历史声明「不修改 src/include」在取证轮成立；2026-10-05 修复轮经用户裁决已修
// src（yolov8_loss.cpp 四处），本探针复刻区随之同步（见上问题二段）。

#include "debug/test.hpp"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/ciou_geometry.h"

#include <string>
#include <memory>
#include <vector>
#include <map>
#include <any>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <algorithm>
#include <array>

using namespace AI::neural_network;
using namespace AI::neural_network::loss;

class ciou_probe_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

namespace {

// ==============================================================================
// 场景常量（与 test_yolov8_loss_targeted 同款中尺寸夹具）
// ==============================================================================
const std::vector<std::pair<int, int>> kMidScales = {{4, 4}, {2, 2}};  // S_px = 2×32 = 64
constexpr float kMidSPx = 64.0f;
constexpr int   kStride0 = 16;   // scale0: round(64/4)
// anchor0 = scale0 (h=0,w=0)，中心 (8,8)，reg_max=16

struct ScaleBlocks {
    size_t off = 0, hw = 0, cls_sz = 0, reg_sz = 0;
    int cum_anchor = 0;
};
std::vector<ScaleBlocks> mid_blocks() {
    std::vector<ScaleBlocks> v;
    size_t off = 0; int cum = 0;
    for (auto& sc : kMidScales) {
        ScaleBlocks b;
        b.off = off;
        b.hw = static_cast<size_t>(sc.first) * sc.second;
        b.cls_sz = b.hw;            // nc=1
        b.reg_sz = 64 * b.hw;
        b.cum_anchor = cum;
        cum += static_cast<int>(b.hw);
        off += b.cls_sz + b.reg_sz;
        v.push_back(b);
    }
    return v;
}
size_t cls_index(int scale, int h, int w) {
    const auto b = mid_blocks()[scale];
    const int W = kMidScales[scale].second;
    return b.off + static_cast<size_t>(h) * W + w;
}
size_t reg_index(int scale, int h, int w, int coord, int j) {
    const auto b = mid_blocks()[scale];
    const int W = kMidScales[scale].second;
    const size_t rel = static_cast<size_t>(h) * W + w;
    const size_t r = static_cast<size_t>(coord) * 16 + j;
    return b.off + b.cls_sz + rel + r * b.hw;   // cls_first
}

// ── pred 构造 ────────────────────────────────────────────────────────────────
// 均匀 reg（全 bin logits=0 ⇒ softmax 均匀 ⇒ decode = mean(0..15) = 7.5）
//   ⇒ l_px = 7.5×16 = 120 ⇒ anchor0 pred 框 = [8-120, 8-120, 8+120, 8+120]
//   = 240×240（问题二场景的「decode=7.5 → pred 框 240×240 @anchor(8,8)」）。
Tensor make_uniform_pred() {
    const auto B = mid_blocks();
    size_t total = 0;
    for (auto& b : B) total += b.cls_sz + b.reg_sz;
    std::vector<float> d(total, 0.0f);
    return Tensor({total}, d);
}
// 常规几何 pred（bin1 峰值：decode≈0.7 ⇒ pred 框边长 ≈ 0.7×16×2 ≈ 22px，同 A 组）
Tensor make_mid_pred(float cls_base = 1.0f) {
    const auto B = mid_blocks();
    size_t total = 0;
    for (auto& b : B) total += b.cls_sz + b.reg_sz;
    std::vector<float> d(total, 0.0f);
    for (size_t s = 0; s < kMidScales.size(); ++s) {
        const int H = kMidScales[s].first, W = kMidScales[s].second;
        const auto& b = B[s];
        for (int h = 0; h < H; ++h) {
            for (int w = 0; w < W; ++w) {
                const size_t rel = static_cast<size_t>(h) * W + w;
                d[b.off + rel] = cls_base + 0.1f * std::sin(static_cast<float>(b.off + rel) * 0.37f);
                for (int r = 0; r < 64; ++r) {
                    const int coord = r / 16, j = r % 16;
                    float v = (j == 1) ? 3.0f : 0.0f;
                    v += 0.05f * std::sin(static_cast<float>(r + rel) * 0.11f);
                    d[b.off + b.cls_sz + rel + static_cast<size_t>(r) * b.hw] = v;
                }
            }
        }
    }
    return Tensor({total}, d);
}

Tensor make_target(const std::vector<float>& rows) {
    return Tensor({rows.size() / 5, 5}, rows);
}

// GT（归一化 ltrb；×S_px=64 → 像素）：
// t_ext     像素 [20,10,39.2,17.04] 19.2×7.04 强偏置 —— 问题二极端几何；
//           anchor0(8,8) 的 DFL 目标 (8-20)/16=-0.75、(8-10)/16=-0.125 ⇒ l/t clamped
// t_clamp   像素 [9,10,30,30]：与 mid pred 正常重叠（IoU≈0.1），但 l=(8-9)/16=-0.0625、
//           t=(8-10)/16=-0.125 ⇒ l/t clamped，r/b=(30-8)/16=1.375 不 clamp —— 问题③场景
// t_noclamp 像素 [7,6,30,30]：与 t_clamp 仅差 1~2px（几何几乎相同），l=(8-7)/16=0.0625、
//           t=(8-6)/16=0.125 ⇒ 四 coord 全不 clamp —— 问题③对照
// t_conv    像素 [4,6,28,32]：与常规 mid pred 正常重叠 —— 问题二常规对照
Tensor target_ext()     { return make_target({0.0f, 20.0f/kMidSPx, 10.0f/kMidSPx, 39.2f/kMidSPx, 17.04f/kMidSPx}); }
Tensor target_clamp()   { return make_target({0.0f,  9.0f/kMidSPx, 10.0f/kMidSPx, 30.0f/kMidSPx, 30.0f/kMidSPx}); }
Tensor target_noclamp() { return make_target({0.0f,  7.0f/kMidSPx,  6.0f/kMidSPx, 30.0f/kMidSPx, 30.0f/kMidSPx}); }
Tensor target_conv()    { return make_target({0.0f,  4.0f/kMidSPx,  6.0f/kMidSPx, 28.0f/kMidSPx, 32.0f/kMidSPx}); }

std::map<std::string, std::any> probe_params(float wb, float wc, float wd) {
    std::map<std::string, std::any> p;
    p["num_classes"] = 1;
    p["reg_max"] = 16;
    p["scale_sizes"] = kMidScales;
    p["block_order"] = std::string("cls_first");
    p["assigner_type"] = std::string("tg_echo_stub");
    p["box_weight"] = wb;
    p["cls_weight"] = wc;
    p["dfl_weight"] = wd;
    return p;
}

// ==============================================================================
// echo 桩（与 test_yolov8_loss_targeted 的 StubEchoGt 同款独立实现：anchor0 置正，
// GT 原样回显；无状态 ⇒ compute 是纯函数，中央差分合法）
// ==============================================================================
class StubEchoGt : public training::AssignerBase {
public:
    mylib::result<training::AssignerResult> assign(
        const std::vector<std::pair<float, float>>&,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>&,
        const std::vector<training::Target>& gts) const override {
        const size_t n = pred_boxes.size();
        training::AssignerResult res;
        res.target_gt_inds.assign(n, -1);
        res.target_classes.assign(n, -1);
        res.target_boxes.assign(n, training::Target{-1, 0, 0, 0, 0});
        res.target_scores.assign(n, 0.0f);
        if (!gts.empty() && n > 0) {
            res.target_gt_inds[0] = 0;
            res.target_classes[0] = gts[0].class_id;
            res.target_boxes[0] = gts[0];
            res.target_scores[0] = 1.0f;
            res.num_pos = 1;
            res.num_neg = static_cast<int>(n) - 1;
        }
        return mylib::result<training::AssignerResult>::success(std::move(res));
    }
    void configure(const std::map<std::string, std::any>&) override {}
    std::string type() const override { return "tg_echo_stub"; }
};

void ensure_echo_registered() {
    if (!registry::AssignerRegistry::has_assigner("tg_echo_stub")) {
        auto rr = registry::AssignerRegistry::register_assigner("tg_echo_stub",
            []() { return std::make_unique<StubEchoGt>(); });
        (void)rr;
    }
}

// ==============================================================================
// 复刻区 1：ciou_forward —— 逐字复制自 yolov8_loss.cpp:239-258
// ==============================================================================
float ciou_forward_r(float px, float py, float pw, float ph,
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
    float d2 = core::ciou_center_dist2(px, py, tx, ty);
    float v = 4.0f/(3.14159265f*3.14159265f)*
              std::pow(std::atan(tw/std::max(th,eps))-std::atan(pw/std::max(ph,eps)),2.0f);
    float alpha = v/std::max(1.0f-iou+v,eps);
    return 1.0f-(iou-d2/std::max(cd,eps)-alpha*v);
}

// loss 三个加性分项（loss = f_iou + f_dist + f_shape；与上式逐运算同构，仅拆开）
void ciou_forward_parts(float px, float py, float pw, float ph,
                        float tx, float ty, float tw, float th,
                        float& f_iou, float& f_dist, float& f_shape,
                        float* mid = nullptr) {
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
    float d2 = core::ciou_center_dist2(px, py, tx, ty);
    float v = 4.0f/(3.14159265f*3.14159265f)*
              std::pow(std::atan(tw/std::max(th,eps))-std::atan(pw/std::max(ph,eps)),2.0f);
    float alpha = v/std::max(1.0f-iou+v,eps);
    f_iou = 1.0f - iou;
    f_dist = d2 / std::max(cd, eps);
    f_shape = alpha * v;
    if (mid) {
        mid[0] = iou; mid[1] = d2; mid[2] = cd; mid[3] = v;
        mid[4] = alpha; mid[5] = inter; mid[6] = ap + at - inter;   // union
        mid[7] = std::sqrt(cd);                                     // 外接对角线长
    }
}

// ==============================================================================
// 复刻区 2：ciou_grad —— 逐字复制自 yolov8_loss.cpp:263-360，仅把三组分项梯度
// 分别输出（原式 total: gpx = giou + dist（px/py 无 shape），gpw = giou + dist + shape）
// ==============================================================================
struct CiouGradParts {
    float giou[4] = {0,0,0,0};   // 对 (px,py,pw,ph) 的 1-IoU 项梯度
    float dist[4] = {0,0,0,0};   // 中心距离项 d2/cd 梯度
    float shape[4] = {0,0,0,0};  // 形状项 d(alpha*v) 梯度（仅 pw/ph 非零）
    float total[4] = {0,0,0,0};  // 汇总（与被测实现 gpx..gph 位级同式）
};

void ciou_grad_parts(float px, float py, float pw, float ph,
                     float tx, float ty, float tw, float th,
                     CiouGradParts& G) {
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
    float d2 = core::ciou_center_dist2(px, py, tx, ty);
    float v = 4.0f / (3.14159265f * 3.14159265f) *
              std::pow(std::atan(tw / std::max(th, eps)) - std::atan(pw / std::max(ph, eps)), 2.0f);
    float alpha = v / std::max(1.0f - iou + v, eps);

    // ── IoU 项梯度（随 2026-10-05 问题二修复同步：与 yolov8_loss.cpp ciou_grad 同式）──
    // ∂(1−iou)/∂X = −[∂inter/∂X·(union+inter) − inter·∂p_area/∂X]/union²
    float inv_union = 1.0f / std::max(union_area, eps);
    float iou_grad_factor = inv_union * inv_union;
    const bool inter_live = inter > 0.0f;
    float di_dpx1 = (inter_live && p_x1 > t_x1) ? -inter_h : 0.0f;
    float di_dpx2 = (inter_live && p_x2 < t_x2) ?  inter_h : 0.0f;
    float di_dpy1 = (inter_live && p_y1 > t_y1) ? -inter_w : 0.0f;
    float di_dpy2 = (inter_live && p_y2 < t_y2) ?  inter_w : 0.0f;
    const bool p_area_live = (pw * ph) > eps;
    float dpa_dpx1 = p_area_live ? -ph : 0.0f;
    float dpa_dpx2 = p_area_live ?  ph : 0.0f;
    float dpa_dpy1 = p_area_live ? -pw : 0.0f;
    float dpa_dpy2 = p_area_live ?  pw : 0.0f;
    float dl1_dpx1 = -(di_dpx1 * (union_area + inter) - inter * dpa_dpx1) * iou_grad_factor;
    float dl1_dpx2 = -(di_dpx2 * (union_area + inter) - inter * dpa_dpx2) * iou_grad_factor;
    float dl1_dpy1 = -(di_dpy1 * (union_area + inter) - inter * dpa_dpy1) * iou_grad_factor;
    float dl1_dpy2 = -(di_dpy2 * (union_area + inter) - inter * dpa_dpy2) * iou_grad_factor;
    G.giou[0] = dl1_dpx1 + dl1_dpx2;
    G.giou[1] = dl1_dpy1 + dl1_dpy2;
    G.giou[2] = (dl1_dpx2 - dl1_dpx1) * 0.5f;
    G.giou[3] = (dl1_dpy2 - dl1_dpy1) * 0.5f;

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
    G.dist[0] = dd2c2_dcx; G.dist[1] = dd2c2_dcy;
    G.dist[2] = dd2c2_dw;  G.dist[3] = dd2c2_dh;

    // ── 形状惩罚项 d(alpha*v) 对 (pw, ph)（随问题二修复4同步：系数 4×two_div_pi2 +
    //    alpha−iou 耦合项 −v·giou）──
    float atan_t = std::atan2(tw, th);
    float atan_p = std::atan2(pw, ph);
    float theta_diff = atan_p - atan_t;
    float two_div_pi2 = 2.0f / (3.14159265f * 3.14159265f);
    float div_w2h2 = 1.0f / std::max(pw * pw + ph * ph, eps);
    float dv_dw = 4.0f * two_div_pi2 * theta_diff * ph * div_w2h2;
    float dv_dh = -4.0f * two_div_pi2 * theta_diff * pw * div_w2h2;
    float one_m_iou = std::max(1.0f - iou, 0.0f);
    float alpha_denom = std::max(one_m_iou + v, eps);
    float alpha_denom2 = alpha_denom * alpha_denom;
    float dalpha_dw = (dv_dw * one_m_iou - v * G.giou[2]) / alpha_denom2;
    float dalpha_dh = (dv_dh * one_m_iou - v * G.giou[3]) / alpha_denom2;
    float dav_dw = alpha * dv_dw + v * dalpha_dw;
    float dav_dh = alpha * dv_dh + v * dalpha_dh;
    G.shape[2] = dav_dw; G.shape[3] = dav_dh;

    // ── 汇总（与原实现 gpx..gph 完全同式 + 同款 clamp/finite 防护）──
    G.total[0] = G.giou[0] + G.dist[0];
    G.total[1] = G.giou[1] + G.dist[1];
    G.total[2] = G.giou[2] + G.dist[2] + G.shape[2];
    G.total[3] = G.giou[3] + G.dist[3] + G.shape[3];
    for (int k = 0; k < 4; ++k) {
        G.total[k] = std::max(-100.0f, std::min(100.0f, G.total[k]));
        if (!std::isfinite(G.total[k])) G.total[k] = 0.0f;
    }
}

// ==============================================================================
// 复刻区 3：DFL 工具 —— dfl_true_grad（yolov8_loss.cpp:388-412 逐字）、
// dfl_decode（DetectHeadOperator::dfl_decode 语义：softmax·proj）、
// ltrb→cxcywh 雅可比反向（:423-430 逐字）
// ==============================================================================
float dfl_true_grad_r(const float* pred, int reg_max, float target, float* out_grad) {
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

float dfl_decode_r(const float* reg, int reg_max) {
    float max_val = reg[0];
    for (int i = 1; i < reg_max; ++i) if (reg[i] > max_val) max_val = reg[i];
    float sum = 0.0f;
    float probs[64];
    for (int i = 0; i < reg_max; ++i) { probs[i] = std::exp(reg[i] - max_val); sum += probs[i]; }
    float dec = 0.0f;
    for (int i = 0; i < reg_max; ++i) dec += static_cast<float>(i) * probs[i] / sum;
    return dec;
}

void ltrb_to_cxcywh_bwd_r(float d_cx, float d_cy, float d_w, float d_h,
                          float& d_l, float& d_t, float& d_r, float& d_b) {
    // 绝对像素约定（随 2026-10-05 问题二修复1同步：d_cx/d_cy 项取正号）
    d_l =  0.5f*d_cx + -1.0f*d_w;
    d_t =  0.5f*d_cy + -1.0f*d_h;
    d_r =  0.5f*d_cx +  1.0f*d_w;
    d_b =  0.5f*d_cy +  1.0f*d_h;
}

} // namespace

// ==============================================================================
// 中央差分 harness（e2e 真实 API；顺序同 fdiff_stateless：compute(base) →
// gradient(base) → 逐 idx compute(base±h)。echo 桩无状态 ⇒ f 纯函数）
// ==============================================================================
namespace {

std::vector<double> fd_indices(Yolov8Loss& loss, const Tensor& base, const Tensor& target,
                               const std::vector<size_t>& idxs, float h) {
    std::vector<double> num(idxs.size(), 0.0);
    Tensor sp({base.size()}), sm({base.size()});
    for (size_t k = 0; k < idxs.size(); ++k) {
        const size_t idx = idxs[k];
        std::memcpy(sp.data(), base.data(), base.size() * sizeof(float));
        std::memcpy(sm.data(), base.data(), base.size() * sizeof(float));
        sp.data()[idx] = base.data()[idx] + h;
        sm.data()[idx] = base.data()[idx] - h;
        auto fp = loss.compute(sp, target);
        auto fm = loss.compute(sm, target);
        if (!fp.ok() || !fm.ok()) continue;
        num[k] = (static_cast<double>(fp.value()) - static_cast<double>(fm.value())) /
                 (2.0 * static_cast<double>(h));
    }
    return num;
}

// anchor0 全部 reg bin 下标（cls_first；64 个）+ cls 下标 0
std::vector<size_t> anchor0_reg_indices() {
    std::vector<size_t> v;
    for (int c = 0; c < 4; ++c)
        for (int j = 0; j < 16; ++j) v.push_back(reg_index(0, 0, 0, c, j));
    return v;
}

// anchor0 几何复刻：从 pred 解码 pred 框、从 target 换算 GT 框（像素 cxcywh）
// 并按 yolov8_loss.cpp:1171-1193 链路复刻 d_dec[4]（CIoU 对 decoded ltrb 的梯度）
struct Anchor0Geo {
    float pa_cx, pa_cy, pa_w, pa_h;      // pred 框 cxcywh（像素）
    float bbox[4];                        // pred 框绝对 ltrb
    float gt_cx, gt_cy, gt_w, gt_h;       // GT 框 cxcywh（像素）
    float dfl_gt[4], target_pos[4];       // DFL 目标（格单位）/ clamp 后
    bool  clamped[4];
    float d_dec[4];                       // CIoU 梯度 → decoded ltrb（已 ×样本权重 w）
    float ciou_mid[8];                    // iou,d2,cd,v,alpha,inter,union,对角线
};

Anchor0Geo build_anchor0_geo(const Tensor& pred, const Tensor& target) {
    Anchor0Geo G{};
    // pred 解码（与 compute_loss_impl:994-1007 同式）
    float dec[4];
    for (int c = 0; c < 4; ++c) {
        float reg[16];
        for (int j = 0; j < 16; ++j) reg[j] = pred.data()[reg_index(0, 0, 0, c, j)];
        dec[c] = dfl_decode_r(reg, 16);
    }
    const float cx = 8.0f, cy = 8.0f, sf = static_cast<float>(kStride0);
    G.bbox[0] = cx - dec[0]*sf; G.bbox[1] = cy - dec[1]*sf;
    G.bbox[2] = cx + dec[2]*sf; G.bbox[3] = cy + dec[3]*sf;
    G.pa_cx = (G.bbox[0]+G.bbox[2])*0.5f; G.pa_cy = (G.bbox[1]+G.bbox[3])*0.5f;
    G.pa_w = std::max(0.0f, G.bbox[2]-G.bbox[0]); G.pa_h = std::max(0.0f, G.bbox[3]-G.bbox[1]);
    // GT（归一化 ×64 → 像素 ltrb → cxcywh；echo 桩回显同一 GT）
    const float tl = target.data()[1]*kMidSPx, tt = target.data()[2]*kMidSPx;
    const float tr = target.data()[3]*kMidSPx, tb = target.data()[4]*kMidSPx;
    G.gt_cx = (tl+tr)*0.5f; G.gt_cy = (tt+tb)*0.5f;
    G.gt_w = std::max(0.0f, tr-tl); G.gt_h = std::max(0.0f, tb-tt);
    // DFL 目标与 clamp 状态（:815-822 / :1224-1230 同式；reg_max=16）
    const float raw[4] = { (cx-tl)/sf, (cy-tt)/sf, (tr-cx)/sf, (tb-cy)/sf };
    for (int c = 0; c < 4; ++c) {
        G.dfl_gt[c] = raw[c];
        G.target_pos[c] = std::max(0.0f, std::min(15.0f, raw[c]));
        G.clamped[c] = (raw[c] != G.target_pos[c]);
    }
    // d_dec 链（:1171-1193；样本权重 w=1 ⇒ ×1 省略）
    // 修复2同步：abs_l = cx − dec·stride ⇒ d_dec = ∓stride·d_abs（乘 stride，非除）
    CiouGradParts gp;
    ciou_grad_parts(G.pa_cx, G.pa_cy, G.pa_w, G.pa_h, G.gt_cx, G.gt_cy, G.gt_w, G.gt_h, gp);
    float d_l, d_t, d_r, d_b;
    ltrb_to_cxcywh_bwd_r(gp.total[0], gp.total[1], gp.total[2], gp.total[3],
                         d_l, d_t, d_r, d_b);
    G.d_dec[0] = -d_l*sf; G.d_dec[1] = -d_t*sf;
    G.d_dec[2] =  d_r*sf; G.d_dec[3] =  d_b*sf;
    float fi_dummy = 0.0f, fsd_dummy = 0.0f, fsh_dummy = 0.0f;
    ciou_forward_parts(G.pa_cx, G.pa_cy, G.pa_w, G.pa_h,
                       G.gt_cx, G.gt_cy, G.gt_w, G.gt_h,
                       fi_dummy, fsd_dummy, fsh_dummy, G.ciou_mid);
    return G;
}

void print_geo(const char* tag, const Anchor0Geo& G) {
    std::cout << "[" << tag << "] pred框=[" << G.bbox[0] << "," << G.bbox[1] << ","
              << G.bbox[2] << "," << G.bbox[3] << "] " << G.pa_w << "x" << G.pa_h
              << " | GT cxcywh=(" << G.gt_cx << "," << G.gt_cy << "," << G.gt_w << ","
              << G.gt_h << ")\n";
    std::cout << "[" << tag << "] iou=" << G.ciou_mid[0] << " d2=" << G.ciou_mid[1]
              << " cd=" << G.ciou_mid[2] << " v=" << G.ciou_mid[3]
              << " alpha=" << G.ciou_mid[4] << " inter=" << G.ciou_mid[5]
              << " union=" << G.ciou_mid[6] << std::endl;
    std::cout << "[" << tag << "] dfl_gt=[" << G.dfl_gt[0] << "," << G.dfl_gt[1] << ","
              << G.dfl_gt[2] << "," << G.dfl_gt[3] << "] clamp=["
              << G.clamped[0] << G.clamped[1] << G.clamped[2] << G.clamped[3]
              << "] d_dec=[" << G.d_dec[0] << "," << G.d_dec[1] << ","
              << G.d_dec[2] << "," << G.d_dec[3] << "]" << std::endl;
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// 问题二 · 用例1：ciou 分项「FD vs 闭式」逐分支归因（复刻对拍）
// 四几何：G1 部分重叠（常规）/ G2 包含 / G3 分离 / G4 极端（240×240 vs 19.2×7.04）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(ciou_probe_fixture, pair_ciou_branch_table) {
    struct Geom { const char* name; float p[4], t[4]; };   // cxcywh
    const Geom geoms[] = {
        {"G1-partial",  {10.f, 10.f, 22.f, 22.f}, {16.f, 19.f, 24.f, 26.f}},
        {"G2-contains", { 8.f,  8.f, 40.f, 40.f}, { 6.f,  8.f,  4.f,  2.f}},
        {"G3-disjoint", { 5.f,  5.f, 10.f, 10.f}, {35.f, 35.f, 10.f, 10.f}},
        {"G4-extreme",  { 8.f,  8.f,240.f,240.f}, {29.6f, 13.52f, 19.2f, 7.04f}},
    };
    const float h = 1e-3f;
    // 回归基线断言（2026-10-05 问题二修复后新增）：追踪全部几何×分量×分项的 max|FD−闭式|。
    // 修后实测 max=2.7e-5（G4 ph ALL；修前 G1 IoU 分项 d 达 2.28e-2），门槛=1e-4
    //（约实测 ×3.7，覆盖 float32 中央差分截断噪声波动）。
    double worst_pair_d = 0.0;
    for (const auto& G : geoms) {
        float mid[8];
        float fi, fsd, fsh;
        ciou_forward_parts(G.p[0], G.p[1], G.p[2], G.p[3],
                           G.t[0], G.t[1], G.t[2], G.t[3], fi, fsd, fsh, mid);
        CiouGradParts gp;
        ciou_grad_parts(G.p[0], G.p[1], G.p[2], G.p[3],
                        G.t[0], G.t[1], G.t[2], G.t[3], gp);
        std::cout << "\n[PAIR-" << G.name << "] loss=" << ciou_forward_r(
                        G.p[0], G.p[1], G.p[2], G.p[3], G.t[0], G.t[1], G.t[2], G.t[3])
                  << " f_iou=" << fi << " f_dist=" << fsd << " f_shape=" << fsh
                  << " | iou=" << mid[0] << " d2=" << mid[1] << " cd=" << mid[2]
                  << " v=" << mid[3] << " alpha=" << mid[4] << " union=" << mid[6]
                  << std::endl;
        const char* kn[4] = {"px", "py", "pw", "ph"};
        for (int k = 0; k < 4; ++k) {
            // 分项 FD
            float a[4], b[4];
            for (int i = 0; i < 4; ++i) { a[i] = G.p[i]; b[i] = G.p[i]; }
            a[k] += h; b[k] -= h;
            float ai, ad, as_, bi, bd, bs;
            ciou_forward_parts(a[0],a[1],a[2],a[3], G.t[0],G.t[1],G.t[2],G.t[3], ai, ad, as_, nullptr);
            ciou_forward_parts(b[0],b[1],b[2],b[3], G.t[0],G.t[1],G.t[2],G.t[3], bi, bd, bs, nullptr);
            const double n_iou = (ai-bi)/(2.0*h), n_dist = (ad-bd)/(2.0*h), n_shp = (as_-bs)/(2.0*h);
            const double n_all = (static_cast<double>(ciou_forward_r(a[0],a[1],a[2],a[3],
                    G.t[0],G.t[1],G.t[2],G.t[3])) -
                    static_cast<double>(ciou_forward_r(b[0],b[1],b[2],b[3],
                    G.t[0],G.t[1],G.t[2],G.t[3])))/(2.0*h);
            std::cout << "  " << kn[k]
                      << " | iou  FD=" << std::scientific << std::setprecision(4) << n_iou
                      << " ana=" << gp.giou[k] << " d=" << n_iou - gp.giou[k]
                      << " | dist FD=" << n_dist << " ana=" << gp.dist[k]
                      << " d=" << n_dist - gp.dist[k]
                      << " | shape FD=" << n_shp << " ana=" << gp.shape[k]
                      << " d=" << n_shp - gp.shape[k]
                      << " | ALL FD=" << n_all << " ana=" << gp.total[k]
                      << " d=" << n_all - gp.total[k] << std::endl;
            // 全分项 max 累积（分项 + ALL 汇总同口径）
            worst_pair_d = std::max(worst_pair_d, std::fabs(n_iou  - gp.giou[k]));
            worst_pair_d = std::max(worst_pair_d, std::fabs(n_dist - gp.dist[k]));
            worst_pair_d = std::max(worst_pair_d, std::fabs(n_shp  - gp.shape[k]));
            worst_pair_d = std::max(worst_pair_d, std::fabs(n_all  - gp.total[k]));
        }
    }
    std::cout << "[PAIR] worst|FD-ana|(全几何全分项)=" << std::scientific
              << std::setprecision(4) << worst_pair_d << std::endl;
    DEBUG_EXPECT_TRUE(worst_pair_d <= 1e-4);
}

// ═════════════════════════════════════════════════════════════════════════════
// 问题二 · 用例2：e2e box-only 臂 · 极端几何（echo 桩 + 均匀 reg decode=7.5 →
// 240×240 pred 框 @anchor(8,8) + GT 19.2×7.04 偏置）—— 复现数值 vs 解析分歧
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(ciou_probe_fixture, e2e_boxonly_extreme) {
    ensure_echo_registered();
    const Tensor pred = make_uniform_pred();
    const Tensor target = target_ext();
    auto p = probe_params(1.0f, 0.0f, 0.0f);   // box-only
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    auto c0 = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    std::cout << "\n[E2E-BOX-EXT] loss=" << c0.value() << " " << loss.format_loss() << std::endl;
    const auto geo = build_anchor0_geo(pred, target);
    print_geo("E2E-BOX-EXT", geo);
    const auto idxs = anchor0_reg_indices();
    auto num = fd_indices(loss, pred, target, idxs, 1e-3f);
    const auto& gv = g.value().values();
    double max_d = 0; size_t max_i = 0;
    for (size_t k = 0; k < idxs.size(); ++k) {
        const double d = std::fabs(num[k] - gv[idxs[k]]);
        if (d > max_d) { max_d = d; max_i = idxs[k]; }
        const int c = static_cast<int>(k) / 16, j = static_cast<int>(k) % 16;
        if (j == 0 || j == 1 || j == 15 || d > 1e-4)
            std::cout << "  idx=" << idxs[k] << " c" << c << "j" << j
                      << " FD=" << std::scientific << std::setprecision(5) << num[k]
                      << " ana=" << gv[idxs[k]] << " d=" << num[k]-gv[idxs[k]]
                      << std::endl;
    }
    std::cout << "[E2E-BOX-EXT] max|FD-ana|=" << max_d << " @idx=" << max_i
              << " (idx32 c0j1 FD=" << num[1] << " ana=" << gv[reg_index(0,0,0,0,1)]
              << ") (idx544 c2j1 FD=" << num[33] << " ana=" << gv[reg_index(0,0,0,2,1)]
              << ")" << std::endl;
    // 回归基线断言（2026-10-05 问题二修复后新增；修复前本臂无 max 断言——钉死待修缺陷
    // 会假红）：修后实测 max=5.54e-5（修前 2.26e-3，修复1-4 收敛），门槛取实测 ×3 余量。
    DEBUG_EXPECT_TRUE(max_d <= 1.5e-4);
}

// ═════════════════════════════════════════════════════════════════════════════
// 问题二 · 用例3：e2e box-only 臂 · 常规几何对照（mid pred + 正常重叠 GT）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(ciou_probe_fixture, e2e_boxonly_conv) {
    ensure_echo_registered();
    const Tensor pred = make_mid_pred();
    const Tensor target = target_conv();
    auto p = probe_params(1.0f, 0.0f, 0.0f);
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    auto c0 = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    std::cout << "\n[E2E-BOX-CONV] loss=" << c0.value() << " " << loss.format_loss() << std::endl;
    const auto geo = build_anchor0_geo(pred, target);
    print_geo("E2E-BOX-CONV", geo);
    const auto idxs = anchor0_reg_indices();
    auto num = fd_indices(loss, pred, target, idxs, 1e-3f);
    const auto& gv = g.value().values();
    double max_d = 0; size_t max_i = 0;
    for (size_t k = 0; k < idxs.size(); ++k) {
        const double d = std::fabs(num[k] - gv[idxs[k]]);
        if (d > max_d) { max_d = d; max_i = idxs[k]; }
    }
    // 抽样打 4 行
    for (size_t k : {size_t(1), size_t(17), size_t(33), size_t(49)}) {
        std::cout << "  idx=" << idxs[k] << " FD=" << std::scientific << std::setprecision(5)
                  << num[k] << " ana=" << gv[idxs[k]] << " d=" << num[k]-gv[idxs[k]]
                  << std::endl;
    }
    std::cout << "[E2E-BOX-CONV] max|FD-ana|=" << max_d << " @idx=" << max_i
              << "  (A组正锚容差已随问题二修复重标 1.5e-2→7.5e-3；修前 1.49e-2 曾贴住旧档被掩盖)"
              << std::endl;
    // 回归基线断言（2026-10-05 问题二修复后新增）：修后实测 max=2.09e-5
    //（修前 1.49e-2，曾恰好贴住 A 组旧容差 1.5e-2 被掩盖），门槛=实测 ×3。
    DEBUG_EXPECT_TRUE(max_d <= 6.5e-5);
}

// ═════════════════════════════════════════════════════════════════════════════
// 问题③ · 用例4：e2e dfl-only 臂 · clamped 场景（主证据）
// 随③修复翻红改绿，金标=官方 clamp-then-CE（2026-10-05 裁决）：
//   修复前取证：clamped coord 前向无任何项 ⇒ FD=0；反向追加 d_dec 常数 ⇒
//     ana−FD ≡ d_dec 逐 bin 恒等（旧 E5 指纹，已随修复作废）。
//   修复后金标：clamped 坐标与非 clamp 完全同式——前向含 CE(clamped 目标) 项，
//     FD 不再为 0；解析 vs FD 全部 coord 收敛到中央差分噪声底（≤2e-3）。
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(ciou_probe_fixture, e2e_dfl_clamped) {
    ensure_echo_registered();
    const Tensor pred = make_mid_pred();
    const Tensor target = target_clamp();
    auto p = probe_params(0.0f, 0.0f, 1.0f);   // dfl-only
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    auto c0 = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    std::cout << "\n[E2E-DFL-CLAMP] loss=" << c0.value() << " " << loss.format_loss() << std::endl;
    const auto geo = build_anchor0_geo(pred, target);
    print_geo("E2E-DFL-CLAMP", geo);
    DEBUG_EXPECT_TRUE(geo.clamped[0] && geo.clamped[1] && !geo.clamped[2] && !geo.clamped[3]);

    // ── 金标A（前向）：loss 含 clamped DFL CE 项，与手算 CE 一致 ──
    // dfl-only 臂：loss = dfl_weight(1) × dfl_loss/wsum；仅 anchor0 置正、w=1、
    // wsum=1 ⇒ loss = Σ_4coord CE(reg, target_pos)。clamped 坐标 target_pos=0，
    // CE = −log(softmax_0)（边界 bin，与官方 clamp-then-CE 同型）。
    double hand_ce_all = 0.0, hand_ce_clamped = 0.0;
    for (int c = 0; c < 4; ++c) {
        float reg[16], og[16];
        for (int j = 0; j < 16; ++j) reg[j] = pred.data()[reg_index(0, 0, 0, c, j)];
        const double ce = dfl_true_grad_r(reg, 16, geo.target_pos[c], og);
        hand_ce_all += ce;
        if (geo.clamped[c]) hand_ce_clamped += ce;
    }
    std::cout << "[E2E-DFL-CLAMP] 手算: ΣCE(全部4coord)=" << hand_ce_all
              << " ΣCE(clamped c0+c1)=" << hand_ce_clamped
              << " | 实际 loss=" << c0.value() << std::endl;
    // clamped CE 项确实 >0 且被计入（修复前前向跳过 ⇒ loss 会缺这 2 项）
    DEBUG_EXPECT_TRUE(hand_ce_clamped > 0.0);
    DEBUG_EXPECT_TRUE(std::fabs(hand_ce_clamped - 0.0) > 1e-6);
    DEBUG_EXPECT_FLOAT_EQ(static_cast<float>(c0.value()), static_cast<float>(hand_ce_all), 1e-3f);

    const auto idxs = anchor0_reg_indices();
    auto num = fd_indices(loss, pred, target, idxs, 1e-3f);
    const auto& gv = g.value().values();
    double worst_all = 0.0;
    for (int c = 0; c < 4; ++c) {
        double max_d = 0;
        for (int j = 0; j < 16; ++j) {
            const size_t idx = reg_index(0, 0, 0, c, j);
            const double d = std::fabs(num[c*16 + j] - gv[idx]);
            if (d > max_d) max_d = d;
            if (c == 0 && j < 4)
                std::cout << "  c" << c << "j" << j << " idx=" << idx
                          << " FD=" << std::scientific << std::setprecision(5) << num[c*16+j]
                          << " ana=" << gv[idx] << " FD-ana=" << num[c*16+j]-gv[idx]
                          << " d_dec=" << geo.d_dec[c] << std::endl;
        }
        if (max_d > worst_all) worst_all = max_d;
        std::cout << "[E2E-DFL-CLAMP] c" << c
                  << " clamped=" << geo.clamped[c]
                  << " max|FD-ana|=" << std::defaultfloat << max_d
                  << "  判读(修复后金标): 解析 vs FD 收敛 CE 型噪声底"
                  << (geo.clamped[c] ? "（clamped 坐标同式照算，旧 d_dec 常数指纹已作废）"
                                     : "（非 clamp coord 与修复前一致）")
                  << std::endl;
    }
    // ③修复后金标断言：全部 coord（含 clamped）解析与 FD 对拍收敛噪声底
    DEBUG_EXPECT_TRUE(worst_all <= 2e-3);
}

// ═════════════════════════════════════════════════════════════════════════════
// 问题③ · 用例5：e2e dfl-only 臂 · 无 clamp 对照（几何仅差 1~2px，四 coord 全不越界）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(ciou_probe_fixture, e2e_dfl_noclamp) {
    ensure_echo_registered();
    const Tensor pred = make_mid_pred();
    const Tensor target = target_noclamp();
    auto p = probe_params(0.0f, 0.0f, 1.0f);
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    auto c0 = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    std::cout << "\n[E2E-DFL-NOCLAMP] loss=" << c0.value() << " " << loss.format_loss() << std::endl;
    const auto geo = build_anchor0_geo(pred, target);
    print_geo("E2E-DFL-NOCLAMP", geo);
    DEBUG_EXPECT_TRUE(!geo.clamped[0] && !geo.clamped[1] && !geo.clamped[2] && !geo.clamped[3]);
    const auto idxs = anchor0_reg_indices();
    auto num = fd_indices(loss, pred, target, idxs, 1e-3f);
    const auto& gv = g.value().values();
    double max_d = 0; size_t max_i = 0;
    for (size_t k = 0; k < idxs.size(); ++k) {
        const double d = std::fabs(num[k] - gv[idxs[k]]);
        if (d > max_d) { max_d = d; max_i = idxs[k]; }
    }
    std::cout << "[E2E-DFL-NOCLAMP] max|FD-ana|=" << std::scientific << std::setprecision(4)
              << max_d << " @idx=" << max_i
              << "  (对照臂：四 coord 全不 clamp，修复前后行为不变，应 ≤ 1e-3 噪声底)"
              << std::endl;
    DEBUG_EXPECT_TRUE(max_d <= 1e-3);
}

// ═════════════════════════════════════════════════════════════════════════════
// 问题③ · 用例6：e2e box-only 臂 · 同 clamped 场景 —— dfl_weight=0 门控
// （③修复后 clamped 分支已无独立线性项，CE 项同样 ×dfl_weight=0 ⇒ box 臂前向/反向
//   与修复前完全一致；本臂同时观察问题二在「常规重叠+clamp 几何」下的残余分歧）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(ciou_probe_fixture, e2e_box_clamped) {
    ensure_echo_registered();
    const Tensor pred = make_mid_pred();
    const Tensor target = target_clamp();
    auto p = probe_params(1.0f, 0.0f, 0.0f);   // box-only
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    auto c0 = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    std::cout << "\n[E2E-BOX-CLAMP] loss=" << c0.value() << " " << loss.format_loss() << std::endl;
    const auto idxs = anchor0_reg_indices();
    auto num = fd_indices(loss, pred, target, idxs, 1e-3f);
    const auto& gv = g.value().values();
    double max_d = 0; size_t max_i = 0;
    for (size_t k = 0; k < idxs.size(); ++k) {
        const double d = std::fabs(num[k] - gv[idxs[k]]);
        if (d > max_d) { max_d = d; max_i = idxs[k]; }
    }
    std::cout << "[E2E-BOX-CLAMP] max|FD-ana|=" << std::scientific << std::setprecision(4)
              << max_d << " @idx=" << max_i
              << "  (dfl_weight=0 ⇒ DFL CE 项被门控；问题二修复后应收敛噪声底)"
              << std::endl;
    // 回归基线断言（2026-10-05 问题二修复后新增）：修后实测 max=2.05e-5（修前 1.45e-2
    // 属问题二残余分歧，已随修复1-4 消除），门槛=实测 ×3。
    DEBUG_EXPECT_TRUE(max_d <= 6.5e-5);
}

// ═════════════════════════════════════════════════════════════════════════════
// 问题③ · 用例7：「前向补 DFL(clamped) 项」假设 H_B 数值检验
// 随③修复翻红改绿，金标=官方 clamp-then-CE：
//   修复后 V0 已含 clamped CE 项（改动一）⇒ FD(V0)≈ana 即金标成立；
//   V1=V0+Σclamped CE 现为**重复计项**（仅作修复前假设的历史对照，预期 FD(V1)≈2×ana）。
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(ciou_probe_fixture, e2e_v1_hypothesis) {
    ensure_echo_registered();
    const Tensor pred = make_mid_pred();
    const Tensor target = target_clamp();
    auto p = probe_params(0.0f, 0.0f, 1.0f);   // dfl-only（与用例4 同臂）
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    auto c0 = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    const auto geo = build_anchor0_geo(pred, target);
    // V1 补项（仅 clamped coords；w=1、wsum=1、dfl_weight=1）
    auto v1 = [&](const Tensor& pr) {
        double add = 0.0;
        for (int c = 0; c < 4; ++c) {
            if (!geo.clamped[c]) continue;
            float reg[16], og[16];
            for (int j = 0; j < 16; ++j) reg[j] = pr.data()[reg_index(0, 0, 0, c, j)];
            add += dfl_true_grad_r(reg, 16, geo.target_pos[c], og);
        }
        auto cc = loss.compute(pr, target);
        return static_cast<double>(cc.value()) + add;
    };
    const auto& gv = g.value().values();
    std::cout << "\n[E2E-V1] loss(V0)=" << c0.value() << " V1(base)=" << v1(pred) << std::endl;
    const float h = 1e-3f;
    Tensor sp({pred.size()}), sm({pred.size()});
    for (int c = 0; c < 2; ++c) {          // 只看两个 clamped coord
        for (int j = 0; j < 16; j += 5) {
            const size_t idx = reg_index(0, 0, 0, c, j);
            std::memcpy(sp.data(), pred.data(), pred.size()*sizeof(float));
            std::memcpy(sm.data(), pred.data(), pred.size()*sizeof(float));
            sp.data()[idx] += h; sm.data()[idx] -= h;
            const double n0 = (static_cast<double>(loss.compute(sp,target).value()) -
                               static_cast<double>(loss.compute(sm,target).value())) / (2.0*h);
            const double n1 = (v1(sp) - v1(sm)) / (2.0*h);
            const double ana = gv[idx];
            std::cout << "  c" << c << "j" << j << " idx=" << idx
                      << " FD(V0)=" << std::scientific << std::setprecision(5) << n0
                      << " FD(V1)=" << n1 << " ana=" << ana
                      << " |V1-ana|=" << std::fabs(n1-ana) << std::endl;
        }
    }
    std::cout << "[E2E-V1] 判读(修复后)：FD(V0)≈ana ⇒ 官方 clamp-then-CE 金标成立；"
              << "FD(V1)≈2×ana 属 V1 重复计项（修复前假设的历史对照，非缺陷）" << std::endl;
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}


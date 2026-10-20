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
#include "AI/neural_network/core/ciou_geometry.h"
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
            // 兼容 double（config_parser 存 JSON number 为 double）、float（代码路径）
            // 与 int（代码字面量，如 p["dfl_weight"]=3）——与 cls_monitor_interval/
            // pos_cls_denom/neg_cls_denom 三处读回的 int 分支口径对齐（修复①）
            try { out = (float)std::any_cast<double>(it->second); } catch (...) {
                try { out = std::any_cast<float>(it->second); } catch (...) {
                    try { out = (float)std::any_cast<int>(it->second); } catch (...) {}
                }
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

    // ── 配置驱动分配器：assigner_type（累积成员，缺键保留旧值）+ 分配器参数 ──
    // 配置驱动挂钩：类型与白名单键同款累积语义——params 显式带 assigner_type 才更新
    // setup_assigner_type_，后续不带该键的 setup（如 run() 期无显式覆盖的二次注入）
    // 沿用上一次配置的类型，不会被本函数的内建默认打回。
    auto at = params.find("assigner_type");
    if (at != params.end()) {
        try {
            if (auto s = std::any_cast<std::string>(&at->second)) setup_assigner_type_ = *s;
        } catch (...) {}
    }
    const std::string& assigner_type = setup_assigner_type_;   // 将要使用的类型（告警里同用）
    // 收集分配器专用参数（选择/对齐 + CQGLW_TAA 状态机；不读裸 top_boost —— 行为开关 = 换 assigner_type）
    //
    // 【累积语义，勿改回局部 map】setup 可能被多次调用（DAGTrainer::build 用 JSON
    // loss.params 首次注入、DAGTrainer::run 再以覆盖键二次注入），而每次都会经注册表
    // **新建**分配器并只用本次收到的白名单键 configure —— 若白名单键存局部 map，
    // 二次调用不带的 JSON 键（alpha/topk/eps/greedy_fallback…）会被静默丢弃。
    // 故累积到成员 setup_assigner_params_（同名键新值覆盖旧值），每次创建后用合并结果
    // configure，build 期 JSON 键与 run 期覆盖键同时生效。
    const char* assigner_keys[] = {"topk", "alpha", "beta", "eps",
                                   "top_boost_negmax", "top_boost_ema", "top_boost_gtmin",
                                   "boost_ema", "soft_gamma", "soft_floor",
                                   "align_ema", "falloff_boost",
                                   "greedy_fallback", "falloff_skip_starved_gt",
                                   "monitor_interval",
                                   "stage_a_score_ema", "conflict_rule",
                                   "min_pos_iou",
                                   "size_select_gamma",
                                   "select_w_geo_gamma",
                                   "w_geo_boost_enable",
                                   "w_geo_boost_min",
                                   "w_geo_boost_qmin",
                                   "boost_no_align_dilute",
                                   "cls_monitor_interval",
                                   "pos_cls_denom",
                                   "neg_cls_denom",
                                   "denom_scope",
                                   "size_weighted_loss"};   // 29 键：前 24 键为分配器键（仅透传 configure，loss 不读回；R2 2026-10-07 补
                                                     // stage_a_score_ema/conflict_rule、补 min_pos_iou，与 cqglw 审计 19 键对齐；
                                                     // R1 +size_select_gamma 为第 19 个分配器键；R-Geo R1 +5 键（select_w_geo_gamma/
                                                     // w_geo_boost_enable/w_geo_boost_min/w_geo_boost_qmin/boost_no_align_dilute）为第 20-24 个）、
                                                     // 末五键为 loss 侧键
                                                     //（accumulate 供下方读回；分配器 configure 忽略未知键）
    for (const char* kv : assigner_keys) {
        auto aw = params.find(kv);   // 注意：不复用外层 it，避免遮蔽
        if (aw != params.end()) setup_assigner_params_[kv] = aw->second;   // 累积：新值覆盖旧值
    }
    // cls 逐锚监控节流（从白名单累积结果读回：build 期 JSON 与 run 期覆盖注入都生效，
    // 缺键保留旧值——与其余白名单键同款累积语义）。0=关闭（默认）；<0 非法拒收保 0。
    {
        auto cm = setup_assigner_params_.find("cls_monitor_interval");
        if (cm != setup_assigner_params_.end()) {
            int v = cls_monitor_interval_;
            try {
                if (auto p = std::any_cast<int>(&cm->second)) v = *p;
                else if (auto p = std::any_cast<double>(&cm->second)) v = (int)*p;
                else if (auto p = std::any_cast<float>(&cm->second)) v = (int)*p;
            } catch (...) {}
            cls_monitor_interval_ = (v < 0) ? 0 : v;
        }
    }
    // 正锚 cls 梯度固定分母（pos_cls_denom，从白名单累积结果读回：build 期 JSON loss.params
    // 与 run 期覆盖注入都生效，缺键保留旧值——与其余白名单键同款累积语义）。
    // 0=不设（默认）：正锚分母固定 ÷max(num_pos,1)，不再跟随 cls_loss_on_negatives
    //（2026-10-04 用户决策：neg 关时与旧值同（原 neg 关→÷num_pos），neg 开时正锚从
    // ÷na 改为 ÷num_pos）；>0=正锚 cls 解析梯度/正值分项固定分母；<0 非法拒收保 0。
    // 拆分动机（R1 双变量解耦）：cls_loss_on_negatives 一个开关同时携带「负项开关」与
    //「正锚梯度分母 na/num_pos」两层语义（d_cls=(p−t)/cls_denom，denom=neg?na:num_pos），
    // 关负项时正锚梯度被 ÷na≈8400 稀释 646 倍（neg 关→÷num_pos 才恢复），归因混杂
    //（T9 三臂消融定责：÷na 稀释正锚 conf 梯度为多图泛化崩坏主因）。本键把正锚分母
    // 单独放开，neg 项开关语义不动；负锚分母由 neg_cls_denom 键独立控制（见下）。
    {
        auto pd = setup_assigner_params_.find("pos_cls_denom");
        if (pd != setup_assigner_params_.end()) {
            float v = pos_cls_denom_;
            try {
                if (auto p = std::any_cast<double>(&pd->second)) v = (float)*p;
                else if (auto p = std::any_cast<float>(&pd->second)) v = *p;
                else if (auto p = std::any_cast<int>(&pd->second)) v = (float)*p;
            } catch (...) {}
            pos_cls_denom_ = (v < 0.0f) ? 0.0f : v;
        }
    }
    // 负锚 cls 梯度分母（neg_cls_denom，从白名单累积结果读回：与 pos_cls_denom 同款
    // 累积语义，缺键保留旧值）。三态哨兵：
    //   <0（缺省 -1）=未设置 → 消费时动态 max(num_pos,1)（与 pos 同款对称，
    //     单 GT topk=13 场景恰好读出 13；2026-10-04 pos 缺省改动致正负不对称、
    //     negMax 恒 ≥0.5 卡死 CQGLW_TAA 阶段B 的修复，用户定稿方案A变体）；
    //   0            → 消费时回退旧行为 ÷na（经 cls_denom 局部变量原路径）；
    //   >0           → 固定分母（如 13）；
    //   显式负值     → 非法拒收回 -1（保缺省语义）。
    {
        auto nd = setup_assigner_params_.find("neg_cls_denom");
        if (nd != setup_assigner_params_.end()) {
            float v = neg_cls_denom_;
            try {
                if (auto p = std::any_cast<double>(&nd->second)) v = (float)*p;
                else if (auto p = std::any_cast<float>(&nd->second)) v = *p;
                else if (auto p = std::any_cast<int>(&nd->second)) v = (float)*p;
            } catch (...) {}
            neg_cls_denom_ = (v < 0.0f) ? -1.0f : v;
        }
    }
    // 分母作用域（denom_scope，从白名单累积结果读回：与 pos_cls_denom 同款累积语义，
    // 缺键保留旧值）。字符串键读回先例 block_order：
    //   "sample"（缺省）= 每样本私有分母，位级=现行为；
    //   "batch"         = 批级共享分母，须配合 public 批级分母两遍协议（Trainer 调用）；
    //   其他值          = 非法拒收保 sample（回缺省语义）。
    {
        auto ds = setup_assigner_params_.find("denom_scope");
        if (ds != setup_assigner_params_.end()) {
            std::string v = denom_scope_;
            try {
                if (auto p = std::any_cast<std::string>(&ds->second)) v = *p;
            } catch (...) {}
            denom_scope_ = (v == "batch") ? "batch" : "sample";   // 非法值拒收保 sample
        }
    }
    // 尺寸加权损失模式（size_weighted_loss，从白名单累积结果读回：与 cls_monitor_interval
    // 同款 int/double/float 三型兼容 + 累积语义，缺键保留旧值）。0/1/2 为合法枚举
    //（0=关缺省位级保旧 | 1=温和 sqrt | 2=激进 area）；枚举外（<0 或 >2）拒收保 0=关
    //（保 0 即保缺省关态，杜绝非法值把键意外打开）。
    {
        auto sw = setup_assigner_params_.find("size_weighted_loss");
        if (sw != setup_assigner_params_.end()) {
            int v = size_weighted_loss_;
            try {
                if (auto p = std::any_cast<int>(&sw->second)) v = *p;
                else if (auto p = std::any_cast<double>(&sw->second)) v = (int)*p;
                else if (auto p = std::any_cast<float>(&sw->second)) v = (int)*p;
            } catch (...) {}
            size_weighted_loss_ = (v < 0 || v > 2) ? 0 : v;   // 枚举外拒收保 0（0/1/2 合法）
        }
    }
    if (registry::AssignerRegistry::has_assigner(assigner_type)) {
        auto created = registry::AssignerRegistry::create(assigner_type);
        if (created.ok()) {
            assigner_ = created.value();
            assigner_->configure(setup_assigner_params_);
        } else {
            // [P2-4] 创建失败不再静默沿用上一个分配器：响亮告警并报出实际回退类型
            print(MES::_war,
                  "[yolov8_loss] 分配器 '{}' 创建失败（{}），沿用当前分配器 '{}'——"
                  "实际生效分配器与请求不一致，分配语义已静默回退",
                  assigner_type, created.message(),
                  assigner_ ? assigner_->type() : std::string("<空>"));
        }
    } else {
        // [P2-4] 类型未注册：构造默认是 task_aligned（或上次 setup 留下的分配器）
        print(MES::_war,
              "[yolov8_loss] 分配器类型 '{}' 未注册，回退实际分配器 '{}'——"
              "请确认 builtin_registry 已注册该类型，否则分配语义与配置不符",
              assigner_type, assigner_ ? assigner_->type() : std::string("<空>"));
    }

    // 分配器/配置可能已更换：旧分配结果缓存一律失效（防陈旧结果跨配置复用）；
    // 批协议状态同理整体复位（槽位里的 res 是旧分配器产物、Σ 是旧分母量）
    cache_valid_ = false;
    batch_slots_.clear();
    batch_wsum_sum_ = 0.0f;
    batch_num_pos_sum_ = 0.0f;
    batch_accumulating_ = false;
    batch_denom_ready_ = false;

    return mylib::result<void>::success();
}

// ==============================================================================
// 尺寸加权乘子（公开静态单一源：compute_loss_impl 前向与 compute_loss_impl_with_grad
// 梯度两路都调本函数，从同一 res 重算 ⇒ 确定性同输入同输出，报告值与梯度严格同口径）
// ==============================================================================
//公式（与头文件声明处注释同源，照抄勿改）：
//   mode==0 → 全 1.0f；n=len；n==0 → 空；
//   否则 min==max 全等短路 → 全 1.0f（理由见下方短路注释）；
//   raw_i = (a_i > 1.0f) ? powf(ref/a_i, mode==1 ? 0.5f : 1.0f) : 1.0f
//   mean = Σraw / n；out_i = raw_i / mean（均值 1 ⇒ 只调相对权重、总损失量级不变）
std::vector<float> Yolov8Loss::compute_size_weights(const std::vector<float>& gt_areas,
                                                     int mode) {
    const size_t n = gt_areas.size();
    if (mode == 0) return std::vector<float>(n, 1.0f);   // 关：全 1（调用方 key==0 通常不进本函数）
    if (n == 0) return {};                               // 无 GT 面积可加权
    // min==max 全等短路（关键）：全部面积浮点完全相等（==）时直接全 1.0f——
    // 保证 nGT=1 样本（全部正锚分到同一 GT ⇒ 面积向量全等）开该键也逐位不变；
    // 若走「÷mean×mean」回除，浮点除法会引入 ulp 噪声，破坏「单框不回退」承诺。
    float mn = gt_areas[0], mx = gt_areas[0];
    for (size_t i = 1; i < n; ++i) {
        if (gt_areas[i] < mn) mn = gt_areas[i];
        if (gt_areas[i] > mx) mx = gt_areas[i];
    }
    if (mn == mx) return std::vector<float>(n, 1.0f);
    // ref = 16384.0f 固定参考面积（128²）：均值归一化下 ref 绝对值完全抵消，
    // 取它仅令 raw 量级 O(1)（避免极端面积比放大/缩小 float 动态范围）。
    const float ref = 16384.0f;
    const float exponent = (mode == 1) ? 0.5f : 1.0f;   // 1=温和 sqrt、2=激进 area（其他值按 area 兜底，setup 已把枚举外拒收为 0）
    std::vector<float> raw(n, 1.0f);
    float sum = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        // a_i ≤ 1 视作退化 GT（面积单位 px²，≤1px² 无几何意义）：该锚不参与加权 raw=1
        if (gt_areas[i] > 1.0f) raw[i] = powf(ref / gt_areas[i], exponent);
        sum += raw[i];
    }
    const float mean = sum / static_cast<float>(n);   // raw 均值（>0：每项 ≥ 下界 >0）
    std::vector<float> out(n, 1.0f);
    for (size_t i = 0; i < n; ++i) out[i] = raw[i] / mean;
    return out;
}

// ==============================================================================
// 内部辅助
// ==============================================================================

namespace {

float sigmoid(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

// R2b 样本身份指纹：target 全量 FNV-1a。
// target 是 [N,5] 小张量（N=GT 数，通常 ≤ 几百 float），全量哈希开销可忽略；
// pred 不参与身份（每步权重更新都改变 pred 内容，见 yolov8_loss.h 成员注释）。
uint64_t fnv1a64(const float* data, size_t n) {
    uint64_t h = 14695981039346656037ull;
    const auto* b = reinterpret_cast<const unsigned char*>(data);
    const size_t bytes = n * sizeof(float);
    for (size_t i = 0; i < bytes; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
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
    // CIoU ρ² 走单一事实源（与分配器 geo_weight 同源纯函数）；表达式与原内联式逐运算相同
    float d2 = core::ciou_center_dist2(px, py, tx, ty);
    float v = 4.0f/(3.14159265f*3.14159265f)*
              std::pow(std::atan(tw/std::max(th,eps))-std::atan(pw/std::max(ph,eps)),2.0f);
    float alpha = v/std::max(1.0f-iou+v,eps);
    return 1.0f-(iou-d2/std::max(cd,eps)-alpha*v);
}

// CIoU 完整解析梯度 w.r.t. (px, py, pw, ph)
// 历史注释曾称「移植自旧分支生产验证」——不可信（旧分支很可能同错），已于 2026-10-05
// 经四路数值闭合取证并修复：IoU 分项活跃条件/缺因子/缺 ∂p_area、shape 项 2× 系数、
// alpha−iou 耦合项（见各段注释）。金标 = 中央差分 FD 与手算，非旧分支。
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
    // CIoU ρ² 走单一事实源（与 ciou_forward / 分配器 geo_weight 同源纯函数）
    float d2 = core::ciou_center_dist2(px, py, tx, ty);
    float v = 4.0f / (3.14159265f * 3.14159265f) *
              std::pow(std::atan(tw / std::max(th, eps)) - std::atan(pw / std::max(ph, eps)), 2.0f);
    float alpha = v / std::max(1.0f - iou + v, eps);

    // ── IoU 项梯度（问题二修复3：交集活跃条件 + ∂union/∂X + ∂p_area/∂X 三缺全补）──
    // iou = inter/union, union = p_area + t_area − inter（t 为常量）⇒
    //   ∂iou/∂X = [∂inter/∂X·union − inter·(∂p_area/∂X − ∂inter/∂X)] / union²
    //           = [∂inter/∂X·(union+inter) − inter·∂p_area/∂X] / union²
    //   ∂(1−iou)/∂X = −上式
    // 交集 corner 参数化：i_x1 = max(p_x1,t_x1) 仅在 p_x1 > t_x1 时随 p_x1 动
    // （旧码把外接矩形 min 条件 p_x1 < t_x1 误用到交集 max 上）；i_x2 = min(p_x2,t_x2)
    // 仅在 p_x2 < t_x2 时随 p_x2 动。对照下方 dist 段 dcw_dpx1/dcw_dpx2 同款条件。
    // inter==0 时交集项对任一 corner 的偏导恒为 0（乘积链 inter_w·inter_h 至少一因子
    // 为 0 且其自身 max/min 夹取导数为 0），乘 inter 的 p_area 项也为 0 ⇒ 整项为 0。
    float inv_union = 1.0f / std::max(union_area, eps);
    float iou_grad_factor = inv_union * inv_union;
    const bool inter_live = inter > 0.0f;
    float di_dpx1 = (inter_live && p_x1 > t_x1) ? -inter_h : 0.0f;
    float di_dpx2 = (inter_live && p_x2 < t_x2) ?  inter_h : 0.0f;
    float di_dpy1 = (inter_live && p_y1 > t_y1) ? -inter_w : 0.0f;
    float di_dpy2 = (inter_live && p_y2 < t_y2) ?  inter_w : 0.0f;
    // ∂p_area/∂corner（p_area = max(pw·ph,eps)，pw = p_x2−p_x1 ⇒ ∂pw/∂p_x1 = −1；
    // inter>0 ⇒ pw·ph ≥ inter > eps，max 左支活跃——inter_live=false 时整项乘 inter=0 无妨）
    const bool p_area_live = (pw * ph) > eps;
    float dpa_dpx1 = p_area_live ? -ph : 0.0f;
    float dpa_dpx2 = p_area_live ?  ph : 0.0f;
    float dpa_dpy1 = p_area_live ? -pw : 0.0f;
    float dpa_dpy2 = p_area_live ?  pw : 0.0f;
    // 每 corner 的 ∂(1−iou)/∂corner
    float dl1_dpx1 = -(di_dpx1 * (union_area + inter) - inter * dpa_dpx1) * iou_grad_factor;
    float dl1_dpx2 = -(di_dpx2 * (union_area + inter) - inter * dpa_dpx2) * iou_grad_factor;
    float dl1_dpy1 = -(di_dpy1 * (union_area + inter) - inter * dpa_dpy1) * iou_grad_factor;
    float dl1_dpy2 = -(di_dpy2 * (union_area + inter) - inter * dpa_dpy2) * iou_grad_factor;
    // 链到 (cx,cy,w,h)：p_x1 = cx − w/2 ⇒ ∂p_x1/∂cx = 1, ∂p_x1/∂w = −0.5（y/w 同型）
    float giou_dcx = dl1_dpx1 + dl1_dpx2;
    float giou_dcy = dl1_dpy1 + dl1_dpy2;
    float giou_dw  = (dl1_dpx2 - dl1_dpx1) * 0.5f;
    float giou_dh  = (dl1_dpy2 - dl1_dpy1) * 0.5f;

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

    // ── 形状惩罚项 d(alpha*v) 对 (pw, ph)（问题二修复4：v 导数系数 2×→4× + 耦合项）──
    // v = (4/π²)·θ²，θ = atan(pw/ph) − atan(tw/th)（pw,ph>0 时 atan2 ≡ atan，同前向）：
    //   ∂θ/∂pw = ph/(pw²+ph²), ∂θ/∂ph = −pw/(pw²+ph²)
    //   ∂v/∂pw = (4/π²)·2θ·∂θ/∂pw = (8/π²)·θ·ph/(pw²+ph²)  ← 系数 4×two_div_pi2
    //   （旧码 2×two_div_pi2 = 4/π²，恰为真值一半——问题二修复4）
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
    // α = v/(1−iou+v) 对 w 的全导数（问题二取证遗留「alpha−iou 耦合项」——已推导确认
    // 漏计并补上）：dα/dw = [dv/dw·(1−iou+v) − v·(dv/dw − diou/dw)] / denom²
    //                = [dv/dw·(1−iou) + v·diou/dw] / denom²
    // 其中 diou/dw = −∂(1−iou)/∂pw = −giou_dw（IoU 段已算），故耦合项为 −v·giou_dw。
    float dalpha_dw = (dv_dw * one_m_iou - v * giou_dw) / alpha_denom2;
    float dalpha_dh = (dv_dh * one_m_iou - v * giou_dh) / alpha_denom2;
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

// 从「绝对像素 ltrb」转 (cx,cy,w,h) 的雅可比（绝对像素约定，非锚点相对）。
// 调用点依据：compute_loss_impl 中 pred 框由 decode 绝对构成（bbox[0]=cx_a−l_px 等，
// 见 :604-607），CIoU 输入即该绝对 ltrb 派生的 pa_cx/pa_w（:1162-1164 注释「预测框与
// GT 框统一绝对像素 ltrb」）。因此此处 l/t/r/b 语义是绝对边坐标 x1/y1/x2/y2：
//   x1 = abs_l, y1 = abs_t, x2 = abs_r, y2 = abs_b
//   cx = (x1+x2)/2, cy = (y1+y2)/2, w = x2−x1, h = y2−y1
// 正向偏导：
//   d(cx)/d(abs_l)=0.5, d(cx)/d(abs_r)=0.5, d(cx)/d(abs_t)=0,  d(cx)/d(abs_b)=0
//   d(cy)/d(abs_t)=0.5, d(cy)/d(abs_b)=0.5, d(cy)/d(abs_l)=0,  d(cy)/d(abs_r)=0
//   d(w)/d(abs_l)=-1,   d(w)/d(abs_r)=+1,   d(w)/d(abs_t)=0,   d(w)/d(abs_b)=0
//   d(h)/d(abs_t)=-1,   d(h)/d(abs_b)=+1,   d(h)/d(abs_l)=0,   d(h)/d(abs_r)=0
// 反向（链式法则收拢）：
//   d_abs_l = +0.5*d_cx − d_w      （旧码误写 −0.5*d_cx，d_cx 项反号——问题二修复1）
//   d_abs_t = +0.5*d_cy − d_h      （同上）
//   d_abs_r = +0.5*d_cx + d_w      （原本已对）
//   d_abs_b = +0.5*d_cy + d_h      （原本已对）

void bbox_ltrb_to_cxcywh_backward(
    float d_cx, float d_cy, float d_w, float d_h,
    float& d_l, float& d_t, float& d_r, float& d_b) {
    d_l =  0.5f*d_cx + -1.0f*d_w;
    d_t =  0.5f*d_cy + -1.0f*d_h;
    d_r =  0.5f*d_cx +  1.0f*d_w;
    d_b =  0.5f*d_cy +  1.0f*d_h;
}

} // anonymous namespace

// ==============================================================================
// R2a/R2b 辅助：分配缓存、样本身份判据、只读评估分配
// ==============================================================================

// 分配链路异常事件的统一告警节拍（防刷屏，纯观测）：
// - 前 3 次：详细 _war（含事件明细与累计计数）；首次额外打一条 _log 副本
//   （用户训练日志只留 _log 级，_war 进不了用户日志 → 必须 _log 落盘一次，
//   参照 dag_trainer F3 模式）；
// - 第 4 次起：每满 200 次打一条带累计计数的 _war 心跳，其余静默但计数照加。
// 调用前对应计数器已自增，total 传自增后的累计值。
void Yolov8Loss::note_assign_anomaly(AnomalyCadence& cad, size_t total,
                                     const char* what, const std::string& detail) const {
    if (cad.detailed < 3) {
        ++cad.detailed;
        print(MES::_war, "[yolov8_loss] {}（第{}次，累计{}次）: {}",
              what, cad.detailed, total, detail);
        if (!cad.logged) {
            cad.logged = true;
            print(MES::_log, "[yolov8_loss] {}（第{}次，累计{}次）: {}",
                  what, cad.detailed, total, detail);
        }
    } else if (total % 200 == 0) {
        // 心跳：只带累计计数（明细在前 3 次已给过），证明事件仍在持续发生
        print(MES::_war, "[yolov8_loss] {} 心跳: 累计{}次（此后每200次报告一次）",
              what, total);
    }
}

void Yolov8Loss::note_sample_identity(const float* target_data, size_t target_size) const {
    const uint64_t h = fnv1a64(target_data, target_size);
    if (has_last_target_ && h == last_target_hash_ && target_size == last_target_size_)
        return;   // 同一样本（同批同内容副本 / 单图跨步）→ 记忆保留
    last_target_hash_ = h;
    last_target_size_ = target_size;
    has_last_target_ = true;
    // 换样本：切到该样本身份自己的记忆仓（R4 记忆按样本身份持久化）：
    // 同指纹命中恢复该样本记忆，新样本新开仓（等价旧清空语义）；
    // 样本间仍完全隔离（R2b 防污染不回归），记忆跨步累积。
    // ema_/last_neg_max_ 全局门与诊断计数保留（网络全局属性，有意共享）。
    if (auto* cq = dynamic_cast<training::CqglwTaaAssigner*>(assigner_.get()))
        cq->switch_sample_memory(h);
}

bool Yolov8Loss::match_assign_cache(const float* pred_data, size_t pred_size,
                                    const float* target_data, size_t target_size) const {
    return cache_valid_ &&
           cache_pred_data_ == pred_data && cache_pred_size_ == pred_size &&
           cache_target_data_ == target_data && cache_target_size_ == target_size;
}

void Yolov8Loss::store_assign_cache(const float* pred_data, size_t pred_size,
                                    const float* target_data, size_t target_size,
                                    const training::AssignerResult& res) const {
    cached_assign_ = res;
    cache_pred_data_ = pred_data;
    cache_pred_size_ = pred_size;
    cache_target_data_ = target_data;
    cache_target_size_ = target_size;
    cache_valid_ = true;
}

// ==============================================================================
// 批级分母两遍协议（denom_scope="batch"；API 形态与调用时序见 yolov8_loss.h 注释）
// ==============================================================================

void Yolov8Loss::begin_batch_denoms() {
    // 批前清零：多槽（上批残余/批尾未消费槽）+ 两个 Σ 累积器；开 pass1 窗口、关消费门。
    // sample 口径（缺省）下 Trainer 不调本函数 ⇒ 这里的一切状态永不被触碰。
    batch_slots_.clear();
    batch_wsum_sum_ = 0.0f;
    batch_num_pos_sum_ = 0.0f;
    batch_accumulating_ = true;
    batch_denom_ready_ = false;
}

void Yolov8Loss::set_batch_denom_ready() {
    // pass1 结束：Σ 集齐 ⇒ 关累加窗口、开消费门；此后 pass2 gradient 经
    // batch_denom_active() 消费批分母并按样本键消费槽位。
    batch_accumulating_ = false;
    batch_denom_ready_ = true;
}

bool Yolov8Loss::take_batch_assign_slot(const float* pred_data, size_t pred_size,
                                        const float* target_data, size_t target_size,
                                        training::AssignerResult& out) const {
    // 键匹配（pred/target 指针+尺寸，与单槽同款判据）：命中 → 拷出 + 移除该槽
    //（一次性消费，与 R2a 单槽语义一致）→ 调用方不再 assign ⇒ 状态机节拍 =
    // 「每样本每步恰好 1 次 assign」全部发生在 pass1 compute。
    for (auto it = batch_slots_.begin(); it != batch_slots_.end(); ++it) {
        if (it->pred_data == pred_data && it->pred_size == pred_size &&
            it->target_data == target_data && it->target_size == target_size) {
            out = it->res;
            batch_slots_.erase(it);
            return true;
        }
    }
    return false;
}

void Yolov8Loss::assign_readonly(
    const std::vector<std::pair<float, float>>& anchor_centers,
    const std::vector<std::array<float, 4>>& pred_boxes,
    const std::vector<std::vector<float>>& pred_scores,
    const std::vector<training::Target>& gt_targets,
    training::AssignerResult& res) const
{
    if (!assigner_) return;
    // cqglw：浅拷贝跑 assign —— 拷贝推进自己的 mutable 状态机，成员状态不动
    //（拷贝含 q_ema_/q_align_/ema_/last_neg_max_ 全部当前状态 ⇒ 分配语义与
    // 成员直调一致，只是不回写）。task_aligned 等无状态分配器（头文件无
    // mutable 状态）直调即只读。
    if (auto* cq = dynamic_cast<training::CqglwTaaAssigner*>(assigner_.get())) {
        training::CqglwTaaAssigner tmp = *cq;
        auto ar = tmp.assign(anchor_centers, pred_boxes, pred_scores, gt_targets);
        if (ar.ok()) res = std::move(ar.value());
        else {
            // [可观测 B'] 只读评估失败原先静默：res 保持默认 → 防御 resize 全 -1
            //（全负样本），验证集该样本 cls 只剩单向打压且完全无告警。
            ++eval_assign_fail_count_;
            note_assign_anomaly(cad_eval_fail_, eval_assign_fail_count_,
                                "只读评估分配器 assign 失败", ar.message());
        }
    } else {
        auto ar = assigner_->assign(anchor_centers, pred_boxes, pred_scores, gt_targets);
        if (ar.ok()) res = std::move(ar.value());
        else {
            // [可观测 B'] 同上（无状态分配器直调分支）
            ++eval_assign_fail_count_;
            note_assign_anomaly(cad_eval_fail_, eval_assign_fail_count_,
                                "只读评估分配器 assign 失败", ar.message());
        }
    }
}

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

    if (anchors.empty()) {
        // detect compute 退化出口（pred 不足一个完整锚点）：显示窗口记全零贡献
        //（该样本无分子/分母可聚合；guard 语义下 box/dfl/cls 贡献均为 0）
        push_loss_report({0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0, 0.0f});
        return 0.0f;
    }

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
        if (eval_mode_) {
            // R2a-2 只读评估：浅拷贝分配器执行，成员状态/缓存/身份判据都不动
            assign_readonly(anchor_centers, pred_boxes, cls_scores, gt_targets, res);
        } else {
            note_sample_identity(target_data, target_size);   // R4：换样本身份 → 切到该样本身份的记忆（持久化）
            auto ar = assigner_->assign(anchor_centers, pred_boxes, cls_scores, gt_targets);
            ++assign_invoke_count_;
            if (ar.ok()) res = std::move(ar.value());
            else {
                // [可观测 B] 训练 assign 失败原先静默：res 保持默认 → 下方防御
                // resize 全 -1（全负样本），该样本 cls 只剩单向打压且无任何告警。
                ++assign_fail_count_;
                note_assign_anomaly(cad_fail_, assign_fail_count_,
                                    "训练分配器 assign 失败", ar.message());
            }
            // R2a：compute 侧写缓存，供紧随其后的 gradient 复用（单次分配）
            store_assign_cache(pred_data, pred_size, target_data, target_size, res);
            // 批协议 pass1：同一 res 另写多槽（键同单槽）；pass2 gradient 键匹配一次性
            // 消费。sample 口径（accumulating 恒 false）不写 ⇒ 旧单槽路径逐位不变。
            if (batch_accumulating_ && !eval_mode_) {
                batch_slots_.push_back(BatchAssignSlot{pred_data, pred_size,
                                                       target_data, target_size, res});
            }
        }
    } else {
        // [可观测 A] 分配器为空且 GT 非空：样本静默降级为全负（原先无告警）
        if (!gt_targets.empty()) {
            ++assigner_null_count_;
            note_assign_anomaly(cad_null_, assigner_null_count_,
                                "分配器为空（GT 非空样本按全负处理）",
                                "assigner_ 为 null，" + std::to_string(gt_targets.size()) +
                                    " 个 GT 未参与分配");
        }
    }
    // 防御：分配器失败/为空时确保数组尺寸与 anchor 数一致（视为全负样本）
    res.target_gt_inds.resize(na, -1);
    res.target_classes.resize(na, -1);
    res.target_boxes.resize(na);
    res.target_scores.resize(na, 0.0f);
    // 样本权重：分配器未填充时为空 → 全 1.0（w 恒 1 时与官方语义逐位一致）
    res.target_weights.resize(na, 1.0f);

    // ── 4. 计算损失 ──
    // 预统计正样本数（梯度/显示同源；避免循环内流式计数随推进漂移）
    int num_pos = 0;
    for (size_t ai = 0; ai < na; ++ai) {
        if (res.target_classes[ai] >= 0) ++num_pos;
    }
    // [可观测 C] GT 非空却零正样本：assign 可能「成功」但没选出任何正锚
    //（R3a per-GT 兜底本应避免），该样本 cls 只剩单向打压——原先无告警，
    // 且批次日志只显示最后一个样本的 pos，其余样本全负完全不可见。
    if (!eval_mode_ && !gt_targets.empty() && num_pos == 0) {
        ++zero_pos_count_;
        note_assign_anomaly(cad_zero_pos_, zero_pos_count_,
                            "GT 非空但零正样本（全负打压）",
                            std::to_string(gt_targets.size()) +
                                " 个 GT → num_pos=0，该样本 cls 仅受负样本单向打压");
    }
    // 样本权重总和：box/DFL 归一化分母（分配器未填充时全 1.0 → Σw == num_pos）
    float wsum = 0.0f;
    for (size_t ai = 0; ai < na; ++ai) {
        if (res.target_classes[ai] >= 0) wsum += res.target_weights[ai];
    }
    wsum = std::max(wsum, 1e-6f);
    last_num_pos_ = num_pos;
    last_num_neg_high_ = 0;
    last_neg_max_p_ = 0.0f;

    // ── 批分母累加（denom_scope="batch" 的 pass1 窗口；sample 口径与 eval 恒不进）───
    // 选 compute 内自动累加而非 Trainer 每样本显式 add_batch_denoms()：wsum/num_pos
    // 局部量本就在此处算出，外部再收需要新增输出 API 或重复整段解析逻辑——侵入更小
    //（协议时序仍由 Trainer 的 begin/set_ready 控制，本处只在窗口内记账）。
    // 累加本样本已钳底的 wsum 与 max(num_pos,1)，与消费端口径严格对偶。
    if (batch_accumulating_ && !eval_mode_) {
        batch_wsum_sum_ += wsum;
        batch_num_pos_sum_ += static_cast<float>(std::max(num_pos, 1));
    }

    // ── [YOLO-CLS] 逐锚 cls 统计监控门控（cls_monitor_interval>0 才计数；0=完全关闭零成本）──
    // 仅训练态计数：eval（set_eval_mode）走只读分配不推进，与分配器 monitor_interval
    // 的成员状态口径一致。每 N 次训练态 loss 计算（compute 路径）打一条 MONITOR。
    // 纯观测：不参与任何损失/梯度计算；打印轮之外聚合变量零写入。
    const bool cls_mon_on = (cls_monitor_interval_ > 0 && !eval_mode_);
    bool cls_mon_print = false;
    if (cls_mon_on) {
        ++cls_monitor_count_;
        cls_mon_print = (cls_monitor_count_ % static_cast<size_t>(cls_monitor_interval_)) == 0;
    }
    // 三组聚合（仅 cls_mon_print 那次累计；窗口=本次 loss 计算）：
    //   健康正锚(IoU≥0.4) / 低质正锚(IoU<0.4) / 废负锚(高conf>0.5 与 低iou<0.2 两口径)
    size_t mon_hi_n = 0, mon_lo_n = 0;                 // 正锚两组计数
    float mon_hi_t = 0, mon_hi_soft = 0, mon_hi_conf = 0, mon_hi_bce = 0;
    float mon_lo_t = 0, mon_lo_soft = 0, mon_lo_conf = 0, mon_lo_bce = 0;
    size_t mon_nhi_n = 0, mon_nlo_n = 0;               // 负锚两口径计数
    float mon_nhi_conf = 0, mon_nhi_bce = 0;
    float mon_nlo_conf = 0, mon_nlo_bce = 0;
    float mon_pos_bce = 0.0f, mon_neg_bce = 0.0f;      // 总 pos / neg cls loss（÷denom 前原始和）

    float box_loss = 0.0f, cls_loss = 0.0f, dfl_loss = 0.0f;
    // R1 pos_cls_denom 拆分用：pos/neg cls 分项和（与 cls_loss 同条件同值同序累加，
    // pos+neg 数学上 = cls_loss；2026-10-04 起缺省也消费：pos÷max(num_pos,1)+neg÷neg 分母
    //（neg_cls_denom 三态：缺省 max(num_pos,1)/0 回退 na/>0 固定））
    float pos_cls_loss = 0.0f, neg_cls_loss = 0.0f;

    // ── 尺寸加权乘子（size_weighted_loss；0=关缺省位级保旧 / 1=温和 sqrt / 2=激进 area）──
    // 乘子 m_i 按正锚 i 所分配 GT 的 ltrb 面积 (r−l)×(b−t) 经公开静态 helper 算出
    //（均值 1 归一化 ⇒ 只调分子的样本间相对权重，总损失量级不变）：
    //   box 分子 ×m、正锚 cls 分子 ×m；**DFL 分子/分母一字不动**（用户裁决）；
    //   wsum / wsum_den / pos_cls_denom / neg_cls_denom 等分母全部不动；
    //   负样本、t=soft×w（target_scores/target_weights 本体）、w_geo、soft、分配器零接触。
    // 两路一致性：梯度 compute_loss_impl_with_grad 从同一 res 用同一 helper 重算 m
    //（确定性同输入同输出）⇒ 前向报告值与梯度报告值严格同口径（R6 值/梯度同步约定）。
    // eval（set_eval_mode 只读分配）与 batch pass2（多槽复用同一 res）都走本函数，
    // m 自动同源重算 ⇒ eval val_loss 与训练同口径（三臂可比）。
    // key==0（缺省）：不调 helper、不跑任何归一化运算（热路径零额外浮点运算），
    // szw 保持空 ⇒ 下方 m 恒走 1.0f 分支，×1.0f 按 IEEE 逐位不变（x·1.0f ≡ x）⇒ 位级保旧。
    // MONITOR [YOLO-CLS] 诊断读原始 bce 不乘 m（保持诊断口径连续；key 开时
    // pos 分项和 ≠ 加权和，见 mon_anchor_bce 消费点注释）。
    std::vector<float> szw;   // per-anchor 乘子；空 = 键关（m 恒 1.0f 分支）
    if (size_weighted_loss_ > 0) {
        std::vector<float> gt_areas;   // 仅正锚面积（与 helper 输入一一对应）
        gt_areas.reserve(static_cast<size_t>(std::max(num_pos, 0)));
        for (size_t ai = 0; ai < na; ++ai) {
            if (res.target_classes[ai] < 0) continue;
            const training::Target& tba = res.target_boxes[ai];   // 绝对像素 ltrb
            gt_areas.push_back((tba.r - tba.l) * (tba.b - tba.t));
        }
        const std::vector<float> ms = compute_size_weights(gt_areas, size_weighted_loss_);
        szw.assign(na, 1.0f);   // 非正锚 / helper 输出不足处恒 1.0f
        size_t k = 0;
        for (size_t ai = 0; ai < na; ++ai) {
            if (res.target_classes[ai] < 0) continue;
            if (k < ms.size()) szw[ai] = ms[k];
            ++k;
        }
    }

    for (size_t ai = 0; ai < na; ++ai) {
        const auto& a = anchors[ai];
        int cls_t = res.target_classes[ai];
        if (cls_t >= 0) {
            const float w = res.target_weights[ai];   // 样本权重（分配器未填充时恒 1.0）
            // 尺寸乘子：键关时 szw 空 ⇒ 恒 1.0f（×1.0 IEEE 逐位不变）；键开时 = 该锚所分配 GT 面积的均值1归一乘子
            const float m = szw.empty() ? 1.0f : szw[ai];
            // 正样本：CIoU + 软标签 BCE + DFL（统一 ltrb，DFL 为目标格单位）
            const training::Target& tb = res.target_boxes[ai];   // 绝对像素 ltrb
            float soft = res.target_scores[ai];
            // CIoU 由 ltrb 派生中心/宽高（预测框与 GT 框统一绝对像素 ltrb）
            const float pa_cx=(a.bbox[0]+a.bbox[2])*0.5f, pa_cy=(a.bbox[1]+a.bbox[3])*0.5f;
            const float pa_w=std::max(0.0f,a.bbox[2]-a.bbox[0]), pa_h=std::max(0.0f,a.bbox[3]-a.bbox[1]);
            const float t_cx=(tb.l+tb.r)*0.5f, t_cy=(tb.t+tb.b)*0.5f;
            const float t_w=std::max(0.0f,tb.r-tb.l), t_h=std::max(0.0f,tb.b-tb.t);
            box_loss += (w * m) * ciou_forward(pa_cx,pa_cy,pa_w,pa_h, t_cx,t_cy,t_w,t_h);   // box 分子 ×m（梯度侧同点镜像）
            // ── MONITOR：正锚分组判据 = pred vs 所分配 GT 的 plain IoU（阈值 0.4）──
            // loss 计算内无现成 IoU 量（CIoU 前向只回传损失值），仅 print 轮由上方
            // 已算的 cxcywh 现场求交（不重跑分配、不改任何损失/梯度数值）。
            float mon_iou = 0.0f;
            if (cls_mon_print) {
                const float ix1 = std::max(pa_cx - pa_w*0.5f, t_cx - t_w*0.5f);
                const float ix2 = std::min(pa_cx + pa_w*0.5f, t_cx + t_w*0.5f);
                const float iy1 = std::max(pa_cy - pa_h*0.5f, t_cy - t_h*0.5f);
                const float iy2 = std::min(pa_cy + pa_h*0.5f, t_cy + t_h*0.5f);
                const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
                mon_iou = inter / std::max(pa_w*pa_h + t_w*t_h - inter, 1e-9f);
            }
            float mon_anchor_bce = 0.0f, mon_anchor_conf = 0.0f;
            for (int c = 0; c < num_classes_; ++c) {
                // 正类目标 = soft×w（对齐官方 soft one-hot：soft 由分配器按该 GT 最大
                // 对齐度归一化，w 为分配器携带的样本权重——未启用时恒 1.0）。
                float t = 0.0f;
                if (c == cls_t) {
                    t = soft * w;
                }
                float p = sigmoid(cls_scores[ai][c]);
                p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                const float bce_v = -(t*std::log(p)+(1-t)*std::log(1-p));
                cls_loss += m * bce_v;             // 正锚 cls 分子 ×m（梯度侧同点镜像）
                pos_cls_loss += m * bce_v;         // R1 拆分项（缺省也参与 pos/neg 分项归一化，见归一化处注释）
                if (cls_mon_print) {
                    // MONITOR 读**原始** bce 不乘 m：诊断口径与 key 关闭时连续可比
                    //（key 开时 mon_pos_bce/分组 bce 均为未加权值 ⇒ pos 分项和 ≠ 加权和，属预期）
                    mon_anchor_bce += bce_v;
                    if (c == cls_t) mon_anchor_conf = p;   // 目标类 pred conf（检测实际消费的 conf）
                }
            }
            if (cls_mon_print) {
                // 组内聚合：t=最终 target（soft×w，与 c==cls_t 消费值同源）、soft、目标类 conf、逐锚 cls BCE
                const float tp = soft * w;
                if (mon_iou >= 0.4f) {
                    ++mon_hi_n; mon_hi_t += tp; mon_hi_soft += soft;
                    mon_hi_conf += mon_anchor_conf; mon_hi_bce += mon_anchor_bce;
                } else {
                    ++mon_lo_n; mon_lo_t += tp; mon_lo_soft += soft;
                    mon_lo_conf += mon_anchor_conf; mon_lo_bce += mon_anchor_bce;
                }
                mon_pos_bce += mon_anchor_bce;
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
                // 官方 clamp-then-CE 语义（2026-10-05 裁决）：DFL 目标 clamp 是常规操作，
                // clamp 后照算 CE——clamped 坐标与非 clamp 完全同式（dfl_true_grad 对边界
                // 目标退化为 CE(边界 bin)，与官方 clamp(reg_max−1−0.01) 同型），不再跳过。
                dfl_loss += w * dfl_true_grad(reg_dist2.data() + coord * reg_max_, reg_max_,
                                              target_pos, dg2);
            }
        } else {
            // 负样本：BCE(target=0)，默认参与（对齐 ultralytics v8DetectionLoss ——
            // 分类损失在全部 anchor 上计算，只有 box/DFL 限定在正样本上）
            if (cls_loss_on_negatives_) {
                // R6 特性 C-soft：负样本逐项 ×w（cqglw 填 1+(k−1)q_ema，task_aligned
                // 未填充 resize 全 1 → ×1 逐位不变）。本处只累原始和，负锚分母由
                // neg_cls_denom 三态在归一化/梯度处消费（见下方解析处）；
                // 诊断（last_neg_max_p_/last_num_neg_high_）仍按原始 p，语义是分数不是 loss 权重。
                const float w_neg = res.target_weights[ai];
                for (int c = 0; c < num_classes_; ++c) {
                    float p = sigmoid(cls_scores[ai][c]);
                    p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                    const float nbce_v = w_neg * (-std::log(1-p));
                    cls_loss += nbce_v;
                    neg_cls_loss += nbce_v;   // R1 拆分项（缺省也参与 pos/neg 分项归一化，见归一化处注释）
                    if (p > last_neg_max_p_) last_neg_max_p_ = p;
                    if (p >= 0.5f) ++last_num_neg_high_;
                }
            }
            // ── MONITOR：废负锚两口径聚合（仅 print 轮；neg cls 关闭时 conf/iou 口径照报、
            // bce 记 0）──
            //   conf 口径 = 逐锚 max_c sigmoid（与 last_neg_max_ 同口径，抓 conf≈0.99 废锚）；
            //   iou 口径 = pred ltrb vs 各 GT 的最大 plain IoU < 0.2（print 轮现场求交，
            //   不重跑分配、不改任何损失/梯度数值）。
            if (cls_mon_print) {
                const float w_neg_m = res.target_weights[ai];
                float nconf = 0.0f, nbce = 0.0f;
                for (int c = 0; c < num_classes_; ++c) {
                    float p = sigmoid(cls_scores[ai][c]);
                    p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                    if (p > nconf) nconf = p;
                    if (cls_loss_on_negatives_) nbce += w_neg_m * (-std::log(1-p));
                }
                float nmiou = 0.0f;
                for (const auto& g : gts) {
                    const float ix1 = std::max(a.bbox[0], g.l), iy1 = std::max(a.bbox[1], g.t);
                    const float ix2 = std::min(a.bbox[2], g.r), iy2 = std::min(a.bbox[3], g.b);
                    const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
                    const float area_p = (a.bbox[2]-a.bbox[0]) * (a.bbox[3]-a.bbox[1]);
                    const float area_g = (g.r-g.l) * (g.b-g.t);
                    const float uni = std::max(area_p, 1e-9f) + std::max(area_g, 1e-9f) - inter;
                    const float iou = inter / std::max(uni, 1e-9f);
                    if (iou > nmiou) nmiou = iou;
                }
                mon_neg_bce += nbce;
                if (nconf > 0.5f) { ++mon_nhi_n; mon_nhi_conf += nconf; mon_nhi_bce += nbce; }
                if (nmiou < 0.2f) { ++mon_nlo_n; mon_nlo_conf += nconf; mon_nlo_bce += nbce; }
            }
        }
    }

    // ── 分母口径分叉（报告侧；与解析梯度同口径 R6 约定，两处不得分叉）───
    // sample（缺省）：每样本私有分母 wsum / max(num_pos,1)，位级=现行为；
    // batch：批级共享分母 Σwsum_i / Σmax(num_pos_i,1)（batch_denom_active() 门 =
    // scope=batch && Σ 已集齐 && 非 eval；pass1 窗口内 ready=false ⇒ 本函数作为
    // pass1 主路时仍走 sample 报告——Σ 未集齐无批值可报，loss 标量取 pass1 返回值
    // 即此样本口径；pass2 gradient 内部重算的报告才切批口径）。
    const bool batch_den = batch_denom_active();
    // 消费点①（box 报告）：sample ÷wsum | batch ÷Σwsum_i（Σ 未集齐的退化态钳到 1e-6，
    // 与每样本 wsum 钳底同款）
    const float wsum_den = batch_den ? std::max(batch_wsum_sum_, 1e-6f) : wsum;
    // 消费点②（cls 动态分母的批扩展）：sample ÷max(num_pos,1) | batch ÷Σmax(num_pos_i,1)
    //（钳到 1 与每样本 max(num_pos,1) 同款；neg_cls_denom=0(÷na)/pos_cls_denom>0/
    // neg_cls_denom>0 等非动态选项不走本值，语义不变）
    const float num_pos_den = batch_den ? std::max(batch_num_pos_sum_, 1.0f)
                                        : static_cast<float>(std::max(num_pos, 1));
    float bl = (num_pos>0)?box_loss/wsum_den:0.0f;
    // cls_loss 归一化：负样本参与时除以全 anchor 数 na（实测单图 200 轮可让正样本收敛到完美框、
    // 冗余 anchor 分数降低到仅余少数高置信残框）；不参与时除以最终正样本数（非循环内流式计数）。
    // 曾试改÷tss：单图 tss≈1 时 cls 梯度放大约 8400× → 验证零框，已回退。
    const float cls_denom_m = static_cast<float>(cls_loss_on_negatives_ ? na
                                                                       : std::max(num_pos, 1));
    // ── 负锚分母三态解析（neg_cls_denom；报告值消费点，与解析梯度同口径 R6 约定）──
    //   <0 未设置 → 动态：sample=max(num_pos,1) | batch=Σmax(num_pos_i,1)（消费点②）；
    //   0         → 回退旧行为 ÷cls_denom_m（neg 开时 =na；na 全批恒同已无剥夺，batch 不替换）；
    //   >0        → 固定分母（batch 不替换）。
    // 仅负锚 cls 消费（正锚/box/DFL/neg 开关语义均不动）。
    const float neg_cls_denom_m = (neg_cls_denom_ < 0.0f)
                                      ? num_pos_den
                                      : (neg_cls_denom_ == 0.0f ? cls_denom_m
                                                                : neg_cls_denom_);
    // R1 拆分：pos_cls_denom 显式设置时正值 = pos÷固定分母 + neg÷neg_cls_denom_m（与解析
    // 梯度同口径）；缺省 0 时 = pos÷num_pos_den（消费点②：sample=max(num_pos,1)、
    // batch=Σmax(num_pos_i,1)）+ neg÷neg_cls_denom_m（2026-10-04 用户决策：缺省正锚
    // 分母固定 num_pos 不再跟随 neg 开关；负锚分母由 neg_cls_denom 三态控制：缺省动态、
    // 0 回退旧行为 ÷na、>0 固定）。
    float cl = (pos_cls_denom_ > 0.0f)
                   ? (pos_cls_loss / pos_cls_denom_ + neg_cls_loss / neg_cls_denom_m)
                   : (pos_cls_loss / num_pos_den + neg_cls_loss / neg_cls_denom_m);
    // 消费点③（dfl 报告）：sample ÷wsum | batch ÷Σwsum_i
    float dl = (num_pos>0)?dfl_loss/wsum_den:0.0f;
    last_box_ = bl; last_cls_ = cl; last_dfl_ = dl;

    // ── [YOLO-CLS] MONITOR 输出（cls_mon_print 那次打一条；默认 interval=0 恒不打）──
    // 字段全部来自本窗口（本次 loss 计算）已算值：t=soft×w 最终 target、soft=分配器
    // target_scores、conf=目标类/逐锚 max pred prob、bce=逐锚 cls BCE 原始和（÷denom 前）；
    // 分组判据：正锚 plain IoU≥0.4 健康 / <0.4 低质；负锚 conf>0.5 与 对GT最大IoU<0.2
    // 两口径并报（neg 占比 = 组 bce / 总 neg bce，总 neg bce 为 0 时记 0）。
    if (cls_mon_print) {
        auto mean_of = [](size_t n, float s) {
            return n > 0 ? s / static_cast<float>(n) : 0.0f;
        };
        const float nhi_share = mon_neg_bce > 0.0f ? mon_nhi_bce / mon_neg_bce : 0.0f;
        const float nlo_share = mon_neg_bce > 0.0f ? mon_nlo_bce / mon_neg_bce : 0.0f;
        print(MES::_log,
              "[YOLO-CLS] MONITOR: 第{}次 loss计算, num_pos={}, na={}, denom={:.1f} | "
              "正锚健康(iou≥0.4): n={}, t均={:.4f}, soft均={:.4f}, conf均={:.4f}, bce均={:.4f} | "
              "正锚低质(iou<0.4): n={}, t均={:.4f}, soft均={:.4f}, conf均={:.4f}, bce均={:.4f} | "
              "负锚高conf(>0.5): n={}, conf均={:.4f}, bce均={:.4f}, neg占比={:.4f} | "
              "负锚低iou(<0.2): n={}, conf均={:.4f}, bce均={:.4f}, neg占比={:.4f} | "
              "posBce总={:.4f}, negBce总={:.4f}",
              cls_monitor_count_, num_pos, na, neg_cls_denom_m,   // denom=负锚生效分母（neg_cls_denom 三态，与报告/梯度同口径）
              mon_hi_n, mean_of(mon_hi_n, mon_hi_t), mean_of(mon_hi_n, mon_hi_soft),
              mean_of(mon_hi_n, mon_hi_conf), mean_of(mon_hi_n, mon_hi_bce),
              mon_lo_n, mean_of(mon_lo_n, mon_lo_t), mean_of(mon_lo_n, mon_lo_soft),
              mean_of(mon_lo_n, mon_lo_conf), mean_of(mon_lo_n, mon_lo_bce),
              mon_nhi_n, mean_of(mon_nhi_n, mon_nhi_conf), mean_of(mon_nhi_n, mon_nhi_bce),
              nhi_share,
              mon_nlo_n, mean_of(mon_nlo_n, mon_nlo_conf), mean_of(mon_nlo_n, mon_nlo_bce),
              nlo_share,
              mon_pos_bce, mon_neg_bce);
    }

    last_value_ = box_weight_*bl + cls_weight_*cl + dfl_weight_*dl;
    // ── 批次日志显示窗口入窗（红线：全部显示量与诊断值已算完，此处只拷贝）───
    // 分母显式取样本私有值：不复用可能已切批口径的 num_pos_den（正常协议下
    // pass1 批消费门未开两者相同，显式重解析防协议外调用漂移）。
    {
        const float np1 = static_cast<float>(std::max(num_pos, 1));
        const float rec_pos_den = (pos_cls_denom_ > 0.0f) ? pos_cls_denom_ : np1;
        // 负锚三态的样本私有解析（动态→max(num_pos,1)；0→cls_denom_m（neg 开=na）；
        // >0→固定值）——与报告/梯度消费的 neg_cls_denom_m 在样本口径下同值。
        const float rec_neg_den = (neg_cls_denom_ < 0.0f)
                                      ? np1
                                      : (neg_cls_denom_ == 0.0f ? cls_denom_m
                                                                : neg_cls_denom_);
        push_loss_report({box_loss, dfl_loss, wsum,
                          pos_cls_loss, rec_pos_den,
                          neg_cls_loss, rec_neg_den,
                          num_pos, last_num_neg_high_, last_neg_max_p_});
    }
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
        // R2a 单次分配：紧随 compute 之后且 pred/target 同一 Tensor（指针+尺寸
        // 匹配）→ 直接复用 compute 的分配结果，不二次推进状态机 —— 报告的 loss
        // 与反向使用的分配严格同源。缓存一次性消费：命中即失效，防止陈旧结果
        // 被后续无 compute 的 gradient 误用。缓存未写过（gradient 单独调用 /
        // 换样本 / 换张量）→ 照常 assign（身份判据在前）。
        if (eval_mode_) {
            assign_readonly(anchor_centers, pred_boxes, cls_scores, gt_targets, res);
        } else if (denom_scope_ == "batch" && !batch_slots_.empty() &&
                   take_batch_assign_slot(pred_data, pred_size, target_data,
                                          target_size, res)) {
            // 批协议 pass2：多槽键命中 ⇒ 复用 pass1 compute 的分配结果，不推进状态机
            //（R2a 单次分配语义经多槽保活；sample 口径 batch_slots_ 恒空，不进本分支
            // ⇒ 旧单槽路径逐位不变）。
        } else if (match_assign_cache(pred_data, pred_size, target_data, target_size)) {
            res = cached_assign_;
            cache_valid_ = false;   // 一次性消费
        } else {
            note_sample_identity(target_data, target_size);   // R4：换样本身份 → 切到该样本身份的记忆（持久化）
            auto ar = assigner_->assign(anchor_centers, pred_boxes, cls_scores, gt_targets);
            ++assign_invoke_count_;
            if (ar.ok()) res = std::move(ar.value());
            else {
                // [可观测 B] 训练 assign 失败（gradient 路径 cache 未命中时独立
                // 走 assign）：同样计数 + 告警，不再静默降级为全负
                ++assign_fail_count_;
                note_assign_anomaly(cad_fail_, assign_fail_count_,
                                    "训练分配器 assign 失败", ar.message());
            }
            // 注意：gradient 侧**不写**缓存 —— 只有 compute 写，保证
            // 「compute→gradient 各 1 次 assign/样本」的节拍不被双 gradient 打乱。
        }
    } else {
        // [可观测 A] 分配器为空且 GT 非空：样本静默降级为全负（原先无告警）
        if (!gt_targets.empty()) {
            ++assigner_null_count_;
            note_assign_anomaly(cad_null_, assigner_null_count_,
                                "分配器为空（GT 非空样本按全负处理）",
                                "assigner_ 为 null，" + std::to_string(gt_targets.size()) +
                                    " 个 GT 未参与分配");
        }
    }
    // 防御：分配器失败/为空时确保数组尺寸与 anchor 数一致（视为全负样本）
    res.target_gt_inds.resize(na, -1);
    res.target_classes.resize(na, -1);
    res.target_boxes.resize(na);
    res.target_scores.resize(na, 0.0f);
    // 样本权重：分配器未填充时为空 → 全 1.0（w 恒 1 时与官方语义逐位一致）
    res.target_weights.resize(na, 1.0f);

    // ── 4. 损失 + 解析梯度 ──
    // 预统计正样本数（梯度与显示同源；避免流式 num_pos 让靠前的正样本梯度被放大）
    int num_pos = 0;
    for (size_t ai = 0; ai < na; ++ai) {
        if (res.target_classes[ai] >= 0) ++num_pos;
    }
    // [可观测 C] GT 非空却零正样本（gradient 路径独立观测，口径见 getter 注释）：
    // 全负打压告警——原先该样本只有单向 cls 打压且完全无告警
    if (!eval_mode_ && !gt_targets.empty() && num_pos == 0) {
        ++zero_pos_count_;
        note_assign_anomaly(cad_zero_pos_, zero_pos_count_,
                            "GT 非空但零正样本（全负打压）",
                            std::to_string(gt_targets.size()) +
                                " 个 GT → num_pos=0，该样本 cls 仅受负样本单向打压");
    }
    // 样本权重总和：box/DFL 梯度归一化分母（分配器未填充时全 1.0 → Σw == num_pos）
    float wsum = 0.0f;
    for (size_t ai = 0; ai < na; ++ai) {
        if (res.target_classes[ai] >= 0) wsum += res.target_weights[ai];
    }
    wsum = std::max(wsum, 1e-6f);
    const float cls_denom =
        static_cast<float>(cls_loss_on_negatives_ ? na : std::max(num_pos, 1));
    // ── 分母口径分叉（梯度侧；batch_denom_active() = scope=batch && Σ 已集齐 && 非 eval）───
    // sample（缺省）= 每样本私有分母，位级=现行为；batch = 批级共享分母（pass2 消费）。
    const bool batch_den = batch_denom_active();
    // 消费点④（box/dfl 梯度归一）：sample ÷wsum | batch ÷Σwsum_i（退化态钳 1e-6 同款）
    const float wsum_den = batch_den ? std::max(batch_wsum_sum_, 1e-6f) : wsum;
    // 消费点⑤（cls 动态分母的批扩展）：sample ÷max(num_pos,1) | batch ÷Σmax(num_pos_i,1)
    //（钳 1 同款；neg_cls_denom=0(÷na)/pos>0/neg>0 等非动态选项不走本值，语义不变）
    const float num_pos_den = batch_den ? std::max(batch_num_pos_sum_, 1.0f)
                                        : static_cast<float>(std::max(num_pos, 1));
    // ── R1 双变量解耦：正锚 cls 梯度独立分母 ──
    // pos_cls_denom>0（白名单键显式设置）时正锚 d_cls 用固定分母；缺省 0 时取值 =
    // num_pos_den（消费点⑤：sample=max(num_pos,1)（2026-10-04 用户决策，缺省不再跟随
    // cls_loss_on_negatives——neg 开时正锚从 ÷na 改为 ÷num_pos，此即决策目标）、
    // batch=Σmax(num_pos_i,1)）。负锚分母由 neg_cls_denom 三态独立控制（见下），
    // neg 项开关语义、pos_cls_denom=0 回退路径均不动。
    const float pos_cls_denom = (pos_cls_denom_ > 0.0f) ? pos_cls_denom_ : num_pos_den;
    // ── 负锚 cls 梯度独立分母（neg_cls_denom 三态；负锚 d_cls 与 loss 报告 neg 分项
    //    均消费本值 —— R6 值/梯度同步约定，两处不得分叉）──
    //   <0 未设置 → 动态 num_pos_den（消费点⑤：sample=max(num_pos,1)、
    //     batch=Σmax(num_pos_i,1)）；
    //   0         → 回退旧行为 ÷cls_denom（neg 开时 =na；na 全批恒同已无剥夺，batch 不替换）；
    //   >0        → 固定分母（如 13；batch 不替换）。
    const float neg_cls_denom = (neg_cls_denom_ < 0.0f)
                                    ? num_pos_den
                                    : (neg_cls_denom_ == 0.0f ? cls_denom
                                                              : neg_cls_denom_);

    // 诊断：分配后的正样本数 + 负样本高置信计数（只读）
    last_num_pos_ = num_pos;
    last_num_neg_high_ = 0;
    last_neg_max_p_ = 0.0f;

    float box_loss = 0, cls_loss = 0, dfl_loss = 0;
    // R1 pos_cls_denom 拆分用分项和（与 compute_loss_impl 同款：2026-10-04 起缺省也消费，
    // pos÷max(num_pos,1)+neg÷neg_cls_denom 三态，与正/负锚梯度分母同口径）
    float pos_cls_loss = 0, neg_cls_loss = 0;

    // ── 尺寸加权乘子（size_weighted_loss；与 compute_loss_impl 前向同款同点镜像）──
    // 从同一 res 用同一静态 helper 重算 m（确定性同输入同输出）⇒ 梯度侧 box_loss/
    // pos_cls_loss 报告累加与前向严格一致（R6 值/梯度同步约定）。消费语义：
    //   box 分子与 CIoU 梯度 ×m、正锚 cls 分子与 d_cls ×m；**DFL 一字不动**；
    //   分母（wsum/pos_cls_denom/neg_cls_denom）与负样本、t=soft×w、分配器零接触。
    // key==0（缺省）：不调 helper（零额外浮点运算进热路径），szw 空 ⇒ m 恒 1.0f 分支，
    // ×1.0f / (w*1.0f) 按 IEEE 逐位不变 ⇒ 位级保旧。eval 与 batch pass2 走本函数自动生效。
    std::vector<float> szw;   // per-anchor 乘子；空 = 键关（m 恒 1.0f 分支）
    if (size_weighted_loss_ > 0) {
        std::vector<float> gt_areas;   // 仅正锚面积（与 helper 输入一一对应）
        gt_areas.reserve(static_cast<size_t>(std::max(num_pos, 0)));
        for (size_t ai = 0; ai < na; ++ai) {
            if (res.target_classes[ai] < 0) continue;
            const training::Target& tba = res.target_boxes[ai];   // 绝对像素 ltrb
            gt_areas.push_back((tba.r - tba.l) * (tba.b - tba.t));
        }
        const std::vector<float> ms = compute_size_weights(gt_areas, size_weighted_loss_);
        szw.assign(na, 1.0f);   // 非正锚 / helper 输出不足处恒 1.0f
        size_t k = 0;
        for (size_t ai = 0; ai < na; ++ai) {
            if (res.target_classes[ai] < 0) continue;
            if (k < ms.size()) szw[ai] = ms[k];
            ++k;
        }
    }

    for (size_t ai = 0; ai < na; ++ai) {
        const auto& a = anchors[ai];
        size_t H_W = static_cast<size_t>(scale_sizes_[a.scale_idx].first) *
                     scale_sizes_[a.scale_idx].second;

        int cls_t = res.target_classes[ai];
        if (cls_t >= 0) {
            const float w = res.target_weights[ai];   // 样本权重（分配器未填充时恒 1.0）
            // 尺寸乘子：键关时 szw 空 ⇒ 恒 1.0f（×1.0 IEEE 逐位不变）；键开时 = 该锚所分配 GT 面积的均值1归一乘子
            const float m = szw.empty() ? 1.0f : szw[ai];
            const training::Target& tb = res.target_boxes[ai];   // 绝对像素 ltrb
            float soft = res.target_scores[ai];

            // CIoU 由 ltrb 派生中心/宽高（预测框与 GT 框统一绝对像素 ltrb）
            const float pa_cx=(a.bbox[0]+a.bbox[2])*0.5f, pa_cy=(a.bbox[1]+a.bbox[3])*0.5f;
            const float pa_w=std::max(0.0f,a.bbox[2]-a.bbox[0]), pa_h=std::max(0.0f,a.bbox[3]-a.bbox[1]);
            const float t_cx=(tb.l+tb.r)*0.5f, t_cy=(tb.t+tb.b)*0.5f;
            const float t_w=std::max(0.0f,tb.r-tb.l), t_h=std::max(0.0f,tb.b-tb.t);

            // ── CIoU 损失 + 梯度（×样本权重×尺寸乘子；w 为分配器携带的几何/对齐常量，
            // m 只依赖 GT 面积（对 pred 常数）——均无需对 w/m 求导）──
            float ciou = ciou_forward(pa_cx,pa_cy,pa_w,pa_h, t_cx,t_cy,t_w,t_h);
            box_loss += (w * m) * ciou;   // box 报告分子 ×m（与前向同点镜像，消费点⑦自动带 m）

            // CIoU 梯度 w.r.t. (cx,cy,w,h)，随后统一 ×(w·m)（clamp 线性路径已于 2026-10-05
            // 裁决删除，d_dec 现仅供下方 box 梯度链消费——该链为问题二范围，本轮不动）
            float d_cx, d_cy, d_w, d_h;
            ciou_grad(pa_cx,pa_cy,pa_w,pa_h, t_cx,t_cy,t_w,t_h,
                      d_cx, d_cy, d_w, d_h);
            d_cx *= (w * m); d_cy *= (w * m); d_w *= (w * m); d_h *= (w * m);

            // 反向: (cx,cy,w,h) → 绝对像素 ltrb 梯度
            float d_abs_l, d_abs_t, d_abs_r, d_abs_b;
            bbox_ltrb_to_cxcywh_backward(d_cx, d_cy, d_w, d_h, d_abs_l, d_abs_t, d_abs_r, d_abs_b);

            // DFL 反向：绝对 ltrb → 锚点相对（像素）→ reg 分布
            core::aligned_vector<float> reg_dist(static_cast<size_t>(reg_max_*4));
            for (int r = 0; r < reg_max_*4; ++r) {
                size_t idx = a.reg_off + static_cast<size_t>(r)*H_W;
                reg_dist[r] = (idx < pred_size) ? pred_data[idx] : 0.0f;
            }
            // 绝对像素 ltrb ← 格单位 dec 的链式法则（decode 见 :602-607 逐分量重推，
            // 非照抄 l/t 模式）：
            //   abs_l = anchor_cx − dec_l·stride ⇒ d_dec_l = −stride·d_abs_l（乘 stride）
            //   abs_t = anchor_cy − dec_t·stride ⇒ d_dec_t = −stride·d_abs_t
            //   abs_r = anchor_cx + dec_r·stride ⇒ d_dec_r = +stride·d_abs_r
            //   abs_b = anchor_cy + dec_b·stride ⇒ d_dec_b = +stride·d_abs_b
            // 旧码写成 ±d_abs/stride（除 stride）：stride=16 时差 16²=256×——问题二修复2。
            const float stride_f3 = static_cast<float>(a.stride);
            const float d_dec[4] = { -d_abs_l * stride_f3, -d_abs_t * stride_f3,
                                      d_abs_r * stride_f3,  d_abs_b * stride_f3 };
            for (int coord = 0; coord < 4; ++coord) {
                float d_reg[64];
                dfl_backward(reg_dist.data() + coord*reg_max_, reg_max_, d_dec[coord], d_reg);
                for (int j = 0; j < reg_max_; ++j) {
                    size_t idx = a.reg_off + static_cast<size_t>(coord*reg_max_+j)*H_W;
                    if (idx < pred_size)
                        // 消费点④：box 链梯度归一 —— sample ÷wsum | batch ÷Σwsum_i
                        grad_out[idx] += box_weight_ * d_reg[j] / wsum_den;
                }
            }

            // ── soft one-hot BCE：正类 t=soft×w（soft 由分配器归一化，w 未启用时恒 1.0）──
            for (int c = 0; c < num_classes_; ++c) {
                float t = 0.0f;
                if (c == cls_t) {
                    t = soft * w;
                }
                float p = sigmoid(cls_scores[ai][c]);
                p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                const float pbce_v = -(t*std::log(p)+(1-t)*std::log(1-p));
                cls_loss += m * pbce_v;             // 正锚 cls 报告分子 ×m（与前向同点镜像，消费点⑧自动带 m）
                pos_cls_loss += m * pbce_v;         // R1 拆分项（缺省也参与 pos/neg 分项归一化，见归一化处注释）
                float d_cls = m * (p - t) / pos_cls_denom;   // 正锚梯度 ×m（m=1.0 时 (p−t)/denom 逐位不变）；正锚分母：缺省=max(num_pos,1)（2026-10-04 决策）；pos_cls_denom>0 固定分母（R1 解耦）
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
                // 官方 clamp-then-CE 语义（2026-10-05 裁决）：clamped 坐标与非 clamp 走
                // 完全相同的 CE 梯度分支（解析梯度 = softmax − 目标分布）；不再走「绕过
                // softmax 的常数 d_dec 线性路径」——该线性项与前向任何项不同源（E5 指纹
                // max=0 已证）。与上方前向 skip 删除配套，两改动绑定缺一不可。
                float d_reg2[64];
                float dfl_v = dfl_true_grad(reg_dist.data() + coord * reg_max_, reg_max_,
                                            target_pos, d_reg2);
                dfl_loss += w * dfl_v;
                for (int j = 0; j < reg_max_; ++j) {
                    size_t idx = a.reg_off + static_cast<size_t>(coord * reg_max_ + j) * H_W;
                    if (idx < pred_size)
                        // 消费点⑥：dfl 链梯度归一 —— sample ÷wsum | batch ÷Σwsum_i
                        grad_out[idx] += w * dfl_weight_ * d_reg2[j] / wsum_den;
                }
            }
        } else {
            // 负样本：BCE(target=0)，默认参与（对齐 ultralytics v8DetectionLoss）
            if (cls_loss_on_negatives_) {
                // R6 特性 C-soft：负样本 loss 值与解析梯度**同步** ×w——
                // 只改 loss 值不改梯度 = 训练侧无效，两处必须一起乘。
                // w（cqglw 填 1+(k−1)q_ema，task_aligned 未填充 resize 全 1 → 逐位不变）。
                // 诊断（last_neg_max_p_/last_num_neg_high_）仍按原始 p 计。
                const float w_neg = res.target_weights[ai];
                for (int c = 0; c < num_classes_; ++c) {
                    float p = sigmoid(cls_scores[ai][c]);
                    p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
                    const float nbce_v = w_neg * (-std::log(1-p));
                    cls_loss += nbce_v;
                    neg_cls_loss += nbce_v;   // R1 拆分项（缺省也参与 pos/neg 分项归一化，见归一化处注释）
                    float d_cls = w_neg * p / neg_cls_denom;   // 负样本 BCE 对 logit 的解析梯度 ×w（neg_cls_denom 三态；不随 pos_cls_denom 变）
                    size_t idx = a.cls_off + static_cast<size_t>(c)*H_W;
                    if (idx < pred_size)
                        grad_out[idx] += cls_weight_ * d_cls;
                    if (p > last_neg_max_p_) last_neg_max_p_ = p;
                    if (p >= 0.5f) ++last_num_neg_high_;
                }
            }
        }
    }

    // 消费点⑦（box 报告，梯度侧）：sample ÷wsum | batch ÷Σwsum_i（与上方梯度同口径 R6）
    // 判定：分子直接复用 box_loss 累加变量（正锚循环内已 ×m）⇒ m 自动透传，本处无需另乘；
    //分母 wsum_den 不含 m（均值1归一化后分母不动，总量口径与前向一致）。
    float bl = (num_pos>0)?box_loss/wsum_den:0;
    // R1 拆分（与 compute_loss_impl 同款口径）：pos_cls_denom 显式设置时正值分项归一化，
    // 缺省 0 时 pos÷num_pos_den（消费点⑤：sample=max(num_pos,1)、
    // batch=Σmax(num_pos_i,1)）+neg÷neg_cls_denom（2026-10-04 用户决策：缺省正锚分母
    // 固定 num_pos，不再跟随 neg 开关；负锚分母由 neg_cls_denom 三态控制——与上方负锚
    // d_cls 同一值，R6 值/梯度同步约定）
    float cl = (pos_cls_denom_ > 0.0f)
                   ? (pos_cls_loss / pos_cls_denom_ + neg_cls_loss / neg_cls_denom)
                   : (pos_cls_loss / num_pos_den + neg_cls_loss / neg_cls_denom);
    // 消费点⑧（dfl 报告，梯度侧）：sample ÷wsum | batch ÷Σwsum_i
    // 判定：分子复用 dfl_loss（DFL 一字不乘 m——用户裁决）、cl 的分子复用 pos_cls_loss
    //（正锚循环内已 ×m）+ neg_cls_loss（负样本不乘 m）⇒ ⑦⑧两处报告零额外改动即与前向同口径。
    float dl = (num_pos>0)?dfl_loss/wsum_den:0;
    last_box_ = bl; last_cls_ = cl; last_dfl_ = dl;
    //（显示窗口不在此入窗：gradient = 两遍协议 pass2 / sample 口径每样本
    //  compute+gradient 双调，入窗必重复计数——窗口只由 compute 侧唯一推进）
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
        // 空 target 早退也入窗（全零记录）：无 GT 样本的真实贡献就是零——
        // wsum/pos_den/neg_den 均 0，聚合侧 Σ 不增、box/dfl（Σwsum）与 cls
        // 两分母 guard 兜底；诊断均值照含该零记录（「每次 compute 一条记录」
        // 的字面口径，无 GT 图只参与均值不参与 Σ分子）
        push_loss_report({0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0, 0.0f});
        return mylib::result<float>::success(0.0f);
    }

    // 自动推断 scale_sizes
    if (scale_sizes_.empty()) {
        size_t per_anchor = static_cast<size_t>(num_classes_) + static_cast<size_t>(reg_max_)*4;
        size_t total_anchors = pred.size() / per_anchor;
        if (total_anchors == 0) {
            // detect 退化成功出口（pred 不足一个完整锚点）：同空 target 语义，全零入窗
            push_loss_report({0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0, 0.0f});
            return mylib::result<float>::success(0.0f);
        }
        float input_f = std::sqrt(static_cast<float>(total_anchors)*1024.0f/21.0f);
        int input_size = static_cast<int>(std::round(input_f));
        if (input_size <= 0) input_size = 640;
        scale_sizes_ = {{input_size/8,input_size/8},{input_size/16,input_size/16},{input_size/32,input_size/32}};
    }

    if (multi_box) {
        float total = compute_loss_impl(pred.data(), pred.size(), target.data(), target.size());
        return mylib::result<float>::success(total);
    }

    // 非多框：MSE 兜底——不入显示窗口：本分支无 box/dfl/pos/neg 分子分母结构，
    // detect 生产链 target 恒 [N,5] 不入本分支；误入会出现无语义记录污染聚合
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

// ─── 批次日志显示窗口（仅显示口径；与 format_loss 末样本语义相互独立）───
// 口径（裁决公式；Σ分子/Σ分母 = 加权平均，与分子/分母数值口径自洽）：
//   box   = Σbox_num/Σwsum              （Σwsum==0 → 0）
//   dfl   = Σdfl_num/Σwsum              （同 guard）
//   cls   = Σpos_num/Σpos_den + Σneg_num/Σneg_den（两分母各自 Σ==0 → 该项 0）
//   total = box_weight×box + cls_weight×cls + dfl_weight×dfl
//   pos / negHi / negMax = 窗口记录算术均值（计数与极值无自然分母，取均值）
// 两口径一致性：compute 路径（pass1/单遍）批分母消费门未开，记录的分母=样本私有
// 分母，而批口径分母本来就是样本分母之和 ⇒ Σ分子/Σ分母在 sample/batch 下数学一致。
// guard 语义：分母和为 0（如窗口全为空 target 零记录）→ 该项取 0，无除零无 NaN；
// 窗口为空 → 全 0 文本（trainer 打印前必有 compute，此为防御态）。
std::string Yolov8Loss::format_loss_batch() const {
    double s_box_num = 0.0, s_dfl_num = 0.0, s_wsum = 0.0;
    double s_pos_num = 0.0, s_pos_den = 0.0, s_neg_num = 0.0, s_neg_den = 0.0;
    double s_np = 0.0, s_nhi = 0.0, s_nmax = 0.0;
    for (const auto& r : report_window_) {
        s_box_num += r.box_num; s_dfl_num += r.dfl_num; s_wsum += r.wsum;
        s_pos_num += r.pos_num; s_pos_den += r.pos_den;
        s_neg_num += r.neg_num; s_neg_den += r.neg_den;
        s_np += r.num_pos; s_nhi += r.neg_hi; s_nmax += r.neg_max;
    }
    const double box = (s_wsum != 0.0) ? s_box_num / s_wsum : 0.0;
    const double dfl = (s_wsum != 0.0) ? s_dfl_num / s_wsum : 0.0;
    const double cls = ((s_pos_den != 0.0) ? s_pos_num / s_pos_den : 0.0)
                     + ((s_neg_den != 0.0) ? s_neg_num / s_neg_den : 0.0);
    const double total = static_cast<double>(box_weight_) * box
                       + static_cast<double>(cls_weight_) * cls
                       + static_cast<double>(dfl_weight_) * dfl;
    const double n = static_cast<double>(report_window_.size());
    const double pos  = (n > 0.0) ? s_np   / n : 0.0;
    const double nhi  = (n > 0.0) ? s_nhi  / n : 0.0;
    const double nmax = (n > 0.0) ? s_nmax / n : 0.0;
    // 文本形态与 format_loss 同构（键序一致，std::to_string 同款）——仅值口径不同
    return "loss " + std::to_string(static_cast<float>(total)) +
           " (box=" + std::to_string(static_cast<float>(box)) +
           " cls=" + std::to_string(static_cast<float>(cls)) +
           " dfl=" + std::to_string(static_cast<float>(dfl)) +
           " pos=" + std::to_string(static_cast<float>(pos)) +
           " negHi=" + std::to_string(static_cast<float>(nhi)) +
           " negMax=" + std::to_string(static_cast<float>(nmax)) + ")";
}

void Yolov8Loss::reset_loss_report_window() { report_window_.clear(); }

// 窗口非空实况：供 DAGTrainer 打印点判断「本批是否还有可消费的聚合数据」——
// 空窗（批行刚消费清窗 / epoch 起点兜底清）时调用方回退 format_loss() 末样本值，
// 避免 F3 观测行打出全零元组（format_loss_batch 空窗语义保持全零不动）
bool Yolov8Loss::has_loss_report_window() const { return !report_window_.empty(); }

void Yolov8Loss::push_loss_report(const LossReportRecord& rec) const {
    // eval（DAGTrainer::evaluate_loss 置位）不入窗：验证/测试集不污染训练日志窗口；
    // 其余情况单线程窗口直接追加（与 loss 其余可变状态同款无锁约定）
    if (eval_mode_) return;
    report_window_.push_back(rec);
}

// 序列化配置 —— 定位 = 配置回环（checkpoint 恢复完整状态）：
// 除核心六键外，补齐 setup 白名单运行键（assigner_keys 24 键）与非分母运行键
//（assigner_type/cls_loss_on_negatives/block_order），避免恢复后静默回缺省。
// 已有六键的写法/顺序不动，新键追加在其后（修复②）。
mylib::result<std::string> Yolov8Loss::serialize_config() const {
    std::ostringstream oss;
    oss << R"({"type":"yolov8","box_weight":)" << box_weight_
        << R"(,"cls_weight":)" << cls_weight_
        << R"(,"dfl_weight":)" << dfl_weight_
        << R"(,"num_classes":)" << num_classes_
        << R"(,"reg_max":)" << reg_max_
        // ── 非分母运行键（成员当前生效值）──
        << R"(,"cls_loss_on_negatives":)" << (cls_loss_on_negatives_ ? "true" : "false")
        << R"(,"block_order":")" << block_order_ << R"(")"
        << R"(,"assigner_type":")" << setup_assigner_type_ << R"(")"
        // ── 白名单 29 键中已解析到成员的五键：序列化成员当前生效值 ──
        //（缺省态原值照写：neg=-1/pos=0/monitor=0/scope=sample/size_weighted_loss=0
        // 回环 setup 后行为等价；白名单末键 = size_weighted_loss）
        << R"(,"cls_monitor_interval":)" << cls_monitor_interval_
        << R"(,"pos_cls_denom":)" << pos_cls_denom_
        << R"(,"neg_cls_denom":)" << neg_cls_denom_
        << R"(,"denom_scope":")" << denom_scope_ << R"(")"
        << R"(,"size_weighted_loss":)" << size_weighted_loss_;
    // ── 白名单 29 键中无对应成员、仅存于累积 map 的 24 键：有才写，缺失不写 ──
    //（顺序与 setup 内 assigner_keys 数组一致，键名不臆造）
    static const char* k_map_only_keys[] = {
        "topk", "alpha", "beta", "eps",
        "top_boost_negmax", "top_boost_ema", "top_boost_gtmin",
        "boost_ema", "soft_gamma", "soft_floor",
        "align_ema", "falloff_boost",
        "greedy_fallback", "falloff_skip_starved_gt",
        "monitor_interval",
        "stage_a_score_ema", "conflict_rule", "min_pos_iou",
        "size_select_gamma",
        "select_w_geo_gamma", "w_geo_boost_enable", "w_geo_boost_min",
        "w_geo_boost_qmin", "boost_no_align_dilute"};
    for (const char* key : k_map_only_keys) {
        auto it = setup_assigner_params_.find(key);
        if (it == setup_assigner_params_.end()) continue;
        // 标量任意类型 → JSON token；未知类型整键跳过（不产出残缺 "key": 均无效 JSON）
        std::string token;
        const std::any& v = it->second;
        if (auto p = std::any_cast<bool>(&v))       token = *p ? "true" : "false";
        else if (auto p = std::any_cast<int>(&v))   token = std::to_string(*p);
        else if (auto p = std::any_cast<float>(&v)) { std::ostringstream t; t << *p; token = t.str(); }
        else if (auto p = std::any_cast<double>(&v)) { std::ostringstream t; t << *p; token = t.str(); }
        else if (auto p = std::any_cast<std::string>(&v)) {
            token = '"' + *p + '"';   // 白名单键预期为标量，字符串值按 JSON 字符串写出
        }
        if (!token.empty()) oss << R"(,")" << key << R"(":)" << token;
    }
    oss << R"(})";
    return mylib::result<std::string>::success(oss.str());
}

} // namespace AI::neural_network::loss

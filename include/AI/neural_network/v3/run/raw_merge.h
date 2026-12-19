// raw_merge.h - V3 T6 原始输出 → RawPrediction 的唯一公共合并适配
//              + pose 裁剪链声明（用户 2026-12-02 三项裁定）
//
// 为什么单独成层（方案 §6 T6）：
//   demo（examples/yolov8_demo/run_yolov8.cpp）与验收（test_v3_acceptance）原先各自
//   维护一份 `merge_det_kpt`，两份都是「4D 空间 kpt 张量逐像素 gather」口径。
//   T5 确认真实 pose 的 pose_head 输出是 3D [N,3K,A] 且已解码（坐标 = letterbox
//   像素、vis 已 sigmoid，C7），4D 口径遇 3D 立即报错。本头文件把合并上提为一份
//   实现，两条路径共用：
//     · 3D [N,3K,A] + head spec 的 decode_folded=true ⇒ 按 anchor 列直接取解码值；
//     · 4D [1,C,H,W]（合成 multitask 回归路径）⇒ 既有逐像素 gather 语义；
//     · kpt == nullptr ⇒ det-only（只解码 det 原始拼接）。
//   布局判定只用「张量维数 + 计划里 pose_head 的 decode_folded」两个图上事实，
//   不猜、不按模型名特化；判定矛盾一律确定性 failure（V3P1001 前缀）。
//
// det 侧口径不变：detect_head 输出仍是未解码的 1D 原始拼接（每尺度
// [cls(nc) 块, reg(4*reg_max) 块]，按 block_order），本层做 8 行 DFL + DFL×stride +
// anchor 中心合成 + cls sigmoid（复用 DetectHeadOperator::dfl_decode，与 v1 同一实现）。

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/core/aligned_allocator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/letterbox.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run {

// ── 合并结果（det 解码布局的旁证，供 demo/用例打印与断言） ─────────────────
struct MergedRaw {
    processors::RawPrediction raw;
    std::int64_t nc = 0;
    std::int64_t reg_max = 0;
    std::int64_t anchors = 0;
    std::string block_order;
    std::vector<std::vector<std::int64_t>> scale_hw;  // 各尺度 (H, W)，按计划输入序
    // kpt 布局判定结论："none"（det-only）| "decoded_3d" | "spatial_4d"
    std::string kpt_layout;
};

namespace raw_merge_detail {

inline mylib::result<MergedRaw> fail(const std::string& msg) {
    return mylib::result<MergedRaw>::failure(mylib::error_code::invalid_argument,
                                             "V3P1001 " + msg);
}

inline const v3::PlanNode* find_plan_node(const v3::ExecPlan& plan, const char* op_key) {
    for (const auto& n : plan.nodes) {
        if (n.op_key == op_key) return &n;
    }
    return nullptr;
}

inline std::int64_t param_i64(const v3::PlanNode& node, const char* key,
                              std::int64_t def) {
    auto it = node.params.find(key);
    if (it == node.params.end()) return def;
    if (auto* p = std::get_if<std::int64_t>(&it->second)) return *p;
    if (auto* p = std::get_if<double>(&it->second)) {
        return static_cast<std::int64_t>(*p);
    }
    return def;
}

// 计划里 pose_head 的 decode_folded（缺键 ⇒ false；类型不符 ⇒ 交由调用方拒绝）
inline mylib::result<bool> pose_decode_folded(const v3::ExecPlan& plan,
                                              const v3::PlanNode*& pose_node) {
    pose_node = find_plan_node(plan, "pose_head");
    if (pose_node == nullptr) return mylib::result<bool>::success(false);
    auto it = pose_node->params.find("decode_folded");
    if (it == pose_node->params.end()) return mylib::result<bool>::success(false);
    if (auto* p = std::get_if<bool>(&it->second)) {
        return mylib::result<bool>::success(*p);
    }
    return mylib::result<bool>::failure(
        mylib::error_code::invalid_argument,
        "V3P1001 pose_head.decode_folded 参数不是布尔（布局无法判定）");
}

}  // namespace raw_merge_detail

// ── 公共合并适配（唯一实现；demo 与 tests 都调用它） ───────────────────────
// 参数：plan（取 detect_head / pose_head 的图上事实）、det（detect_head 原始拼接）、
//       kpt（可为 nullptr；3D 已解码或 4D 空间张量）、letterbox meta、画布 H/W。
// 失败：确定性 failure（V3P1001 前缀），调用方负责转成日志/用例失败，不做部分输出。
inline mylib::result<MergedRaw> merge_det_kpt(const v3::ExecPlan& plan,
                                              const Tensor& det, const Tensor* kpt,
                                              const data::letterbox_meta& meta,
                                              std::int64_t canvas_h,
                                              std::int64_t canvas_w) {
    using raw_merge_detail::fail;
    using raw_merge_detail::param_i64;

    const v3::PlanNode* det_node = raw_merge_detail::find_plan_node(plan, "detect_head");
    if (det_node == nullptr) return fail("计划中没有 detect_head 节点");

    MergedRaw out;
    out.nc = param_i64(*det_node, "num_classes", 0);
    out.reg_max = param_i64(*det_node, "reg_max", 16);
    if (auto it = det_node->params.find("block_order"); it != det_node->params.end()) {
        if (auto* s = std::get_if<std::string>(&it->second)) out.block_order = *s;
    }
    if (out.block_order.empty()) out.block_order = "cls_first";  // 算子缺省
    if (out.nc <= 0 || out.reg_max <= 0) {
        return fail("detect_head 的 num_classes/reg_max 非法");
    }

    // 每尺度 H/W：优先取 detect_head 的输入 value 形状；真实前端的中间 value 不携带
    // 形状 ⇒ 退回缺省 strides {8,16,32} 与画布边长推导（与 demo 既有口径一致）。
    std::vector<std::pair<std::int64_t, std::int64_t>> hw;
    bool all_shaped = true;
    for (const auto& [port, vname] : det_node->inputs) {
        (void)port;
        const v3::Value* v = nullptr;
        for (const auto& val : plan.values) {
            if (val.name == vname) {
                v = &val;
                break;
            }
        }
        if (v != nullptr && v->shape.size() == 4 && v->shape[2] > 0 &&
            v->shape[3] > 0) {
            hw.emplace_back(v->shape[2], v->shape[3]);
        } else {
            all_shaped = false;
            break;
        }
    }
    if (!all_shaped) {
        hw.clear();
        // 第二来源：detect_head 声明的 strides（图上事实；detect_head 契约要求该键，
        // lower.cpp 对缺失直接拒绝）。缺键时保持既有缺省 {8,16,32} 推导——非缺省
        // strides 的网络（如小画布 4/8/16）必须用声明值，否则分尺度锚点数与真实输出
        // 元素数不符，必被下方元素数校验以 V3P1001 拒绝。
        std::vector<std::int64_t> strides = {8, 16, 32};
        if (auto it = det_node->params.find("strides"); it != det_node->params.end()) {
            if (auto* v = std::get_if<std::vector<std::int64_t>>(&it->second)) {
                if (!v->empty()) strides = *v;
            }
        }
        if (det_node->inputs.size() == strides.size() && canvas_h > 0 && canvas_w > 0) {
            for (std::size_t s = 0; s < strides.size(); ++s) {
                const std::int64_t st = strides[s];
                const std::int64_t h = canvas_h / st;
                const std::int64_t w = canvas_w / st;
                if (h <= 0 || w <= 0) {
                    return fail("画布 " + std::to_string(canvas_h) + "x" +
                                std::to_string(canvas_w) + " 对 strides " +
                                std::to_string(st) + " 过小");
                }
                hw.emplace_back(h, w);
            }
        } else {
            return fail("detect_head 输入 value 无形状，且无法按声明 strides 推导");
        }
    }
    if (hw.empty()) return fail("detect_head 没有输入");

    std::size_t total = 0;
    std::size_t anchors = 0;
    for (const auto& [h, w] : hw) {
        total += static_cast<std::size_t>(out.nc + 4 * out.reg_max) *
                 static_cast<std::size_t>(h * w);
        anchors += static_cast<std::size_t>(h * w);
    }
    if (det.size() != total) {
        return fail("detect_head 输出元素数 " + std::to_string(det.size()) +
                    " 与分尺度布局累加 " + std::to_string(total) + " 不符");
    }

    // ── kpt 布局判定：3D 已解码 vs 4D 空间张量，唯一依据 = 维数 + decode_folded ──
    const v3::PlanNode* pose_node = nullptr;
    auto folded_r = raw_merge_detail::pose_decode_folded(plan, pose_node);
    if (!folded_r.ok()) {
        return mylib::result<MergedRaw>::failure(folded_r.error(), folded_r.message());
    }
    const bool folded = folded_r.value();

    std::int64_t kpt_channels = 0;
    std::int64_t kpt_h = 0, kpt_w = 0;
    out.kpt_layout = "none";
    if (kpt != nullptr) {
        const auto& ks = kpt->shape();
        if (ks.size() == 3) {
            // 3D [N, 3K, A]：pose_head 已解码布局（坐标 letterbox 像素、vis 已 sigmoid）
            if (pose_node == nullptr) {
                return fail("kpt 输出是 3D 已解码布局，但计划中没有 pose_head 节点"
                            "（布局来源无法判定，拒绝猜测）");
            }
            if (!folded) {
                return fail("kpt 输出是 3D 布局，但 pose_head.decode_folded != true"
                            "（无法判定是否已解码，拒绝猜测）");
            }
            if (ks[0] != 1) {
                return fail("kpt 输出 batch=" + std::to_string(ks[0]) +
                            "（期望 1；[N,3K,A] 的 N 必须是 1）");
            }
            kpt_channels = static_cast<std::int64_t>(ks[1]);
            const std::int64_t kpt_anchors = static_cast<std::int64_t>(ks[2]);
            if (kpt_channels <= 0 || kpt_anchors <= 0) {
                return fail("kpt 3D 输出形状非法");
            }
            if (kpt_channels % 3 != 0) {
                return fail("kpt 3D 输出的通道数 " + std::to_string(kpt_channels) +
                            " 不是 3 的整数倍（每点 x/y/vis 三通道）");
            }
            if (kpt_anchors != static_cast<std::int64_t>(anchors)) {
                return fail("kpt 3D 输出 anchors=" + std::to_string(kpt_anchors) +
                            " 与 detect_head 分尺度锚点累加 " +
                            std::to_string(anchors) + " 不符");
            }
            if (pose_node != nullptr) {
                const std::int64_t declared = param_i64(*pose_node, "kpt_channels", -1);
                if (declared >= 0 && declared != kpt_channels) {
                    return fail("pose_head 声明 kpt_channels=" +
                                std::to_string(declared) + " 与实际输出通道 " +
                                std::to_string(kpt_channels) + " 不符");
                }
            }
            out.kpt_layout = "decoded_3d";
        } else if (ks.size() == 4) {
            // 4D [1, C, H, W]：合成 multitask 回归路径的空间 kpt 张量。
            // pose_head 声明 decode_folded=true 时出现 4D 属布局矛盾（拒绝静默误读）。
            if (folded) {
                return fail("pose_head.decode_folded=true，但 kpt 输出是 4D 空间张量"
                            "（布局矛盾：已解码输出不应是空间布局）");
            }
            kpt_channels = static_cast<std::int64_t>(ks[1]);
            kpt_h = static_cast<std::int64_t>(ks[2]);
            kpt_w = static_cast<std::int64_t>(ks[3]);
            if (kpt_channels <= 0 || kpt_h <= 0 || kpt_w <= 0) {
                return fail("kpt 分支输出形状非法");
            }
            out.kpt_layout = "spatial_4d";
        } else {
            return fail("kpt 输出维数 " + std::to_string(ks.size()) +
                        " 既不是 3D 已解码 [N,3K,A] 也不是 4D 空间 [1,C,H,W]");
        }
    }

    out.anchors = static_cast<std::int64_t>(anchors);
    processors::RawPrediction& raw = out.raw;
    raw.nc = out.nc;
    raw.kpt_channels = kpt_channels;
    raw.anchors = out.anchors;
    raw.decode_folded = (out.kpt_layout == "decoded_3d");
    raw.values.assign(static_cast<std::size_t>(raw.rows() * raw.anchors), 0.0);
    raw.letterbox_ratio = static_cast<double>(meta.scale);
    raw.letterbox_pad = {static_cast<double>(meta.pad_x),
                         static_cast<double>(meta.pad_y)};
    raw.image_hw = {std::max<std::int64_t>(1, meta.orig_h),
                    std::max<std::int64_t>(1, meta.orig_w)};
    if (raw.image_hw[0] <= 1 || raw.image_hw[1] <= 1) {
        raw.image_hw = {std::max<std::int64_t>(1, canvas_h),
                        std::max<std::int64_t>(1, canvas_w)};
    }
    auto set = [&](std::int64_t row, std::int64_t anchor, double v) {
        raw.values[static_cast<std::size_t>(row * raw.anchors + anchor)] = v;
    };

    const bool reg_first = (out.block_order == "reg_first");
    std::size_t flat = 0;
    std::int64_t anchor_base = 0;
    for (const auto& [h, w] : hw) {
        const std::size_t sp = static_cast<std::size_t>(h * w);
        const double stride_x = static_cast<double>(canvas_w) / static_cast<double>(w);
        const double stride_y = static_cast<double>(canvas_h) / static_cast<double>(h);
        const std::size_t cls_base = flat;
        const std::size_t reg_base = flat + static_cast<std::size_t>(out.nc) * sp;
        if (reg_first) {
            // block_order=reg_first：reg 块在前、cls 块在后
            flat += static_cast<std::size_t>(4 * out.reg_max) * sp;
        }
        const std::size_t reg_off = reg_first ? cls_base : reg_base;
        const std::size_t cls_off =
            reg_first ? (cls_base + static_cast<std::size_t>(4 * out.reg_max) * sp)
                      : cls_base;
        const float* det_p = det.data();
        for (std::size_t j = 0; j < sp; ++j) {
            const std::int64_t a = anchor_base + static_cast<std::int64_t>(j);
            const std::size_t row = j / static_cast<std::size_t>(w);
            const std::size_t col = j % static_cast<std::size_t>(w);
            const double acx = (static_cast<double>(col) + 0.5) * stride_x;
            const double acy = (static_cast<double>(row) + 0.5) * stride_y;
            // ★ C7：det 侧是原始拼接，这里必须做 DFL（8 行 softmax 期望）。
            //   kpt 侧若 decode_folded=true 则一律不再解码（下方分支）。
            core::aligned_vector<float> dist(static_cast<std::size_t>(4 * out.reg_max));
            for (int64_t c = 0; c < 4; ++c) {
                for (int64_t b = 0; b < out.reg_max; ++b) {
                    const std::size_t ch =
                        static_cast<std::size_t>(c * out.reg_max + b);
                    dist[static_cast<std::size_t>(c * out.reg_max + b)] =
                        det_p[reg_off + ch * sp + j];
                }
            }
            const auto bbox = operators::DetectHeadOperator::dfl_decode(
                dist, static_cast<int>(out.reg_max));
            // DFL 输出是格单位；乘 stride 后与 anchor 中心合成绝对像素 ltrb
            const double l = acx - static_cast<double>(bbox[0]) * stride_x;
            const double t = acy - static_cast<double>(bbox[1]) * stride_y;
            const double r = acx + static_cast<double>(bbox[2]) * stride_x;
            const double b = acy + static_cast<double>(bbox[3]) * stride_y;
            set(0, a, 0.5 * (l + r));         // cx（letterbox 像素）
            set(1, a, 0.5 * (t + b));         // cy
            set(2, a, std::max(0.0, r - l));  // w
            set(3, a, std::max(0.0, b - t));  // h
            for (int64_t c = 0; c < out.nc; ++c) {
                const double logit = static_cast<double>(
                    det_p[cls_off + static_cast<std::size_t>(c) * sp + j]);
                set(4 + c, a, 1.0 / (1.0 + std::exp(-logit)));
            }
            if (kpt != nullptr && out.kpt_layout == "decoded_3d") {
                // ★ 3D [N,3K,A] 已解码布局：anchor 列直接取，不做空间 gather、
                //   不做任何 sigmoid（vis 已 sigmoid；坐标已是 letterbox 像素）。
                const float* kp = kpt->data();
                for (std::int64_t ch = 0; ch < kpt_channels; ++ch) {
                    set(4 + out.nc + ch, a,
                        static_cast<double>(
                            kp[static_cast<std::size_t>(ch) * anchors +
                               static_cast<std::size_t>(a)]));
                }
            } else if (kpt != nullptr) {
                // 4D 空间张量：按 (scale, row, col) 取 kpt 通道值（合成 IR 旧口径）
                std::int64_t kr = static_cast<std::int64_t>(row);
                std::int64_t kc = static_cast<std::int64_t>(col);
                if (kpt_h != h || kpt_w != w) {
                    kr = std::min<std::int64_t>(
                        kpt_h - 1,
                        static_cast<std::int64_t>((static_cast<double>(row) + 0.5) *
                                                  static_cast<double>(kpt_h) /
                                                  static_cast<double>(h)));
                    kc = std::min<std::int64_t>(
                        kpt_w - 1,
                        static_cast<std::int64_t>((static_cast<double>(col) + 0.5) *
                                                  static_cast<double>(kpt_w) /
                                                  static_cast<double>(w)));
                }
                const float* kp = kpt->data();
                const std::size_t spk = static_cast<std::size_t>(kpt_h * kpt_w);
                const std::size_t pos = static_cast<std::size_t>(kr * kpt_w + kc);
                for (std::int64_t ch = 0; ch < kpt_channels; ++ch) {
                    set(4 + out.nc + ch, a,
                        static_cast<double>(
                            kp[static_cast<std::size_t>(ch) * spk + pos]));
                }
            }
        }
        flat += static_cast<std::size_t>(out.nc + 4 * out.reg_max) * sp;
        anchor_base += static_cast<std::int64_t>(sp);
        out.scale_hw.push_back({h, w});
    }
    return mylib::result<MergedRaw>::success(std::move(out));
}

// ── pose 裁剪链声明（用户 2026-12-02 裁定①） ───────────────────────────────
// 4 步 = nms / class_gather / box_gate / temporal。
// 为什么不是七步：几何安全门控（safety_zone / allowed_offset）与优先级定档
// （risk_grading）需要深度/标定信息，AI 模块与输入图都没有（C++ 侧毫米来自占位
// mm_per_px=0.1，不能当安全结论）。库侧 ProcessorDesc 与实现全部保留，只是
// pose 调用点传这条裁剪链 ⇒ rule_set_version / 5 个 plan_hash 台账逐字不变
// （builtin_processor_chain_spec() 的返回值不动，office 与既有用例继续用全链）。
inline std::string pose_processor_chain_spec() {
    return "v3.pp.nms,v3.pp.class_gather,v3.pp.box_gate,v3.pp.temporal";
}

// 裁剪链排除的处理器（诊断/断言用：它们登记在库里，但不进 pose 链）
inline const std::vector<std::string>& pose_chain_excluded_processors() {
    static const std::vector<std::string> kExcluded = {
        "v3.pp.safety_zone", "v3.pp.allowed_offset", "v3.pp.risk_grading"};
    return kExcluded;
}

// ── 裁剪链的 record 终态化（没有第 7 步） ──────────────────────────────────
// 口径（用户 2026-12-02 裁定③）：
//   veto_reason = select_primary_veto(veto_reasons)（管线最早一条）
//   vision_pass = 有关键点 && veto_reasons 为空
//                 —— kp 存在性口径：保护区作物（is_target=false）结构上无 kp ⇒ 恒 false；
//                    这与被排除的第 7 步「is_target && 无 veto」等价，因为本链里
//                    「is_target」就是「该类别有关键点通道」的结构事实。
// 不写 priority（不调用 grade_priority；字段保持 Record 缺省值）；
// 不写 d_to_asparagus / allowed_offset（第 4/5 步不在链上，保持 nullopt）。
// 结构自检覆盖裁剪链仍然成立的不变量；不调用 validate_record —— 它的
// 「作物 priority == -1」属第 7 步定档语义，本链按裁定不写 priority。
inline mylib::result<void> finalize_pose_records(std::vector<processors::Record>& records) {
    auto fail = [](const std::string& msg) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "V3P1006 " + msg);
    };
    for (auto& rec : records) {
        rec.veto_reason = processors::select_primary_veto(rec.veto_reasons);
        rec.vision_pass = rec.kp.has_value() && rec.veto_reasons.empty();
        if (rec.is_target) {
            if (rec.kp.has_value() != rec.kp_conf.has_value()) {
                return fail("候选记录的 kp 与 kp_conf 必须同时存在");
            }
            if (rec.kp.has_value() && !rec.kp_slot.has_value()) {
                return fail("候选记录有关键点就必须有 kp_slot（类别 ↔ 通道自洽）");
            }
        } else {
            if (rec.kp.has_value() || rec.kp_conf.has_value() ||
                rec.kp_uncertainty.has_value() || rec.kp_slot.has_value() ||
                rec.kp_in_box.has_value() || rec.kp_in_other_box.has_value() ||
                rec.kp_in_protected_box.has_value()) {
                return fail("保护区作物记录的 kp/kp_conf/kp_uncertainty/kp_slot/"
                            "kp_in_* 必须全为空");
            }
            if (rec.vision_pass) return fail("保护区作物记录 vision_pass 必须为 false");
            if (rec.temporal_frames_seen != 0 || !rec.temporal_exemptions.empty()) {
                return fail("保护区作物记录不得携带时序状态");
            }
        }
    }
    return mylib::result<void>::success();
}

// ── 帧级计数（裁剪链口径：targets 与 vision_pass 是同一集合） ──────────
// 用户 2026-12-02 裁定③：`targets` 与 `vision_pass` 同集合 = 通过剩余 veto 的候选数
// （不再依赖 priority）。n_targets 因此按「有关键点且无 veto」计，恒等于 n_vision_pass。
struct PoseFrameCounts {
    std::int64_t n_records = 0;
    std::int64_t n_targets = 0;        // = n_vision_pass（同集合）
    std::int64_t n_vision_pass = 0;
    std::int64_t n_crop_records = 0;   // is_target=false（保护区作物证据）
    std::int64_t n_vetoed_targets = 0; // 有关键点但被剩余 veto 拦下
};

inline PoseFrameCounts count_pose_records(
    const std::vector<processors::Record>& records) {
    PoseFrameCounts c;
    c.n_records = static_cast<std::int64_t>(records.size());
    for (const auto& r : records) {
        if (!r.is_target) {
            ++c.n_crop_records;
        } else if (r.vision_pass) {
            ++c.n_targets;
            ++c.n_vision_pass;
        } else {
            ++c.n_vetoed_targets;
        }
    }
    return c;
}

}  // namespace AI::neural_network::v3::run

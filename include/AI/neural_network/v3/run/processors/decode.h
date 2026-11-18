// decode.h - V3 T6 无状态解码（第 1-3 步）：NMS / 类别条件 gather / 框滤关键点
//
// 语义真源（逐字对齐）：
//   E:\...\python\除草机-框选-关键点模型\src\postprocess.py（nms_per_class / 第 2 步 / 第 3 步）
//   docs\控制接口文档.md §3.1-§3.3（字段、一级作物结构性零关键点）、§5A.2（gather 在框滤之前）
//   docs\阈值表.md §1（nms.* / class_gate.* / keypoint_gate.*）
//   docs\数据集格式要求.md（nc=4；class 0 asparagus 只框无关键点；grass_a/b/c 各独占 1 slot）
//
// 关键口径：
// - NMS：conf 0.25 / iou 0.7 / max_det 100 / class_agnostic=false（按类独立抑制）；
//   同一 anchor 可以同时以不同类别存活（不是 bug：第 2 步类别门会判 class_ambiguous）。
// - 类别条件 gather：按检测类别取**本类那一个** slot 的 (x,y,vis)；作物类
//   class_kpt_channels == 0 ⇒ **结构上**永不产出 kp（不是阈值过滤）。
// - 框滤三布尔分开记（D3 修复语义）：kp_in_box / kp_in_other_box（其他草种候选框，
//   只降 priority 不 veto）/ kp_in_protected_box（保护区作物框，独立信号恒记录）。
// - low_kp_conf 只作用于**草种本 slot**，绝不用来挡作物。
//
// 确定性：全部 double 运算 + 固定循环序 + 固定 tie-break（同分取 anchor 下标升序），
// 无并行、无浮点顺序敏感项 ⇒ 同输入同输出（用例断言可复现）。

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/run/processors/postprocess_config.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run::processors {

// ── 类别 → 关键点绑定（由 HeadLayout 派生；改草种表零代码） ─────────────────
struct ClassKptBinding {
    std::int64_t class_id = -1;
    std::string name;              // 类别名（真源：草种表/数据集 schema）
    bool crop = false;             // true = 一级作物（保护区作物，只出框不出点）
    bool has_keypoints = false;    // = crop ? false : (kpt_channels > 0)
    // 本类占用的关键点 slot；作物 = -1（Python CLASS_KEYPOINT_SLOT[0] is None）
    std::int64_t slot = -1;
    // 本类主关键点（激光有效破坏点）在 kpt 段内的起始通道；作物 = -1
    std::int64_t kpt_channel = -1;
    std::int64_t kpt_channels = 0;  // 本类 kpt 通道数（作物 = 0，结构无通道）
    std::int64_t keypoints = 0;     // = kpt_channels / 3
};

struct HeadBinding {
    std::int64_t num_classes = 0;
    std::int64_t kpt_channels = 0;  // Σ 全部类别（作物恒 0）
    std::vector<ClassKptBinding> classes;  // index = class_id

    const ClassKptBinding* class_of(std::int64_t class_id) const noexcept {
        if (class_id < 0 ||
            static_cast<std::size_t>(class_id) >= classes.size()) {
            return nullptr;
        }
        return &classes[static_cast<std::size_t>(class_id)];
    }
    std::int64_t crop_class_count() const noexcept;
};

// 由 HeadLayout（T5 派生结果）构造绑定：class_kpt_offset / class_kpt_channels 逐类取用。
// crop_flags[c] == true ⇒ 该类 kpt 通道必须为 0，否则 V3P1003（结构冲突）。
mylib::result<HeadBinding> make_head_binding(const HeadLayout& layout,
                                             const std::vector<std::string>& class_names,
                                             const std::vector<bool>& crop_flags);

// 由 HeadSpec 派生（内部调用 derive_head_layout；crop/名称取自草种表）。
// class_names 为空时用草种名；非空时必须与 num_classes 等长。
mylib::result<HeadBinding> make_head_binding(const HeadSpec& spec,
                                             const std::vector<std::string>& class_names = {});

// ── 原始预测（与 Python RawModelOutput 同构；两条后端共用这一层） ───────────
// 行布局：0:4 = box cx,cy,w,h（letterbox 像素）| 4:4+nc = 各类 sigmoid 概率 |
//         4+nc: = kpt 段，每 KEYPOINT_DIM=3 行一组 (x, y, vis)，按 class_kpt_channel 定位。
struct RawPrediction {
    std::int64_t nc = 0;
    std::int64_t kpt_channels = 0;
    std::int64_t anchors = 0;
    // row-major：values[row * anchors + anchor]，rows = 4 + nc + kpt_channels
    std::vector<double> values;
    // letterbox 反算（坐标域与原图一致性由这里保证）
    double letterbox_ratio = 1.0;
    std::array<double, 2> letterbox_pad{0.0, 0.0};
    std::array<std::int64_t, 2> image_hw{0, 0};  // 原图 (高, 宽)

    std::int64_t rows() const noexcept { return 4 + nc + kpt_channels; }
    double at(std::int64_t row, std::int64_t anchor) const noexcept {
        return values[static_cast<std::size_t>(row * anchors + anchor)];
    }
};

// 形状/通道自检（确定性错误 V3P1001）：nc / kpt_channels 必须与 head 绑定一致
mylib::result<void> check_raw_prediction(const RawPrediction& raw,
                                         const HeadBinding& head);

// ── 帧元信息（与模型输出无关） ─────────────────────────────────────────────
struct FrameMeta {
    std::string frame_id;
    std::int64_t frame_index = 0;
    double timestamp = 0.0;
    std::int64_t imgsz = 0;
};

// ── 检测框（NMS 之后；坐标已换回原图像素） ─────────────────────────────────
struct Detection {
    std::int64_t anchor_index = -1;
    std::int64_t class_id = 0;
    double class_conf = 0.0;
    std::array<double, 4> bbox{0.0, 0.0, 0.0, 0.0};  // 原图像素 x1,y1,x2,y2
    std::vector<double> class_scores;  // 该 anchor 上全部类别概率（类别混淆判定用）
};

// 坐标换算（letterbox 像素 → 原图像素，并夹到图像范围内）
double to_origin_coord(const RawPrediction& raw, double v, std::int64_t axis,
                       std::int64_t limit) noexcept;
std::array<double, 4> to_origin_box(const RawPrediction& raw,
                                    const std::array<double, 4>& lb_box) noexcept;

std::array<double, 4> xyxy_from_cxcywh(double cx, double cy, double w, double h) noexcept;
double box_iou_xyxy(const std::array<double, 4>& a,
                    const std::array<double, 4>& b) noexcept;
// 点是否在框内（tol = 容差，允许超出 tol 像素仍算框内；负 tol 视为 0）
bool point_in_box(double x, double y, const std::array<double, 4>& box,
                  double tol = 0.0) noexcept;

// ── 第 1 步：按类 NMS ─────────────────────────────────────────────────────
struct Survivor {
    std::int64_t class_id = 0;
    std::int64_t anchor = -1;
    double class_conf = 0.0;
};

// 输出顺序（确定性，与 Python 一致）：类别升序；同类内按分数降序（同分 anchor 升序）。
std::vector<Survivor> nms_per_class(const RawPrediction& raw, const HeadBinding& head,
                                    const NmsConfig& cfg);

// 第 1 步完整产出：survivors → Detection（坐标换回原图像素 + 全类分数）
std::vector<Detection> decode_detections(const RawPrediction& raw,
                                         const HeadBinding& head, const NmsConfig& cfg);

// ── 第 2 步：类别条件 gather ──────────────────────────────────────────────
struct GatheredKeypoint {
    double x = 0.0;   // 原图像素
    double y = 0.0;
    double conf = 0.0;  // 本类 slot 的 vis（原样，不做阈值处理）
};

// 取**本类那一个** slot 的第一个关键点（激光有效破坏点 = 主茎基部）。
// 作物类（class_kpt_channels == 0）恒返回 nullopt —— 结构上没有通道，与阈值无关。
std::optional<GatheredKeypoint> gather_keypoint(const RawPrediction& raw,
                                                const HeadBinding& head,
                                                std::int64_t class_id,
                                                std::int64_t anchor);

}  // namespace AI::neural_network::v3::run::processors

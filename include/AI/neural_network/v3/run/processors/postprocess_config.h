// postprocess_config.h - V3 T6 后处理阈值配置（C++ 侧无 YAML；字段名与 safety.yaml 逐项对应）
//
// 真源：E:\文档\work_space\python\除草机-框选-关键点模型\docs\阈值表.md §1
//       （后处理安全链路 configs/safety.yaml 的全部参数，含占位值标注与责任方）
//
// 三条硬口径：
// 1. **键路径写进注释**：每个字段注释里给出 safety.yaml 的键路径，便于 Python/C++ 对账；
// 2. **缺省值 == 阈值表当前值**：缺省构造出来的配置必须与阈值表逐项一致
//    （test_postprocess_safety.cpp 硬编码期望，防漂移）；
// 3. **可选 JSON 载入**：键路径与 safety.yaml 同构（顶层可带 "safety" 包裹），
//    缺键 ⇒ 确定性失败而不是静默兜底（C5 阈值零硬编码）。
//
// ★ 占位值（阈值表标注，代码注释与手册必须写明「未经标定，不得当安全结论」）：
//   offset.mm_per_px=0.1、safety_zone.margin_mm=10.0、offset.r_spot_mm=0.5、
//   offset.min_tol_mm=1.0、offset.max_offset_mm=30.0、priority.offset_tiers_mm=[2,6,15]。
//   责任方：★控制/系统安全、★控制/硬件 牵头（识别侧不得单方面调松）。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "mylib/result.hpp"

namespace AI::neural_network::v3::run::processors {

// ── safety.safety_zone.geometry ────────────────────────────────────────────
enum class ZoneGeometry { rect, ellipse };
const char* zone_geometry_name(ZoneGeometry g) noexcept;
bool zone_geometry_from_name(const std::string& s, ZoneGeometry& out) noexcept;

// ── safety.offset.below_min_tol_action ─────────────────────────────────────
enum class BelowMinTolAction { veto, high_risk };
const char* below_min_tol_action_name(BelowMinTolAction a) noexcept;
bool below_min_tol_action_from_name(const std::string& s, BelowMinTolAction& out) noexcept;

// ── safety.temporal.single_frame_policy（T6 第二阶段消费；本阶段只承载配置）──
enum class SingleFramePolicy { exempt, veto, error };
const char* single_frame_policy_name(SingleFramePolicy p) noexcept;
bool single_frame_policy_from_name(const std::string& s, SingleFramePolicy& out) noexcept;

// ── 第 1 步 NMS（safety.nms.*） ─────────────────────────────────────────────
struct NmsConfig {
    // safety.nms.conf_threshold：低于它连候选都不算（责任方：识别侧）
    double conf_threshold = 0.25;
    // safety.nms.iou_threshold：同类内去重复框（**不是物理安全距离**；识别侧）
    double iou_threshold = 0.7;
    // safety.nms.max_det：每类最多保留多少个框（0 = 不限；识别侧）
    std::int64_t max_det = 100;
    // safety.nms.class_agnostic：false = 按类独立抑制（不同类的框不互相抑制；识别侧）
    bool class_agnostic = false;
};

// ── 第 2 步 类别门（safety.class_gate.*） ───────────────────────────────────
struct ClassGateConfig {
    // safety.class_gate.min_class_conf：本类置信度低于此值 ⇒ veto class_ambiguous（识别侧）
    double min_class_conf = 0.25;
    // safety.class_gate.min_margin：本类与次优类概率差下限（识别侧）
    double min_margin = 0.1;
    // safety.class_gate.keep_as_evidence：true = 类别不明确的框保留为证据记录 + veto（识别侧）
    bool keep_as_evidence = true;
};

// ── 第 3 步 关键点门（safety.keypoint_gate.*） ──────────────────────────────
struct KeypointGateConfig {
    // safety.keypoint_gate.box_tolerance_px：允许超出自己检测框多少像素（识别侧）
    double box_tolerance_px = 4.0;
    // safety.keypoint_gate.min_kp_conf：**只作用于草种本 slot**，绝不用来挡作物（识别侧）
    double min_kp_conf = 0.55;
    // safety.keypoint_gate.penalize_in_other_box：落在其他草种框内降 priority 一档（不 veto）
    bool penalize_in_other_box = true;
};

// ── 第 4 步 安全区几何（safety.safety_zone.*） ──────────────────────────────
struct SafetyZoneConfig {
    // safety.safety_zone.geometry：rect | ellipse（识别侧结构 / 控制侧推荐值）
    ZoneGeometry geometry = ZoneGeometry::rect;
    // safety.safety_zone.ellipse_axis_ratio：椭圆横向半轴 =
    //   max(框半宽, (框半宽+margin)×ratio)；纵向 = 框半高 + margin（★控制/系统安全）
    double ellipse_axis_ratio = 0.5;
    // safety.safety_zone.margin_mm：安全边距（★占位值，控制/系统安全牵头，须田间标定）
    double margin_mm = 10.0;
};

// ── 第 5 步 allowed_offset（safety.offset.*） ───────────────────────────────
struct OffsetConfig {
    // safety.offset.r_spot_mm：激光光斑半径（★占位值，控制/硬件牵头）
    double r_spot_mm = 0.5;
    // safety.offset.min_tol_mm：allowed_offset < min_tol ⇒ 太近（★占位值，控制/系统安全）
    double min_tol_mm = 1.0;
    // safety.offset.max_offset_mm：物理上限（★占位值，控制/系统安全）
    double max_offset_mm = 30.0;
    // safety.offset.u_conf_anchors：u 的分段线性锚点（严格升序；识别侧形态/控制侧量级）
    std::vector<double> u_conf_anchors{0.0, 0.3, 0.5, 0.65, 0.75, 0.9, 1.0};
    // safety.offset.u_mm_at_anchors：对应 u（非递增且每项 > 0；★控制/系统安全）
    std::vector<double> u_mm_at_anchors{8.0, 5.0, 3.5, 2.5, 1.5, 0.6, 0.2};
    // safety.offset.below_min_tol_action：veto | high_risk（★控制/系统安全）
    BelowMinTolAction below_min_tol_action = BelowMinTolAction::veto;
    // safety.offset.mm_per_px：像素→毫米（★占位值 0.1；必须来自相机标定）
    // ★★ 未经标定，任何毫米数值不得用于安全判定（C7）★★
    double mm_per_px = 0.1;
};

// ── 第 6 步 时序（safety.temporal.*；T6 第二阶段消费，本阶段只承载配置） ────
struct TemporalConfig {
    // safety.temporal.window_frames：连续多少帧稳定才进候选（识别侧）
    std::int64_t window_frames = 2;
    // safety.temporal.assoc_tol_px_min：关联的绝对距离下限（识别侧）
    double assoc_tol_px_min = 3.0;
    // safety.temporal.assoc_tol_ratio：关联的相对系数（× 框短边；识别侧）
    double assoc_tol_ratio = 0.05;
    // safety.temporal.assoc_iou_min：关联的框 IoU 下限（识别侧）
    double assoc_iou_min = 0.3;
    // safety.temporal.single_frame_policy：exempt | veto | error（识别侧）
    SingleFramePolicy single_frame_policy = SingleFramePolicy::exempt;
    // safety.temporal.single_frame_priority_floor：单帧豁免 priority 的数值下限（识别侧）
    std::int64_t single_frame_priority_floor = 2;
};

// ── 第 7 步 风险分级（safety.priority.*） ───────────────────────────────────
struct PriorityConfig {
    // safety.priority.offset_tiers_mm：分档边界 <tier0⇒1、<tier1⇒2、<tier2⇒3、其余 4
    std::vector<double> offset_tiers_mm{2.0, 6.0, 15.0};
    // safety.priority.in_other_box_penalty：跨框降级幅度（priority += 该值）
    std::int64_t in_other_box_penalty = 1;
    // safety.priority.min_priority：钳制下界（-2 专留 veto，-1 专留作物证据）
    std::int64_t min_priority = -2;
    // safety.priority.max_priority：钳制上界
    std::int64_t max_priority = 9;
};

// ── 输出（safety.output.*） ─────────────────────────────────────────────────
struct OutputConfig {
    // safety.output.write_summary：是否另写人眼摘要（不影响任何判定；识别侧）
    bool write_summary = true;
    // safety.output.include_asparagus_records：是否包含作物证据记录（识别侧）
    bool include_asparagus_records = true;
};

// ── 后处理全部阈值（safety.yaml §1 的 C++ 镜像） ────────────────────────────
struct PostprocessConfig {
    NmsConfig nms;
    ClassGateConfig class_gate;
    KeypointGateConfig keypoint_gate;
    SafetyZoneConfig safety_zone;
    OffsetConfig offset;
    TemporalConfig temporal;
    PriorityConfig priority;
    OutputConfig output;
};

// 缺省配置：逐项等于 阈值表.md §1 的当前值（占位值已在字段注释标注）
PostprocessConfig default_postprocess_config();

// 配置自检（确定性错误 V3P1004）：枚举值域、区间关系、锚点单调性、u>0 等
mylib::result<void> validate_postprocess_config(const PostprocessConfig& cfg);

// 从 JSON 文本载入（键路径与 safety.yaml 同构；顶层可带 "safety" 包裹）。
// 缺键 / 类型不符 / 取值非法 ⇒ 确定性失败（V3P1004 / V3P1007），不做静默兜底。
mylib::result<PostprocessConfig> postprocess_config_from_json(const std::string& text);

// 配置的确定性 JSON 文本（取证/对账用；键路径与 safety.yaml 同构）
mylib::result<std::string> postprocess_config_to_json(const PostprocessConfig& cfg);

// 单位换算（单位漂移只发生在这一处）
inline double margin_px(const PostprocessConfig& cfg) {
    return cfg.safety_zone.margin_mm / cfg.offset.mm_per_px;
}

}  // namespace AI::neural_network::v3::run::processors

// examples/model/run/outcome_data.h
// 黑盒层数据：一帧的绘制数据（框 / 标签 / 类别 / 关键点）与搬运 helper。
// T4：V3FrameOutcome 增加关键点字段，关键点由 v3_build_outcome 从 pose 裁剪链的
// Record（kp / kp_slot / kp_conf）搬运；det-only 帧的关键点项恒为无效占位（与 boxes 对齐）。

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/data/letterbox.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"

namespace app {

// 单个框的关键点绘制数据（原图像素；与 Record 的单点契约一致）
struct V3KeypointData {
    bool valid = false;    // 该框有可用的关键点数据（模型输出 + 目标记录 + 槽位齐全）
    int slot = -1;         // 关键点槽位（s 对应 pose 输出通道 [3s, 3s+3)）；-1 = 无
    double x = 0.0;        // 原图像素 x
    double y = 0.0;        // 原图像素 y
    double vis = 0.0;      // 可见度（模型输出已 sigmoid，0..1；不二次变换）
};

// 一帧的绘制数据（框已由 letterbox meta 反算回该帧原图像素）
struct V3FrameOutcome {
    bool ok = false;
    std::string error;
    // [T13-C] true = 该错误运行期不可恢复（C-1：已打过一行 ERROR）⇒ 交付线程据此中止
    // 本次运行（非零退出），而不是每帧继续刷同一条 WARN。
    bool fatal = false;
    AI::neural_network::data::letterbox_meta meta{};  // 产出帧的 letterbox 反算参数
    std::vector<std::array<double, 4>> boxes;         // 原图像素 x1,y1,x2,y2
    std::vector<std::string> labels;                  // 与 boxes 对齐（类名 + 置信度）
    std::vector<std::int64_t> class_ids;              // 与 boxes 对齐（绘制取色/关键点判定）
    std::vector<V3KeypointData> keypoints;            // 与 boxes 对齐；无关键点项 valid=false
    bool has_keypoint_output = false;                 // 本帧模型实际产出关键点分支
    std::size_t class_count = 0;                      // 运行时 det 类别数（调色板兜底）
    std::uint64_t seq = 0;
    double frame_ms = 0.0;
};

// 追加一个框：boxes / labels / class_ids / keypoints 四表保持对齐
void outcome_push_box(V3FrameOutcome& out, const std::array<double, 4>& box,
                      std::string label, std::int64_t class_id,
                      const V3KeypointData& kp);

// 由 pose 裁剪链 Record 搬运关键点数据：
//   - 非目标记录（保护区作物 / 证据记录）恒无 kp（结构性，不绘制）
//   - 无 kp 或无 kp_slot 的记录 → valid=false
//   - kp 坐标已是原图像素、kp_conf 已是 sigmoid 概率（不二次解码/二次 sigmoid）
V3KeypointData keypoint_from_pose_record(
    const AI::neural_network::v3::run::processors::Record& r);

// 追加一条 pose 记录（框 / 标签 / 类 id / 关键点）
void outcome_push_pose_record(V3FrameOutcome& out,
                              const AI::neural_network::v3::run::processors::Record& r,
                              std::string label);

}  // namespace app

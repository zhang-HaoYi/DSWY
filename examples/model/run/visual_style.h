// examples/model/run/visual_style.h
// 绘制样式逻辑（纯函数）：按类条目数派生调色板、按类取色、关键点绘制资格与可见度。
// v1/v2 与 v3 框绘制、标签底色共用；颜色不写文件、与帧状态无关。

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/models/class_palette.h"

namespace app {

// 一次派生好的显示调色板（count 与 colors.size() 一致；count==0 表示空表）
struct DisplayPalette {
    std::size_t count = 0;
    std::vector<AI::neural_network::ClassColor> colors;
};

// 条目数优先；条目为空/缺失时用 fallback_count（模型 nc / 运行时类别数）兜底
DisplayPalette make_display_palette(std::size_t entry_count, std::size_t fallback_count);

// 按 class_id 取色：id 在调色板内直接取；越界用 class_color_at(class_id, count) 兜底；
// 负 id 按 0 处理（避免无符号回绕）
AI::neural_network::ClassColor display_color_for(const DisplayPalette& palette,
                                                 std::int64_t class_id);

// 关键点绘制资格（全部满足才画）：
//   model_has_kp_output、class_id 合法、条目标记非保护、条目槽位 >= 0、
//   槽位与模型输出槽位一致、槽位 < kpt_shape 的 K
bool keypoint_draw_allowed(const AI::neural_network::ClassEntries& entries,
                           std::int64_t class_id, bool model_has_kp_output,
                           int keypoint_slot);

// vis 可见度阈值（与库默认 keypoint_gate.min_kp_conf=0.55 同值；vis 已 sigmoid）
inline constexpr double kKeypointMinVisible = 0.55;
bool keypoint_visible(double vis);

}  // namespace app

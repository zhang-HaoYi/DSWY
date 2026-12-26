// examples/model/run/visual_style.cpp
// 绘制样式逻辑实现（对接口见 visual_style.h）。

#include "run/visual_style.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace app {

DisplayPalette make_display_palette(std::size_t entry_count, std::size_t fallback_count) {
    DisplayPalette palette;
    palette.count = (entry_count > 0) ? entry_count : fallback_count;
    palette.colors = AI::neural_network::make_class_palette(palette.count);
    return palette;
}

AI::neural_network::ClassColor display_color_for(const DisplayPalette& palette,
                                                 std::int64_t class_id) {
    if (class_id < 0) class_id = 0;
    const auto id = static_cast<std::size_t>(class_id);
    if (id < palette.colors.size()) return palette.colors[id];
    return AI::neural_network::class_color_at(id, palette.count);
}

bool keypoint_draw_allowed(const AI::neural_network::ClassEntries& entries,
                           std::int64_t class_id, bool model_has_kp_output,
                           int keypoint_slot) {
    if (!model_has_kp_output) return false;
    if (class_id < 0) return false;
    const auto id = static_cast<std::size_t>(class_id);
    if (id >= entries.entries.size()) return false;
    if (keypoint_slot < 0) return false;
    const AI::neural_network::ClassEntry& entry = entries.entries[id];
    if (entry.protected_flag) return false;
    if (entry.keypoint_slot < 0) return false;
    if (entry.keypoint_slot != keypoint_slot) return false;
    const int k = entries.keypoint_count();
    if (k <= 0) return false;
    return keypoint_slot < k;
}

bool keypoint_visible(double vis) {
    return vis >= kKeypointMinVisible;
}

}  // namespace app

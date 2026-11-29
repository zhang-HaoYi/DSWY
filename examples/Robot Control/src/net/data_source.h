// ==============================================================================
// examples/Robot Control/src/net/data_source.h —— 数据源标记（§4.9 一键切换点）
//
// 口径：
//   · T3/T4 阶段数据全部来自 src/ui/mock_data.h 与 src/view/view_data.h，
//     标记串为 "MOCK(...)"
//   · T5 数据链路闭环后，标记串切到 "REAL(4.4) ..."，说明「哪个话题、什么频率、
//     什么载荷轨道」回填了界面
//   · `--mock` 命令行 或 config 的 sim.use_mock=true → 切回 MOCK 标记
//     （界面取值也随之保持 mock；见 data_bridge::attach 未被调用）
//
// 该字符串会渲染到界面（左页 Others + 终端页种子行），故一律 ASCII。
// ==============================================================================
#pragma once

#include <atomic>
#include <string>

namespace robot_control {
namespace data_source {

/// 是否已切到真实订阅（由 data_bridge::attach 成功时置 true）
inline std::atomic<bool>& real_flag() {
    static std::atomic<bool> f{false};
    return f;
}

inline void set_real(bool on) { real_flag().store(on); }
inline bool is_real() { return real_flag().load(); }

/// mock 侧标记（与 T3/T4 原文一致，便于基线比对）
inline const char* mock_note() {
    return "MOCK(4.9) src/ui/mock_data.h - T5 swaps to real subscription";
}
inline const char* mock_note_view() {
    return "MOCK(T4) src/view/view_data.h - T5 swaps to real subscription";
}

/// 真实订阅侧标记（写清话题、频率、轨道；§4.4 双轨口径）
inline const char* real_note() {
    return "REAL(4.4) mcast bin: scan10Hz/cloud5Hz/depth5Hz/map1Hz | http json: odom20Hz";
}
inline const char* real_note_view() {
    return "REAL(4.4) layers <- scan/pointcloud/depth/map/costmap/path (udp_mcast fragments)";
}

/// 统一取用：真实订阅优先，否则回落到 mock 标记
inline const char* note() { return is_real() ? real_note() : mock_note(); }
inline const char* note_view() { return is_real() ? real_note_view() : mock_note_view(); }

} // namespace data_source
} // namespace robot_control

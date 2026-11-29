// ==============================================================================
// examples/Robot Control/src/net/topic_msgs.h —— T5 话题载荷类型（C4 双轨）
//
// 口径（方案 §4.4「数据量分界」）：
//   · JSON 轨（payload_traits<T>::is_json = true）：odom / battery / tf / 心跳 /
//     返航点 / 快捷指令 —— 小状态，带 message_base JSON 封装，≤1368 B
//     （kMaxFragmentBody；单数据报 1400 B 上限含 32 B 分片头，超限报错丢弃）。
//   · 二进制轨（is_json = false）：scan / pointcloud / depth / map / costmap / path
//     —— 含数组/栅格，按 §4.4 分片（>1368 B = kMaxFragmentBody 自动切；
//     片数 = ceil(总长/1368)：10000 点点云 120016 B ⇒ 88 片、128 KB ⇒ 96 片。
//     旧注「>1400 B 自动切、128 KB ≈ 92 片」为 1400 B/片口径估算，2026-11-29 修复轮更正）。
//
// 二进制结构全部**自定义 payload_traits 特化**（不是默认 memcpy）：
// 用 message/node/typed_payload.h 的 byte_writer / byte_reader 做小端定序，
// 字节布局与平台无关，收发两侧严格对称。
//
// 日志/界面可见字符串一律 ASCII（SDL2 字体无非 ASCII/ASCII 外字形）。
// ==============================================================================
#pragma once

#include "message/node/typed_payload.h"

#include <cstdint>
#include <string>
#include <vector>

namespace robot_control {

// 话题名统一由 src/app_config.h 的 topics.* 字段提供（exe 旁 config/robot_control.json），
// 两侧程序都读同一份配置，避免话题名漂移。

// ---------------------------------------------------------------- 二进制轨载荷

/// 激光扫描（scan ≤ 10 Hz × 500 点；每点 4 B 距离）
struct scan_msg {
    std::uint32_t seq = 0;
    float angle_min = -3.14159265f;
    float angle_increment = 0.012566f;
    float range_max = 12.0f;
    std::vector<float> ranges;
};

/// 点云（单帧 ≤ 128 KB；每点 3×float = 12 B ⇒ ≤ 10000 点）
struct cloud_msg {
    std::uint32_t seq = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 1;
    std::vector<float> xyz;   ///< 长度 = 点数 × 3
};

/// 深度图（单通道 float，米；与 engine 反投影口径一致）
struct depth_msg {
    std::uint32_t seq = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float max_range = 4.5f;
    std::vector<float> data;
};

/// 栅格（map / costmap 共用；values 行主序 [0,1]，-1 = 未知）
struct raster_msg {
    std::uint32_t seq = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float cell = 0.1f;
    float origin_x = 0.0f;
    float origin_y = 0.0f;
    float alpha = 0.85f;
    std::vector<float> values;
};

/// 路径（折线，米；每点 2×float）
struct path_msg {
    std::uint32_t seq = 0;
    std::vector<float> xy;   ///< 长度 = 点数 × 2
};

// ---------------------------------------------------------------- JSON 轨载荷（小状态）
// 直接用 nlohmann::json 表达，字段在 data_bridge / sim_robot_node 两侧显式约定：
//   odom    : {seq, frame, x, y, yaw, vx, wz}
//   battery : {seq, percent, voltage, charging}
//   tf      : {seq, parent, child, x, y, z, yaw}
//   home_point: {seq, frame, x, y, z, w, source}
//   quick_cmd : {seq, action, arg}
//   hello  : {node, seq, text}

} // namespace robot_control

// ==============================================================================
// payload_traits 特化（必须位于 message::node 命名空间）
// ==============================================================================
namespace message::node {

/// scan → 二进制轨
template<>
struct payload_traits<robot_control::scan_msg, void> {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;

    static std::vector<std::uint8_t> to_bytes(const robot_control::scan_msg& m) {
        byte_writer w;
        w.u32(m.seq);
        w.f32(m.angle_min);
        w.f32(m.angle_increment);
        w.f32(m.range_max);
        w.f32_array(m.ranges);
        return w.take();
    }
    static bool from_bytes(const std::vector<std::uint8_t>& blob,
                           robot_control::scan_msg& m) {
        byte_reader r(blob);
        m.seq = r.u32();
        m.angle_min = r.f32();
        m.angle_increment = r.f32();
        m.range_max = r.f32();
        m.ranges = r.f32_array();
        return r.ok();
    }
};

/// pointcloud → 二进制轨
template<>
struct payload_traits<robot_control::cloud_msg, void> {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;

    static std::vector<std::uint8_t> to_bytes(const robot_control::cloud_msg& m) {
        byte_writer w;
        w.u32(m.seq);
        w.u32(m.width);
        w.u32(m.height);
        w.f32_array(m.xyz);
        return w.take();
    }
    static bool from_bytes(const std::vector<std::uint8_t>& blob,
                           robot_control::cloud_msg& m) {
        byte_reader r(blob);
        m.seq = r.u32();
        m.width = r.u32();
        m.height = r.u32();
        m.xyz = r.f32_array();
        return r.ok();
    }
};

/// depth → 二进制轨
template<>
struct payload_traits<robot_control::depth_msg, void> {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;

    static std::vector<std::uint8_t> to_bytes(const robot_control::depth_msg& m) {
        byte_writer w;
        w.u32(m.seq);
        w.u32(m.width);
        w.u32(m.height);
        w.f32(m.max_range);
        w.f32_array(m.data);
        return w.take();
    }
    static bool from_bytes(const std::vector<std::uint8_t>& blob,
                           robot_control::depth_msg& m) {
        byte_reader r(blob);
        m.seq = r.u32();
        m.width = r.u32();
        m.height = r.u32();
        m.max_range = r.f32();
        m.data = r.f32_array();
        return r.ok();
    }
};

/// raster（map / costmap）→ 二进制轨
template<>
struct payload_traits<robot_control::raster_msg, void> {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;

    static std::vector<std::uint8_t> to_bytes(const robot_control::raster_msg& m) {
        byte_writer w;
        w.u32(m.seq);
        w.u32(m.width);
        w.u32(m.height);
        w.f32(m.cell);
        w.f32(m.origin_x);
        w.f32(m.origin_y);
        w.f32(m.alpha);
        w.f32_array(m.values);
        return w.take();
    }
    static bool from_bytes(const std::vector<std::uint8_t>& blob,
                           robot_control::raster_msg& m) {
        byte_reader r(blob);
        m.seq = r.u32();
        m.width = r.u32();
        m.height = r.u32();
        m.cell = r.f32();
        m.origin_x = r.f32();
        m.origin_y = r.f32();
        m.alpha = r.f32();
        m.values = r.f32_array();
        return r.ok();
    }
};

/// path → 二进制轨
template<>
struct payload_traits<robot_control::path_msg, void> {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;

    static std::vector<std::uint8_t> to_bytes(const robot_control::path_msg& m) {
        byte_writer w;
        w.u32(m.seq);
        w.f32_array(m.xy);
        return w.take();
    }
    static bool from_bytes(const std::vector<std::uint8_t>& blob,
                           robot_control::path_msg& m) {
        byte_reader r(blob);
        m.seq = r.u32();
        m.xy = r.f32_array();
        return r.ok();
    }
};

} // namespace message::node

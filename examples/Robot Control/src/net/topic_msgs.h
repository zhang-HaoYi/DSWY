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

/// 相机彩色图（3 期 T3：stereo 发左目、realsense 发彩色；红外两路不发，D16）
/// 头部给出宽/高/通道/每行字节数；width/height/channels/step 恒为解压后的原始图像尺寸，
/// 与深度图逐像素对齐；data 为像素字节流，编码格式由 codec 指定。
/// codec=0：data 为原始 BGR 字节（行主序，无压缩），长度 = step × height。
/// codec=1：data 为 JPEG 码流（有损 q90），接收端 imdecode 还原成同尺寸 BGR，
///          码流长度远小于 step × height，不再按该式校验。
/// 新字段放在 step 之后、data 之前，payload 头由 5 个 u32 扩为 6 个 u32（24 字节）。
struct image_msg {
    std::uint32_t seq = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t channels = 0;
    std::uint32_t step = 0;              ///< 每行字节数（width × channels），原始图像尺寸
    std::uint32_t codec = 0;             ///< 0=raw 原始 BGR，1=jpeg 压缩码流
    std::vector<std::uint8_t> data;      ///< raw 时长度 = step × height；jpeg 时为码流字节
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

/// image（相机彩色图）→ 二进制轨
/// 头部 6 个 u32（seq/width/height/channels/step/codec，共 24 字节）之后跟像素字节：
/// width/height/channels/step 恒为解压后的原始图像尺寸；codec 指示 data 的编码格式。
/// writer 侧用 byte_writer::raw 原样写入、不加长度前缀；reader 侧按 codec 分支截取：
/// codec=0 按 step×height 截取原始 BGR；codec=1 把剩余全部字节当作 JPEG 码流。
/// 两侧严格对称，头字段与深度图逐像素对齐不变。
template<>
struct payload_traits<robot_control::image_msg, void> {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;

    static std::vector<std::uint8_t> to_bytes(const robot_control::image_msg& m) {
        byte_writer w;
        w.u32(m.seq);
        w.u32(m.width);
        w.u32(m.height);
        w.u32(m.channels);
        w.u32(m.step);
        w.u32(m.codec);
        if (!m.data.empty()) {
            w.raw(m.data.data(), m.data.size());
        }
        return w.take();
    }
    static bool from_bytes(const std::vector<std::uint8_t>& blob,
                           robot_control::image_msg& m) {
        byte_reader r(blob);
        m.seq = r.u32();
        m.width = r.u32();
        m.height = r.u32();
        m.channels = r.u32();
        m.step = r.u32();
        m.codec = r.u32();
        if (!r.ok()) return false;
        const std::size_t off = r.consumed();
        if (off > blob.size()) return false;   // 头部越界，判整帧无效
        if (m.codec == 1) {
            // jpeg：剩余全部字节为码流，不按 step×height 校验（码流远短于原始帧）
            m.data.assign(blob.begin() + static_cast<std::ptrdiff_t>(off), blob.end());
            return true;
        }
        if (m.codec != 0) {
            // 未知 codec 无法安全解码，按 raw 处理会读出错位数据，故判整帧无效
            return false;
        }
        // raw：按头部声明的 step×height 截取原始 BGR 字节
        const std::uint64_t need =
            static_cast<std::uint64_t>(m.step) * static_cast<std::uint64_t>(m.height);
        if (need > blob.size() || off + need > blob.size()) {
            return false;   // 头部声明的像素字节数越界，判整帧无效
        }
        m.data.assign(blob.begin() + static_cast<std::ptrdiff_t>(off),
                      blob.begin() + static_cast<std::ptrdiff_t>(off + need));
        return true;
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

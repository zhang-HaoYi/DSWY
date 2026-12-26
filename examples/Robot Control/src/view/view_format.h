// ==============================================================================
// examples/Robot Control/src/view/view_format.h —— T5 视图与话题格式校验
//
// 职责：
//   · 定义中央区三种单视图类型（3D / 深度 / RGB）；
//   · 绑定前校验视图要求与话题载荷类型是否匹配；
//   · 数据到达时校验 image_msg(codec/w/h/channels/step/data)、depth_msg(w/h/data)
//     与 camera_info 来源和尺寸，坏帧一律拒绝并给出可读原因，不抛异常。
//   · codec=0 原始 BGR 与 codec=1 JPEG 码流统一解码为 BGR（stb_image 等价路径）。
//
// 本头仅依赖消息载荷、nlohmann/json 与仓库自带 stb_image，CPU 侧可独立单测。
// ==============================================================================
#pragma once

#include "net/topic_msgs.h"

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace robot_control {
namespace view_format {

/// 中央区单视图类型（与人工绑定及渲染通路一一对应）
enum class view_kind {
    scene3d = 0,
    depth = 1,
    rgb = 2,
    count = 3
};

inline const char* view_kind_name(view_kind k) {
    switch (k) {
        case view_kind::scene3d: return "3D";
        case view_kind::depth:   return "Depth";
        case view_kind::rgb:     return "RGB";
        default:                 return "Unknown";
    }
}

inline bool parse_view_kind(const std::string& text, view_kind& out) {
    if (text == "3D" || text == "3d" || text == "scene3d" || text == "Scene3D") {
        out = view_kind::scene3d;
        return true;
    }
    if (text == "depth" || text == "Depth") {
        out = view_kind::depth;
        return true;
    }
    if (text == "rgb" || text == "RGB" || text == "color" || text == "Color") {
        out = view_kind::rgb;
        return true;
    }
    return false;
}

/// 校验结果：ok=false 时 reason 为可直接弹窗显示的原因
struct format_check {
    bool ok = true;
    std::string reason;

    static format_check pass() { return format_check{true, std::string()}; }
    static format_check fail(std::string why) {
        return format_check{false, std::move(why)};
    }
    operator bool() const { return ok; }
};

/// 尺寸上限（防畸形头触发超大分配）
inline constexpr std::uint32_t kMaxImageWidth = 8192;
inline constexpr std::uint32_t kMaxImageHeight = 8192;
inline constexpr std::uint32_t kMaxDepthWidth = 4096;
inline constexpr std::uint32_t kMaxDepthHeight = 4096;

/// 绑定前：视图类型 vs 话题载荷类型
inline format_check validate_binding(view_kind kind, const std::string& payload_type,
                                     const std::string& topic) {
    if (topic.empty() || topic.front() != '/') {
        return format_check::fail("topic must be absolute (starts with /)");
    }
    switch (kind) {
        case view_kind::depth:
            if (payload_type != "depth_msg") {
                return format_check::fail("Depth view requires depth_msg, got " + payload_type);
            }
            return format_check::pass();
        case view_kind::rgb:
            if (payload_type != "image_msg") {
                return format_check::fail("RGB view requires image_msg, got " + payload_type);
            }
            return format_check::pass();
        case view_kind::scene3d:
            return format_check::fail("3D view does not bind camera streams");
        default:
            return format_check::fail("unknown view kind");
    }
}

/// image_msg 头与像素长度校验（codec=0 raw BGR / codec=1 JPEG）
inline format_check validate_image_message(const image_msg& m) {
    if (m.width == 0 || m.height == 0 ||
        m.width > kMaxImageWidth || m.height > kMaxImageHeight) {
        return format_check::fail("image_msg invalid dimensions " +
                                  std::to_string(m.width) + "x" +
                                  std::to_string(m.height));
    }
    if (m.channels != 3) {
        return format_check::fail("image_msg channels=" + std::to_string(m.channels) +
                                  " (RGB view requires 3)");
    }
    const std::uint64_t expect_step = static_cast<std::uint64_t>(m.width) * m.channels;
    if (m.step != expect_step) {
        return format_check::fail("image_msg step=" + std::to_string(m.step) +
                                  " != width*channels=" + std::to_string(expect_step));
    }
    if (m.codec == 0) {
        const std::uint64_t need = expect_step * m.height;
        if (m.data.size() != need) {
            return format_check::fail("image_msg raw data bytes=" +
                                      std::to_string(m.data.size()) +
                                      " != step*height=" + std::to_string(need));
        }
    } else if (m.codec == 1) {
        if (m.data.size() < 4 || m.data[0] != 0xFFu || m.data[1] != 0xD8u) {
            return format_check::fail("image_msg jpeg codec=1 missing SOI marker");
        }
        bool eoi = false;
        for (std::size_t i = 2; i + 1 < m.data.size(); ++i) {
            if (m.data[i] == 0xFFu && m.data[i + 1] == 0xD9u) { eoi = true; break; }
        }
        if (!eoi) {
            return format_check::fail("image_msg jpeg codec=1 missing EOI marker");
        }
    } else {
        return format_check::fail("image_msg unsupported codec=" +
                                  std::to_string(m.codec));
    }
    return format_check::pass();
}

/// depth_msg 宽高/数据长度/量程校验
inline format_check validate_depth_message(const depth_msg& m) {
    if (m.width == 0 || m.height == 0 ||
        m.width > kMaxDepthWidth || m.height > kMaxDepthHeight) {
        return format_check::fail("depth_msg invalid dimensions " +
                                  std::to_string(m.width) + "x" +
                                  std::to_string(m.height));
    }
    if (!(m.max_range > 0.0f) || !std::isfinite(m.max_range)) {
        return format_check::fail("depth_msg invalid max_range");
    }
    const std::uint64_t need = static_cast<std::uint64_t>(m.width) * m.height;
    if (m.data.size() != need) {
        return format_check::fail("depth_msg data.size=" +
                                  std::to_string(m.data.size()) +
                                  " != width*height=" + std::to_string(need));
    }
    for (float d : m.data) {
        if (!std::isfinite(d) || d < 0.0f) {
            return format_check::fail("depth_msg contains non-finite or negative sample");
        }
    }
    return format_check::pass();
}

/// camera_info 内参 JSON 结构校验
inline format_check validate_camera_info(const nlohmann::json& info) {
    if (!info.is_object()) return format_check::fail("camera_info is not an object");
    if (!info.contains("camera") || !info["camera"].is_string() ||
        info["camera"].get<std::string>().empty()) {
        return format_check::fail("camera_info missing camera source");
    }
    static const char* kPositiveNumbers[] = {"fx", "fy", "cx", "cy", "width", "height",
                                             "depth_width", "depth_height", "stride",
                                             "max_range"};
    for (const char* key : kPositiveNumbers) {
        if (!info.contains(key) || !info[key].is_number() ||
            !(info[key].get<double>() > 0.0)) {
            return format_check::fail(std::string("camera_info invalid field ") + key);
        }
    }
    if (!info.contains("depth_unit") || !info["depth_unit"].is_string() ||
        info["depth_unit"].get<std::string>() != "m") {
        return format_check::fail("camera_info depth_unit must be m");
    }
    return format_check::pass();
}

/// camera_info 来源（camera 字段）与人工绑定节点的期望来源比对
inline format_check match_camera_source(const nlohmann::json& info,
                                        const std::string& expected_camera) {
    if (expected_camera.empty()) return format_check::pass();
    std::string actual = info.value("camera", std::string());
    if (actual != expected_camera) {
        return format_check::fail("camera_info source=" + actual +
                                  " does not match bound camera=" + expected_camera);
    }
    return format_check::pass();
}

/// camera_info 彩色尺寸与 image_msg 比对
inline format_check match_camera_info_image(const nlohmann::json& info,
                                            const image_msg& m) {
    const format_check base = validate_camera_info(info);
    if (!base) return base;
    if (info.value("width", 0u) != m.width ||
        info.value("height", 0u) != m.height) {
        return format_check::fail("image_msg " + std::to_string(m.width) + "x" +
                                  std::to_string(m.height) +
                                  " != camera_info " +
                                  std::to_string(info.value("width", 0u)) + "x" +
                                  std::to_string(info.value("height", 0u)));
    }
    return format_check::pass();
}

/// camera_info 深度尺寸与 depth_msg 比对
inline format_check match_camera_info_depth(const nlohmann::json& info,
                                            const depth_msg& m) {
    const format_check base = validate_camera_info(info);
    if (!base) return base;
    if (info.value("depth_width", 0u) != m.width ||
        info.value("depth_height", 0u) != m.height) {
        return format_check::fail("depth_msg " + std::to_string(m.width) + "x" +
                                  std::to_string(m.height) +
                                  " != camera_info depth " +
                                  std::to_string(info.value("depth_width", 0u)) + "x" +
                                  std::to_string(info.value("depth_height", 0u)));
    }
    return format_check::pass();
}

/// 解码结果（BGR 3 通道，行主序，尺寸与 image_msg 头一致）
struct decoded_image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> bgr;
    format_check status;
    bool ok() const { return status.ok && !bgr.empty(); }
};

/// image_msg → BGR：codec=0 直接拷贝；codec=1 走 stb_image 解码（等价 cv::imdecode）
inline decoded_image decode_image_message(const image_msg& m) {
    decoded_image out;
    out.status = validate_image_message(m);
    if (!out.status) return out;
    out.width = static_cast<int>(m.width);
    out.height = static_cast<int>(m.height);
    const std::size_t bytes = static_cast<std::size_t>(out.width) * out.height * 3;
    if (m.codec == 0) {
        out.bgr = m.data;
        return out;
    }
    int w = 0, h = 0, ch = 0;
    unsigned char* px = stbi_load_from_memory(m.data.data(),
                                              static_cast<int>(m.data.size()),
                                              &w, &h, &ch, 3);
    if (!px) {
        out.status = format_check::fail(std::string("jpeg decode failed: ") +
                                        stbi_failure_reason());
        return out;
    }
    if (w != out.width || h != out.height) {
        stbi_image_free(px);
        out.status = format_check::fail("jpeg decoded " + std::to_string(w) + "x" +
                                        std::to_string(h) + " != header " +
                                        std::to_string(out.width) + "x" +
                                        std::to_string(out.height));
        return out;
    }
    out.bgr.assign(px, px + bytes);
    stbi_image_free(px);
    return out;
}

/// 深度归一化到 [0,1]（0 表示无效，保持伪彩可辨识）
inline std::vector<float> normalize_depth(const depth_msg& m) {
    std::vector<float> out;
    out.reserve(m.data.size());
    const float inv = m.max_range > 0.0f ? 1.0f / m.max_range : 0.0f;
    for (float d : m.data) {
        const float v = d * inv;
        out.push_back(v > 1.0f ? 1.0f : (v < 0.0f ? 0.0f : v));
    }
    return out;
}

} // namespace view_format
} // namespace robot_control

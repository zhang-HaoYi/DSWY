// ==============================================================================
// examples/Robot Control/src/app_config.h
// Robot Control 默认配置读取（T1：组播地址/端口 + 话题名 + UI 刷新率）
//
// 口径（方案 §4.10）：
//   · 配置文件 = exe 旁 config/robot_control.json（构建时 POST_BUILD 复制）
//   · 缺失字段用默认值；配置文件不存在**不报错**（全默认）并打一条日志
//   · 解析失败同样回退全默认并打日志（不抛异常）
//   · 默认值：组播 239.255.42.97:14550（与方案 §4.10 表一致）
//
// 读取用 mylib_parser（parser::json::json_value），文件 IO 用 mylib_file。
// ==============================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "file/file.hpp"                    // file::read_text
#include "file/path.hpp"                    // file::get_executable_path
#include "parser/json/json_value.h"         // parser::json::json_value

namespace robot_control {

namespace fs = std::filesystem;

/// 配置结构（全部字段带默认值 = 文件缺失时的生效值）
struct app_config {
    // ---- 组播（默认值即方案 §4.10 的默认）----
    std::string multicast_group = "239.255.42.97";
    std::uint16_t multicast_port = 14550;
    /**
     * 组播出口/入组接口（默认回环）：显式绑定，不依赖内核默认路由选路。
     * 本机同时有以太网与 WLAN 且 metric 相同时内核不保证选回环，组播会直接
     * 落到物理网卡进入局域网；TTL=1 只阻止跨路由转发，不阻止上局域网。
     * 配置键为 multicast.interface，缺失或为空时用默认回环。
     */
    std::string multicast_interface = "127.0.0.1";

    // ---- 话题名（§4.10 topics.*，T5 扩到全话题）----
    std::string topic_heartbeat = "/robot_control/heartbeat";
    std::string topic_ui_status = "/robot_control/ui_status";
    std::string topic_shutdown  = "/robot_control/shutdown";
    std::string topic_odom      = "/robot_control/odom";
    std::string topic_scan      = "/robot_control/scan";
    std::string topic_battery   = "/robot_control/battery";
    std::string topic_tf        = "/robot_control/tf";
    std::string topic_map       = "/robot_control/map";
    std::string topic_path      = "/robot_control/path";
    std::string topic_costmap   = "/robot_control/costmap";
    std::string topic_pointcloud = "/robot_control/pointcloud";
    std::string topic_depth     = "/robot_control/depth";
    std::string topic_home_point = "/robot_control/home_point";
    std::string topic_quick_cmd = "/robot_control/quick_cmd";
    std::string topic_hello     = "/robot_control/hello";
    // 相机图像话题（3 期 T3，D16）：stereo 与 realsense 各发一路彩色 image，
    // 话题名必须分别命名，避免两包同时在场时同名互相覆盖
    std::string topic_image_stereo = "/robot_control/image_stereo";
    std::string topic_image_realsense = "/robot_control/image_realsense";
    // 相机内参话题（3 期 T3）：stereo 与 realsense 各自 1Hz 周期发布同一话题名，
    // payload 带 camera 字段区分来源（两包不同时在场，与 depth/image 同口径）
    std::string topic_camera_info = "/robot_control/camera_info";

    // ---- 采样节拍（§4.4 性能预算落频；T5 新增，缺失用默认）----
    int sim_scan_hz = 10;          ///< scan ≤ 10 Hz（500 点/帧）
    int sim_cloud_hz = 5;          ///< 点云/深度 ≤ 5 Hz（单帧 ≤ 128 KB）
    int sim_odom_hz = 20;          ///< odom 小状态 JSON
    int sim_state_hz = 2;          ///< battery / tf 低频 JSON
    int sim_map_hz = 1;            ///< map / costmap / path 低频大宗

    // ---- UI / 日志 ----
    std::string fixed_frame = "map";
    int ui_refresh_hz = 30;
    std::string log_level = "info";

    /// 数据源：false = 真实订阅（默认，T5 闭环）；true = mock（一键切回，§4.9）
    bool use_mock = false;

    // ---- 状态（用于启动日志与检查点取证）----
    bool loaded = false;          // 是否成功从文件读到配置
    std::string source_path;      // 实际尝试的路径（UTF-8）
    std::string note;             // 人读说明（缺失/失败 → 说明为何用默认）
};

/// 从 exe 旁 config/robot_control.json 读取；任何失败都回退默认且不抛异常
inline app_config load_config() {
    app_config cfg;

    const fs::path exe_dir = file::get_executable_path().parent_path();
    const fs::path path = exe_dir / "config" / "robot_control.json";
    // C++20 下 path::u8string() 返回 std::u8string，窄化到 std::string 走字节搬运
    // （与 examples/云杼/模型预览/main.cpp 的 u8_to_narrow 同一口径）
    const std::u8string u8 = path.u8string();
    cfg.source_path.assign(u8.begin(), u8.end());

    // ① 文件不存在 → 全默认，不报错
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        cfg.note = "config/robot_control.json 不存在，使用默认组播 " +
                   cfg.multicast_group + ":" + std::to_string(cfg.multicast_port);
        return cfg;
    }

    // ② 读取失败 → 全默认
    auto text = file::read_text(path);
    if (!text) {
        cfg.note = "config/robot_control.json 读取失败（" + text.error_string() +
                   "），使用默认值";
        return cfg;
    }

    // ③ 解析失败（json_value::parse 抛异常）→ 捕获后全默认
    parser::json::json_value root;
    try {
        root = parser::json::json_value::parse(text.value());
    } catch (const std::exception& e) {
        cfg.note = std::string("config/robot_control.json 解析失败（") + e.what() +
                   "），使用默认值";
        return cfg;
    } catch (...) {
        cfg.note = "config/robot_control.json 解析失败（未知异常），使用默认值";
        return cfg;
    }
    if (!root.is_object()) {
        cfg.note = "config/robot_control.json 根非对象，使用默认值";
        return cfg;
    }

    // ④ 逐字段读取：缺失/类型错 → 保持该字段默认（不整体失败）
    bool any_field = false;

    const auto& mc = root["multicast"];
    if (mc.is_object()) {
        const auto& group = mc["group"];
        if (group.is_string() && !group.as_string().empty()) {
            cfg.multicast_group = group.as_string();
            any_field = true;
        }
        const auto& port = mc["port"];
        if (port.is_number()) {
            const int p = port.as_int();
            if (p > 0 && p <= 65535) {
                cfg.multicast_port = static_cast<std::uint16_t>(p);
                any_field = true;
            }
        }
        const auto& iface = mc["interface"];
        if (iface.is_string() && !iface.as_string().empty()) {
            cfg.multicast_interface = iface.as_string();
            any_field = true;
        }
    }

    const auto& topics = root["topics"];
    if (topics.is_object()) {
        // 表驱动：字段名 → 成员指针，缺失/类型错自动保持默认
        struct topic_entry { const char* key; std::string* dst; };
        const topic_entry entries[] = {
            {"heartbeat",  &cfg.topic_heartbeat},
            {"ui_status",  &cfg.topic_ui_status},
            {"shutdown",   &cfg.topic_shutdown},
            {"odom",       &cfg.topic_odom},
            {"scan",       &cfg.topic_scan},
            {"battery",    &cfg.topic_battery},
            {"tf",         &cfg.topic_tf},
            {"map",        &cfg.topic_map},
            {"path",       &cfg.topic_path},
            {"costmap",    &cfg.topic_costmap},
            {"pointcloud", &cfg.topic_pointcloud},
            {"depth",      &cfg.topic_depth},
            {"home_point", &cfg.topic_home_point},
            {"quick_cmd",  &cfg.topic_quick_cmd},
            {"hello",      &cfg.topic_hello},
            {"image_stereo",    &cfg.topic_image_stereo},
            {"image_realsense", &cfg.topic_image_realsense},
            {"camera_info",     &cfg.topic_camera_info},
        };
        for (const auto& e : entries) {
            const auto& v = topics[e.key];
            if (v.is_string() && !v.as_string().empty()) {
                *e.dst = v.as_string();
                any_field = true;
            }
        }
    }

    // 采样节拍（T5 新增；区间校验防配错把 CPU 打满）
    const auto& sim = root["sim"];
    if (sim.is_object()) {
        struct rate_entry { const char* key; int* dst; int lo; int hi; };
        const rate_entry rates[] = {
            {"scan_hz",  &cfg.sim_scan_hz,  1, 30},
            {"cloud_hz", &cfg.sim_cloud_hz, 1, 15},
            {"odom_hz",  &cfg.sim_odom_hz,  1, 100},
            {"state_hz", &cfg.sim_state_hz, 1, 20},
            {"map_hz",   &cfg.sim_map_hz,   1, 10},
        };
        for (const auto& e : rates) {
            const auto& v = sim[e.key];
            if (v.is_number()) {
                const int n = v.as_int();
                if (n >= e.lo && n <= e.hi) {
                    *e.dst = n;
                    any_field = true;
                }
            }
        }
        const auto& mock = sim["use_mock"];
        if (mock.is_boolean()) {
            cfg.use_mock = mock.as_bool();
            any_field = true;
        }
    }

    const auto& ff = root["fixed_frame"];
    if (ff.is_string() && !ff.as_string().empty()) {
        cfg.fixed_frame = ff.as_string();
        any_field = true;
    }

    const auto& ui = root["ui"];
    if (ui.is_object()) {
        const auto& hz = ui["refresh_hz"];
        if (hz.is_number()) {
            const int v = hz.as_int();
            if (v > 0 && v <= 1000) {
                cfg.ui_refresh_hz = v;
                any_field = true;
            }
        }
    }

    const auto& log = root["log"];
    if (log.is_object()) {
        const auto& lvl = log["level"];
        if (lvl.is_string() && !lvl.as_string().empty()) {
            cfg.log_level = lvl.as_string();
            any_field = true;
        }
    }

    cfg.loaded = true;
    cfg.note = any_field
        ? "已加载 config/robot_control.json"
        : "config/robot_control.json 无可用字段，按默认值运行";
    return cfg;
}

} // namespace robot_control

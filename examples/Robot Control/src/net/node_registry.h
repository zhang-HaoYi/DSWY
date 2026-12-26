// ==============================================================================
// examples/Robot Control/src/net/node_registry.h —— T5 节点清单汇集
//
// 职责：仿 ROS 的「主程序先知道有什么节点，再人工绑定视图与节点」：
//   · 静态清单：package_manager::list_package_names()（exe 旁 package/ 有效包）；
//   · 运行时发现：message::node::node_handle::discover_peers(0) 的组播公告；
//   · Master 在线节点：可选 HTTP 查询 127.0.0.1:11311 的 /node/list 与 /topic/list；
//   · 按节点名去重、推断相机来源（stereo / realsense）与候选话题，供 UI 展示与绑定。
//
// 默认不建立任何 image/depth 订阅；本类只做清单汇集，纯 CPU 可单测。
// ==============================================================================
#pragma once

// 网络模块（winsock2）必须先于 windows.h（package_manager.h 间接引入）引入
#include "network/core/multicast_discovery.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include "app_config.h"
#include "package_manager.h"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace robot_control {
namespace node_registry {

/// 已知节点条目（source: static / mcast / master / self）
struct known_node {
    std::string name;
    std::string source;
    std::string host;
    int port = 0;
    std::string endpoint;
    std::vector<std::string> subs;       ///< 组播公告中的订阅表
    std::vector<std::string> topics;     ///< 推断或 Master 上报的发布话题
    std::string camera;                  ///< stereo / realsense / 空
    std::int64_t last_seen_ms = 0;
};

/// 从节点名推断相机来源
inline std::string infer_camera(const std::string& name) {
    if (name.find("stereo") != std::string::npos) return "stereo";
    if (name.find("realsense") != std::string::npos) return "realsense";
    return std::string();
}

/// 从节点名与配置推断其可能发布的相机话题（用于 UI 候选与绑定前校验）
inline std::vector<std::string> infer_topics(const std::string& name,
                                             const app_config& cfg) {
    const std::string camera = infer_camera(name);
    std::vector<std::string> out;
    if (camera == "stereo") {
        out.push_back(cfg.topic_depth);
        out.push_back(cfg.topic_image_stereo);
        out.push_back(cfg.topic_camera_info);
    } else if (camera == "realsense") {
        out.push_back(cfg.topic_depth);
        out.push_back(cfg.topic_image_realsense);
        out.push_back(cfg.topic_camera_info);
    }
    if (name.find("sim_robot_node") != std::string::npos) {
        out.push_back(cfg.topic_scan);
        out.push_back(cfg.topic_pointcloud);
        out.push_back(cfg.topic_map);
        out.push_back(cfg.topic_costmap);
        out.push_back(cfg.topic_path);
        out.push_back(cfg.topic_odom);
        out.push_back(cfg.topic_battery);
        out.push_back(cfg.topic_tf);
    }
    return out;
}

/// 话题名 → 绑定前要求的载荷类型（配置内全部相机话题）
inline std::string payload_type_of_topic(const std::string& topic,
                                         const app_config& cfg) {
    if (topic == cfg.topic_depth) return "depth_msg";
    if (topic == cfg.topic_image_stereo || topic == cfg.topic_image_realsense) {
        return "image_msg";
    }
    return std::string();
}

/// 所有可供 RGB / 深度单视图绑定的候选话题（顺序固定，供 UI 下拉与轮选）
inline std::vector<std::string> camera_topic_options(const app_config& cfg) {
    return {cfg.topic_depth, cfg.topic_image_stereo, cfg.topic_image_realsense};
}

class registry {
public:
    /// 用静态包清单刷新（保留运行时发现的节点）
    void update_static(const std::vector<std::string>& package_names,
                       const app_config& cfg) {
        std::lock_guard<std::mutex> lock(mtx_);
        for (const auto& name : package_names) {
            if (name.empty() || name == self_name()) continue;
            known_node& n = find_or_create_locked(name, "static");
            if (n.camera.empty()) n.camera = infer_camera(name);
            if (n.topics.empty()) n.topics = infer_topics(name, cfg);
        }
    }

    /// 用组播发现的 peers 刷新（保留静态包清单）
    void update_discovered(const std::vector<network::discovery::discovered_node>& peers,
                           const app_config& cfg) {
        std::lock_guard<std::mutex> lock(mtx_);
        for (const auto& p : peers) {
            if (p.name.empty() || p.name == self_name()) continue;
            known_node& n = find_or_create_locked(p.name, "mcast");
            n.source = "mcast";
            n.host = p.host;
            n.port = p.port;
            n.endpoint = p.host + ":" + std::to_string(p.port);
            n.last_seen_ms = p.last_seen_ms;
            n.subs = p.subs;
            if (n.camera.empty()) n.camera = infer_camera(p.name);
            if (n.topics.empty()) n.topics = infer_topics(p.name, cfg);
        }
    }

    /// 用 Master 在线节点/主题刷新（可选；HTTP 不可达时静默跳过）
    void update_master(const std::vector<known_node>& master_nodes,
                       const app_config& cfg) {
        std::lock_guard<std::mutex> lock(mtx_);
        for (const auto& m : master_nodes) {
            if (m.name.empty() || m.name == self_name()) continue;
            known_node& n = find_or_create_locked(m.name, "master");
            n.source = "master";
            if (!m.endpoint.empty()) n.endpoint = m.endpoint;
            if (!m.topics.empty()) n.topics = m.topics;
            if (n.camera.empty()) n.camera = infer_camera(m.name);
            if (n.topics.empty()) n.topics = infer_topics(m.name, cfg);
        }
    }

    std::vector<known_node> nodes() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return nodes_;
    }

    bool known(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mtx_);
        for (const auto& n : nodes_) if (n.name == name) return true;
        return false;
    }

    known_node find(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mtx_);
        for (const auto& n : nodes_) if (n.name == name) return n;
        return known_node{};
    }

    std::string camera_of(const std::string& name) const {
        return find(name).camera;
    }

    /// UI 可显示的纯 ASCII 多行清单（静态 + 运行时发现）
    std::string text() const {
        std::lock_guard<std::mutex> lock(mtx_);
        std::string out;
        for (const auto& n : nodes_) {
            out += n.name + " (" + n.source + ")";
            if (!n.camera.empty()) out += " cam=" + n.camera;
            if (!n.endpoint.empty()) out += " @" + n.endpoint;
            if (!n.topics.empty()) {
                out += " pub=[";
                for (std::size_t i = 0; i < n.topics.size(); ++i) {
                    if (i) out += ",";
                    out += n.topics[i];
                }
                out += "]";
            }
            out += "\n";
        }
        return out;
    }

    std::size_t count() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return nodes_.size();
    }

    /// 查询 Master 在线节点（127.0.0.1:11311；不可达返回空，不抛异常）
    static std::vector<known_node> fetch_master_nodes(int port = 11311) {
        std::vector<known_node> out;
        try {
            httplib::Client cli("127.0.0.1", port);
            cli.set_connection_timeout(0, 150000);
            cli.set_read_timeout(0, 150000);
            auto res = cli.Get("/node/list");
            if (!res || res->status != 200) return out;
            const auto doc = nlohmann::json::parse(res->body);
            if (doc.is_object() && doc.contains("nodes") && doc["nodes"].is_array()) {
                for (const auto& item : doc["nodes"]) {
                    if (!item.is_object() || !item.contains("name")) continue;
                    known_node n;
                    n.name = item.value("name", std::string());
                    n.host = item.value("host", std::string("127.0.0.1"));
                    n.port = item.value("port", 0);
                    n.source = "master";
                    n.endpoint = n.host + ":" + std::to_string(n.port);
                    out.push_back(std::move(n));
                }
            }
            auto tres = cli.Get("/topic/list");
            if (tres && tres->status == 200) {
                const auto tdoc = nlohmann::json::parse(tres->body);
                if (tdoc.is_object() && tdoc.contains("topics") && tdoc["topics"].is_array()) {
                    for (const auto& item : tdoc["topics"]) {
                        if (!item.is_object()) continue;
                        const std::string topic = item.value("topic", std::string());
                        const std::string node = item.value("node_name", std::string());
                        if (topic.empty() || node.empty()) continue;
                        auto it = std::find_if(out.begin(), out.end(),
                            [&node](const known_node& n) { return n.name == node; });
                        if (it != out.end()) it->topics.push_back(topic);
                    }
                }
            }
        } catch (...) {
            return std::vector<known_node>{};
        }
        return out;
    }

    static const char* self_name() { return "robot_control_ui"; }

private:
    known_node& find_or_create_locked(const std::string& name, const char* source) {
        for (auto& n : nodes_) {
            if (n.name == name) return n;
        }
        known_node n;
        n.name = name;
        n.source = source;
        nodes_.push_back(std::move(n));
        return nodes_.back();
    }

    mutable std::mutex mtx_;
    std::vector<known_node> nodes_;
};

} // namespace node_registry
} // namespace robot_control

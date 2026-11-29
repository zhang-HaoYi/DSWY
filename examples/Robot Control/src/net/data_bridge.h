// ==============================================================================
// examples/Robot Control/src/net/data_bridge.h —— T5 数据链路闭环（订阅 → UI 快照）
//
// 职责（方案 §6 T5 改动意图）：
//   把 sim_robot_node / ext_node_demo 发布的话题**实时订阅回来**，回填到
//   src/ui/mock_data.h 与 src/view/view_data.h 的装配接口上 —— 两个 mock 文件
//   的装配代码零改动（这就是 §4.9 留的「一键切换点」）。
//
// 线程模型：
//   · 订阅回调跑在**传输层自己的线程**（组播接收线程 / HTTP 服务线程）；
//   · 回调只做「解析 + 加锁写最新快照」，绝不做 UI/GL 操作；
//   · 主线程每帧调 pump()，一次加锁把快照拷出来再回填 —— 无锁竞争面最小。
//
// 双轨选路（§4.4）：
//   · 二进制轨（mcast transport）：scan / pointcloud / depth / map / costmap / path
//   · JSON 轨（http transport）：odom / battery / tf / heartbeat / hello
//
// 数据源开关（§4.9 一键切回）：
//   `--mock` 命令行或 config 的 `sim.use_mock=true` → 本类不 attach，
//   mock_data/view_data 的取值保持原状，界面显示 MOCK 标记。
// ==============================================================================
#pragma once

// 网络模块（winsock2）必须先于 windows.h 引入
#include "message/node/node_handle.h"

#include "message/node/typed_payload.h"
#include "message/node/fragment_codec.h"
#include "message/node/udp_mcast_transport.h"   // 分片统计/组播加入状态取证

#include "app_config.h"
#include "net/data_source.h"
#include "net/topic_msgs.h"
#include "ros_log.h"
#include "ui/mock_data.h"                        // T5 回填目标（装配接口不变）

#include <UI/Window/render/view_scene_data.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace robot_control {

/// 订阅侧累计计数（检查点取证：证明数据真的从话题来了）
struct bridge_counters {
    std::uint64_t odom = 0;
    std::uint64_t battery = 0;
    std::uint64_t tf = 0;
    std::uint64_t heartbeat = 0;
    std::uint64_t hello = 0;
    std::uint64_t scan = 0;
    std::uint64_t pointcloud = 0;
    std::uint64_t depth = 0;
    std::uint64_t map = 0;
    std::uint64_t costmap = 0;
    std::uint64_t path = 0;
    std::uint64_t parse_failed = 0;

    std::string format() const {
        char b[384];
        std::snprintf(b, sizeof(b),
                      "rx odom=%llu battery=%llu tf=%llu hb=%llu hello=%llu "
                      "scan=%llu cloud=%llu depth=%llu map=%llu costmap=%llu "
                      "path=%llu parse_failed=%llu",
                      static_cast<unsigned long long>(odom),
                      static_cast<unsigned long long>(battery),
                      static_cast<unsigned long long>(tf),
                      static_cast<unsigned long long>(heartbeat),
                      static_cast<unsigned long long>(hello),
                      static_cast<unsigned long long>(scan),
                      static_cast<unsigned long long>(pointcloud),
                      static_cast<unsigned long long>(depth),
                      static_cast<unsigned long long>(map),
                      static_cast<unsigned long long>(costmap),
                      static_cast<unsigned long long>(path),
                      static_cast<unsigned long long>(parse_failed));
        return std::string(b);
    }
};

/**
 * @brief 话题 → UI 快照桥
 *
 * 生命周期：main 里构造 → attach()（订阅） → 每帧 pump() → detach()（反注册）。
 * attach 失败（组播端口被占等）不致命：日志说明后界面保持 mock 取值。
 */
class data_bridge {
public:
    data_bridge() = default;
    data_bridge(const data_bridge&) = delete;
    data_bridge& operator=(const data_bridge&) = delete;

    ~data_bridge() { detach(); }

    /**
     * @brief 建立全部订阅
     * @param node   已创建的节点（提供 qualify 与 http transport）
     * @param mcast  组播载荷 transport（可为 nullptr → 二进制轨不可用，只订阅 JSON）
     * @param cfg    配置（话题名 + 频率仅供日志）
     * @return 成功建立的订阅数
     */
    int attach(const std::shared_ptr<message::node::node_handle>& node,
               std::shared_ptr<message::node::transport> mcast,
               const app_config& cfg) {
        if (!node) return 0;
        node_ = node;
        mcast_ = std::move(mcast);
        cfg_ = cfg;
        int n = 0;

        // ---------------- JSON 轨（http transport，小状态）----------------
        odom_sub_ = node_->subscribe_typed<nlohmann::json>(
            cfg_.topic_odom, [this](const nlohmann::json& m) { on_odom(m); });
        if (odom_sub_.is_subscribed()) ++n;

        battery_sub_ = node_->subscribe_typed<nlohmann::json>(
            cfg_.topic_battery, [this](const nlohmann::json& m) { on_battery(m); });
        if (battery_sub_.is_subscribed()) ++n;

        tf_sub_ = node_->subscribe_typed<nlohmann::json>(
            cfg_.topic_tf, [this](const nlohmann::json& m) { on_tf(m); });
        if (tf_sub_.is_subscribed()) ++n;

        hb_sub_ = node_->subscribe_typed<nlohmann::json>(
            cfg_.topic_heartbeat, [this](const nlohmann::json& m) { on_heartbeat(m); });
        if (hb_sub_.is_subscribed()) ++n;

        // ext_node_demo 的示范话题：收到即打 [RX]（质量门 5 的取证点）
        hello_sub_ = node_->subscribe_typed<nlohmann::json>(
            cfg_.topic_hello, [this](const nlohmann::json& m) { on_hello(m); });
        if (hello_sub_.is_subscribed()) ++n;

        // ---------------- 二进制轨（mcast transport，大数据）----------------
        if (mcast_) {
            scan_sub_ = node_->subscribe_typed<scan_msg>(
                cfg_.topic_scan, [this](const scan_msg& m) { on_scan(m); }, mcast_);
            if (scan_sub_.is_subscribed()) ++n;

            cloud_sub_ = node_->subscribe_typed<cloud_msg>(
                cfg_.topic_pointcloud, [this](const cloud_msg& m) { on_cloud(m); }, mcast_);
            if (cloud_sub_.is_subscribed()) ++n;

            depth_sub_ = node_->subscribe_typed<depth_msg>(
                cfg_.topic_depth, [this](const depth_msg& m) { on_depth(m); }, mcast_);
            if (depth_sub_.is_subscribed()) ++n;

            map_sub_ = node_->subscribe_typed<raster_msg>(
                cfg_.topic_map, [this](const raster_msg& m) { on_map(m); }, mcast_);
            if (map_sub_.is_subscribed()) ++n;

            costmap_sub_ = node_->subscribe_typed<raster_msg>(
                cfg_.topic_costmap, [this](const raster_msg& m) { on_costmap(m); }, mcast_);
            if (costmap_sub_.is_subscribed()) ++n;

            path_sub_ = node_->subscribe_typed<path_msg>(
                cfg_.topic_path, [this](const path_msg& m) { on_path(m); }, mcast_);
            if (path_sub_.is_subscribed()) ++n;
        }

        attached_ = (n > 0);
        data_source::set_real(attached_);
        return n;
    }

    /// 反注册全部订阅（幂等）
    void detach() {
        odom_sub_.unsubscribe();
        battery_sub_.unsubscribe();
        tf_sub_.unsubscribe();
        hb_sub_.unsubscribe();
        hello_sub_.unsubscribe();
        scan_sub_.unsubscribe();
        cloud_sub_.unsubscribe();
        depth_sub_.unsubscribe();
        map_sub_.unsubscribe();
        costmap_sub_.unsubscribe();
        path_sub_.unsubscribe();
        attached_ = false;
    }

    bool attached() const { return attached_; }

    /**
     * @brief 主线程每帧调用：把最新快照回填到 UI 数据
     *
     * @param data 中央 3D 视图的图层数据（scene_view::data()）
     * @return 本帧是否有任一新消息（供调用方决定是否重绘/打日志）
     */
    bool pump(ui::render::view_scene_data& data) {
        if (!attached_) return false;

        // ---------- 1. 顶部状态条 ----------
        {
            std::lock_guard<std::mutex> lock(mtx_);
            auto& st = mock::status_mut();
            if (snap_.has_battery) {
                st.battery_percent = snap_.battery_percent;
                char vb[32];
                std::snprintf(vb, sizeof(vb), "%.1fV", snap_.battery_voltage);
                st.voltage = vb;
            }
            if (snap_.has_odom) {
                st.state_text = snap_.state_text.empty() ? std::string("Online")
                                                        : snap_.state_text;
            }
        }

        // ---------- 2. 底部状态栏（§4.8 格式，真实位姿）----------
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (snap_.has_odom) {
                auto& b = mock::bar();
                b.frame = snap_.frame_;
                b.x = fmt5(snap_.robot_x);
                b.y = fmt5(snap_.robot_y);
                b.z = fmt5(0.0);
                b.w = fmt5(1.0);   // 平面机器人：四元数 (0,0,0,1) 的 w
            }
        }

        // ---------- 3. 3D 图层（二进制轨数据）----------
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            const std::uint64_t v = version_;
            if (v != last_pumped_version_) {
                last_pumped_version_ = v;
                changed = true;
            }
            if (snap_.has_map) {
                data.map.values = snap_.map_values;
                data.map.width = static_cast<int>(snap_.map_w);
                data.map.height = static_cast<int>(snap_.map_h);
                data.map.cell = snap_.map_cell;
                data.map.origin_x = snap_.map_origin_x;
                data.map.origin_y = snap_.map_origin_y;
                data.map.alpha = snap_.map_alpha;
            }
            if (snap_.has_costmap) {
                data.costmap.values = snap_.costmap_values;
                data.costmap.width = static_cast<int>(snap_.costmap_w);
                data.costmap.height = static_cast<int>(snap_.costmap_h);
                data.costmap.cell = snap_.costmap_cell;
                data.costmap.origin_x = snap_.costmap_origin_x;
                data.costmap.origin_y = snap_.costmap_origin_y;
                data.costmap.alpha = snap_.costmap_alpha;
            }
            if (snap_.has_path) {
                data.path.points.clear();
                data.path.points.reserve(snap_.path_xy.size() / 2);
                for (std::size_t i = 0; i + 1 < snap_.path_xy.size(); i += 2) {
                    data.path.points.push_back(
                        ui::render::vec3{snap_.path_xy[i], snap_.path_xy[i + 1], 0.0f});
                }
            }
            if (snap_.has_scan) {
                data.laser.points.clear();
                data.laser.points.reserve(snap_.scan_ranges.size());
                const double c = std::cos(snap_.robot_yaw);
                const double s = std::sin(snap_.robot_yaw);
                for (std::size_t i = 0; i < snap_.scan_ranges.size(); ++i) {
                    const double r = snap_.scan_ranges[i];
                    if (!(r > 0.05) || r > snap_.scan_range_max) continue;
                    const double a = snap_.scan_angle_min +
                                     static_cast<double>(i) * snap_.scan_angle_inc;
                    const double lx = r * std::cos(a);
                    const double ly = r * std::sin(a);
                    data.laser.points.push_back(ui::render::vec3{
                        static_cast<float>(snap_.robot_x + lx * c - ly * s),
                        static_cast<float>(snap_.robot_y + lx * s + ly * c), 0.08f});
                }
            }
            if (snap_.has_cloud) {
                data.cloud.points.clear();
                data.cloud.points.reserve(snap_.cloud_xyz.size() / 3);
                for (std::size_t i = 0; i + 2 < snap_.cloud_xyz.size(); i += 3) {
                    data.cloud.points.push_back(ui::render::vec3{
                        snap_.cloud_xyz[i], snap_.cloud_xyz[i + 1], snap_.cloud_xyz[i + 2]});
                }
            }
            if (snap_.has_depth) {
                data.depth.values.clear();
                data.depth.values.reserve(snap_.depth_data.size());
                const float inv = snap_.depth_max > 0.0f ? 1.0f / snap_.depth_max : 0.0f;
                for (float d : snap_.depth_data) {
                    data.depth.values.push_back(d * inv);
                }
                data.depth.width = static_cast<int>(snap_.depth_w);
                data.depth.height = static_cast<int>(snap_.depth_h);
                data.depth.cell = 0.03f;
                data.depth.origin_x = 2.4f;
                data.depth.origin_y = 1.5f;
                data.depth.alpha = 0.9f;
            }
            // TF / 机器人位姿
            if (snap_.has_odom) {
                data.robot.position.x = static_cast<float>(snap_.robot_x);
                data.robot.position.y = static_cast<float>(snap_.robot_y);
                data.robot.position.z = 0.0f;
                data.robot.yaw = static_cast<float>(snap_.robot_yaw);
            }
            if (snap_.has_home_from_node) {
                data.home.position.x = static_cast<float>(snap_.home_x);
                data.home.position.y = static_cast<float>(snap_.home_y);
                data.home.position.z = 0.0f;
                data.home.yaw = 0.0f;
                data.has_home = true;
            }
        }
        return changed;
    }

    bridge_counters counters() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return counters_;
    }

    /// 本桥的组播分片统计（发送侧不受影响；接收侧 drop_rate 供终端页显示）
    std::string fragment_stats_text() const {
        if (!mcast_) return std::string("mcast=off");
        auto* m = dynamic_cast<message::node::udp_mcast_transport*>(mcast_.get());
        if (!m) return std::string("mcast=unknown");
        std::string out = "group=" + m->get_group() + ":" +
                          std::to_string(m->get_port()) +
                          (m->joined() ? " joined=yes" : " joined=NO");
        if (!m->last_error().empty()) out += " err=" + m->last_error();
        for (const auto& s : m->stats().snapshot()) {
            if (s.rx_fragments == 0 && s.tx_fragments == 0) continue;
            out += "\n       " + s.format();
        }
        return out;
    }

private:
    // ---------------------------------------------------------------- 快照
    struct snapshot {
        // odom / battery / tf
        bool has_odom = false;
        double robot_x = 0.0, robot_y = 0.0, robot_yaw = 0.0;
        std::string frame_ = "map";
        std::string state_text;

        bool has_battery = false;
        int battery_percent = 0;
        double battery_voltage = 0.0;

        bool has_tf = false;

        bool has_home_from_node = false;
        double home_x = 0.0, home_y = 0.0;

        // scan
        bool has_scan = false;
        float scan_angle_min = -3.14159265f;
        float scan_angle_inc = 0.012566f;
        float scan_range_max = 12.0f;
        std::vector<float> scan_ranges;

        // pointcloud / depth
        bool has_cloud = false;
        std::vector<float> cloud_xyz;

        bool has_depth = false;
        std::uint32_t depth_w = 0, depth_h = 0;
        float depth_max = 4.5f;
        std::vector<float> depth_data;

        // map / costmap
        bool has_map = false;
        std::uint32_t map_w = 0, map_h = 0;
        float map_cell = 0.1f, map_origin_x = 0.0f, map_origin_y = 0.0f, map_alpha = 0.85f;
        std::vector<float> map_values;

        bool has_costmap = false;
        std::uint32_t costmap_w = 0, costmap_h = 0;
        float costmap_cell = 0.1f, costmap_origin_x = 0.0f, costmap_origin_y = 0.0f,
              costmap_alpha = 0.55f;
        std::vector<float> costmap_values;

        bool has_path = false;
        std::vector<float> path_xy;
    };

    // ---------------------------------------------------------------- 回调（传输层线程）
    void on_odom(const nlohmann::json& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.odom;
        if (!m.is_object()) { ++counters_.parse_failed; return; }
        snap_.robot_x = m.value("x", snap_.robot_x);
        snap_.robot_y = m.value("y", snap_.robot_y);
        snap_.robot_yaw = m.value("yaw", snap_.robot_yaw);
        snap_.frame_ = m.value("frame", std::string("map"));
        snap_.has_odom = true;
        snap_.state_text = m.value("state", std::string("Online"));
        ++version_;
    }

    void on_battery(const nlohmann::json& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.battery;
        if (!m.is_object()) { ++counters_.parse_failed; return; }
        snap_.battery_percent = m.value("percent", snap_.battery_percent);
        snap_.battery_voltage = m.value("voltage", snap_.battery_voltage);
        snap_.has_battery = true;
        ++version_;
    }

    void on_tf(const nlohmann::json& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.tf;
        (void)m;
        snap_.has_tf = true;
    }

    void on_heartbeat(const nlohmann::json& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.heartbeat;
        (void)m;
    }

    void on_hello(const nlohmann::json& m) {
        std::string who = "-";
        std::string text;
        if (m.is_object()) {
            who = m.value("node", std::string("-"));
            text = m.value("text", std::string());
        }
        {
            std::lock_guard<std::mutex> lock(mtx_);
            ++counters_.hello;
        }
        // 外部节点接入取证：收到即打 §4.10 格式的 [RX]
        log_rx(cfg_.topic_hello, who, m.dump());
        (void)text;
    }

    void on_scan(const scan_msg& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.scan;
        snap_.scan_angle_min = m.angle_min;
        snap_.scan_angle_inc = m.angle_increment;
        snap_.scan_range_max = m.range_max;
        snap_.scan_ranges = m.ranges;
        snap_.has_scan = true;
        ++version_;
    }

    void on_cloud(const cloud_msg& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.pointcloud;
        snap_.cloud_xyz = m.xyz;
        snap_.has_cloud = true;
        ++version_;
    }

    void on_depth(const depth_msg& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.depth;
        snap_.depth_w = m.width;
        snap_.depth_h = m.height;
        snap_.depth_max = m.max_range;
        snap_.depth_data = m.data;
        snap_.has_depth = true;
        ++version_;
    }

    void on_map(const raster_msg& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.map;
        snap_.map_w = m.width;
        snap_.map_h = m.height;
        snap_.map_cell = m.cell;
        snap_.map_origin_x = m.origin_x;
        snap_.map_origin_y = m.origin_y;
        snap_.map_alpha = m.alpha;
        snap_.map_values = m.values;
        snap_.has_map = true;
        ++version_;
    }

    void on_costmap(const raster_msg& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.costmap;
        snap_.costmap_w = m.width;
        snap_.costmap_h = m.height;
        snap_.costmap_cell = m.cell;
        snap_.costmap_origin_x = m.origin_x;
        snap_.costmap_origin_y = m.origin_y;
        snap_.costmap_alpha = m.alpha;
        snap_.costmap_values = m.values;
        snap_.has_costmap = true;
        ++version_;
    }

    void on_path(const path_msg& m) {
        std::lock_guard<std::mutex> lock(mtx_);
        ++counters_.path;
        snap_.path_xy = m.xy;
        snap_.has_path = true;
        ++version_;
    }

    static std::string fmt5(double v) {
        char b[48];
        std::snprintf(b, sizeof(b), "%.5f", v);
        return std::string(b);
    }

    std::shared_ptr<message::node::node_handle> node_;
    std::shared_ptr<message::node::transport> mcast_;
    app_config cfg_;
    std::atomic<bool> attached_{false};

    mutable std::mutex mtx_;
    snapshot snap_;
    bridge_counters counters_;
    std::uint64_t version_ = 0;
    std::uint64_t last_pumped_version_ = 0;

    message::node::typed_subscriber<nlohmann::json> odom_sub_;
    message::node::typed_subscriber<nlohmann::json> battery_sub_;
    message::node::typed_subscriber<nlohmann::json> tf_sub_;
    message::node::typed_subscriber<nlohmann::json> hb_sub_;
    message::node::typed_subscriber<nlohmann::json> hello_sub_;
    message::node::typed_subscriber<scan_msg> scan_sub_;
    message::node::typed_subscriber<cloud_msg> cloud_sub_;
    message::node::typed_subscriber<depth_msg> depth_sub_;
    message::node::typed_subscriber<raster_msg> map_sub_;
    message::node::typed_subscriber<raster_msg> costmap_sub_;
    message::node::typed_subscriber<path_msg> path_sub_;
};

} // namespace robot_control

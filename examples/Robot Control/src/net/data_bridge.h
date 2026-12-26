// ==============================================================================
// examples/Robot Control/src/net/data_bridge.h —— T5 数据链路闭环（订阅 → UI 快照）
//
// 职责（方案 §6 T5 改动意图）：
//   · 固定订阅仅保留与节点发现/状态/导航相关的 10 个话题（5 JSON + 5 二进制），
//     默认不订阅任何 image/depth 节点（仿 ROS 人工绑定口径）；
//   · 按视图（Depth / RGB）人工绑定节点与话题后动态 subscribe_typed（含 mcast），
//     解绑或切换时立即 unsubscribe 并置 alive 防回调残留；
//   · 绑定前与数据到达时做格式校验（视图类型、codec/w/h/channels/step、depth 数据
//     长度、camera_info 来源与尺寸），不匹配时入队待弹错误信息，由主线程
//     pump_popup_errors() 序列化后弹 popup_manager::show_info 报错并拒绝绑定/丢弃坏帧，不抛异常不崩进程；
//   · 主线程每帧调 pump()，一次加锁把状态快照拷出来再回填，无锁竞争面最小。
//
// 双轨选路（§4.4）：
//   · 二进制轨（mcast transport）：scan / pointcloud / map / costmap / path
//     + 动态绑定的 depth / image；
//   · JSON 轨（http transport）：odom / battery / tf / heartbeat / hello
//     + 动态绑定的 camera_info。
// ==============================================================================
#pragma once

// 网络模块（winsock2）必须先于 windows.h 引入
#include "message/node/node_handle.h"

#include "message/node/typed_payload.h"
#include "message/node/fragment_codec.h"
#include "message/node/udp_mcast_transport.h"   // 分片统计/组播加入状态取证

#include "app_config.h"
#include "net/data_source.h"
#include "net/node_registry.h"
#include "net/topic_msgs.h"
#include "ros_log.h"
#include "ui/mock_data.h"                        // T5 回填目标（装配接口不变）
#include "view/view_format.h"

#include <UI/Window/render/view_scene_data.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <deque>
#include <cmath>
#include <cstdint>
#include <functional>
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
    std::uint64_t rgb = 0;
    std::uint64_t camera_info = 0;
    std::uint64_t map = 0;
    std::uint64_t costmap = 0;
    std::uint64_t path = 0;
    std::uint64_t parse_failed = 0;
    std::uint64_t bind_ok = 0;
    std::uint64_t bind_rejected = 0;
    std::uint64_t frame_rejected = 0;

    std::string format() const {
        char b[512];
        std::snprintf(b, sizeof(b),
                      "rx odom=%llu battery=%llu tf=%llu hb=%llu hello=%llu "
                      "scan=%llu cloud=%llu depth=%llu rgb=%llu caminfo=%llu "
                      "map=%llu costmap=%llu path=%llu parse_failed=%llu "
                      "bind_ok=%llu bind_rejected=%llu frame_rejected=%llu",
                      static_cast<unsigned long long>(odom),
                      static_cast<unsigned long long>(battery),
                      static_cast<unsigned long long>(tf),
                      static_cast<unsigned long long>(heartbeat),
                      static_cast<unsigned long long>(hello),
                      static_cast<unsigned long long>(scan),
                      static_cast<unsigned long long>(pointcloud),
                      static_cast<unsigned long long>(depth),
                      static_cast<unsigned long long>(rgb),
                      static_cast<unsigned long long>(camera_info),
                      static_cast<unsigned long long>(map),
                      static_cast<unsigned long long>(costmap),
                      static_cast<unsigned long long>(path),
                      static_cast<unsigned long long>(parse_failed),
                      static_cast<unsigned long long>(bind_ok),
                      static_cast<unsigned long long>(bind_rejected),
                      static_cast<unsigned long long>(frame_rejected));
        return std::string(b);
    }
};

/// 动态绑定的深度帧快照（已按 max_range 归一化到 0..1）
struct depth_view_frame {
    bool valid = false;
    std::uint64_t seq = 0;
    int width = 0;
    int height = 0;
    float max_range = 4.5f;
    std::string node;
    std::string topic;
    std::vector<float> normalized;
};

/// 动态绑定的 RGB 帧快照（BGR 3 通道，行主序）
struct rgb_view_frame {
    bool valid = false;
    std::uint64_t seq = 0;
    int width = 0;
    int height = 0;
    std::uint32_t codec = 0;
    std::string node;
    std::string topic;
    std::vector<std::uint8_t> bgr;
};

/// 视图 ↔ 节点绑定描述
struct view_binding_info {
    bool bound = false;
    std::string node;
    std::string topic;
    std::string camera;
    std::string payload_type;
};

/**
 * @brief 话题 → UI 快照桥 + 按视图动态订阅
 *
 * 生命周期：main 里构造 → attach()（10 个固定订阅） → 人工 bind_view_stream()
 * → 每帧 pump()/frame() → unbind_view_stream()/detach()（反注册）。
 */
class data_bridge {
public:
    /// pending_errors_ 硬容量上限：传输线程异常洪泛时丢弃最旧条目，防无界增长。
    /// 512 高于既有 200 条并发压力用例的全部入队量，不破坏节流与回调计数口径。
    static constexpr std::size_t max_pending_errors = 512;

    /// 弹窗/错误回调：仅由主线程 pump_popup_errors() 调用，接到 popup_manager::show_info
    using format_error_callback = std::function<void(const std::string& title,
                                                     const std::string& message)>;

    data_bridge() = default;
    data_bridge(const data_bridge&) = delete;
    data_bridge& operator=(const data_bridge&) = delete;

    ~data_bridge() { detach(); }

    /// 固定订阅话题表（不含 image / depth；供测试与启动日志取证）
    static std::vector<std::string> default_subscription_topics(const app_config& cfg) {
        return {cfg.topic_odom, cfg.topic_battery, cfg.topic_tf,
                cfg.topic_heartbeat, cfg.topic_hello,
                cfg.topic_scan, cfg.topic_pointcloud,
                cfg.topic_map, cfg.topic_costmap, cfg.topic_path};
    }

    /**
     * @brief 建立固定订阅（无 image/depth）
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
        // 注意：depth / image 不在此默认订阅 —— 必须人工绑定视图与节点后才动态订阅。
        if (mcast_) {
            scan_sub_ = node_->subscribe_typed<scan_msg>(
                cfg_.topic_scan, [this](const scan_msg& m) { on_scan(m); }, mcast_);
            if (scan_sub_.is_subscribed()) ++n;

            cloud_sub_ = node_->subscribe_typed<cloud_msg>(
                cfg_.topic_pointcloud, [this](const cloud_msg& m) { on_cloud(m); }, mcast_);
            if (cloud_sub_.is_subscribed()) ++n;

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

    /// 反注册全部订阅（幂等，含动态视图订阅）
    void detach() {
        unbind_view_stream(view_format::view_kind::depth);
        unbind_view_stream(view_format::view_kind::rgb);
        odom_sub_.unsubscribe();
        battery_sub_.unsubscribe();
        tf_sub_.unsubscribe();
        hb_sub_.unsubscribe();
        hello_sub_.unsubscribe();
        scan_sub_.unsubscribe();
        cloud_sub_.unsubscribe();
        map_sub_.unsubscribe();
        costmap_sub_.unsubscribe();
        path_sub_.unsubscribe();
        attached_ = false;
    }

    bool attached() const { return attached_; }

    void set_format_error_callback(format_error_callback cb) {
        std::lock_guard<std::mutex> lock(mtx_);
        error_cb_ = std::move(cb);
    }

    /// 因超过 max_pending_errors 硬上限而丢弃的最旧条目累计计数（取证用）
    std::uint64_t dropped_error_count() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return errors_dropped_;
    }

    /// 主线程每帧调用：把传输线程入队的格式错误序列化到当前线程执行回调
    void pump_popup_errors() {
        std::deque<std::pair<std::string, std::string>> pending;
        format_error_callback cb;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            pending.swap(pending_errors_);
            cb = error_cb_;
        }
        if (!cb) return;
        for (const auto& e : pending) {
            try {
                cb(e.first, e.second);
            } catch (...) {
                // 弹窗控件异常不得穿透主线程
            }
        }
    }

    /// 弹窗限频窗口（默认 800ms 防刷屏；测试可设 0 以逐帧取证）
    void set_error_throttle_ms(int ms) {
        std::lock_guard<std::mutex> lock(mtx_);
        error_throttle_ms_ = ms > 0 ? ms : 0;
    }

    /**
     * @brief 人工绑定视图 ↔ 节点（绑定前校验，失败弹窗且保持原订阅不变）
     *
     * @param kind          深度或 RGB 视图（3D 视图不接受相机流绑定）
     * @param node_name     已知节点名（来自 node_registry）
     * @param topic         话题名（绝对路径）
     * @param payload_type  声明的载荷类型（depth_msg / image_msg；由调用方按话题推断，
     *                      允许测试注入不匹配类型以验证弹窗防护）
     * @param expected_camera 期望 camera_info 来源（stereo / realsense；空 = 不校验来源）
     * @return 绑定成功返回 true
     */
    bool bind_view_stream(view_format::view_kind kind,
                          const std::string& node_name,
                          const std::string& topic,
                          const std::string& payload_type,
                          const std::string& expected_camera = std::string()) {
        if (!node_ || !attached_) {
            emit_error("View bind rejected", "data_bridge not attached");
            return false;
        }
        const auto check = view_format::validate_binding(kind, payload_type, topic);
        if (!check) {
            {
                std::lock_guard<std::mutex> lock(mtx_);
                ++counters_.bind_rejected;
            }
            emit_error("View format mismatch",
                       "Bind " + std::string(view_format::view_kind_name(kind)) +
                       " view to " + node_name + " topic " + topic + ": " + check.reason);
            return false;
        }
        if (kind == view_format::view_kind::depth) {
            depth_view_sub_ = node_->subscribe_typed<depth_msg>(
                topic, [this](const depth_msg& m) { on_view_depth(m); }, mcast_);
            if (!depth_view_sub_.is_subscribed()) {
                {
                    std::lock_guard<std::mutex> lock(mtx_);
                    ++counters_.bind_rejected;
                }
                emit_error("View bind rejected",
                           "Cannot subscribe depth topic " + topic +
                           " (mcast binary transport unavailable?)");
                return false;
            }
        } else if (kind == view_format::view_kind::rgb) {
            rgb_view_sub_ = node_->subscribe_typed<image_msg>(
                topic, [this](const image_msg& m) { on_view_image(m); }, mcast_);
            if (!rgb_view_sub_.is_subscribed()) {
                {
                    std::lock_guard<std::mutex> lock(mtx_);
                    ++counters_.bind_rejected;
                }
                emit_error("View bind rejected",
                           "Cannot subscribe image topic " + topic +
                           " (mcast binary transport unavailable?)");
                return false;
            }
        } else {
            return false;
        }

        // camera_info 只在有视图绑定时动态订阅（JSON 轨走能收内参的 transport）
        ensure_camera_info_subscription();
        {
            std::lock_guard<std::mutex> lock(mtx_);
            auto& b = bindings_[static_cast<int>(kind)];
            b.bound = true;
            b.node = node_name;
            b.topic = topic;
            b.camera = expected_camera;
            b.payload_type = payload_type;
            ++counters_.bind_ok;
        }
        return true;
    }

    /// 解绑视图：立即 unsubscribe（alive=false 先置，避免回调残留），清空快照
    void unbind_view_stream(view_format::view_kind kind) {
        const int idx = static_cast<int>(kind);
        if (idx < 0 || idx >= static_cast<int>(view_format::view_kind::count)) return;
        if (kind == view_format::view_kind::depth) {
            depth_view_sub_.unsubscribe();
        } else if (kind == view_format::view_kind::rgb) {
            rgb_view_sub_.unsubscribe();
        }
        bool any_bound = false;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            bindings_[idx] = view_binding_info{};
            if (kind == view_format::view_kind::depth) depth_frame_ = depth_view_frame{};
            if (kind == view_format::view_kind::rgb) rgb_frame_ = rgb_view_frame{};
            any_bound = bindings_[static_cast<int>(view_format::view_kind::depth)].bound ||
                        bindings_[static_cast<int>(view_format::view_kind::rgb)].bound;
        }
        if (!any_bound) {
            camera_info_sub_.unsubscribe();
        }
    }

    view_binding_info binding(view_format::view_kind kind) const {
        const int idx = static_cast<int>(kind);
        if (idx < 0 || idx >= static_cast<int>(view_format::view_kind::count)) {
            return view_binding_info{};
        }
        std::lock_guard<std::mutex> lock(mtx_);
        return bindings_[idx];
    }

    /// 当前动态订阅数（含 camera_info；测试钉住绑定/解绑计数）
    int dynamic_subscription_count() const {
        int n = 0;
        if (depth_view_sub_.is_subscribed()) ++n;
        if (rgb_view_sub_.is_subscribed()) ++n;
        if (camera_info_sub_.is_subscribed()) ++n;
        return n;
    }

    std::vector<std::string> dynamic_subscription_topics() const {
        std::vector<std::string> out;
        if (depth_view_sub_.is_subscribed()) out.push_back(depth_view_sub_.get_topic());
        if (rgb_view_sub_.is_subscribed()) out.push_back(rgb_view_sub_.get_topic());
        if (camera_info_sub_.is_subscribed()) out.push_back(camera_info_sub_.get_topic());
        return out;
    }

    depth_view_frame depth_frame() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return depth_frame_;
    }
    rgb_view_frame rgb_frame() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return rgb_frame_;
    }

    /// 注入 camera_info（测试用，与订阅回调同口径）
    void on_view_camera_info(const nlohmann::json& m) {
        const auto check = view_format::validate_camera_info(m);
        {
            std::lock_guard<std::mutex> lock(mtx_);
            ++counters_.camera_info;
            if (!check) {
                ++counters_.frame_rejected;
                emit_error_locked("Camera info mismatch", check.reason);
            } else {
                camera_info_ = m;
                has_camera_info_ = true;
            }
        }
    }

    /**
     * @brief 主线程每帧调用：把最新快照回填到 UI 数据
     *
     * @param data 中央 3D 视图的图层数据（scene_view::data()）
     * @return 本帧是否有任一新消息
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

        // ---------- 3. 3D 图层（二进制轨数据；深度图不再平铺 3D）----------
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

        bool has_scan = false;
        float scan_angle_min = -3.14159265f;
        float scan_angle_inc = 0.012566f;
        float scan_range_max = 12.0f;
        std::vector<float> scan_ranges;

        bool has_cloud = false;
        std::vector<float> cloud_xyz;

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

    // ---------------------------------------------------------------- 错误弹窗（限频防刷屏）
    void emit_error(const std::string& title, const std::string& message) {
        std::lock_guard<std::mutex> lock(mtx_);
        emit_error_locked(title, message);
    }

    /// 调用方已持 mtx_ 时的限频错误入队版本（不在此线程触碰 UI）
    void emit_error_locked(const std::string& title, const std::string& message) {
        log_info("[bridge][format] " + title + ": " + message);
        if (!error_cb_) return;
        const auto now = std::chrono::steady_clock::now();
        if (now - last_error_at_ < std::chrono::milliseconds(error_throttle_ms_)) return;
        last_error_at_ = now;
        if (pending_errors_.size() >= max_pending_errors) {
            pending_errors_.pop_front();
            ++errors_dropped_;
            log_info("[bridge][format] pending_errors_ 达到硬上限 " +
                     std::to_string(max_pending_errors) +
                     "，丢弃最旧一条（累计丢弃 " +
                     std::to_string(errors_dropped_) + "）");
        }
        pending_errors_.emplace_back(title, message);
    }

    void ensure_camera_info_subscription() {
        if (camera_info_sub_.is_subscribed() || !node_) return;
        auto transport = mcast_ ? mcast_ : node_->get_mcast_transport();
        camera_info_sub_ = node_->subscribe_typed<nlohmann::json>(
            cfg_.topic_camera_info,
            [this](const nlohmann::json& m) { on_view_camera_info(m); },
            transport);
    }

    // ---------------------------------------------------------------- 固定回调（传输层线程）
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

    // ---------------------------------------------------------------- 动态视图回调（传输层线程）
    void on_view_depth(const depth_msg& m) {
        const auto b = binding(view_format::view_kind::depth);
        if (!b.bound) return;
        const auto check = view_format::validate_depth_message(m);
        if (!check) {
            std::lock_guard<std::mutex> lock(mtx_);
            ++counters_.frame_rejected;
            emit_error_locked("Depth view format mismatch",
                              "topic=" + b.topic + " " + check.reason);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (has_camera_info_) {
                const auto cc = check_camera_info_for_locked(
                    view_format::view_kind::depth, camera_info_, &m, nullptr);
                if (!cc) {
                    ++counters_.frame_rejected;
                    emit_error_locked("Depth view format mismatch",
                                      "topic=" + b.topic + " " + cc.reason);
                    return;
                }
            }
            auto& f = depth_frame_;
            f.valid = true;
            f.seq = m.seq;
            f.width = static_cast<int>(m.width);
            f.height = static_cast<int>(m.height);
            f.max_range = m.max_range;
            f.node = b.node;
            f.topic = b.topic;
            f.normalized = view_format::normalize_depth(m);
            ++counters_.depth;
            ++version_;
        }
    }

    void on_view_image(const image_msg& m) {
        const auto b = binding(view_format::view_kind::rgb);
        if (!b.bound) return;
        auto check = view_format::validate_image_message(m);
        if (check) {
            const auto decoded = view_format::decode_image_message(m);
            check = decoded.status;
            if (check) {
                {
                    std::lock_guard<std::mutex> lock(mtx_);
                    if (has_camera_info_) {
                        const auto cc = check_camera_info_for_locked(
                            view_format::view_kind::rgb, camera_info_, nullptr, &m);
                        if (!cc) check = cc;
                    }
                }
                if (check) {
                    std::lock_guard<std::mutex> lock(mtx_);
                    auto& f = rgb_frame_;
                    f.valid = true;
                    f.seq = m.seq;
                    f.width = decoded.width;
                    f.height = decoded.height;
                    f.codec = m.codec;
                    f.node = b.node;
                    f.topic = b.topic;
                    f.bgr = decoded.bgr;
                    ++counters_.rgb;
                    ++version_;
                    return;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(mtx_);
            ++counters_.frame_rejected;
            emit_error_locked("RGB view format mismatch",
                              "topic=" + b.topic + " " + check.reason);
        }
    }

    /// 调用方已持 mtx_ 的 camera_info 比对版本（按当前入帧尺寸校验，首帧即拒绝不符）
    view_format::format_check check_camera_info_for_locked(view_format::view_kind kind,
                                                            const nlohmann::json& info,
                                                            const depth_msg* depth,
                                                            const image_msg* image) const {
        const auto& b = bindings_[static_cast<int>(kind)];
        const auto src = view_format::match_camera_source(info, b.camera);
        if (!src) return src;
        if (kind == view_format::view_kind::depth && depth) {
            return view_format::match_camera_info_depth(info, *depth);
        }
        if (kind == view_format::view_kind::rgb && image) {
            return view_format::match_camera_info_image(info, *image);
        }
        return view_format::format_check::pass();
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
    view_binding_info bindings_[static_cast<int>(view_format::view_kind::count)];
    depth_view_frame depth_frame_;
    rgb_view_frame rgb_frame_;
    nlohmann::json camera_info_;
    bool has_camera_info_ = false;
    format_error_callback error_cb_;
    std::deque<std::pair<std::string, std::string>> pending_errors_;
    std::uint64_t errors_dropped_ = 0;
    int error_throttle_ms_ = 800;
    std::chrono::steady_clock::time_point last_error_at_{};

    message::node::typed_subscriber<nlohmann::json> odom_sub_;
    message::node::typed_subscriber<nlohmann::json> battery_sub_;
    message::node::typed_subscriber<nlohmann::json> tf_sub_;
    message::node::typed_subscriber<nlohmann::json> hb_sub_;
    message::node::typed_subscriber<nlohmann::json> hello_sub_;
    message::node::typed_subscriber<scan_msg> scan_sub_;
    message::node::typed_subscriber<cloud_msg> cloud_sub_;
    message::node::typed_subscriber<raster_msg> map_sub_;
    message::node::typed_subscriber<raster_msg> costmap_sub_;
    message::node::typed_subscriber<path_msg> path_sub_;

    message::node::typed_subscriber<depth_msg> depth_view_sub_;
    message::node::typed_subscriber<image_msg> rgb_view_sub_;
    message::node::typed_subscriber<nlohmann::json> camera_info_sub_;
};

} // namespace robot_control

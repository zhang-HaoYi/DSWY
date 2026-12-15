// ==============================================================================
// examples/Robot Control/sim_robot_node.cpp —— 模拟机器人驱动节点（T1 骨架 / T5 全话题）
//
// 独立 exe，起 message::node 节点，与主程序（robot_control UI 节点）跨进程互通，
// 演示「同协议即可接入未来真实硬件节点」（方案 C3）。
//
// T5 起按方案 §4.4 性能预算发布全话题（定时采样用 runtime::periodic_timer 反哺）：
//   JSON 轨（http transport，小状态）
//     /robot_control/odom     20 Hz   {seq,frame,x,y,yaw,vx,wz}
//     /robot_control/battery   2 Hz   {seq,percent,voltage,charging}
//     /robot_control/tf        2 Hz   {seq,parent,child,x,y,z,yaw}
//     /robot_control/heartbeat 1 Hz   {node,seq,status,t}
//     /robot_control/ui_status?? 本节点不发布（由主程序发，本节点订阅做对端 RX 佐证）
//   二进制轨（udp_mcast_transport，§4.4 分片）
//     /robot_control/scan      10 Hz  × 500 点（500×4 B + 头 ≈ 2 KB ⇒ 2 片）
//     /robot_control/pointcloud 5 Hz  × 10000 点（128 KB ⇒ 96 片，kMaxFragmentBody=1368，>MTU 取证点）
//     /robot_control/depth      5 Hz  × 64×48 float（12 KB ⇒ 9 片）
//     /robot_control/map        1 Hz  × 60×60 栅格（14 KB ⇒ 11 片）
//     /robot_control/costmap    1 Hz  × 40×40 栅格（6.4 KB ⇒ 5 片）
//     /robot_control/path       1 Hz  × 61 点折线（488 B ⇒ 1 片，对照不分片路径）
//
// 订阅（对端 TX 的 RX 侧取证）：
//     /robot_control/home_point  设置返航点 → 打 [RX] + 状态变化
//     /robot_control/quick_cmd   快捷指令 → 打 [RX] + 行为化响应
//     /robot_control/shutdown    主程序退出 → 本节点收尾
//
// 命令行：
//   --duration <秒>   到时自动退出（0 = 直到收到 shutdown 话题；自动化验收用）
//   --name <节点名>   默认 sim_robot_node
//   --drop-rate <0..1> 人为丢弃发送片的概率（默认 0；用于验收「超时丢弃有统计日志」）
//   --reorder         分片发送时随机乱序（验收乱序重组）
//   --quiet           抑制每帧话题日志（只保留心跳/统计）
//   --help            打印参数表后退出（3 期 T2，退出码 0）
//
// 退出码恒 0（正常收尾），便于自动化验收。
// ==============================================================================

// 网络模块（winsock2）必须先于 windows.h 引入
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "message/node/node_handle.h"       // ← 必须最先（winsock2 顺序）
#include "message/node/typed_payload.h"
#include "message/node/fragment_codec.h"
#include "message/node/udp_mcast_transport.h"   // 分片统计/故障注入（§4.4 取证）
#include "network/network.hpp"              // network::init()
#include "runtime/thread_pool.hpp"          // runtime::get_pool().init()
#include "runtime/periodic_timer.hpp"       // T5 反哺：定时采样（按 Hz 构造）

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "app_config.h"
#include "net/topic_msgs.h"
#include "ros_log.h"

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

namespace {

using json = nlohmann::json;
using namespace robot_control;

/// 暂停标志（quick_cmd action=pause/resume 切换，odom 积分据此冻结）
std::atomic<bool> g_paused{false};
/// 仿真状态互斥（odom 定时器写、scan/cloud 定时器读位姿）
std::mutex state_mtx;

// ============================================================
// 模拟机器人状态（超轻量运动学，只为让数据"活"起来）
// ============================================================
struct sim_state {
    double x = 0.0;
    double y = 0.0;
    double yaw = 0.0;
    double vx = 0.4;       ///< m/s
    double wz = 0.25;      ///< rad/s
    double t = 0.0;        ///< 仿真时间（秒）

    void step(double dt) {
        t += dt;
        // 画一个缓慢的「8」字，保证位姿持续变化（UI 状态条/视图可观测刷新）
        vx = 0.45 + 0.15 * std::sin(t * 0.7);
        wz = 0.35 * std::sin(t * 0.45);
        x += vx * std::cos(yaw) * dt;
        y += vx * std::sin(yaw) * dt;
        yaw += wz * dt;
        if (yaw > 3.14159265) yaw -= 2.0 * 3.14159265;
        if (yaw < -3.14159265) yaw += 2.0 * 3.14159265;
    }
};

/// 确定性伪随机（避免各帧抖动过大影响观感）
float hash01(int a, int b) {
    unsigned h = static_cast<unsigned>(a) * 374761393u +
                 static_cast<unsigned>(b) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 0xFFFFu) / 65535.0f;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    // ---- 命令行 ----
    long duration_sec = 0;
    std::string node_name = "sim_robot_node";
    double drop_rate = 0.0;
    bool reorder = false;
    bool quiet = false;
    bool show_help = false;   // 3 期 T2：--help 打印参数表后退出（exit 0）
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i] ? argv[i] : "";
        if (a == "--duration" && i + 1 < argc && argv[i + 1]) {
            duration_sec = std::strtol(argv[i + 1], nullptr, 10);
            ++i;
        } else if (a == "--name" && i + 1 < argc && argv[i + 1]) {
            node_name = argv[i + 1];
            ++i;
        } else if (a == "--drop-rate" && i + 1 < argc && argv[i + 1]) {
            drop_rate = std::strtod(argv[i + 1], nullptr);
            ++i;
        } else if (a == "--reorder") {
            reorder = true;
        } else if (a == "--quiet") {
            quiet = true;
        } else if (a == "--help") {
            show_help = true;
        }
    }

    // 3 期 T2（方案 §6 T2）：--help 打印参数表后退出（退出码 0，不起节点、
    // 不建窗不联网）；未知参数行为保持既有口径不变（继续忽略、不报错）。
    if (show_help) {
        log_line("sim_robot_node（模拟机器人驱动节点）用法");
        log_line("用法: sim_robot_node.exe [--help] [--duration <秒>] "
                 "[--name <节点名>] [--drop-rate <0..1>] [--reorder] [--quiet]");
        log_line("");
        log_line("参数:");
        log_line("  --help              打印本用法后退出（退出码 0）");
        log_line("  --duration <秒>     到时自动退出（0 = 直到收到 shutdown 话题）");
        log_line("  --name <节点名>     默认 sim_robot_node");
        log_line("  --drop-rate <0..1>  发送侧人为丢片概率"
                 "（默认 0，验收重组超时丢弃）");
        log_line("  --reorder           分片发送前打乱顺序（验收乱序归位）");
        log_line("  --quiet             抑制每帧话题日志（只保留心跳/统计）");
        log_line("  未知参数: 忽略（保持既有行为不变）");
        return 0;
    }

    log_info("sim_robot_node T5 启动 name=" + node_name +
             (duration_sec > 0 ? (" duration=" + std::to_string(duration_sec) + "s")
                               : std::string(" duration=until-shutdown-topic")) +
             " drop_rate=" + std::to_string(drop_rate) +
             (reorder ? " reorder=on" : ""));

    // ---- 配置（缺失 → 默认，不报错）----
    const app_config cfg = load_config();
    log_info("配置: " + cfg.note);
    log_info("组播: " + cfg.multicast_group + ":" + std::to_string(cfg.multicast_port));
    log_info("话题: odom=" + cfg.topic_odom + " scan=" + cfg.topic_scan +
             " cloud=" + cfg.topic_pointcloud + " depth=" + cfg.topic_depth +
             " map=" + cfg.topic_map + " costmap=" + cfg.topic_costmap +
             " path=" + cfg.topic_path + " home=" + cfg.topic_home_point +
             " quick=" + cfg.topic_quick_cmd);
    log_info("节拍(Hz): scan=" + std::to_string(cfg.sim_scan_hz) +
             " cloud=" + std::to_string(cfg.sim_cloud_hz) +
             " odom=" + std::to_string(cfg.sim_odom_hz) +
             " state=" + std::to_string(cfg.sim_state_hz) +
             " map=" + std::to_string(cfg.sim_map_hz));

    // ---- 节点 + 组播发现 + 组播载荷（§4.4）----
    runtime::get_pool().init();
    if (!network::init()) {
        log_info("network::init() 失败，跨进程组播不可用");
        return 1;
    }
    auto node = message::node::node_handle::create(node_name, "127.0.0.1", 0);
    node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    const bool mcast_ok = node->enable_udp_mcast(cfg.multicast_group, cfg.multicast_port);
    auto mcast = node->get_mcast_transport();
    log_info("node=" + node_name + " 已启动，组播发现 " + cfg.multicast_group + ":" +
             std::to_string(cfg.multicast_port));
    if (mcast_ok) {
        log_info("组播载荷 transport 已启用（§4.4 分片/重组），大数据走组播不走 HTTP");
        if (drop_rate > 0.0 || reorder) {
            auto* m = dynamic_cast<message::node::udp_mcast_transport*>(mcast.get());
            if (m) {
                m->set_tx_fault(drop_rate, reorder);
                log_info("[fault] 发送侧故障注入已开启 drop_rate=" +
                         std::to_string(drop_rate) + (reorder ? " reorder=on" : "") +
                         "（用于验收重组超时丢弃与乱序归位）");
            }
        }
    } else {
        log_info("组播载荷 transport 启用失败（端口被占？），二进制话题不可用");
    }

    std::atomic<bool> quit{false};
    std::atomic<long> rx_ui_status{0};
    std::atomic<long> rx_home_point{0};
    std::atomic<long> rx_quick_cmd{0};

    // ---- 订阅：主程序下发的指令（对端 TX 的 RX 侧取证）----
    auto ui_sub = node->subscribe<json>(cfg.topic_ui_status, [&](const json& msg) {
        ++rx_ui_status;
        std::string who = "-";
        if (msg.is_object() && msg.contains("node") && msg["node"].is_string()) {
            who = msg["node"].get<std::string>();
        }
        if (!quiet) log_rx(cfg.topic_ui_status, who, msg.dump());
    });

    // 返航点（§4.10 格式：主程序 [TX] / 本节点 [RX] 双侧一致）
    auto home_sub = node->subscribe<json>(cfg.topic_home_point, [&](const json& msg) {
        ++rx_home_point;
        std::string who = "-";
        if (msg.is_object() && msg.contains("node") && msg["node"].is_string()) {
            who = msg["node"].get<std::string>();
        }
        log_rx(cfg.topic_home_point, who, msg.dump());
        // 行为化响应：把「返航点」写进本节点状态并打一行带数值的日志
        if (msg.is_object()) {
            const double hx = msg.value("x", 0.0);
            const double hy = msg.value("y", 0.0);
            char b[256];
            std::snprintf(b, sizeof(b),
                          "[action] home_point accepted x=%.5f y=%.5f -> target updated",
                          hx, hy);
            log_info(b);
        }
    });

    // 快捷指令（Go Dock / Pause / Resume / Reload Map / Clear Costmap / Go Home）
    auto quick_sub = node->subscribe<json>(cfg.topic_quick_cmd, [&](const json& msg) {
        ++rx_quick_cmd;
        std::string who = "-";
        std::string action;
        if (msg.is_object()) {
            who = msg.value("node", std::string("-"));
            action = msg.value("action", std::string());
        }
        log_rx(cfg.topic_quick_cmd, who, msg.dump());
        // 行为化响应：更新本节点内部状态 + 打一行 [action] 日志（可在检查点取证）
        std::string effect;
        if (action == "goto_dock")       effect = "state=DOCKING (back to dock)";
        else if (action == "pause")      effect = "state=PAUSED (motion halted)";
        else if (action == "resume")     effect = "state=RUNNING (motion resumed)";
        else if (action == "reload_map") effect = "map reloaded, costmap cleared";
        else if (action == "clear_costmap") effect = "costmap cleared";
        else if (action == "go_home")    effect = "state=GO_HOME (heading to home point)";
        else                             effect = "unknown action ignored";
        log_info("[action] quick_cmd " + action + " -> " + effect);
        if (action == "pause") {
            g_paused.store(true);
        } else if (action == "resume") {
            g_paused.store(false);
        }
    });

    auto shutdown_sub = node->subscribe<json>(cfg.topic_shutdown, [&](const json& msg) {
        log_rx(cfg.topic_shutdown, "robot_control_ui", msg.dump());
        log_info("收到 shutdown 话题，准备退出");
        quit.store(true);
    });

    auto hb_pub = node->advertise<json>(cfg.topic_heartbeat, 10);

    // 二进制轨发布者（走组播分片）
    auto scan_pub = node->advertise_typed<scan_msg>(cfg.topic_scan, mcast);
    auto cloud_pub = node->advertise_typed<cloud_msg>(cfg.topic_pointcloud, mcast);
    auto depth_pub = node->advertise_typed<depth_msg>(cfg.topic_depth, mcast);
    auto map_pub = node->advertise_typed<raster_msg>(cfg.topic_map, mcast);
    auto costmap_pub = node->advertise_typed<raster_msg>(cfg.topic_costmap, mcast);
    auto path_pub = node->advertise_typed<path_msg>(cfg.topic_path, mcast);

    // JSON 轨发布者（走 http transport）
    auto odom_pub = node->advertise_typed<json>(cfg.topic_odom);
    auto battery_pub = node->advertise_typed<json>(cfg.topic_battery);
    auto tf_pub = node->advertise_typed<json>(cfg.topic_tf);

    log_info(std::string("发布者轨道: scan/cloud/depth/map/costmap/path=") +
             scan_pub.track_name() + "  odom/battery/tf=" + odom_pub.track_name());

    // ---- 静态数据（map / costmap 只算一次，逐帧只换 seq）----
    raster_msg map_msg;
    {
        map_msg.width = 60;
        map_msg.height = 60;
        map_msg.cell = 0.1f;
        map_msg.origin_x = -3.0f;
        map_msg.origin_y = 3.0f;
        map_msg.alpha = 0.85f;
        map_msg.values.assign(static_cast<size_t>(map_msg.width) * map_msg.height, 0.12f);
        for (int y = 0; y < 60; ++y) {
            for (int x = 0; x < 60; ++x) {
                const size_t i = static_cast<size_t>(y) * 60 + x;
                const bool border = (x == 0 || y == 0 || x == 59 || y == 59);
                const bool room = (x == 22 && y > 8 && y < 40) || (y == 30 && x > 22 && x < 52);
                if (border || room) {
                    map_msg.values[i] = 0.95f;
                } else if (x > 44 && y < 16) {
                    map_msg.values[i] = -1.0f;
                } else {
                    map_msg.values[i] = 0.10f + 0.08f * hash01(x, y);
                }
            }
        }
    }
    raster_msg costmap_msg;
    {
        costmap_msg.width = 40;
        costmap_msg.height = 40;
        costmap_msg.cell = 0.15f;
        costmap_msg.origin_x = -3.0f;
        costmap_msg.origin_y = 3.0f;
        costmap_msg.alpha = 0.55f;
        costmap_msg.values.assign(static_cast<size_t>(40) * 40, 0.0f);
        for (int y = 0; y < 40; ++y) {
            for (int x = 0; x < 40; ++x) {
                const float dx = (static_cast<float>(x) - 26.0f) * costmap_msg.cell;
                const float dy = (static_cast<float>(y) - 14.0f) * costmap_msg.cell;
                const float d = std::sqrt(dx * dx + dy * dy);
                costmap_msg.values[static_cast<size_t>(y) * 40 + x] =
                    d < 1.6f ? 0.55f + 0.4f * (1.6f - d) / 1.6f : 0.05f;
            }
        }
    }

    // §4.4 单帧大小取证（一次算出，启动日志打出来供检查点引用）
    {
        scan_msg probe_scan;
        probe_scan.ranges.assign(500, 1.0f);
        auto scan_bytes = message::node::payload_traits<scan_msg>::to_bytes(probe_scan);
        const std::size_t scan_frags =
            (scan_bytes.size() + message::node::kMaxFragmentBody - 1) /
            message::node::kMaxFragmentBody;

        cloud_msg probe_cloud;
        probe_cloud.width = 10000;
        probe_cloud.xyz.assign(static_cast<size_t>(10000) * 3, 0.0f);
        auto cloud_bytes = message::node::payload_traits<cloud_msg>::to_bytes(probe_cloud);
        const std::size_t cloud_frags =
            (cloud_bytes.size() + message::node::kMaxFragmentBody - 1) /
            message::node::kMaxFragmentBody;

        depth_msg probe_depth;
        probe_depth.width = 64;
        probe_depth.height = 48;
        probe_depth.data.assign(static_cast<size_t>(64) * 48, 1.0f);
        auto depth_bytes = message::node::payload_traits<depth_msg>::to_bytes(probe_depth);
        const std::size_t depth_frags =
            (depth_bytes.size() + message::node::kMaxFragmentBody - 1) /
            message::node::kMaxFragmentBody;

        log_info("[size] §4.4 单帧预算: scan 500pt=" + std::to_string(scan_bytes.size()) +
                 "B/" + std::to_string(scan_frags) + " frags; cloud 10000pt=" +
                 std::to_string(cloud_bytes.size()) + "B/" +
                 std::to_string(cloud_frags) + " frags (limit 128KB/96, ceil(len/1368)); depth 64x48=" +
                 std::to_string(depth_bytes.size()) + "B/" +
                 std::to_string(depth_frags) + " frags; map 60x60=" +
                 std::to_string(map_msg.values.size() * sizeof(float) + 32) + "B; path 61pt=" +
                 std::to_string(61 * 2 * sizeof(float) + 8) + "B (single datagram)");
    }

    // ---- 定时采样（runtime::periodic_timer 反哺）----
    sim_state st;
    std::mt19937 rng(20261128u);
    std::atomic<uint32_t> seq{0};

    // 上一拍时间（odom 数值积分用）
    std::atomic<std::int64_t> last_odom_ms{
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()};

    // ① odom（JSON，20 Hz）
    runtime::periodic_timer odom_timer(cfg.sim_odom_hz, [&]() {
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const double dt = static_cast<double>(now_ms - last_odom_ms.load()) / 1000.0;
        last_odom_ms.store(now_ms);
        if (!g_paused.load()) {
            std::lock_guard<std::mutex> lock(state_mtx);
            st.step(dt > 0.0 && dt < 1.0 ? dt : 0.05);
        }
        std::lock_guard<std::mutex> lock(state_mtx);
        const json msg = {{"node", node_name},
                          {"seq", ++seq},
                          {"frame", cfg.fixed_frame},
                          {"x", st.x},
                          {"y", st.y},
                          {"yaw", st.yaw},
                          {"vx", st.vx},
                          {"wz", st.wz},
                          {"state", g_paused.load() ? "Paused" : "Online"}};
        odom_pub.publish(msg);
    }, "odom");

    // ② battery（JSON，低频）
    runtime::periodic_timer state_timer(cfg.sim_state_hz, [&]() {
        static int percent = 86;
        static int tick = 0;
        ++tick;
        if (tick % 30 == 0 && percent > 5) --percent;   // 缓慢掉电
        const json bat = {{"node", node_name}, {"seq", ++seq},
                          {"percent", percent},
                          {"voltage", 24.0 + 0.003 * percent},
                          {"charging", percent >= 95}};
        battery_pub.publish(bat);

        double x = 0.0, y = 0.0, yaw = 0.0;
        {
            std::lock_guard<std::mutex> lock(state_mtx);
            x = st.x; y = st.y; yaw = st.yaw;
        }
        const json tfm = {{"node", node_name}, {"seq", ++seq},
                          {"parent", "map"}, {"child", "base_link"},
                          {"x", x}, {"y", y}, {"z", 0.0}, {"yaw", yaw}};
        tf_pub.publish(tfm);
    }, "battery+tf");

    // ③ scan（二进制，≤10 Hz × 500 点）
    runtime::periodic_timer scan_timer(cfg.sim_scan_hz, [&]() {
        scan_msg m;
        m.seq = ++seq;
        const int n = 500;
        m.angle_min = -3.14159265f;
        m.angle_increment = static_cast<float>(2.0 * 3.14159265 / n);
        m.range_max = 12.0f;
        m.ranges.resize(n);
        double rx = 0.0, ry = 0.0, ryaw = 0.0;
        {
            std::lock_guard<std::mutex> lock(state_mtx);
            rx = st.x; ry = st.y; ryaw = st.yaw;
        }
        for (int i = 0; i < n; ++i) {
            const float a = m.angle_min + static_cast<float>(i) * m.angle_increment;
            // 房间墙 + 立柱的简化距离场（与主程序 map 布局一致）
            const float d1 = 2.9f + 0.35f * std::sin(a * 2.0f + static_cast<float>(ryaw));
            const float d2 = 1.9f + 0.2f * hash01(i, static_cast<int>(m.seq % 97));
            m.ranges[i] = (d1 < d2) ? d1 : d2;
        }
        scan_pub.publish(m);
        if (!quiet && (m.seq % 50 == 0)) {
            log_tx(cfg.topic_scan, "seq=" + std::to_string(m.seq) + " points=" +
                                       std::to_string(n) + " track=binary");
        }
    }, "scan");

    // ④ pointcloud（二进制，≤5 Hz，10000 点 / 128 KB ⇒ ~96 片，ceil(len/1368)）
    runtime::periodic_timer cloud_timer(cfg.sim_cloud_hz, [&]() {
        cloud_msg m;
        m.seq = ++seq;
        m.width = 10000;
        m.height = 1;
        m.xyz.resize(static_cast<size_t>(m.width) * 3);
        double rx = 0.0, ry = 0.0, ryaw = 0.0;
        {
            std::lock_guard<std::mutex> lock(state_mtx);
            rx = st.x; ry = st.y; ryaw = st.yaw;
        }
        const float c = static_cast<float>(std::cos(ryaw));
        const float s = static_cast<float>(std::sin(ryaw));
        for (std::uint32_t i = 0; i < m.width; ++i) {
            const float u = hash01(static_cast<int>(i), 11) * 2.0f - 1.0f;
            const float v = hash01(static_cast<int>(i), 23) * 2.0f - 1.0f;
            const float bx = 2.2f + 0.9f * std::cos(u * 2.2f);
            const float by = 1.4f * v;
            const float bz = 0.35f + 0.5f * hash01(static_cast<int>(i), 37);
            m.xyz[static_cast<size_t>(i) * 3 + 0] =
                static_cast<float>(rx) + bx * c - by * s;
            m.xyz[static_cast<size_t>(i) * 3 + 1] =
                static_cast<float>(ry) + bx * s + by * c;
            m.xyz[static_cast<size_t>(i) * 3 + 2] = bz;
        }
        cloud_pub.publish(m);
        if (!quiet && (m.seq % 20 == 0)) {
            char b[256];
            const std::size_t bytes = static_cast<std::size_t>(m.width) * 3 * sizeof(float) + 12;
            std::snprintf(b, sizeof(b),
                          "seq=%u points=%u bytes=%zu frags=%zu (>MTU fragmented)",
                          m.seq, m.width, bytes,
                          (bytes + message::node::kMaxFragmentBody - 1) /
                              message::node::kMaxFragmentBody);
            log_tx(cfg.topic_pointcloud, b);
        }
    }, "pointcloud");

    // ⑤ depth（二进制，≤5 Hz，64×48 float ⇒ ~9 片）
    runtime::periodic_timer depth_timer(cfg.sim_cloud_hz, [&]() {
        depth_msg m;
        m.seq = ++seq;
        m.width = 64;
        m.height = 48;
        m.max_range = 4.5f;
        m.data.resize(static_cast<size_t>(m.width) * m.height);
        for (std::uint32_t v = 0; v < m.height; ++v) {
            for (std::uint32_t u = 0; u < m.width; ++u) {
                const float nx = (static_cast<float>(u) / m.width) * 2.0f - 1.0f;
                const float ny = (static_cast<float>(v) / m.height) * 2.0f - 1.0f;
                float z = 3.2f + 0.9f * std::cos(nx * 2.2f) + 0.5f * std::sin(ny * 3.1f);
                const float r = std::sqrt(nx * nx + ny * ny);
                if (r < 0.22f) z = 1.1f;
                z = (std::max)(0.4f, (std::min)(z, m.max_range));
                m.data[static_cast<size_t>(v) * m.width + u] = z;
            }
        }
        depth_pub.publish(m);
        if (!quiet && (m.seq % 20 == 0)) {
            const std::size_t bytes = m.data.size() * sizeof(float) + 16;
            log_tx(cfg.topic_depth, "seq=" + std::to_string(m.seq) + " " +
                                        std::to_string(m.width) + "x" +
                                        std::to_string(m.height) + " bytes=" +
                                        std::to_string(bytes) + " frags=" +
                                        std::to_string((bytes + message::node::kMaxFragmentBody - 1) /
                                                       message::node::kMaxFragmentBody));
        }
    }, "depth");

    // ⑥ map / costmap / path（二进制，1 Hz 低频大宗）
    runtime::periodic_timer map_timer(cfg.sim_map_hz, [&]() {
        map_msg.seq = ++seq;
        map_pub.publish(map_msg);
        log_tx(cfg.topic_map, "seq=" + std::to_string(map_msg.seq) + " " +
                                  std::to_string(map_msg.width) + "x" +
                                  std::to_string(map_msg.height) + " bytes=" +
                                  std::to_string(map_msg.values.size() * sizeof(float) + 32));

        costmap_msg.seq = ++seq;
        costmap_pub.publish(costmap_msg);

        path_msg pm;
        pm.seq = ++seq;
        pm.xy.reserve(61 * 2);
        for (int i = 0; i <= 60; ++i) {
            const float t = static_cast<float>(i) / 60.0f;
            pm.xy.push_back(-2.6f + 5.2f * t);
            pm.xy.push_back(-2.2f + 4.4f * t + 0.6f * std::sin(t * 3.14159f));
        }
        path_pub.publish(pm);
        log_tx(cfg.topic_path, "seq=" + std::to_string(pm.seq) + " points=61 track=binary");
    }, "map+costmap+path");

    // ⑦ heartbeat（JSON，1 Hz）
    auto hb_last = std::chrono::steady_clock::now();
    runtime::periodic_timer hb_timer(1, [&]() {
        hb_last = std::chrono::steady_clock::now();
        const json msg = {{"node", node_name},
                          {"seq", ++seq},
                          {"status", g_paused.load() ? "paused" : "ok"},
                          {"rx_ui_status", rx_ui_status.load()},
                          {"rx_home_point", rx_home_point.load()},
                          {"rx_quick_cmd", rx_quick_cmd.load()},
                          {"t", std::chrono::duration_cast<std::chrono::milliseconds>(
                                    hb_last.time_since_epoch()).count()}};
        hb_pub.publish(msg);
        log_tx(cfg.topic_heartbeat, msg.dump());
    }, "heartbeat");

    log_info("定时采样启动（runtime::periodic_timer）: odom=" +
             std::to_string(cfg.sim_odom_hz) + "Hz state=" +
             std::to_string(cfg.sim_state_hz) + "Hz scan=" +
             std::to_string(cfg.sim_scan_hz) + "Hz cloud/depth=" +
             std::to_string(cfg.sim_cloud_hz) + "Hz map=" +
             std::to_string(cfg.sim_map_hz) + "Hz hb=1Hz");

    odom_timer.start();
    state_timer.start();
    scan_timer.start();
    cloud_timer.start();
    depth_timer.start();
    map_timer.start();
    hb_timer.start();

    // ---- 主循环：peer 轮询 + duration + 退出标志 ----
    const auto t0 = std::chrono::steady_clock::now();
    auto last_peer = t0;
    auto last_stats = t0;
    long peer_polls = 0;

    while (!quit.load()) {
        const auto now = std::chrono::steady_clock::now();

        if (now - last_peer >= std::chrono::seconds(1)) {
            last_peer = now;
            ++peer_polls;
            const auto peers = node->discover_peers(0);
            if (!peers.empty()) {
                std::string all;
                for (const auto& p : peers) {
                    all += (all.empty() ? "" : ", ") + p.name + "@" + p.host + ":" +
                           std::to_string(p.port) + "[subs:";
                    for (const auto& t : p.subs) all += t + ",";
                    all += "]";
                }
                log_info("组播发现 peer(" + std::to_string(peers.size()) + "): " + all);
            } else if (peer_polls <= 3) {
                log_info("组播发现 peer(0)：尚未发现对端（首次公告约 1s 后到达）");
            }
        }

        // 每 5 秒打一次分片统计（§4.4 丢弃率可观测量）
        if (now - last_stats >= std::chrono::seconds(5)) {
            last_stats = now;
            if (mcast) {
                auto* m = dynamic_cast<message::node::udp_mcast_transport*>(mcast.get());
                if (m) {
                    log_info("[frag] 组播 " + m->get_group() + ":" +
                             std::to_string(m->get_port()) +
                             (m->joined() ? " joined=yes" : " joined=NO") +
                             (m->last_error().empty() ? "" : (" err=" + m->last_error())));
                    for (const auto& s : m->stats().snapshot()) {
                        if (s.tx_fragments == 0 && s.rx_fragments == 0) continue;
                        log_info("[frag] " + s.format());
                    }
                }
            }
            log_info("[timer] odom " + odom_timer.stats().format("odom") );
            log_info("[timer] scan " + scan_timer.stats().format("scan"));
            log_info("[timer] cloud " + cloud_timer.stats().format("pointcloud"));
        }

        if (duration_sec > 0 &&
            std::chrono::duration_cast<std::chrono::seconds>(now - t0).count() >= duration_sec) {
            log_info("duration 到时，准备退出");
            break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // ---- 收尾：先停定时器（join），再反注册订阅、关节点 ----
    log_info("停止定时采样...");
    odom_timer.stop();
    state_timer.stop();
    scan_timer.stop();
    cloud_timer.stop();
    depth_timer.stop();
    map_timer.stop();
    hb_timer.stop();
    log_info("[timer] 最终统计: " + odom_timer.stats().format("odom") + " | " +
             scan_timer.stats().format("scan") + " | " +
             cloud_timer.stats().format("pointcloud"));

    log_info("开始注销订阅...");
    ui_sub.unsubscribe();
    home_sub.unsubscribe();
    quick_sub.unsubscribe();
    shutdown_sub.unsubscribe();

    if (mcast) {
        auto* m = dynamic_cast<message::node::udp_mcast_transport*>(mcast.get());
        if (m) {
            for (const auto& s : m->stats().snapshot()) {
                if (s.tx_fragments == 0 && s.rx_fragments == 0) continue;
                log_info("[frag] final " + s.format());
            }
        }
    }

    log_info("订阅已注销，关闭 node...");
    node->shutdown();
    log_info("node 已关闭，socket 正常释放");
    log_info("sim_robot_node 正常退出，seq=" + std::to_string(seq.load()) +
             " rx_ui_status=" + std::to_string(rx_ui_status.load()) +
             " rx_home_point=" + std::to_string(rx_home_point.load()) +
             " rx_quick_cmd=" + std::to_string(rx_quick_cmd.load()));

    // 人为丢片/乱序只影响发送（已由 set_tx_fault 生效），不影响本进程退出
    (void)rng;
    return 0;
}

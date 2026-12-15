// ==============================================================================
// examples/Robot Control/tools/ext_node_demo.cpp —— 外部第三方节点接入验收物
//
// 方案 C3 硬要求：外部节点接入必须有验收物。本文件是**独立 exe**，
// 只依赖 message（node_handle）+ parser（配置 JSON），**不依赖**
// ui / rhi / engine / SDL2 —— 证明第三方节点无需链接本程序任何 UI 侧模块，
// 只按同一组播协议即可挂上来。
//
// 行为（仿 ROS 外部节点）：
//   · 起 message::node 节点 ext_node_demo，启用与主程序相同的组播发现
//   · 订阅主程序的 /robot_control/odom（JSON 轨，证明双向收）+ 打 [RX]
//   · 每秒发布 /robot_control/hello（JSON 轨，主程序订阅并打 [RX]）
//   · 收到主程序 shutdown 话题则收尾；--duration <秒> 到时自动退出
//
// 验收口径（方案 T5 质量门第 5 条）：
//   主程序日志里出现 `[RX] topic=/robot_control/hello node=ext_node_demo payload=…`
//
// 命令行：
//   --duration <秒>   到时自动退出（0 = 直到收到 shutdown；自动化验收用）
//   --name <节点名>   默认 ext_node_demo
//   --interval <ms>   hello 发布间隔，默认 1000
//   --help            打印参数表后退出（3 期 T2，退出码 0）
//
// 注意：本文件也必须让 winsock2 先于 windows.h 引入（node_handle.h 内部保证）。
// ==============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "message/node/node_handle.h"    // ← 必须最先（winsock2 顺序）
#include "network/network.hpp"
#include "runtime/thread_pool.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include "app_config.h"      // 复用示例配置读取（只用到组播地址/端口/话题名）
#include "ros_log.h"

namespace {

using json = nlohmann::json;
using namespace robot_control;

std::mutex g_log_mtx;

void say(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_log_mtx);
    log_info(text);
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    long duration_sec = 0;
    std::string node_name = "ext_node_demo";
    long interval_ms = 1000;
    bool show_help = false;   // 3 期 T2：--help 打印参数表后退出（exit 0）
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i] ? argv[i] : "";
        if (a == "--duration" && i + 1 < argc && argv[i + 1]) {
            duration_sec = std::strtol(argv[++i], nullptr, 10);
        } else if (a == "--name" && i + 1 < argc && argv[i + 1]) {
            node_name = argv[++i];
        } else if (a == "--interval" && i + 1 < argc && argv[i + 1]) {
            interval_ms = std::strtol(argv[++i], nullptr, 10);
            if (interval_ms < 50) interval_ms = 50;
        } else if (a == "--help") {
            show_help = true;
        }
    }

    // 3 期 T2（方案 §6 T2）：--help 打印参数表后退出（退出码 0，不起节点、
    // 不建窗不联网）；未知参数行为保持既有口径不变（继续忽略、不报错）。
    if (show_help) {
        log_line("ext_node_demo（外部第三方节点接入验收物）用法");
        log_line("用法: ext_node_demo.exe [--help] [--duration <秒>] "
                 "[--name <节点名>] [--interval <ms>]");
        log_line("");
        log_line("参数:");
        log_line("  --help              打印本用法后退出（退出码 0）");
        log_line("  --duration <秒>     到时自动退出（0 = 直到收到 shutdown 话题）");
        log_line("  --name <节点名>     默认 ext_node_demo");
        log_line("  --interval <ms>     hello 发布间隔（默认 1000，下限 50）");
        log_line("  未知参数: 忽略（保持既有行为不变）");
        return 0;
    }

    say("ext_node_demo (third-party node acceptance object, C3) 启动 name=" + node_name +
        " interval=" + std::to_string(interval_ms) + "ms");
    say("依赖面: message::node + parser + network only (no ui/rhi/engine/SDL2)");

    const app_config cfg = load_config();
    say("配置: " + cfg.note);
    say("组播: " + cfg.multicast_group + ":" + std::to_string(cfg.multicast_port) +
        "  订阅 odom=" + cfg.topic_odom + "  发布 hello=" + cfg.topic_hello);

    runtime::get_pool().init();
    if (!network::init()) {
        say("network::init() 失败，跨进程组播不可用");
        return 1;
    }

    auto node = message::node::node_handle::create(node_name, "127.0.0.1", 0);
    node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    say("node=" + node_name + " 已启动，组播发现 " + cfg.multicast_group + ":" +
        std::to_string(cfg.multicast_port));

    std::atomic<bool> quit{false};
    std::atomic<long> rx_odom{0};
    std::atomic<long> rx_shutdown{0};

    // 订阅主程序侧话题（双向互通的 RX 侧证据）
    auto odom_sub = node->subscribe<json>(cfg.topic_odom, [&](const json& msg) {
        const long n = ++rx_odom;
        if (n == 1 || n % 20 == 0) {   // 限流：每 20 条打一行，避免刷屏
            log_rx(cfg.topic_odom, "sim_robot_node", msg.dump());
        }
    });

    auto shutdown_sub = node->subscribe<json>(cfg.topic_shutdown, [&](const json& msg) {
        ++rx_shutdown;
        log_rx(cfg.topic_shutdown, "robot_control_ui", msg.dump());
        say("收到 shutdown 话题，准备退出");
        quit.store(true);
    });

    // 发布 hello（主程序订阅并打 [RX] —— 质量门第 5 条的取证点）
    auto hello_pub = node->advertise<json>(cfg.topic_hello, 10);

    const auto t0 = std::chrono::steady_clock::now();
    auto last_hello = t0;
    long seq = 0;

    while (!quit.load()) {
        const auto now = std::chrono::steady_clock::now();

        if (now - last_hello >= std::chrono::milliseconds(interval_ms)) {
            last_hello = now;
            const json msg = {{"node", node_name},
                              {"seq", ++seq},
                              {"text", "hello from third-party node"},
                              {"rx_odom", rx_odom.load()},
                              {"t", std::chrono::duration_cast<std::chrono::milliseconds>(
                                        now.time_since_epoch()).count()}};
            hello_pub.publish(msg);
            log_tx(cfg.topic_hello, msg.dump());
        }

        if (duration_sec > 0 &&
            std::chrono::duration_cast<std::chrono::seconds>(now - t0).count() >= duration_sec) {
            say("duration 到时，准备退出");
            break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    say("开始注销订阅...");
    odom_sub.unsubscribe();
    shutdown_sub.unsubscribe();
    say("订阅已注销，关闭 node...");
    node->shutdown();
    say("node 已关闭，socket 正常释放");
    say("ext_node_demo 正常退出 seq=" + std::to_string(seq) +
        " rx_odom=" + std::to_string(rx_odom.load()) +
        " rx_shutdown=" + std::to_string(rx_shutdown.load()));
    return 0;
}

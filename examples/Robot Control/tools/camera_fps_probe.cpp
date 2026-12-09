// ==============================================================================
// examples/Robot Control/tools/camera_fps_probe.cpp —— 相机组播链路帧率取证探针
//
// 用途：独立 exe，供用户在真机上亲自运行，探查相机到组播链路中 image 与
//       depth 两路的实际收发帧率、同话题 seq 单调性与载荷字节数。只订阅、不发布、
//       不碰相机 SDK，不改动任何生产路径（相机节点、python 节点与协议本体）。
//
// 链路口径：相机节点经 UDP 组播发布 image_msg 与 depth_msg；本探针用单个
//       node_handle 建一个组播 transport，两路订阅共用它（与 python
//       node_main.py 及 C++ 侧订阅口径一致，不起多个节点）。回调只做原子
//       计数与最近 seq/字节数记录，不打印、不拷贝大图。
//
// seq 口径：相机节点的 seq 是全局计数，由 image/depth/cloud/camera_info 共用
//       同一个 ++seq，同话题相邻帧的 seq 跨度天然大于本话题帧数。故 seqOk
//       按本话题相邻帧是否重复或回退判定，不再用跨度等于帧数这一错误口径。
//
// 命令行：
//   --duration <秒>   到时自动收尾退出（0 = 持续运行，Ctrl+C 终止，默认 0）
//   --interval <秒>   统计打印间隔，默认 1.0，最小 0.1
//   --mcast-if <IP>   组播出口/入组接口，默认 127.0.0.1；跨机收流传物理网卡地址
//   --help            打印用法后退出（退出码 0）
//   未知参数忽略（与 ext_node_demo 一致）。
//
// 依赖面：message::node + parser + file + runtime + network；
//         不依赖 ui / rhi / engine / SDL2，不需要 OpenCV / realsense。
// ==============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "message/node/node_handle.h"    // 必须最先（winsock2 顺序）
#include "network/network.hpp"
#include "runtime/thread_pool.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "app_config.h"
#include "net/topic_msgs.h"
#include "ros_log.h"

namespace {

using namespace robot_control;

constexpr double kDefaultIntervalSec = 1.0;
constexpr double kMinIntervalSec = 0.1;
constexpr std::uint32_t kSeqUnset = 0xFFFFFFFFu;
constexpr std::uint32_t kSeqBackwardThreshold = 0x80000000u;
const char* const kDefaultMcastIf = "127.0.0.1";

/// 打印参数表；由 main 在 --help 时调用后以退出码 0 返回
void print_usage() {
    log_line("camera_fps_probe（相机组播链路帧率取证探针）用法");
    log_line("用法: camera_fps_probe.exe [--help] [--duration <秒>] "
             "[--interval <秒>] [--mcast-if <IP>]");
    log_line("");
    log_line("参数:");
    log_line("  --help            打印本用法后退出（退出码 0，不联网不起节点）");
    log_line("  --duration <秒>   到时自动收尾退出（0 = 持续运行，Ctrl+C 终止，默认 0）");
    log_line("  --interval <秒>   统计打印间隔（默认 1.0，最小 0.1）");
    log_line("  --mcast-if <IP>   组播出口/入组接口（默认 127.0.0.1；"
             "跨机收流传物理网卡地址，如 192.168.10.188）");
    log_line("  未知参数: 忽略（与 ext_node_demo 一致）");
    log_line("说明: 只订阅 image 与 depth 两路组播话题，统计实际帧率与同话题 seq 单调性；");
    log_line("      话题名与组播地址取自 exe 旁 config/robot_control.json。");
}

/// 计算 uint32 seq 的环绕安全增量
std::uint32_t seq_delta(std::uint32_t cur, std::uint32_t prev) {
    return cur - prev;
}

/// 同话题相邻帧 seq 单调性判定：首帧基线不判；重复（增量 0）或回退（增量进入高位）记为乱序
bool is_seq_out_of_order(std::uint32_t cur, std::uint32_t prev) {
    if (prev == kSeqUnset) {
        return false;
    }
    const std::uint32_t delta = seq_delta(cur, prev);
    return delta == 0u || delta >= kSeqBackwardThreshold;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    long duration_sec = 0;
    double interval_sec = kDefaultIntervalSec;
    std::string mcast_if = kDefaultMcastIf;
    bool show_help = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i] ? argv[i] : "";
        const bool has_next = (i + 1 < argc) && argv[i + 1] != nullptr;
        if (a == "--help") {
            show_help = true;
        } else if (has_next && a == "--duration") {
            duration_sec = std::strtol(argv[++i], nullptr, 10);
            if (duration_sec < 0) duration_sec = 0;
        } else if (has_next && a == "--interval") {
            interval_sec = std::strtod(argv[++i], nullptr);
            if (!std::isfinite(interval_sec)) interval_sec = kDefaultIntervalSec;
            if (interval_sec < kMinIntervalSec) interval_sec = kMinIntervalSec;
        } else if (has_next && a == "--mcast-if") {
            mcast_if = argv[++i];
        }
    }

    if (show_help) {
        print_usage();
        return 0;
    }

    const app_config cfg = load_config();
    log_line("camera_fps_probe 配置: group:port=" + cfg.multicast_group + ":" +
             std::to_string(cfg.multicast_port) + " iface=" + mcast_if);
    log_line("camera_fps_probe 订阅: image topic=" + cfg.topic_image_realsense +
             " depth topic=" + cfg.topic_depth);
    log_line("camera_fps_probe 参数: interval=" + std::to_string(interval_sec) +
             "s duration=" + std::to_string(duration_sec) +
             "s（0=持续运行，Ctrl+C 终止）");
    log_line("配置来源: " + cfg.note);

    runtime::get_pool().init();
    if (!network::init()) {
        log_line(now_stamp() + " [ERR] network::init() 失败，组播收流不可用");
        return 1;
    }

    auto node = message::node::node_handle::create("camera_fps_probe", "127.0.0.1", 0);
    if (!node->enable_udp_mcast(cfg.multicast_group, cfg.multicast_port, mcast_if)) {
        log_line(now_stamp() + " [ERR] enable_udp_mcast 失败（端口被占或 --mcast-if "
                 "无效？），无法收流");
        return 1;
    }
    auto mcast = node->get_mcast_transport();
    if (!mcast) {
        log_line(now_stamp() + " [ERR] get_mcast_transport() 为空，无法收流");
        return 1;
    }
    log_info("组播 transport 已启用，两路订阅共用（" + cfg.multicast_group + ":" +
             std::to_string(cfg.multicast_port) + "）");

    // 回调只做原子计数、同话题 seq 单调性判定与最近 seq/字节数记录，绝不打印或拷贝大图。
    // last_cb_seq_* 用 exchange 取旧值并原子前移，多线程回调下形成一致的全序；
    // 首帧基线为 kSeqUnset，不参与乱序判定。
    std::atomic<std::uint64_t> rx_image{0};
    std::atomic<std::uint64_t> rx_depth{0};
    std::atomic<std::uint32_t> last_seq_image{0};
    std::atomic<std::uint32_t> last_seq_depth{0};
    std::atomic<std::uint32_t> last_cb_seq_image{kSeqUnset};
    std::atomic<std::uint32_t> last_cb_seq_depth{kSeqUnset};
    std::atomic<std::uint64_t> out_of_order_image{0};
    std::atomic<std::uint64_t> out_of_order_depth{0};
    std::atomic<std::uint64_t> last_bytes_image{0};
    std::atomic<std::uint64_t> last_bytes_depth{0};

    auto image_sub = node->subscribe_typed<image_msg>(
        cfg.topic_image_realsense,
        [&](const image_msg& m) {
            ++rx_image;
            const std::uint32_t prev = last_cb_seq_image.exchange(
                m.seq, std::memory_order_relaxed);
            if (is_seq_out_of_order(m.seq, prev)) {
                ++out_of_order_image;
            }
            last_seq_image.store(m.seq, std::memory_order_relaxed);
            last_bytes_image.store(static_cast<std::uint64_t>(m.data.size()),
                                   std::memory_order_relaxed);
        },
        mcast);

    auto depth_sub = node->subscribe_typed<depth_msg>(
        cfg.topic_depth,
        [&](const depth_msg& m) {
            ++rx_depth;
            const std::uint32_t prev = last_cb_seq_depth.exchange(
                m.seq, std::memory_order_relaxed);
            if (is_seq_out_of_order(m.seq, prev)) {
                ++out_of_order_depth;
            }
            last_seq_depth.store(m.seq, std::memory_order_relaxed);
            last_bytes_depth.store(static_cast<std::uint64_t>(m.data.size()) *
                                       sizeof(float),
                                   std::memory_order_relaxed);
        },
        mcast);

    log_info("两路订阅已建立，开始统计（每 " + std::to_string(interval_sec) + " 秒一行）");

    const auto t0 = std::chrono::steady_clock::now();
    auto last_print = t0;
    std::uint64_t prev_image = 0;
    std::uint64_t prev_depth = 0;
    std::uint64_t prev_ooo_image = 0;
    std::uint64_t prev_ooo_depth = 0;
    std::uint32_t prev_print_seq_image = kSeqUnset;
    std::uint32_t prev_print_seq_depth = kSeqUnset;

    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const auto now = std::chrono::steady_clock::now();
        const double elapsed =
            std::chrono::duration<double>(now - t0).count();

        if (duration_sec > 0 && elapsed >= static_cast<double>(duration_sec)) {
            break;
        }

        const double since_print =
            std::chrono::duration<double>(now - last_print).count();
        if (since_print < interval_sec) {
            continue;
        }

        const std::uint64_t cur_image = rx_image.load();
        const std::uint64_t cur_depth = rx_depth.load();
        const std::uint32_t cur_seq_image = last_seq_image.load();
        const std::uint32_t cur_seq_depth = last_seq_depth.load();
        const std::uint64_t cur_ooo_image = out_of_order_image.load();
        const std::uint64_t cur_ooo_depth = out_of_order_depth.load();
        const std::uint64_t bytes_image = last_bytes_image.load();
        const std::uint64_t bytes_depth = last_bytes_depth.load();

        const std::uint64_t frames_image = cur_image - prev_image;
        const std::uint64_t frames_depth = cur_depth - prev_depth;
        // dSeq 仅保留作观测：相机全局 seq 被多话题共用，跨度大于本话题帧数属正常，
        // 不再作为丢帧判据。seqOk 改由本话题相邻帧单调性决定，即本周期乱序增量是否为 0；
        // 首周期无历史可判时增量为 0，输出 yes。
        const std::uint32_t dseq_image =
            (prev_print_seq_image == kSeqUnset)
                ? 0u
                : seq_delta(cur_seq_image, prev_print_seq_image);
        const std::uint32_t dseq_depth =
            (prev_print_seq_depth == kSeqUnset)
                ? 0u
                : seq_delta(cur_seq_depth, prev_print_seq_depth);
        const std::uint64_t ooo_delta_image = cur_ooo_image - prev_ooo_image;
        const std::uint64_t ooo_delta_depth = cur_ooo_depth - prev_ooo_depth;
        const bool seq_ok_image = (ooo_delta_image == 0);
        const bool seq_ok_depth = (ooo_delta_depth == 0);

        char buf[896];
        const int n = std::snprintf(
            buf, sizeof(buf),
            "[fps] t=%.1fs | image: fps=%.2f dFrames=%llu total=%llu seq=%u dSeq=%u "
            "ooo=%llu seqOk=%s bytes=%llu | depth: fps=%.2f dFrames=%llu total=%llu "
            "seq=%u dSeq=%u ooo=%llu seqOk=%s bytes=%llu",
            elapsed,
            static_cast<double>(frames_image) / since_print,
            static_cast<unsigned long long>(frames_image),
            static_cast<unsigned long long>(cur_image),
            cur_seq_image, dseq_image,
            static_cast<unsigned long long>(cur_ooo_image),
            seq_ok_image ? "yes" : "NO",
            static_cast<unsigned long long>(bytes_image),
            static_cast<double>(frames_depth) / since_print,
            static_cast<unsigned long long>(frames_depth),
            static_cast<unsigned long long>(cur_depth),
            cur_seq_depth, dseq_depth,
            static_cast<unsigned long long>(cur_ooo_depth),
            seq_ok_depth ? "yes" : "NO",
            static_cast<unsigned long long>(bytes_depth));
        if (n > 0) {
            log_line(std::string(buf, static_cast<std::size_t>(n)));
        }

        prev_image = cur_image;
        prev_depth = cur_depth;
        prev_ooo_image = cur_ooo_image;
        prev_ooo_depth = cur_ooo_depth;
        if (cur_image != 0) {
            prev_print_seq_image = cur_seq_image;
        }
        if (cur_depth != 0) {
            prev_print_seq_depth = cur_seq_depth;
        }
        last_print = now;
    }

    const auto end = std::chrono::steady_clock::now();
    const double total_sec = std::chrono::duration<double>(end - t0).count();
    image_sub.unsubscribe();
    depth_sub.unsubscribe();
    node->shutdown();

    log_line("camera_fps_probe 汇总: 运行 " +
             std::to_string(static_cast<long long>(total_sec + 0.5)) + " 秒，" +
             "image 累计 " + std::to_string(rx_image.load()) + " 帧，最近 seq=" +
             std::to_string(last_seq_image.load()) + "，乱序 " +
             std::to_string(out_of_order_image.load()) + " 次；depth 累计 " +
             std::to_string(rx_depth.load()) + " 帧，最近 seq=" +
             std::to_string(last_seq_depth.load()) + "，乱序 " +
             std::to_string(out_of_order_depth.load()) + " 次");
    log_info("两路订阅已注销，node 已关闭，正常退出");
    return 0;
}

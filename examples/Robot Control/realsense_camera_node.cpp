// ==============================================================================
// examples/Robot Control/realsense_camera_node.cpp —— RealSense 深度相机官方包（3 期 T3）
//
// 定位（方案 §6 T3 / D13 / D14 / D16）：
//   单个 exe，进程内起 3 个 message::node::node_handle（depth / cloud / rgb 三节点），
//   共享同一台 RealSense 相机 CV::RealSenseCamera 的一次采集，分发三路话题：
//     /robot_control/depth            米制深度图（depth_msg）
//     /robot_control/pointcloud       点云（cloud_msg，米制深度经 engine 反投影，
//                                      发布前光学系→机体系转轴：+X前/+Y左/+Z上）
//     /robot_control/image_realsense  彩色图（image_msg，原始 BGR 字节）
//   红外两路不发布（D16）；深度直出公制米（无效 0.0f，判据 z > 0），节点零换算。
//
// 零 SDK 泄漏（D13）：只 include CV/camera/realsense_camera.h，SDK 类型全在 PIMPL 之后，
//   本文件不需要任何 librealsense 的 include 路径或宏，只链 mylib_CV。
//
// init 失败语义（D14）：无设备 / SDK 缺失（降级 stub）/ 序列号或索引不存在 / 流协商失败
//   一律以非零退出码结束，交由 --run 的存活探测判失败并整条链 failfast 中止，
//   不降级常驻。设备不可读时先用 enumerate_realsense_devices 给出可读提示。
//
// 带宽防线（D11）：depth/cloud 默认 stride=8 降采样 + 10Hz 节流，image 默认 5Hz；
//   默认档位按 logs/run3_t3_*.log 实测丢弃率定档，口径记在 README §5.4。
//
// 退出码：0 正常收尾；1 设备/网络/标定断言失败。
// ==============================================================================

// 网络模块（winsock2）必须先于 windows.h 引入
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "message/node/node_handle.h"           // ← 必须最先（winsock2 顺序）
#include "message/node/typed_payload.h"
#include "message/node/fragment_codec.h"        // kMaxFragmentBody（单帧分片数取证）
#include "message/node/udp_mcast_transport.h"   // 组播载荷 transport 与分片统计

#include "network/network.hpp"                  // network::init()
#include "runtime/thread_pool.hpp"              // runtime::get_pool().init()
#include "runtime/periodic_timer.hpp"           // 定时发布（D11 节流）

#include "CV/camera/realsense_camera.h"         // PIMPL，零 SDK 泄漏（D13）
#include "engine/core/depth_backproject_cv.h"   // 米制深度 -> 点云（CV 内参重载）

#include <algorithm>   // std::find（序列号在枚举结果里定位）
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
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

// 话题常量 / 载荷类型 / 日志口径全部来自示例侧 src/（与 sim_robot_node 同取法）
using namespace robot_control;

namespace {

/// 命令行选项：全部带默认值，与 --help 打印的参数表逐项对应
struct node_options {
    int device = 0;                     ///< 设备索引（口径来自 enumerate 的返回顺序）
    std::string serial;                 ///< 非空则改用序列号重载（长期运行推荐）
    int fps = 30;                       ///< 帧率
    int stride = 8;                     ///< depth/cloud 降采样步长（1 = 全分辨率）
    double rate_hz = 10.0;              ///< depth/cloud 发布频率（D11 节流）
    double image_rate_hz = 5.0;         ///< 彩色 image 发布频率（D11 节流）
    float max_range = 8.0f;             ///< 超过该距离按无效 0.0f 处理（米）
    long duration_sec = 0;              ///< 到时自动退出（0 = 直到 shutdown 话题）
    bool quiet = false;                 ///< 抑制逐帧 TX/RX 日志
    bool show_help = false;             ///< 打印参数表后退出（退出码 0）
};

/// 打印参数表后由 main 退出（退出码 0，不起节点、不联网、不碰相机）
void print_usage() {
    log_line("realsense_camera_node（RealSense 深度相机官方包，3 期 T3）用法");
    log_line("用法: realsense_camera_node.exe [--help] [--device <索引>] "
             "[--serial <序列号>] [--fps <帧率>] [--stride <步长>]");
    log_line("      [--rate <Hz>] [--image-rate <Hz>] [--max-range <米>] "
             "[--duration <秒>] [--quiet]");
    log_line("");
    log_line("参数:");
    log_line("  --help                打印本用法后退出（退出码 0，不联网不起节点）");
    log_line("  --device <索引>       设备索引，默认 0（与 enumerate 返回顺序一致）");
    log_line("  --serial <序列号>     按序列号打开（与 --device 二选一，给了即优先；");
    log_line("                        索引随 USB 口与上下电顺序变化，序列号恒定）");
    log_line("  --fps <帧率>          帧率，默认 30");
    log_line("  --stride <步长>       depth/cloud 降采样步长，默认 8（1 = 全分辨率）");
    log_line("  --rate <Hz>           depth/cloud 发布频率，默认 10");
    log_line("  --image-rate <Hz>     彩色 image 发布频率，默认 5");
    log_line("  --max-range <米>      超过该距离按无效 0.0f 处理（与点云过滤同口径），默认 8.0");
    log_line("  --duration <秒>       到时自动退出（0 = 直到收到 shutdown 话题）");
    log_line("  --quiet               抑制逐帧 TX/RX 日志（保留周期统计）");
    log_line("  未知参数: 忽略（与 sim_robot_node 同口径）");
    log_line("深度口径: 库直出米（无效 0.0f，判据 z > 0），对齐彩色默认开，节点不做换算；");
    log_line("红外两路不发布；话题名见 exe 旁 config/robot_control.json 的 topics 段。");
}

/// 解析命令行；缺值的参数按未知参数忽略，不报错
void parse_args(int argc, char** argv, node_options& opt) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i] ? argv[i] : "";
        const bool has_next = (i + 1 < argc) && argv[i + 1] != nullptr;
        if (a == "--help") {
            opt.show_help = true;
        } else if (a == "--quiet") {
            opt.quiet = true;
        } else if (has_next && a == "--device") {
            opt.device = std::atoi(argv[++i]);
        } else if (has_next && a == "--serial") {
            opt.serial = argv[++i];
        } else if (has_next && a == "--fps") {
            opt.fps = std::atoi(argv[++i]);
        } else if (has_next && a == "--stride") {
            opt.stride = std::atoi(argv[++i]);
        } else if (has_next && a == "--rate") {
            opt.rate_hz = std::strtod(argv[++i], nullptr);
        } else if (has_next && a == "--image-rate") {
            opt.image_rate_hz = std::strtod(argv[++i], nullptr);
        } else if (has_next && a == "--max-range") {
            opt.max_range = std::strtof(argv[++i], nullptr);
        } else if (has_next && a == "--duration") {
            opt.duration_sec = std::strtol(argv[++i], nullptr, 10);
        }
    }
}

/// FNV-1a 32 位指纹：TX/RX 两侧对同一段字节求值，相等即证明载荷往返未被改动
std::uint32_t fnv1a32(const void* data, std::size_t n) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

std::string hex32(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "0x%08x", v);
    return std::string(b);
}

/// 近期发布帧指纹环：RX 侧按 seq + 指纹比对，命中即证明该帧就是刚发出去的那帧
class tx_fingerprint_ring {
public:
    void push(std::uint32_t seq, std::uint32_t hash) {
        std::lock_guard<std::mutex> lock(mtx_);
        buf_[head_ % buf_.size()] = {seq, hash};
        ++head_;
        if (count_ < buf_.size()) ++count_;
    }

    bool match(std::uint32_t seq, std::uint32_t hash) const {
        std::lock_guard<std::mutex> lock(mtx_);
        for (std::size_t i = 0; i < count_; ++i) {
            const auto& e = buf_[(head_ - count_ + i) % buf_.size()];
            if (e.first == seq && e.second == hash) return true;
        }
        return false;
    }

private:
    mutable std::mutex mtx_;
    std::array<std::pair<std::uint32_t, std::uint32_t>, 32> buf_{};
    std::size_t head_ = 0;
    std::size_t count_ = 0;
};

/// 按 stride 抽样降采样（行主序），无效与超量程像素写 0.0f ——
/// 抽样网格与 engine::core::backproject_depth 的 stride 循环同构，
/// 因此 depth 话题第 (r, c) 个像素恰对应点云里同一个 (u, v) 采样点
void downsample_depth(const cv::Mat& src, int stride, float max_range, cv::Mat& out) {
    const int cols = (src.cols + stride - 1) / stride;
    const int rows = (src.rows + stride - 1) / stride;
    out.create(rows, cols, CV_32FC1);
    for (int v = 0, r = 0; v < src.rows; v += stride, ++r) {
        const float* s = src.ptr<float>(v);
        float* d = out.ptr<float>(r);
        for (int u = 0, c = 0; u < src.cols; u += stride, ++c) {
            const float z = s[u];
            const bool good = std::isfinite(z) && z > 0.0f &&
                              !(max_range > 0.0f && z > max_range);
            d[c] = good ? z : 0.0f;
        }
    }
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    node_options opt;
    parse_args(argc, argv, opt);

    // --help：打印参数表后退出（退出码 0，不起节点、不联网、不碰相机）
    if (opt.show_help) {
        print_usage();
        return 0;
    }

    if (opt.stride < 1) opt.stride = 1;
    if (opt.rate_hz <= 0.0) opt.rate_hz = 1.0;
    if (opt.image_rate_hz <= 0.0) opt.image_rate_hz = 1.0;
    if (opt.max_range < 0.0f) opt.max_range = 0.0f;

    char banner[512];
    std::snprintf(banner, sizeof(banner),
                  "realsense_camera_node 启动 device=%d serial=%s fps=%d stride=%d "
                  "rate=%.1fHz image_rate=%.1fHz max_range=%.1fm duration=%lds",
                  opt.device, opt.serial.empty() ? "(未指定)" : opt.serial.c_str(),
                  opt.fps, opt.stride, opt.rate_hz, opt.image_rate_hz,
                  static_cast<double>(opt.max_range), opt.duration_sec);
    log_info(banner);

    // ---- 配置（缺失/解析失败 → 全默认，不报错）----
    const app_config cfg = load_config();
    log_info("配置: " + cfg.note);
    log_info("组播: " + cfg.multicast_group + ":" + std::to_string(cfg.multicast_port));
    log_info("话题: depth=" + cfg.topic_depth + " cloud=" + cfg.topic_pointcloud +
             " image=" + cfg.topic_image_realsense +
             " camera_info=" + cfg.topic_camera_info);

    // ---- 线程池：CameraBase::start 要求已初始化（thread::get_pool 是别名，同一实例）----
    runtime::get_pool().init();
    log_info("线程池已初始化 (runtime::get_pool().init())");

    // ---- 设备预检（D14：失败必须可读 + 非零退出，不降级常驻）----
    // 降级构建（未编入 realsense2 SDK）同样返回空列表，故空列表一条提示覆盖两种成因。
    const std::vector<std::string> serials = CV::enumerate_realsense_devices();
    {
        std::string list;
        for (std::size_t i = 0; i < serials.size(); ++i) {
            list += (i ? ", " : "") + std::string("[") + std::to_string(i) + "]" +
                    (serials[i].empty() ? "(无序列号)" : serials[i]);
        }
        char b[512];
        std::snprintf(b, sizeof(b),
                      "[enumerate] 可见 RealSense 设备 %zu 台: %s",
                      serials.size(), serials.empty() ? "(空)" : list.c_str());
        log_info(b);
    }
    if (serials.empty()) {
        log_line(now_stamp() +
                 " [ERR] 未发现任何 RealSense 设备：请确认 D435i 已插入 USB3 口且"
                 "驱动正常；若本构建未编入 realsense2 SDK（降级 stub）同样返回空列表");
        log_line(now_stamp() + " [ERR] 按 D14 以非零退出码结束，--run 整条链将 failfast 中止");
        return 1;
    }
    std::string use_serial;
    if (!opt.serial.empty()) {
        const auto it = std::find(serials.begin(), serials.end(), opt.serial);
        if (it == serials.end()) {
            log_line(now_stamp() + " [ERR] 序列号不存在: " + opt.serial +
                     "（可用上一行 [enumerate] 列表核对）");
            return 1;
        }
        use_serial = opt.serial;
        log_info("按序列号打开设备: " + use_serial);
    } else {
        if (opt.device < 0 || opt.device >= static_cast<int>(serials.size())) {
            char b[320];
            std::snprintf(b, sizeof(b),
                          "[ERR] 设备索引越界: --device %d（可见设备 %zu 台，"
                          "索引范围 0..%zu）",
                          opt.device, serials.size(),
                          serials.empty() ? 0 : serials.size() - 1);
            log_line(now_stamp() + " " + b);
            return 1;
        }
        use_serial = serials[static_cast<std::size_t>(opt.device)];
        log_info("按索引打开设备: --device " + std::to_string(opt.device) +
                 " -> 序列号 " + (use_serial.empty() ? "(无序列号信息)" : use_serial));
    }

    if (!network::init()) {
        log_line(now_stamp() + " [ERR] network::init() 失败，组播通道不可用");
        return 1;
    }

    // ---- 相机初始化（D13 PIMPL / D14 失败即非零退出）----
    CV::RealSenseCamera cam;
    const bool inited = use_serial.empty()
        ? cam.init(opt.device, opt.fps, false)
        : cam.init(use_serial, opt.fps, false);
    if (!inited) {
        log_line(now_stamp() +
                 " [ERR] RealSense init 失败（设备被占用 / 流协商失败 / SDK 降级）"
                 "——按 D14 以非零退出码结束，不降级常驻");
        return 1;
    }
    if (!cam.start()) {
        log_line(now_stamp() + " [ERR] 采集循环启动失败（线程池或初始化状态异常）");
        return 1;
    }

    // ---- 对齐语义（D16）：默认对齐到彩色，深度尺寸 = 彩色分辨率 ----
    log_info(std::string("align_to_color=") + (cam.align_to_color() ? "开" : "关") +
             "（默认开：深度与彩色逐像素配准，深度图尺寸 = 彩色分辨率）");
    if (cam.depth_unit() != CV::DepthUnit::meters) {
        log_line(now_stamp() +
                 " [ERR] depth_unit() 非 meters——按 D12/D16 拒发 depth/cloud 并非零退出");
        return 1;
    }
    log_info("[unit] 断言通过 depth_unit()==CV::DepthUnit::meters"
             "（库直出米，节点内不做换算，无效像素 0.0f 判据 z > 0）");

    // ---- 内参（D16：供 backproject_depth）----
    const CV::CameraIntrinsics color_k = cam.get_color_intrinsics();
    const CV::CameraIntrinsics depth_k = cam.get_depth_intrinsics();
    {
        char b[448];
        std::snprintf(b, sizeof(b),
                      "[intrinsics] color fx=%.2f fy=%.2f cx=%.2f cy=%.2f %dx%d | "
                      "depth fx=%.2f fy=%.2f cx=%.2f cy=%.2f %dx%d | align=%s",
                      static_cast<double>(color_k.fx), static_cast<double>(color_k.fy),
                      static_cast<double>(color_k.cx), static_cast<double>(color_k.cy),
                      color_k.width, color_k.height,
                      static_cast<double>(depth_k.fx), static_cast<double>(depth_k.fy),
                      static_cast<double>(depth_k.cx), static_cast<double>(depth_k.cy),
                      depth_k.width, depth_k.height,
                      cam.align_to_color() ? "开(两者应相等)" : "关(两者可不同)");
        log_info(b);
        if (!color_k.valid()) {
            log_line(now_stamp() + " [ERR] 彩色内参无效（fx/fy 或尺寸非正），无法反投影点云");
            return 1;
        }
    }

    // ---- camera_info 快照（3 期 T3）：1Hz 周期发布的内参，启动时一次性捕获 ----
    // 内参取彩色流实际值（与上方 [intrinsics] 日志同一来源 cam.get_color_intrinsics()）；
    // 深度已对齐彩色，depth 流几何 = 彩色尺寸，按 T3 口径 stride=1、align=true
    struct CameraInfoSnapshot {
        double fx;
        double fy;
        double cx;
        double cy;
        int width;
        int height;
        float max_range;
    };
    const CameraInfoSnapshot info_k{
        static_cast<double>(color_k.fx), static_cast<double>(color_k.fy),
        static_cast<double>(color_k.cx), static_cast<double>(color_k.cy),
        color_k.width, color_k.height, opt.max_range};

    // ---- 三节点（D2：单进程 3 个 node_handle 共享同一台相机）----
    auto depth_node = message::node::node_handle::create(
        "realsense_camera_node_depth", "127.0.0.1", 0);
    auto cloud_node = message::node::node_handle::create(
        "realsense_camera_node_cloud", "127.0.0.1", 0);
    auto rgb_node = message::node::node_handle::create(
        "realsense_camera_node_rgb", "127.0.0.1", 0);

    depth_node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    cloud_node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    rgb_node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    log_info("三节点已创建并加入组播发现: realsense_camera_node_depth / "
             "realsense_camera_node_cloud / realsense_camera_node_rgb");

    if (!depth_node->enable_udp_mcast(cfg.multicast_group, cfg.multicast_port)) {
        log_line(now_stamp() +
                 " [ERR] 组播载荷 transport 启用失败（端口被占？），三路话题不可用");
        return 1;
    }
    auto mcast = depth_node->get_mcast_transport();
    if (!mcast) {
        log_line(now_stamp() + " [ERR] get_mcast_transport() 为空，三路话题不可用");
        return 1;
    }
    log_info("组播载荷 transport 已启用（三路发布与 RX 探针共用）: " +
             cfg.multicast_group + ":" + std::to_string(cfg.multicast_port));

    // ---- 发布者（depth/cloud 走既有数据桥话题，image 走 T3 新增话题，红外不发）----
    auto depth_pub = depth_node->advertise_typed<depth_msg>(cfg.topic_depth, mcast);
    auto cloud_pub = cloud_node->advertise_typed<cloud_msg>(cfg.topic_pointcloud, mcast);
    auto image_pub = rgb_node->advertise_typed<image_msg>(cfg.topic_image_realsense, mcast);
    // camera_info（JSON 轨）：{topic,type,payload} 封装由 typed_publisher 生成，
    // 与二进制轨共用同一组播 transport；载荷为本节点的内参 JSON 对象
    auto camera_info_pub =
        depth_node->advertise_typed<nlohmann::json>(cfg.topic_camera_info, mcast);

    // ---- RX 探针（同进程三节点环形互订，给出三话题 RX 计数与载荷指纹比对）----
    // 图像话题没有 GUI 侧消费方（方案 §3: 不做 GUI 端 RGB 回填），故在本进程内
    // 用另一个 node_handle 订阅，走真实组播收包路径计数；depth/cloud 另有 rocore
    // 数据桥的跨进程 RX 计数互证（README §5.4）。
    tx_fingerprint_ring depth_ring;
    tx_fingerprint_ring cloud_ring;
    tx_fingerprint_ring image_ring;
    std::atomic<std::uint64_t> rx_depth{0};
    std::atomic<std::uint64_t> rx_cloud{0};
    std::atomic<std::uint64_t> rx_image{0};
    std::atomic<std::uint64_t> rx_match_depth{0};
    std::atomic<std::uint64_t> rx_match_cloud{0};
    std::atomic<std::uint64_t> rx_match_image{0};

    auto probe_image_sub = depth_node->subscribe_typed<image_msg>(
        cfg.topic_image_realsense,
        [&](const image_msg& m) {
            ++rx_image;
            const std::uint32_t h = fnv1a32(m.data.data(), m.data.size());
            const bool ok = image_ring.match(m.seq, h);
            if (ok) ++rx_match_image;
            if (!opt.quiet) {
                char b[320];
                std::snprintf(b, sizeof(b),
                              "{\"seq\":%u,\"w\":%u,\"h\":%u,\"ch\":%u,\"bytes\":%zu,"
                              "\"hash\":\"%s\",\"tx_match\":%s}",
                              m.seq, m.width, m.height, m.channels, m.data.size(),
                              hex32(h).c_str(), ok ? "true" : "false");
                log_rx(cfg.topic_image_realsense, "realsense_camera_node_rgb", b);
            }
        },
        mcast);

    auto probe_depth_sub = cloud_node->subscribe_typed<depth_msg>(
        cfg.topic_depth,
        [&](const depth_msg& m) {
            const std::uint64_t n = ++rx_depth;
            const std::uint32_t h = fnv1a32(m.data.data(), m.data.size() * sizeof(float));
            const bool ok = depth_ring.match(m.seq, h);
            if (ok) ++rx_match_depth;
            if (!opt.quiet && (m.seq % 10 == 0 || n <= 2)) {
                char b[320];
                std::snprintf(b, sizeof(b),
                              "{\"seq\":%u,\"w\":%u,\"h\":%u,\"unit\":\"m\","
                              "\"bytes\":%zu,\"hash\":\"%s\",\"tx_match\":%s}",
                              m.seq, m.width, m.height,
                              m.data.size() * sizeof(float), hex32(h).c_str(),
                              ok ? "true" : "false");
                log_rx(cfg.topic_depth, "realsense_camera_node_depth", b);
            }
        },
        mcast);

    auto probe_cloud_sub = rgb_node->subscribe_typed<cloud_msg>(
        cfg.topic_pointcloud,
        [&](const cloud_msg& m) {
            const std::uint64_t n = ++rx_cloud;
            const std::uint32_t h = fnv1a32(m.xyz.data(), m.xyz.size() * sizeof(float));
            const bool ok = cloud_ring.match(m.seq, h);
            if (ok) ++rx_match_cloud;
            if (!opt.quiet && (m.seq % 10 == 0 || n <= 2)) {
                char b[320];
                std::snprintf(b, sizeof(b),
                              "{\"seq\":%u,\"points\":%u,\"bytes\":%zu,"
                              "\"hash\":\"%s\",\"tx_match\":%s}",
                              m.seq, m.width, m.xyz.size() * sizeof(float),
                              hex32(h).c_str(), ok ? "true" : "false");
                log_rx(cfg.topic_pointcloud, "realsense_camera_node_cloud", b);
            }
        },
        mcast);

    // camera_info RX 探针：同进程互订走真实组播收包路径，给 1Hz 内参到达计数
    // 与字段取证（首 2 条全打，之后每 60 条抽一条，与 depth 探针抽样同口径）
    std::atomic<std::uint64_t> rx_camera_info{0};
    auto probe_info_sub = depth_node->subscribe_typed<nlohmann::json>(
        cfg.topic_camera_info,
        [&](const nlohmann::json& m) {
            const std::uint64_t n = ++rx_camera_info;
            if (n <= 2 || n % 60 == 0) {
                log_rx(cfg.topic_camera_info, "realsense_camera_node_depth",
                       m.dump());
            }
        },
        mcast);

    // shutdown 话题：主程序退出时本节点收尾（与 sim_robot_node 同口径）
    std::atomic<bool> quit{false};
    auto shutdown_sub = depth_node->subscribe<nlohmann::json>(
        cfg.topic_shutdown, [&](const nlohmann::json& msg) {
            log_rx(cfg.topic_shutdown, "robot_control_ui", msg.dump());
            log_info("收到 shutdown 话题，准备退出");
            quit.store(true);
        });

    log_info("RX 探针已就位: depth(由 cloud 节点订) / cloud(由 rgb 节点订) / "
             "image(由 depth 节点订)，均为同进程真实组播收包路径");

    // ---- 定时发布（D11 节流）----
    std::atomic<std::uint32_t> seq{0};
    std::atomic<std::uint64_t> tx_depth{0};
    std::atomic<std::uint64_t> tx_cloud{0};
    std::atomic<std::uint64_t> tx_image{0};
    std::atomic<std::uint64_t> skip_depth{0};
    std::atomic<std::uint64_t> skip_image{0};
    std::atomic<std::uint64_t> unit_reject{0};

    // 采集一次 -> 同一帧同时出 depth 与 cloud，保证「同帧」可比对
    runtime::periodic_timer dc_timer(opt.rate_hz, [&]() {
        cv::Mat depth_full;
        if (!cam.get_depth_image(depth_full) || depth_full.empty()) {
            ++skip_depth;
            return;
        }
        if (depth_full.type() != CV_32FC1) {
            log_line(now_stamp() + " [ERR] 深度图非 CV_32FC1，跳过本帧");
            ++skip_depth;
            return;
        }
        if (cam.depth_unit() != CV::DepthUnit::meters) {
            if (++unit_reject == 1) {
                log_line(now_stamp() +
                         " [ERR] depth_unit() 非 meters，停止发布 depth/cloud");
            }
            return;
        }

        // 内参：对齐开启时深度图落在彩色坐标系，用彩色内参反投影（尺寸按本帧深度图校正）
        CV::CameraIntrinsics k = color_k;
        k.width = depth_full.cols;
        k.height = depth_full.rows;

        // ---- depth 话题：按 stride 降采样，超量程按无效 0.0f（与点云同口径）----
        cv::Mat ds;
        downsample_depth(depth_full, opt.stride, opt.max_range, ds);

        depth_msg dm;
        dm.seq = ++seq;
        dm.width = static_cast<std::uint32_t>(ds.cols);
        dm.height = static_cast<std::uint32_t>(ds.rows);
        dm.max_range = opt.max_range;
        dm.data.assign(ds.ptr<float>(0),
                       ds.ptr<float>(0) + static_cast<std::size_t>(ds.total()));

        cv::Mat mask = ds > 0.0f;
        double z_min = 0.0, z_max = 0.0;
        cv::minMaxLoc(ds, &z_min, &z_max, nullptr, nullptr, mask);
        const int valid_px = cv::countNonZero(mask);

        // ---- cloud 话题：同一帧的全分辨率深度经 engine 反投影（stride 同参）----
        const std::vector<glm::vec3> pts = engine::core::backproject_depth(
            k, depth_full.ptr<float>(0), depth_full.total(), opt.max_range, opt.stride);

        cloud_msg cm;
        cm.seq = dm.seq;
        cm.width = static_cast<std::uint32_t>(pts.size());
        cm.height = 1;
        cm.xyz.resize(pts.size() * 3);
        for (std::size_t i = 0; i < pts.size(); ++i) {
            // 轴向变换（用户人工验收 m00055/m00057 缺陷修复）：backproject_depth 输出为
            // 光学系 (+X右/+Y下/+Z前)，而 cloud 话题契约=机体系/世界系 (+X前/+Y左/+Z上)
            // —— sim_robot_node.cpp:494-501 与 view_data.h:306-309 同口径，
            // data_bridge.h:281-284 原样渲染不做变换。发布前不转轴 ⇒ 光学 Z（前方距离）
            // 被当成世界 +Z（上），点云以原点为中心向上发散（m00055/m00057）。
            cm.xyz[i * 3 + 0] = pts[i].z;     // 光学前 → 机体系 +X 前
            cm.xyz[i * 3 + 1] = -pts[i].x;    // 光学右 → 机体系 -Y（+Y 为左）
            cm.xyz[i * 3 + 2] = -pts[i].y;    // 光学下 → 机体系 -Z（+Z 为上）
        }

        // 指纹环先入再发：RX 回调可能在 publish 返回前就到达
        depth_ring.push(dm.seq, fnv1a32(dm.data.data(), dm.data.size() * sizeof(float)));
        cloud_ring.push(cm.seq, fnv1a32(cm.xyz.data(), cm.xyz.size() * sizeof(float)));

        depth_pub.publish(dm);
        cloud_pub.publish(cm);
        const auto nd = ++tx_depth;
        ++tx_cloud;

        if (!opt.quiet) {
            const std::size_t dbytes = dm.data.size() * sizeof(float) + 20;
            const std::size_t cbytes = cm.xyz.size() * sizeof(float) + 12;
            char b[512];
            std::snprintf(b, sizeof(b),
                          "{\"seq\":%u,\"w\":%u,\"h\":%u,\"unit\":\"m\","
                          "\"z_min\":%.3f,\"z_max\":%.3f,\"valid\":%d,"
                          "\"bytes\":%zu,\"frags\":%zu}",
                          dm.seq, dm.width, dm.height, z_min, z_max, valid_px, dbytes,
                          (dbytes + message::node::kMaxFragmentBody - 1) /
                              message::node::kMaxFragmentBody);
            log_tx(cfg.topic_depth, b);
            std::snprintf(b, sizeof(b),
                          "{\"seq\":%u,\"points\":%u,\"bytes\":%zu,\"frags\":%zu}",
                          cm.seq, cm.width, cbytes,
                          (cbytes + message::node::kMaxFragmentBody - 1) /
                              message::node::kMaxFragmentBody);
            log_tx(cfg.topic_pointcloud, b);
        }

        // ---- 取证抽样（每 20 帧一次）：点云与同帧 depth + 彩色内参反投影一致 ----
        // 修正后口径：发布值=机体系 (z, -x, -y)（见上轴向变换），期望按同一变换由
        // 深度 + 彩色内参推出，逐点核对发布值；同时打印光学系原值供场景-坐标对照。
        if (nd % 20 == 0) {
            // 场景-坐标对照抽样：上/中/下三行的首个有效像素（对照“墙在前 x>0、桌面在下 z<0”）；
            // pts 索引=光栅顺序中有效像素的序号（与 backproject_depth 输出同构）。
            const int want[3] = {0, ds.rows / 2, ds.rows - 1};
            std::size_t pi = 0;
            int checked = 0;
            for (int r = 0; r < ds.rows && checked < 3 && pi < pts.size(); ++r) {
                const float* row = ds.ptr<float>(r);
                const bool is_want = (r == want[0] || r == want[1] || r == want[2]);
                bool first_valid = true;
                for (int c = 0; c < ds.cols && pi < pts.size(); ++c) {
                    const float z = row[c];
                    if (!(z > 0.0f)) continue;
                    if (first_valid) {
                        first_valid = false;
                        if (is_want) {
                            const auto& p = pts[pi];
                            const double u = static_cast<double>(c) * opt.stride;
                            const double v = static_cast<double>(r) * opt.stride;
                            const double ex = (u - k.cx) * z / k.fx;   // 光学系 x（右）
                            const double ey = (v - k.cy) * z / k.fy;   // 光学系 y（下）
                            const double bx = static_cast<double>(z);  // 期望机体系 x = 光学前
                            const double by = -ex;                     // 期望机体系 y = -光学右
                            const double bz = -ey;                     // 期望机体系 z = -光学下
                            const float* q = &cm.xyz[pi * 3];
                            const bool ok = std::fabs(q[0] - bx) < 1e-4 &&
                                            std::fabs(q[1] - by) < 1e-4 &&
                                            std::fabs(q[2] - bz) < 1e-4;
                            char b[512];
                            std::snprintf(b, sizeof(b),
                                          "[check] cloud 样本 i=%zu (u,v)=(%d,%d) "
                                          "光学=(%.4f,%.4f,%.4f) 发布xyz=(%.4f,%.4f,%.4f) "
                                          "期望机体系=(%.4f,%.4f,%.4f) %s "
                                          "| K %dx%d == depth %dx%d  intrinsics=color",
                                          pi, static_cast<int>(u), static_cast<int>(v),
                                          static_cast<double>(p.x), static_cast<double>(p.y),
                                          static_cast<double>(p.z),
                                          static_cast<double>(q[0]), static_cast<double>(q[1]),
                                          static_cast<double>(q[2]), bx, by, bz,
                                          ok ? "OK" : "MISMATCH",
                                          k.width, k.height, depth_full.cols, depth_full.rows);
                            log_line(now_stamp() + " " + b);
                            ++checked;
                        }
                    }
                    ++pi;
                }
            }
        }
    }, "depth+cloud");

    // 彩色 image：原始 BGR 字节，全分辨率发布（D11 靠降频，默认 5Hz）
    runtime::periodic_timer image_timer(opt.image_rate_hz, [&]() {
        cv::Mat color;
        if (!cam.get_color_image(color) || color.empty()) {
            ++skip_image;
            return;
        }
        if (!color.isContinuous()) color = color.clone();

        image_msg im;
        im.seq = ++seq;
        im.width = static_cast<std::uint32_t>(color.cols);
        im.height = static_cast<std::uint32_t>(color.rows);
        im.channels = static_cast<std::uint32_t>(color.channels());
        im.step = im.width * im.channels;
        im.data.resize(static_cast<std::size_t>(im.step) * im.height);
        for (std::uint32_t r = 0; r < im.height; ++r) {
            std::memcpy(im.data.data() + static_cast<std::size_t>(r) * im.step,
                        color.ptr(static_cast<int>(r)), im.step);
        }

        const std::uint32_t h = fnv1a32(im.data.data(), im.data.size());
        image_ring.push(im.seq, h);
        image_pub.publish(im);
        ++tx_image;

        if (!opt.quiet) {
            const std::size_t bytes = im.data.size() + 20;
            char b[320];
            std::snprintf(b, sizeof(b),
                          "{\"seq\":%u,\"w\":%u,\"h\":%u,\"ch\":%u,\"bytes\":%zu,"
                          "\"frags\":%zu,\"hash\":\"%s\"}",
                          im.seq, im.width, im.height, im.channels, bytes,
                          (bytes + message::node::kMaxFragmentBody - 1) /
                              message::node::kMaxFragmentBody,
                          hex32(h).c_str());
            log_tx(cfg.topic_image_realsense, b);
        }
    }, "image");

    // ---- camera_info 定时发布（3 期 T3）：启动后立即发一次，随后 1Hz 周期 ----
    auto publish_camera_info = [&]() {
        nlohmann::json payload;
        payload["camera"] = "realsense";
        payload["fx"] = info_k.fx;
        payload["fy"] = info_k.fy;
        payload["cx"] = info_k.cx;
        payload["cy"] = info_k.cy;
        payload["width"] = info_k.width;
        payload["height"] = info_k.height;
        payload["depth_width"] = info_k.width;
        payload["depth_height"] = info_k.height;
        payload["stride"] = 1;
        payload["align"] = true;
        payload["depth_unit"] = "m";
        payload["max_range"] = info_k.max_range;
        payload["stamp"] = static_cast<std::int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count());
        camera_info_pub.publish(payload);

        if (!opt.quiet) {
            char b[448];
            std::snprintf(b, sizeof(b),
                          "{\"camera\":\"realsense\",\"fx\":%.2f,\"fy\":%.2f,"
                          "\"cx\":%.2f,\"cy\":%.2f,\"w\":%d,\"h\":%d,"
                          "\"depth_w\":%d,\"depth_h\":%d,\"stride\":1,"
                          "\"align\":true,\"unit\":\"m\",\"max_range\":%.1f}",
                          info_k.fx, info_k.fy, info_k.cx, info_k.cy,
                          info_k.width, info_k.height, info_k.width,
                          info_k.height, static_cast<double>(info_k.max_range));
            log_tx(cfg.topic_camera_info, b);
        }
    };
    publish_camera_info();   // 启动后立即发一次（1Hz 周期的第一发）
    runtime::periodic_timer camera_info_timer(1.0, [&]() { publish_camera_info(); },
                                              "camera_info");

    log_info("定时发布启动: depth/cloud=" + std::to_string(opt.rate_hz) +
             "Hz stride=" + std::to_string(opt.stride) + "  image=" +
             std::to_string(opt.image_rate_hz) + "Hz 全分辨率  camera_info=1Hz");

    dc_timer.start();
    image_timer.start();
    camera_info_timer.start();

    // ---- 主循环：peer 轮询 + 周期统计 + duration / shutdown ----
    const auto t0 = std::chrono::steady_clock::now();
    auto last_peer = t0;
    auto last_stats = t0;

    while (!quit.load()) {
        const auto now = std::chrono::steady_clock::now();

        if (now - last_peer >= std::chrono::seconds(5)) {
            last_peer = now;
            const auto peers = depth_node->discover_peers(0);
            std::string all;
            for (const auto& p : peers) {
                all += (all.empty() ? "" : ", ") + p.name;
            }
            log_info("组播发现 peer(" + std::to_string(peers.size()) + "): " + all);
        }

        if (now - last_stats >= std::chrono::seconds(5)) {
            last_stats = now;
            char b[512];
            std::snprintf(b, sizeof(b),
                          "[probe] rx depth=%llu (tx_match %llu) "
                          "cloud=%llu (tx_match %llu) image=%llu (tx_match %llu) | "
                          "tx depth=%llu cloud=%llu image=%llu skip_depth=%llu "
                          "skip_image=%llu unit_reject=%llu camera_info_rx=%llu",
                          static_cast<unsigned long long>(rx_depth.load()),
                          static_cast<unsigned long long>(rx_match_depth.load()),
                          static_cast<unsigned long long>(rx_cloud.load()),
                          static_cast<unsigned long long>(rx_match_cloud.load()),
                          static_cast<unsigned long long>(rx_image.load()),
                          static_cast<unsigned long long>(rx_match_image.load()),
                          static_cast<unsigned long long>(tx_depth.load()),
                          static_cast<unsigned long long>(tx_cloud.load()),
                          static_cast<unsigned long long>(tx_image.load()),
                          static_cast<unsigned long long>(skip_depth.load()),
                          static_cast<unsigned long long>(skip_image.load()),
                          static_cast<unsigned long long>(unit_reject.load()),
                          static_cast<unsigned long long>(rx_camera_info.load()));
            log_line(now_stamp() + " " + b);

            auto* m = dynamic_cast<message::node::udp_mcast_transport*>(mcast.get());
            if (m) {
                for (const auto& s : m->stats().snapshot()) {
                    if (s.tx_fragments == 0 && s.rx_fragments == 0) continue;
                    log_line(now_stamp() + " [frag] " + s.format());
                }
            }
            log_line(now_stamp() + " [timer] " + dc_timer.stats().format("depth+cloud") +
                     " | " + image_timer.stats().format("image") +
                     " | " + camera_info_timer.stats().format("camera_info"));
        }

        if (opt.duration_sec > 0 &&
            std::chrono::duration_cast<std::chrono::seconds>(now - t0).count() >=
                opt.duration_sec) {
            log_info("duration 到时，准备退出");
            break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // ---- 收尾：停定时器（join） -> 反注册订阅 -> 关三节点 -> 停相机 -> 关线程池 ----
    log_info("停止定时发布...");
    dc_timer.stop();
    image_timer.stop();
    camera_info_timer.stop();

    probe_image_sub.unsubscribe();
    probe_depth_sub.unsubscribe();
    probe_cloud_sub.unsubscribe();
    probe_info_sub.unsubscribe();
    shutdown_sub.unsubscribe();

    depth_node->shutdown();
    cloud_node->shutdown();
    rgb_node->shutdown();

    cam.stop();

    char b[384];
    std::snprintf(b, sizeof(b),
                  "realsense_camera_node 正常退出 tx depth=%llu cloud=%llu image=%llu "
                  "rx depth=%llu cloud=%llu image=%llu",
                  static_cast<unsigned long long>(tx_depth.load()),
                  static_cast<unsigned long long>(tx_cloud.load()),
                  static_cast<unsigned long long>(tx_image.load()),
                  static_cast<unsigned long long>(rx_depth.load()),
                  static_cast<unsigned long long>(rx_cloud.load()),
                  static_cast<unsigned long long>(rx_image.load()));
    log_info(b);

    runtime::get_pool().shut_down();
    return 0;
}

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
// 带宽防线（D11）：depth 默认 stride=8 降采样，与 image 共用 image_rate_hz
//   频率变量（默认 27Hz，--rate 为其别名），depth 与彩色实时视频流同频对齐；
//   cloud 走独立定时器默认 5Hz（--cloud-rate 可调，上限钳到 image_rate_hz）。
//   逐帧 TX 探针默认 quiet 静默，--verbose 恢复全量；RX 由外部 GUI 消费方
//   与 transport 的 rx_fragments 统计取证，本节点不再自订阅回环。
//   [check] 抽样与 [timer]/[frag]/[probe] 周期统计保留。
//
// image 回调开销治理（T7 实现轮；真机取证 image 设定 27Hz 实测仅 4.59~12.93Hz，
//   隔离实验 depth/cloud 降到 1Hz 后 image 仍 5.56Hz、单拍墙钟约 180ms）：
//   一是缓冲复用（容量足够不再每帧 resize），二是连续内存整块单次 memcpy
//   （非连续才回退逐行），三是指纹改按需计算。
//   指纹仅 TX 侧按需计算：quiet 档不算、不 push，--verbose 档才算并随
//   log_tx 输出 hash；RX 侧指纹比对交外部消费方，本节点不自收。
//   [probe] 统计行显式标注当前档位是否算指纹，避免把跳过读成假失败。
//
// 点云与深度解耦：depth 定时器每拍缓存一份全分辨率深度快照（含匹配内参与降采样图），
//   cloud 独立定时器复用该快照做反投影，自己不调 get_depth_image，
//   避免第二个取帧者与 depth 定时器抢帧、导致 depth 掉帧或两者取到不同帧。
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

#include <opencv2/imgcodecs.hpp>                // cv::imencode：image JPEG q90 压缩

#include <algorithm>   // std::find（序列号在枚举结果里定位）
#include <exception>   // 定时器回调异常捕获与可读文本落盘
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
    double cloud_rate_hz = 5.0;         ///< cloud 独立定时器频率（与 depth 解耦，不得高于 image_rate_hz）
    double image_rate_hz = 27.0;        ///< image 与 depth 共用的发布频率（D11 节流，默认 27Hz）
    float max_range = 8.0f;             ///< 超过该距离按无效 0.0f 处理（米）
    long duration_sec = 0;              ///< 到时自动退出（0 = 直到 shutdown 话题）
    bool quiet = true;                  ///< 默认静默逐帧 TX/RX 探针（用户裁定消日志洪水）
    bool verbose = false;               ///< 恢复逐帧 TX/RX 全量输出
    bool show_help = false;             ///< 打印参数表后退出（退出码 0）
    /**
     * 组播出口/入组接口（默认回环）：显式绑定，不依赖内核默认路由选路。
     * 本机同时有以太网与 WLAN 且 metric 相同时，内核不保证选回环，组播会
     * 直接落到物理网卡进入局域网；TTL=1 只阻止跨路由转发，不阻止上局域网。
     * 传物理网卡地址即可恢复跨机收流。
     */
    std::string mcast_if = "127.0.0.1";
};

/// 打印参数表后由 main 退出（退出码 0，不起节点、不联网、不碰相机）
void print_usage() {
    log_line("realsense_camera_node（RealSense 深度相机官方包，3 期 T3）用法");
    log_line("用法: realsense_camera_node.exe [--help] [--device <索引>] "
             "[--serial <序列号>] [--fps <帧率>] [--stride <步长>]");
    log_line("      [--rate <Hz>] [--cloud-rate <Hz>] [--image-rate <Hz>] [--max-range <米>] "
             "[--duration <秒>] [--quiet] [--verbose] [--mcast-if <IP>]");
    log_line("");
    log_line("参数:");
    log_line("  --help                打印本用法后退出（退出码 0，不联网不起节点）");
    log_line("  --device <索引>       设备索引，默认 0（与 enumerate 返回顺序一致）");
    log_line("  --serial <序列号>     按序列号打开（与 --device 二选一，给了即优先；");
    log_line("                        索引随 USB 口与上下电顺序变化，序列号恒定）");
    log_line("  --fps <帧率>          帧率，默认 30");
    log_line("  --stride <步长>       depth/cloud 降采样步长，默认 8（1 = 全分辨率）");
    log_line("  --rate <Hz>           --image-rate 的别名：depth/image 共用频率，默认 27");
    log_line("  --cloud-rate <Hz>     cloud 独立定时器频率，默认 5（不得高于 --image-rate）");
    log_line("  --image-rate <Hz>     image 与 depth 共用的发布频率，默认 27");
    log_line("  --max-range <米>      超过该距离按无效 0.0f 处理（与点云过滤同口径），默认 8.0");
    log_line("  --duration <秒>       到时自动退出（0 = 直到收到 shutdown 话题）");
    log_line("  --quiet               默认已开启：抑制逐帧 TX 探针（保留周期统计）");
    log_line("                        该档位 TX 跳过指纹，[probe] 行会标注；RX 由外部消费方取证");
    log_line("  --verbose             恢复逐帧 TX 全量输出与指纹 hash（覆盖默认 quiet）");
    log_line("  --mcast-if <IP>       组播出口/入组接口，默认 127.0.0.1（回环，流量不上局域网）");
    log_line("                        本机多网卡时内核不保证选回环，故显式绑定；传物理网卡");
    log_line("                        地址（如 192.168.10.188）可恢复跨机收流");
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
        } else if (a == "--verbose") {
            opt.verbose = true;
            opt.quiet = false;
        } else if (has_next && a == "--device") {
            opt.device = std::atoi(argv[++i]);
        } else if (has_next && a == "--serial") {
            opt.serial = argv[++i];
        } else if (has_next && a == "--fps") {
            opt.fps = std::atoi(argv[++i]);
        } else if (has_next && a == "--stride") {
            opt.stride = std::atoi(argv[++i]);
        } else if (has_next && a == "--rate") {
            opt.image_rate_hz = std::strtod(argv[++i], nullptr);
        } else if (has_next && a == "--cloud-rate") {
            opt.cloud_rate_hz = std::strtod(argv[++i], nullptr);
        } else if (has_next && a == "--image-rate") {
            opt.image_rate_hz = std::strtod(argv[++i], nullptr);
        } else if (has_next && a == "--max-range") {
            opt.max_range = std::strtof(argv[++i], nullptr);
        } else if (has_next && a == "--duration") {
            opt.duration_sec = std::strtol(argv[++i], nullptr, 10);
        } else if (has_next && a == "--mcast-if") {
            opt.mcast_if = argv[++i];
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

/// 近期发布帧指纹队列：TX 侧保存 seq + 指纹，供 --verbose 档逐帧 log_tx 取证比对
/// 移除自订阅后本节点不再做 RX 侧 match，指纹只入队不外查，外部消费方自行核对
class tx_fingerprint_ring {
public:
    void push(std::uint32_t seq, std::uint32_t hash) {
        std::lock_guard<std::mutex> lock(mtx_);
        buf_[head_ % buf_.size()] = {seq, hash};
        ++head_;
        if (count_ < buf_.size()) ++count_;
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

/// 载荷上界保护：超限直接拒绝发送，避免异常尺寸引发超大分配或分片洪水
constexpr std::size_t kMaxDepthPixels = 1u << 24;   // 16M 像素 = 64 MB 浮点深度
constexpr std::size_t kMaxImageBytes = 1u << 26;    // 64 MB 彩色/JPEG 字节

/// 发布回调统一异常落盘：带定时器名、阶段、回调帧计数与异常文本，
/// 不受 quiet 抑制；异常不穿透定时线程，也不静默吞掉。
template <typename Fn>
bool run_publish_stage(const char* timer_name, std::string& stage,
                       std::atomic<std::uint64_t>& frame_counter,
                       std::atomic<std::uint64_t>& error_counter, Fn&& fn) {
    stage = "入口";
    const std::uint64_t frame = frame_counter.fetch_add(1) + 1;
    try {
        fn();
        return true;
    } catch (const cv::Exception& e) {
        const std::uint64_t n = error_counter.fetch_add(1) + 1;
        if (n == 1 || n % 100 == 0) {
            log_line(now_stamp() + " [ERR] [" + timer_name + "] 回调异常 stage=" + stage +
                     " frame=" + std::to_string(frame) + " errors=" + std::to_string(n) +
                     " type=cv::Exception: " + e.what());
        }
    } catch (const std::exception& e) {
        const std::uint64_t n = error_counter.fetch_add(1) + 1;
        if (n == 1 || n % 100 == 0) {
            log_line(now_stamp() + " [ERR] [" + timer_name + "] 回调异常 stage=" + stage +
                     " frame=" + std::to_string(frame) + " errors=" + std::to_string(n) +
                     " type=std::exception: " + e.what());
        }
    } catch (...) {
        const std::uint64_t n = error_counter.fetch_add(1) + 1;
        if (n == 1 || n % 100 == 0) {
            log_line(now_stamp() + " [ERR] [" + timer_name + "] 回调未知异常 stage=" + stage +
                     " frame=" + std::to_string(frame) + " errors=" + std::to_string(n));
        }
    }
    return false;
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
    if (opt.image_rate_hz <= 0.0) opt.image_rate_hz = 1.0;
    // cloud 与 depth 解耦后可独立降频，但不得高于共用频率（超了就钳回，避免抢拍）
    if (opt.cloud_rate_hz <= 0.0) opt.cloud_rate_hz = 1.0;
    if (opt.cloud_rate_hz > opt.image_rate_hz) opt.cloud_rate_hz = opt.image_rate_hz;
    if (opt.max_range < 0.0f) opt.max_range = 0.0f;

    char banner[512];
    std::snprintf(banner, sizeof(banner),
                  "realsense_camera_node 启动 device=%d serial=%s fps=%d stride=%d "
                  "depth_image_rate=%.1fHz(共用,--rate 同义) cloud_rate=%.1fHz "
                  "max_range=%.1fm duration=%lds mode=%s mcast_if=%s",
                  opt.device, opt.serial.empty() ? "(未指定)" : opt.serial.c_str(),
                  opt.fps, opt.stride, opt.image_rate_hz, opt.cloud_rate_hz,
                  static_cast<double>(opt.max_range), opt.duration_sec,
                  opt.quiet ? "quiet" : "verbose", opt.mcast_if.c_str());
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
    // 定界行：若卡在「线程池已初始化」之后，下一条日志必须是本行；若本行后无
    // [enumerate] 汇总，则由库内 [ERR] 枚举设备超时定界（绝不无限挂起）。
    log_info("[stage] 即将调用 CV::enumerate_realsense_devices()（独立线程+有界等待）");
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

    log_info("[stage] 设备预检完成，即将 network::init()");
    if (!network::init()) {
        log_line(now_stamp() + " [ERR] network::init() 失败，组播通道不可用");
        return 1;
    }

    // ---- 相机初始化（D13 PIMPL / D14 失败即非零退出）----
    log_info("[stage] 即将构造 CV::RealSenseCamera 并调用 init()（SDK 上下文与四路流协商）");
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
    log_info("[stage] init() 完成，即将 cam.start()（提交采集循环）");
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

    log_info("三节点已创建（不启用组播发现，无自订阅探针）: realsense_camera_node_depth / "
             "realsense_camera_node_cloud / realsense_camera_node_rgb，"
             "组播接口=" + opt.mcast_if);

    if (!depth_node->enable_udp_mcast(cfg.multicast_group, cfg.multicast_port,
                                      opt.mcast_if)) {
        log_line(now_stamp() +
                 " [ERR] 组播载荷 transport 启用失败（端口被占或 --mcast-if 无效？），"
                 "三路话题不可用");
        return 1;
    }
    auto mcast = depth_node->get_mcast_transport();
    if (!mcast) {
        log_line(now_stamp() + " [ERR] get_mcast_transport() 为空，三路话题不可用");
        return 1;
    }
    log_info("组播载荷 transport 已启用（三路发布共用，RX 由外部消费方取证）: " +
             cfg.multicast_group + ":" + std::to_string(cfg.multicast_port));

    // ---- 发布者（depth/cloud 走既有数据桥话题，image 走 T3 新增话题，红外不发）----
    auto depth_pub = depth_node->advertise_typed<depth_msg>(cfg.topic_depth, mcast);
    auto cloud_pub = cloud_node->advertise_typed<cloud_msg>(cfg.topic_pointcloud, mcast);
    auto image_pub = rgb_node->advertise_typed<image_msg>(cfg.topic_image_realsense, mcast);
    // camera_info（JSON 轨）：{topic,type,payload} 封装由 typed_publisher 生成，
    // 与二进制轨共用同一组播 transport；载荷为本节点的内参 JSON 对象
    auto camera_info_pub =
        depth_node->advertise_typed<nlohmann::json>(cfg.topic_camera_info, mcast);

    // ---- TX 指纹环（--verbose 档随发布入队，供外部消费方核对载荷未被改动）----
    // 指纹只入不外查：RX 侧比对由外部 GUI 消费方与 transport 的 rx_fragments 统计承担，
    // 本节点不自订阅任何数据话题，也就不再有 RX 计数与 tx_match 自证。
    tx_fingerprint_ring depth_ring;
    tx_fingerprint_ring cloud_ring;
    tx_fingerprint_ring image_ring;

    // shutdown 话题：主程序退出时本节点收尾（与 sim_robot_node 同口径）
    std::atomic<bool> quit{false};
    auto shutdown_sub = depth_node->subscribe<nlohmann::json>(
        cfg.topic_shutdown, [&](const nlohmann::json& msg) {
            log_rx(cfg.topic_shutdown, "robot_control_ui", msg.dump());
            log_info("收到 shutdown 话题，准备退出");
            quit.store(true);
        });

    // ---- 定时发布（D11 节流）----
    std::atomic<std::uint32_t> seq{0};
    std::atomic<std::uint32_t> cloud_seq{0};   ///< 点云独立序号（与 depth 序号解耦）
    std::atomic<std::uint64_t> tx_depth{0};
    std::atomic<std::uint64_t> tx_cloud{0};
    std::atomic<std::uint64_t> tx_image{0};
    std::atomic<std::uint64_t> skip_depth{0};
    std::atomic<std::uint64_t> skip_cloud{0};
    std::atomic<std::uint64_t> skip_image{0};
    std::atomic<std::uint64_t> unit_reject{0};
    std::atomic<bool> jpeg_err_logged{false};   ///< JPEG 编码失败限流：只打一次 [ERR]
    std::atomic<std::uint64_t> depth_frames{0};
    std::atomic<std::uint64_t> cloud_frames{0};
    std::atomic<std::uint64_t> image_frames{0};
    std::atomic<std::uint64_t> info_frames{0};
    std::atomic<std::uint64_t> depth_errs{0};
    std::atomic<std::uint64_t> cloud_errs{0};
    std::atomic<std::uint64_t> image_errs{0};
    std::atomic<std::uint64_t> info_errs{0};

    // ---- 深度快照（点云异步解耦的桥）----
    // 取帧语义核实：get_depth_image / get_color_image 每次加锁从基类缓存深拷贝返回，
    //   不消费任何帧队列，因此第二个取帧者本身不会造成 depth 掉帧；但两次独立取帧
    //   可能落在不同帧上，故 cloud 仍按本快照复用 depth 那一拍的结果，保证点云与
    //   最近一次 depth 发布同源，且 depth 定时器不被点云计算拖慢。
    struct DepthSnapshot {
        cv::Mat depth_full;                ///< 全分辨率深度（CV_32FC1，米）
        cv::Mat downsampled;               ///< 与 depth 话题同口径的降采样图（供 [check] 抽样）
        CV::CameraIntrinsics intrinsics;   ///< 与 depth_full 尺寸匹配的内参
        std::uint32_t seq = 0;             ///< 产生该快照的 depth 帧序号
    };
    std::mutex snapshot_mutex;
    DepthSnapshot snapshot;
    bool snapshot_ready = false;

    // depth：每拍只做 取帧 -> 降采样 -> 发布 -> 存快照（点云计算已移出本定时器）
    // 与 image 共用 image_rate_hz，depth 与实时视频流同频对齐
    std::string depth_stage;
    runtime::periodic_timer depth_timer(opt.image_rate_hz, [&]() {
        run_publish_stage("depth", depth_stage, depth_frames, depth_errs, [&]() {
        depth_stage = "get_depth_image";
        cv::Mat depth_full;
        if (!cam.get_depth_image(depth_full) || depth_full.empty()) {
            ++skip_depth;
            return;
        }
        depth_stage = "深度格式与尺寸校验";
        if (depth_full.type() != CV_32FC1 || depth_full.dims != 2 ||
            !depth_full.isContinuous() || depth_full.cols <= 0 || depth_full.rows <= 0 ||
            depth_full.total() > kMaxDepthPixels) {
            log_line(now_stamp() + " [ERR] [depth] 深度图非法（type/dims/size），跳过本帧 frame=" +
                     std::to_string(depth_frames.load()));
            ++skip_depth;
            return;
        }
        depth_stage = "depth_unit校验";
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
        depth_stage = "downsample_depth";
        cv::Mat ds;
        downsample_depth(depth_full, opt.stride, opt.max_range, ds);
        depth_stage = "depth载荷校验";
        if (ds.empty() || ds.type() != CV_32FC1 || !ds.isContinuous() ||
            ds.cols <= 0 || ds.rows <= 0 || ds.total() > kMaxDepthPixels) {
            log_line(now_stamp() + " [ERR] [depth] 降采样结果非法，跳过本帧 frame=" +
                     std::to_string(depth_frames.load()));
            ++skip_depth;
            return;
        }

        depth_msg dm;
        dm.seq = ++seq;
        dm.width = static_cast<std::uint32_t>(ds.cols);
        dm.height = static_cast<std::uint32_t>(ds.rows);
        dm.max_range = opt.max_range;
        dm.data.assign(ds.ptr<float>(0),
                       ds.ptr<float>(0) + static_cast<std::size_t>(ds.total()));
        if (dm.data.size() != ds.total()) {
            log_line(now_stamp() + " [ERR] [depth] 载荷尺寸不符，跳过本帧 frame=" +
                     std::to_string(depth_frames.load()));
            ++skip_depth;
            return;
        }

        cv::Mat mask = ds > 0.0f;
        double z_min = 0.0, z_max = 0.0;
        cv::minMaxLoc(ds, &z_min, &z_max, nullptr, nullptr, mask);
        const int valid_px = cv::countNonZero(mask);

        // 指纹环先入再发：RX 回调可能在 publish 返回前就到达
        depth_ring.push(dm.seq, fnv1a32(dm.data.data(), dm.data.size() * sizeof(float)));

        depth_stage = "depth_pub.publish";
        depth_pub.publish(dm);
        ++tx_depth;

        // 存快照供 cloud 定时器复用（不重新取帧，理由见 DepthSnapshot 处取帧语义说明）
        {
            std::lock_guard<std::mutex> lock(snapshot_mutex);
            snapshot.depth_full = depth_full;
            snapshot.downsampled = ds;
            snapshot.intrinsics = k;
            snapshot.seq = dm.seq;
            snapshot_ready = true;
        }

        if (!opt.quiet) {
            const std::size_t dbytes = dm.data.size() * sizeof(float) + 20;
            char b[512];
            std::snprintf(b, sizeof(b),
                          "{\"seq\":%u,\"w\":%u,\"h\":%u,\"unit\":\"m\","
                          "\"z_min\":%.3f,\"z_max\":%.3f,\"valid\":%d,"
                          "\"bytes\":%zu,\"frags\":%zu}",
                          dm.seq, dm.width, dm.height, z_min, z_max, valid_px, dbytes,
                          (dbytes + message::node::kMaxFragmentBody - 1) /
                              message::node::kMaxFragmentBody);
            log_tx(cfg.topic_depth, b);
        }
        });
    }, "depth");

    // ---- 点云：独立异步定时器（用户裁定「点云可以不同步，但 py 侧需要实时深度做
    //      三维门控」；depth 实时性不降，cloud 可独立降频/按需）----
    // 本定时器只读 depth 那一拍的快照做反投影，绝不自己取帧：
    // 取帧语义核实——get_depth_image 是「加锁深拷贝基类缓存」，不消费帧队列，
    // 故第二个取帧者本身不抢帧；但两次独立取帧会落到不同帧，点云就不再与
    // 最近一次 depth 同源。复用快照同时把反投影开销从 depth 线程移出。
    std::string cloud_stage;
    runtime::periodic_timer cloud_timer(opt.cloud_rate_hz, [&]() {
        run_publish_stage("cloud", cloud_stage, cloud_frames, cloud_errs, [&]() {
        cloud_stage = "读取深度快照";
        DepthSnapshot snap;
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(snapshot_mutex);
            ready = snapshot_ready;
            if (ready) snap = snapshot;
        }
        if (!ready) {
            ++skip_cloud;   // 快照未就绪（首拍或 depth 尚未成功出帧）
            return;
        }
        cloud_stage = "快照格式校验";
        if (snap.depth_full.empty() || snap.depth_full.type() != CV_32FC1 ||
            snap.depth_full.dims != 2 || !snap.depth_full.isContinuous() ||
            snap.depth_full.total() > kMaxDepthPixels) {
            ++skip_cloud;
            return;
        }
        if (snap.downsampled.empty() || snap.downsampled.type() != CV_32FC1 ||
            snap.downsampled.dims != 2 || !snap.downsampled.isContinuous()) {
            ++skip_cloud;
            return;
        }

        const CV::CameraIntrinsics& k = snap.intrinsics;
        const cv::Mat& depth_full = snap.depth_full;
        const cv::Mat& ds = snap.downsampled;

        // ---- cloud 话题：快照的全分辨率深度经 engine 反投影（stride 同参）----
        const std::vector<glm::vec3> pts = engine::core::backproject_depth(
            k, depth_full.ptr<float>(0), depth_full.total(), opt.max_range, opt.stride);

        cloud_msg cm;
        cm.seq = ++cloud_seq;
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

        cloud_stage = "cloud_pub.publish";
        cloud_ring.push(cm.seq, fnv1a32(cm.xyz.data(), cm.xyz.size() * sizeof(float)));
        cloud_pub.publish(cm);
        const auto nc = ++tx_cloud;

        if (!opt.quiet) {
            const std::size_t cbytes = cm.xyz.size() * sizeof(float) + 12;
            char b[512];
            std::snprintf(b, sizeof(b),
                          "{\"seq\":%u,\"points\":%u,\"depth_seq\":%u,"
                          "\"bytes\":%zu,\"frags\":%zu}",
                          cm.seq, cm.width, snap.seq, cbytes,
                          (cbytes + message::node::kMaxFragmentBody - 1) /
                              message::node::kMaxFragmentBody);
            log_tx(cfg.topic_pointcloud, b);
        }

        // ---- 取证抽样（每 20 帧一次）：点云与同源 depth + 彩色内参反投影一致 ----
        // 修正后口径：发布值=机体系 (z, -x, -y)（见上轴向变换），期望按同一变换由
        // 深度 + 彩色内参推出，逐点核对发布值；同时打印光学系原值供场景-坐标对照。
        if (nc % 20 == 0) {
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
                                          "| K %dx%d == depth %dx%d  intrinsics=color "
                                          "| depth_seq=%u cloud_seq=%u",
                                          pi, static_cast<int>(u), static_cast<int>(v),
                                          static_cast<double>(p.x), static_cast<double>(p.y),
                                          static_cast<double>(p.z),
                                          static_cast<double>(q[0]), static_cast<double>(q[1]),
                                          static_cast<double>(q[2]), bx, by, bz,
                                          ok ? "OK" : "MISMATCH",
                                          k.width, k.height, depth_full.cols, depth_full.rows,
                                          snap.seq, cm.seq);
                            log_line(now_stamp() + " " + b);
                            ++checked;
                        }
                    }
                    ++pi;
                }
            }
        }
        });
    }, "cloud");

    // 彩色 image：原始 BGR 字节，全分辨率发布（D11 靠降频，默认 27Hz）
    // 三处开销治理（T7）：
    //   一是缓冲复用：im 提到 lambda 外，容量够就不再每帧重分配 921600 B；
    //   二是整块单次 memcpy：连续内存一次拷完，非连续才回退逐行；
    //   三是指纹按需：quiet 档不算、不 push，--verbose 档才算（RX 侧同口径，见探针）。
    // 缓冲复用安全性已核实：publish 走 payload_traits::to_bytes 生成新的字节向量
    //   （image 特化里 byte_writer::raw 逐字节拷入），transport::publish_binary 再按
    //   该向量分片发送，均在本调用内同步完成，不持有 im.data 的引用或指针；
    //   故下一拍覆盖 im.data 不会改动已发出的数据，无需 double-buffer 轮换。
    image_msg im;
    std::size_t im_capacity = 0;
    std::string image_stage;
    runtime::periodic_timer image_timer(opt.image_rate_hz, [&]() {
        run_publish_stage("image", image_stage, image_frames, image_errs, [&]() {
        image_stage = "get_color_image";
        cv::Mat color;
        if (!cam.get_color_image(color) || color.empty()) {
            ++skip_image;
            return;
        }
        image_stage = "彩色格式与尺寸校验";
        if (color.dims != 2 || color.cols <= 0 || color.rows <= 0 ||
            color.type() != CV_8UC3 || color.elemSize() != 3) {
            log_line(now_stamp() + " [ERR] [image] 彩色图非法（type/dims/size），跳过本帧 frame=" +
                     std::to_string(image_frames.load()));
            ++skip_image;
            return;
        }
        const bool continuous = color.isContinuous();
        const std::size_t step = static_cast<std::size_t>(color.cols) * color.channels();
        const std::size_t need = step * static_cast<std::size_t>(color.rows);
        if (need == 0 || need > kMaxImageBytes || (!continuous && color.step[0] < step)) {
            log_line(now_stamp() + " [ERR] [image] 缓冲步长/尺寸非法，跳过本帧 frame=" +
                     std::to_string(image_frames.load()));
            ++skip_image;
            return;
        }

        im.seq = ++seq;
        im.width = static_cast<std::uint32_t>(color.cols);
        im.height = static_cast<std::uint32_t>(color.rows);
        im.channels = static_cast<std::uint32_t>(color.channels());
        im.step = static_cast<std::uint32_t>(step);
        // 仅容量不足时扩容；尺寸不变时不再触碰分配器。
        // 上帧 jpeg 码流较短会使 size 小于 need，需恢复 size 以承接本帧 memcpy
        // （容量已够，resize 不触发重分配）。
        if (im_capacity < need) {
            im.data.resize(need);
            im_capacity = need;
        } else if (im.data.size() != need) {
            im.data.resize(need);
        }
        image_stage = "拷贝BGR缓冲";
        if (im.data.size() != need) {
            log_line(now_stamp() + " [ERR] [image] 缓冲分配不符，跳过本帧 frame=" +
                     std::to_string(image_frames.load()));
            ++skip_image;
            return;
        }

        if (continuous) {
            // 连续内存：一次拷完（原逐行循环 480 次调用的等价结果）
            std::memcpy(im.data.data(), color.data, need);
        } else {
            // 非连续（含行尾填充/子矩阵）：回退逐行，语义与原来一致
            for (std::uint32_t r = 0; r < im.height; ++r) {
                std::memcpy(im.data.data() + static_cast<std::size_t>(r) * im.step,
                            color.ptr(static_cast<int>(r)), im.step);
            }
        }

        // JPEG q90 压缩（T15）：须在 memcpy 之后、hash/probe/publish 之前完成。
        // 编码成功后 im.data 换成 jpeg 码流、codec=1；宽/高/通道/step 保持原始
        // 640×480×3 不变，接收端解码回原尺寸后与深度严格逐像素对齐。
        // 编码失败回退 raw（codec=0，保留原始 BGR 字节），[ERR] 限流只打一次。
        image_stage = "JPEG编码";
        im.codec = 0;
        std::vector<unsigned char> jpeg_buf;
        try {
            if (cv::imencode(".jpg", color, jpeg_buf,
                             {cv::IMWRITE_JPEG_QUALITY, 90}) && !jpeg_buf.empty()) {
                im.data.assign(jpeg_buf.begin(), jpeg_buf.end());
                im.codec = 1;
            }
        } catch (const cv::Exception&) {
            jpeg_buf.clear();
        }
        if (im.codec == 0 && !jpeg_err_logged.exchange(true)) {
            log_line(now_stamp() + " [ERR] image JPEG 编码失败，回退 raw 原始 BGR（本轮只报一次）");
        }
        image_stage = "image载荷校验";
        if (im.data.empty() || im.data.size() > kMaxImageBytes) {
            log_line(now_stamp() + " [ERR] [image] 发送载荷为空或超限，跳过本帧 frame=" +
                     std::to_string(image_frames.load()));
            ++skip_image;
            return;
        }

        // 指纹按需：quiet 档跳过，--verbose 档才算并随 log_tx 输出 hash。
        // 编码后计算，哈希覆盖实际发送字节（jpeg 码流或回退的 raw 字节）。
        image_stage = "指纹与image_pub.publish";
        std::uint32_t h = 0;
        if (!opt.quiet) {
            h = fnv1a32(im.data.data(), im.data.size());
            image_ring.push(im.seq, h);
        }
        image_pub.publish(im);
        ++tx_image;

        if (!opt.quiet) {
            // 24 字节头（6 个 u32）+ 实际发送字节（jpeg 码流或回退 raw）
            const std::size_t bytes = im.data.size() + 24;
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
        });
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
    std::string info_stage;
    runtime::periodic_timer camera_info_timer(1.0, [&]() {
        run_publish_stage("camera_info", info_stage, info_frames, info_errs,
                          [&]() { info_stage = "camera_info_pub.publish"; publish_camera_info(); });
    }, "camera_info");

    log_info("定时发布启动: depth/image 同频=" + std::to_string(opt.image_rate_hz) +
             "Hz（--rate 为别名） stride=" + std::to_string(opt.stride) + "  cloud=" +
             std::to_string(opt.cloud_rate_hz) + "Hz 独立异步（复用 depth 快照）  "
             "image 全分辨率  camera_info=1Hz");
    log_info("[stage] 发送链阶段日志: [depth] get_depth_image/downsample_depth/depth_pub.publish; "
             "[image] get_color_image/拷贝BGR缓冲/JPEG编码/image_pub.publish; "
             "异常与非法尺寸以 [ERR] 落 stdout/stderr（不受 quiet 抑制）");

    // 四个定时器 start() 返回值必须检查：线程创建失败会让发布链静默停摆
    if (!depth_timer.start() || !cloud_timer.start() || !image_timer.start() ||
        !camera_info_timer.start()) {
        log_line(now_stamp() + " [ERR] 定时发布线程启动失败，退出（已启动的定时器由析构停止）");
        return 1;
    }

    // ---- 主循环：peer 轮询 + 周期统计 + duration / shutdown ----
    const auto t0 = std::chrono::steady_clock::now();
    auto last_peer = t0;
    auto last_stats = t0;

    while (!quit.load()) {
        const auto now = std::chrono::steady_clock::now();

        if (now - last_peer >= std::chrono::seconds(5)) {
            last_peer = now;
            // 本节点未启用组播发现，discover_peers 返回空列表（无发现 socket 开销）；
            // 保留该调用只为诊断口径一致，peer(0) 属预期，RX 由外部消费方取证
            const auto peers = depth_node->discover_peers(0);
            std::string all;
            for (const auto& p : peers) {
                all += (all.empty() ? "" : ", ") + p.name;
            }
            log_info("组播发现 peer(" + std::to_string(peers.size()) + "): " + all);
        }

        if (now - last_stats >= std::chrono::seconds(5)) {
            last_stats = now;
            char b[960];
            std::snprintf(b, sizeof(b),
                          "[probe] tx depth=%llu cloud=%llu image=%llu skip_depth=%llu "
                          "skip_cloud=%llu skip_image=%llu unit_reject=%llu | "
                          "stage_frames depth=%llu image=%llu stage_errs depth=%llu "
                          "cloud=%llu image=%llu camera_info=%llu | "
                          "fingerprint=%s | RX 由外部消费方/transport rx_fragments 取证，"
                          "本节点不自收",
                          static_cast<unsigned long long>(tx_depth.load()),
                          static_cast<unsigned long long>(tx_cloud.load()),
                          static_cast<unsigned long long>(tx_image.load()),
                          static_cast<unsigned long long>(skip_depth.load()),
                          static_cast<unsigned long long>(skip_cloud.load()),
                          static_cast<unsigned long long>(skip_image.load()),
                          static_cast<unsigned long long>(unit_reject.load()),
                          static_cast<unsigned long long>(depth_frames.load()),
                          static_cast<unsigned long long>(image_frames.load()),
                          static_cast<unsigned long long>(depth_errs.load()),
                          static_cast<unsigned long long>(cloud_errs.load()),
                          static_cast<unsigned long long>(image_errs.load()),
                          static_cast<unsigned long long>(info_errs.load()),
                          opt.quiet ? "off(quiet 档不计算指纹)"
                                    : "on(--verbose 档计算指纹并随 log_tx 输出 hash)");
            log_line(now_stamp() + " " + b);

            auto* m = dynamic_cast<message::node::udp_mcast_transport*>(mcast.get());
            if (m) {
                for (const auto& s : m->stats().snapshot()) {
                    if (s.tx_fragments == 0 && s.rx_fragments == 0) continue;
                    log_line(now_stamp() + " [frag] " + s.format());
                }
            }
            log_line(now_stamp() + " [timer] " + depth_timer.stats().format("depth") +
                     " | " + cloud_timer.stats().format("cloud") +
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
    depth_timer.stop();
    cloud_timer.stop();
    image_timer.stop();
    camera_info_timer.stop();

    shutdown_sub.unsubscribe();

    depth_node->shutdown();
    cloud_node->shutdown();
    rgb_node->shutdown();

    cam.stop();

    char b[384];
    std::snprintf(b, sizeof(b),
                  "realsense_camera_node 正常退出 tx depth=%llu cloud=%llu image=%llu "
                  "（RX 由外部消费方取证，本节点不自收）",
                  static_cast<unsigned long long>(tx_depth.load()),
                  static_cast<unsigned long long>(tx_cloud.load()),
                  static_cast<unsigned long long>(tx_image.load()));
    log_info(b);

    runtime::get_pool().shut_down();
    return 0;
}

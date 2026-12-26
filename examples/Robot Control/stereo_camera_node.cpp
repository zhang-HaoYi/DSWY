// ==============================================================================
// examples/Robot Control/stereo_camera_node.cpp —— 双目深度相机官方包（3 期 T3）
//
// 定位（方案 §6 T3 / D2 / D12）：
//   单个 exe，进程内起 3 个 message::node::node_handle（depth / cloud / rgb 三节点），
//   共享同一台双目相机 CV::StereoCamera 的一次采集，分发三路话题：
//     /robot_control/depth          米制深度图（depth_msg）
//     /robot_control/pointcloud     点云（cloud_msg，米制深度经 engine 反投影，
//                                    发布前光学系→机体系转轴：+X前/+Y左/+Z上）
//     /robot_control/image_stereo   左目彩色图（image_msg，JPEG q90 压缩，失败回退 raw）
//
// D12 红线（2026-12-03 库更新后的口径）：
//   库内置标定默认有效，get_depth_image 直出公制米（无效 0.0f，有效判据 z > 0）。
//   本节点不做任何 视差到米 的换算（再换一次即双重换算，判本轮失败）。启动时断言
//   depth_unit() == CV::DepthUnit::meters；为 disparity 时拒发并以非零退出码结束。
//   --fx/--fy/--cx/--cy/--baseline 只用来组装 stereo_calibration 后经 set_calibration
//   覆盖库内默认，width/height 必填实际单目尺寸（否则 valid() 为假会静默退回视差，
//   风险 R11）。本文件里唯一出现 fx/baseline 的算式是取证用的逆运算 d = fx * B / z，
//   结果只进日志，绝不回写深度缓冲。
//
// 带宽防线（D11）：depth/cloud 默认 stride=8 降采样 + 10Hz 节流，image 默认 5Hz；
//   默认档位按 logs/run3_t3_*.log 实测丢弃率定档，口径记在 README §5.3。
//
// 退出码：0 正常收尾；1 相机/网络/标定断言失败或参数导致的拒发。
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

#include "CV/camera/stereo_camera.h"            // CV::StereoCamera（D12 新口径）
#include "engine/core/depth_backproject_cv.h"   // 米制深度 -> 点云（CV 内参重载）

#include <opencv2/imgcodecs.hpp>                // cv::imencode：image JPEG q90 压缩

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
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

constexpr std::size_t kMaxImageBytes = 1u << 26;    // 64 MB 彩色/JPEG 字节（与 realsense_camera_node 同口径）

/// 命令行选项：全部带默认值，与 --help 打印的参数表逐项对应
struct node_options {
    int device = 0;                     ///< 双目设备索引
    int fps = 30;                       ///< 采集帧率
    int stride = 8;                     ///< depth/cloud 降采样步长（1 = 全分辨率）
    double rate_hz = 10.0;              ///< depth/cloud 发布频率（D11 节流）
    double image_rate_hz = 5.0;         ///< 左目 image 发布频率（D11 节流）
    float max_range = 8.0f;             ///< 超过该距离按无效 0.0f 处理（米）
    long duration_sec = 0;              ///< 到时自动退出（0 = 直到 shutdown 话题）
    bool quiet = false;                 ///< 抑制逐帧 TX/RX 日志
    bool show_help = false;             ///< 打印参数表后退出（退出码 0）

    // 标定覆盖：负值表示未给该参数，沿用库内默认标定
    float fx = -1.0f;
    float fy = -1.0f;
    float cx = -1.0f;
    float cy = -1.0f;
    float baseline_mm = -1.0f;          ///< 毫米；传 0 使标定无效，触发 D12 拒发路径
};

/// 打印参数表后由 main 退出（退出码 0，不起节点、不联网、不碰相机）
void print_usage() {
    log_line("stereo_camera_node（双目深度相机官方包，3 期 T3）用法");
    log_line("用法: stereo_camera_node.exe [--help] [--device <索引>] [--fps <帧率>] "
             "[--stride <步长>] [--rate <Hz>] [--image-rate <Hz>] [--max-range <米>]");
    log_line("      [--fx <像素>] [--fy <像素>] [--cx <像素>] [--cy <像素>] "
             "[--baseline <毫米>] [--duration <秒>] [--quiet]");
    log_line("");
    log_line("参数:");
    log_line("  --help                打印本用法后退出（退出码 0，不联网不起节点）");
    log_line("  --device <索引>       双目设备索引，默认 0");
    log_line("  --fps <帧率>          采集帧率，默认 30");
    log_line("  --stride <步长>       depth/cloud 降采样步长，默认 8（1 = 全分辨率）");
    log_line("  --rate <Hz>           depth/cloud 发布频率，默认 10");
    log_line("  --image-rate <Hz>     左目 image 发布频率，默认 5");
    log_line("  --max-range <米>      超过该距离按无效 0.0f 处理（与点云过滤同口径），默认 8.0");
    log_line("  --fx <像素>           覆盖单目焦距 x（缺省沿用库内默认标定）");
    log_line("  --fy <像素>           覆盖单目焦距 y（缺省沿用库内默认标定）");
    log_line("  --cx <像素>           覆盖主点 x（缺省沿用库内默认标定）");
    log_line("  --cy <像素>           覆盖主点 y（缺省沿用库内默认标定）");
    log_line("  --baseline <毫米>     覆盖双目基线（缺省 60mm；传 0 使标定无效，");
    log_line("                        节点按 D12 拒发并以非零退出码结束）");
    log_line("  --duration <秒>       到时自动退出（0 = 直到收到 shutdown 话题）");
    log_line("  --quiet               抑制逐帧 TX/RX 日志（保留周期统计）");
    log_line("  未知参数: 忽略（与 sim_robot_node 同口径）");
    log_line("深度口径: 库内置标定有效即直出米，节点不做视差换算（D12）；");
    log_line("话题名见 exe 旁 config/robot_control.json 的 topics 段。");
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
        } else if (has_next && a == "--fx") {
            opt.fx = std::strtof(argv[++i], nullptr);
        } else if (has_next && a == "--fy") {
            opt.fy = std::strtof(argv[++i], nullptr);
        } else if (has_next && a == "--cx") {
            opt.cx = std::strtof(argv[++i], nullptr);
        } else if (has_next && a == "--cy") {
            opt.cy = std::strtof(argv[++i], nullptr);
        } else if (has_next && a == "--baseline") {
            opt.baseline_mm = std::strtof(argv[++i], nullptr);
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
                  "stereo_camera_node 启动 device=%d fps=%d stride=%d rate=%.1fHz "
                  "image_rate=%.1fHz max_range=%.1fm duration=%lds",
                  opt.device, opt.fps, opt.stride, opt.rate_hz, opt.image_rate_hz,
                  static_cast<double>(opt.max_range), opt.duration_sec);
    log_info(banner);

    // ---- 配置（缺失/解析失败 → 全默认，不报错）----
    const app_config cfg = load_config();
    log_info("配置: " + cfg.note);
    log_info("组播: " + cfg.multicast_group + ":" + std::to_string(cfg.multicast_port));
    log_info("话题: depth=" + cfg.topic_depth + " cloud=" + cfg.topic_pointcloud +
             " image=" + cfg.topic_image_stereo +
             " camera_info=" + cfg.topic_camera_info);

    // ---- 线程池：CameraBase::start 与 StereoCamera::init 都要求已初始化 ----
    //（thread::get_pool() 是 runtime::get_pool() 的向后兼容别名，同一实例）
    runtime::get_pool().init();
    log_info("线程池已初始化 (runtime::get_pool().init())");

    if (!network::init()) {
        log_line(now_stamp() + " [ERR] network::init() 失败，组播通道不可用");
        return 1;
    }

    // ---- 相机：显式完整重载（方案 T3：勿用默认 640x480 的短路重载）----
    CV::StereoCamera cam;
    const cv::Size requested_mono(1280, 720);
    {
        char b[256];
        std::snprintf(b, sizeof(b),
                      "双目 init: device=%d layout=left_right mono=%dx%d fps=%d",
                      opt.device, requested_mono.width, requested_mono.height, opt.fps);
        log_info(b);
    }
    if (!cam.init(opt.device, CV::StereoCamera::stereo_layout::left_right,
                  requested_mono, opt.fps, false)) {
        char b[320];
        std::snprintf(b, sizeof(b),
                      "[ERR] 双目 init 失败 device=%d（确认设备索引有效、未被占用、"
                      "支持 2560x720 拼接流）", opt.device);
        log_line(now_stamp() + " " + b);
        return 1;
    }
    if (!cam.start()) {
        log_line(now_stamp() + " [ERR] 采集循环启动失败（线程池或初始化状态异常）");
        return 1;
    }

    // 实测单目尺寸：取首帧左目。标定的 width/height 必填实际尺寸，
    // 否则 stereo_calibration::valid() 为假会静默退回视差（风险 R11）。
    int actual_w = requested_mono.width;
    int actual_h = requested_mono.height;
    bool got_frame = false;
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        cv::Mat probe;
        while (std::chrono::steady_clock::now() < deadline) {
            if (cam.get_left_image(probe) && !probe.empty()) {
                actual_w = probe.cols;
                actual_h = probe.rows;
                got_frame = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    if (got_frame) {
        char b[160];
        std::snprintf(b, sizeof(b), "实测单目尺寸 %dx%d（来自首帧左目）", actual_w, actual_h);
        log_info(b);
    } else {
        char b[256];
        std::snprintf(b, sizeof(b),
                      "[WAR] 5s 内未取到左目帧，标定 width/height 按请求值 %dx%d 处理",
                      actual_w, actual_h);
        log_line(now_stamp() + " " + b);
    }

    // ---- 标定组装与覆盖（D12）：只改标定，不做任何深度换算 ----
    {
        CV::StereoCamera::stereo_calibration calib = cam.calibration();
        std::string cover;
        auto cover_f = [&cover](const char* key, float v, const char* unit) {
            char b[64];
            std::snprintf(b, sizeof(b), " %s=%.4g%s", key, static_cast<double>(v), unit);
            cover += b;
        };
        if (opt.fx > 0.0f)    { calib.intrinsics.fx = opt.fx;     cover_f("fx", opt.fx, "px"); }
        if (opt.fy > 0.0f)    { calib.intrinsics.fy = opt.fy;     cover_f("fy", opt.fy, "px"); }
        if (opt.cx > 0.0f)    { calib.intrinsics.cx = opt.cx;     cover_f("cx", opt.cx, "px"); }
        if (opt.cy > 0.0f)    { calib.intrinsics.cy = opt.cy;     cover_f("cy", opt.cy, "px"); }
        if (opt.baseline_mm >= 0.0f) {
            calib.baseline_m = opt.baseline_mm * 0.001f;          // 毫米 -> 米（只组装标定）
            cover_f("baseline", opt.baseline_mm, "mm");
        }
        calib.intrinsics.width = actual_w;                        // 必填实际单目尺寸
        calib.intrinsics.height = actual_h;
        cam.set_calibration(calib);

        const CV::StereoCamera::stereo_calibration snap = cam.calibration();
        char b[448];
        std::snprintf(b, sizeof(b),
                      "[calib] set_calibration -> stereo_calibration{fx=%.2f fy=%.2f "
                      "cx=%.2f cy=%.2f W=%d H=%d baseline=%.4fm} valid=%s%s",
                      static_cast<double>(snap.intrinsics.fx),
                      static_cast<double>(snap.intrinsics.fy),
                      static_cast<double>(snap.intrinsics.cx),
                      static_cast<double>(snap.intrinsics.cy),
                      snap.intrinsics.width, snap.intrinsics.height,
                      static_cast<double>(snap.baseline_m),
                      snap.valid() ? "true" : "false",
                      cover.empty() ? "  来源=库内默认标定（仅校正 width/height 为实际单目尺寸）"
                                    : "  来源=--cmd 覆盖:");
        log_info(b);
        if (!cover.empty()) log_info("[calib] 覆盖项:" + cover);
    }

    // ---- D12 断言：单位必须是米，否则拒发并以非零退出码结束 ----
    if (cam.depth_unit() != CV::DepthUnit::meters) {
        log_line(now_stamp() +
                 " [ERR] depth_unit() 为 disparity（标定无效）——按 D12 拒发 depth/cloud "
                 "并以非零退出码结束");
        log_line(now_stamp() +
                 " [ERR] 排查: --fx/--fy/--cx/--cy 须为正、--baseline 须 > 0，"
                 "且 width/height 已按实际单目尺寸组装（否则 valid() 为假）");
        return 1;
    }
    log_info("[unit] 断言通过 depth_unit()==CV::DepthUnit::meters"
             "（D12: 深度由库直出米，节点内不做视差换算）");

    // ---- camera_info 快照（3 期 T3）：1Hz 周期发布的内参，启动时一次性捕获 ----
    // 内参为左目全分辨率值（与上方 [calib] 日志同一来源 cam.calibration()）；
    // width/height=左目图像尺寸，depth 尺寸=stride 降采样后尺寸，align=false
    //（同光心但深度分辨率低于图像，消费者须按 stride 换算），baseline 米制一并带出
    struct CameraInfoSnapshot {
        double fx;
        double fy;
        double cx;
        double cy;
        int width;
        int height;
        int depth_width;
        int depth_height;
        double baseline;
        float max_range;
    };
    const CV::StereoCamera::stereo_calibration info_calib = cam.calibration();
    const CameraInfoSnapshot info_k{
        static_cast<double>(info_calib.intrinsics.fx),
        static_cast<double>(info_calib.intrinsics.fy),
        static_cast<double>(info_calib.intrinsics.cx),
        static_cast<double>(info_calib.intrinsics.cy),
        actual_w, actual_h,
        (actual_w + opt.stride - 1) / opt.stride,
        (actual_h + opt.stride - 1) / opt.stride,
        static_cast<double>(info_calib.baseline_m), opt.max_range};

    // ---- 三节点（D2：单进程 3 个 node_handle 共享同一台相机）----
    auto depth_node = message::node::node_handle::create(
        "stereo_camera_node_depth", "127.0.0.1", 0);
    auto cloud_node = message::node::node_handle::create(
        "stereo_camera_node_cloud", "127.0.0.1", 0);
    auto rgb_node = message::node::node_handle::create(
        "stereo_camera_node_rgb", "127.0.0.1", 0);

    depth_node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    cloud_node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    rgb_node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    log_info("三节点已创建并加入组播发现: stereo_camera_node_depth / "
             "stereo_camera_node_cloud / stereo_camera_node_rgb");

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

    // ---- 发布者（depth / cloud 走既有数据桥话题，image 走 T3 新增话题）----
    auto depth_pub = depth_node->advertise_typed<depth_msg>(cfg.topic_depth, mcast);
    auto cloud_pub = cloud_node->advertise_typed<cloud_msg>(cfg.topic_pointcloud, mcast);
    auto image_pub = rgb_node->advertise_typed<image_msg>(cfg.topic_image_stereo, mcast);
    // camera_info（JSON 轨）：{topic,type,payload} 封装由 typed_publisher 生成，
    // 与二进制轨共用同一组播 transport；载荷为本节点的内参 JSON 对象
    auto camera_info_pub =
        depth_node->advertise_typed<nlohmann::json>(cfg.topic_camera_info, mcast);

    // ---- RX 探针（同进程三节点环形互订，给出三话题 RX 计数与载荷指纹比对）----
    // 图像话题没有 GUI 侧消费方（方案 §3: 不做 GUI 端 RGB 回填），故在本进程内
    // 用另一个 node_handle 订阅，走真实组播收包路径计数；depth/cloud 另有 rocore
    // 数据桥的跨进程 RX 计数互证（README §5.3）。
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
        cfg.topic_image_stereo,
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
                log_rx(cfg.topic_image_stereo, "stereo_camera_node_rgb", b);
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
                log_rx(cfg.topic_depth, "stereo_camera_node_depth", b);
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
                log_rx(cfg.topic_pointcloud, "stereo_camera_node_cloud", b);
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
                log_rx(cfg.topic_camera_info, "stereo_camera_node_depth",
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
        // D12 每帧复核：单位一旦不是米就停发（启动时已断言过一次）
        if (cam.depth_unit() != CV::DepthUnit::meters) {
            if (++unit_reject == 1) {
                log_line(now_stamp() +
                         " [ERR] depth_unit() 变为 disparity，停止发布 depth/cloud（D12）");
            }
            return;
        }

        const CV::StereoCamera::stereo_calibration calib = cam.calibration();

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
        CV::CameraIntrinsics k;
        k.fx = calib.intrinsics.fx;
        k.fy = calib.intrinsics.fy;
        k.cx = calib.intrinsics.cx;
        k.cy = calib.intrinsics.cy;
        k.width = depth_full.cols;      // 必须等于深度图尺寸（质量门）
        k.height = depth_full.rows;
        const std::vector<glm::vec3> pts = engine::core::backproject_depth(
            k, depth_full.ptr<float>(0), depth_full.total(), opt.max_range, opt.stride);

        cloud_msg cm;
        cm.seq = dm.seq;
        cm.width = static_cast<std::uint32_t>(pts.size());
        cm.height = 1;
        cm.xyz.resize(pts.size() * 3);
        for (std::size_t i = 0; i < pts.size(); ++i) {
            // 轴向变换（与 realsense_camera_node 同构；用户人工验收 m00055/m00057 缺陷修复）：
            // backproject_depth 输出=光学系 (+X右/+Y下/+Z前)，cloud 话题契约=机体系/世界系
            // (+X前/+Y左/+Z上)（sim_robot_node.cpp:494-501、view_data.h:306-309 同口径，
            // data_bridge.h:281-284 原样渲染）。发布前不转轴 ⇒ 点云以原点为中心向上发散。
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

        // ---- 取证抽样（每 20 帧一次）：反解与反投影双自检 ----
        if (nd % 20 == 0) {
            // ① 深度单位反解：d = fx * B / z。这是库公式 z = fx * B / d 的逆运算，
            //    只进日志不回写深度（D12 禁止的是把视差当输入的正向换算）。
            int printed = 0;
            for (int r = 0; r < ds.rows && printed < 3; ++r) {
                const float* row = ds.ptr<float>(r);
                for (int c = 0; c < ds.cols && printed < 3; ++c) {
                    const float z = row[c];
                    if (!(z > 0.0f)) continue;
                    const double u = static_cast<double>(c) * opt.stride;
                    const double d_px = static_cast<double>(calib.intrinsics.fx) *
                                        static_cast<double>(calib.baseline_m) /
                                        static_cast<double>(z);
                    char b[384];
                    std::snprintf(b, sizeof(b),
                                  "[check] depth 反解样本 u=%d v=%d z=%.4fm "
                                  "d=fx*B/z=%.2fpx (fx=%.1f B=%.4fm)",
                                  static_cast<int>(u), r * opt.stride,
                                  static_cast<double>(z), d_px,
                                  static_cast<double>(calib.intrinsics.fx),
                                  static_cast<double>(calib.baseline_m));
                    log_line(now_stamp() + " " + b);
                    ++printed;
                }
            }
            // ② 点云与同帧 depth + 内参反投影一致性：降采样网格与点云采样网格同构。
            //    修正后口径：发布值=机体系 (z, -x, -y)（见上轴向变换），期望按同一变换由
            //    深度 + 内参推出，逐点核对发布值；同时打印光学系原值供场景-坐标对照。
            //    抽样=上/中/下三行首个有效像素（对照“墙在前 x>0、桌面在下 z<0”）；
            //    pts 索引=光栅顺序中有效像素的序号（与 backproject_depth 输出同构）。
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
                                          "| K %dx%d == depth %dx%d",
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

    // 左目 image：JPEG q90 压缩（codec=1）全分辨率发布，失败回退 raw（codec=0）。
    // 复用 im / jpeg_buf 缓冲避免每帧分配；异常防护与 realsense_camera_node 对齐。
    std::atomic<bool> jpeg_err_logged{false};
    image_msg im;
    std::size_t im_capacity = 0;
    std::vector<unsigned char> jpeg_buf;
    runtime::periodic_timer image_timer(opt.image_rate_hz, [&]() {
        try {
            cv::Mat left;
            if (!cam.get_left_image(left) || left.empty()) {
                ++skip_image;
                return;
            }
            if (left.dims != 2 || left.cols <= 0 || left.rows <= 0 ||
                left.type() != CV_8UC3 || left.elemSize() != 3) {
                log_line(now_stamp() + " [ERR] [image] 左目彩色图非法（type/dims/size），跳过本帧");
                ++skip_image;
                return;
            }
            const bool continuous = left.isContinuous();
            const std::size_t step = static_cast<std::size_t>(left.cols) * left.channels();
            const std::size_t need = step * static_cast<std::size_t>(left.rows);
            if (need == 0 || need > kMaxImageBytes || (!continuous && left.step[0] < step)) {
                log_line(now_stamp() + " [ERR] [image] 缓冲步长/尺寸非法，跳过本帧");
                ++skip_image;
                return;
            }
            if (!continuous) left = left.clone();

            im.seq = ++seq;
            im.width = static_cast<std::uint32_t>(left.cols);
            im.height = static_cast<std::uint32_t>(left.rows);
            im.channels = static_cast<std::uint32_t>(left.channels());
            im.step = static_cast<std::uint32_t>(step);
            // 仅容量不足时扩容；上帧 jpeg 码流较短会使 size 小于 need，需恢复 size 承接 memcpy
            if (im_capacity < need) {
                im.data.resize(need);
                im_capacity = need;
            } else if (im.data.size() != need) {
                im.data.resize(need);
            }
            if (im.data.size() != need) {
                log_line(now_stamp() + " [ERR] [image] 缓冲分配不符，跳过本帧");
                ++skip_image;
                return;
            }
            std::memcpy(im.data.data(), left.data, need);

            // JPEG q90 压缩（与 realsense_camera_node 同口径）：在 memcpy 之后、
            // hash/probe/publish 之前完成。宽/高/通道/step 保持解压后原始尺寸
            // （1280x720x3, step=3840），与深度逐像素对齐；编码失败回退 raw 并限流打一次 [ERR]。
            im.codec = 0;
            jpeg_buf.clear();
            try {
                if (cv::imencode(".jpg", left, jpeg_buf,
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
            if (im.data.empty() || im.data.size() > kMaxImageBytes) {
                log_line(now_stamp() + " [ERR] [image] 发送载荷为空或超限，跳过本帧");
                ++skip_image;
                return;
            }

            // 指纹在编码后计算，哈希覆盖实际发送字节，确保 RX 自订阅探针 tx_match 成立
            const std::uint32_t h = fnv1a32(im.data.data(), im.data.size());
            image_ring.push(im.seq, h);
            image_pub.publish(im);
            ++tx_image;

            if (!opt.quiet) {
                // 24 字节头（6 个 u32）+ 实际发送字节
                const std::size_t bytes = im.data.size() + 24;
                char b[360];
                std::snprintf(b, sizeof(b),
                              "{\"seq\":%u,\"w\":%u,\"h\":%u,\"ch\":%u,"
                              "\"codec\":%u,\"bytes\":%zu,\"frags\":%zu,"
                              "\"hash\":\"%s\"}",
                              im.seq, im.width, im.height, im.channels, im.codec, bytes,
                              (bytes + message::node::kMaxFragmentBody - 1) /
                                  message::node::kMaxFragmentBody,
                              hex32(h).c_str());
                log_tx(cfg.topic_image_stereo, b);
            }
        } catch (const cv::Exception& e) {
            log_line(now_stamp() + std::string(" [ERR] [image] OpenCV 异常，跳过本帧: ") + e.what());
            ++skip_image;
        } catch (const std::exception& e) {
            log_line(now_stamp() + std::string(" [ERR] [image] 异常，跳过本帧: ") + e.what());
            ++skip_image;
        }
    }, "image");

    // ---- camera_info 定时发布（3 期 T3）：启动后立即发一次，随后 1Hz 周期 ----
    auto publish_camera_info = [&]() {
        nlohmann::json payload;
        payload["camera"] = "stereo";
        payload["fx"] = info_k.fx;
        payload["fy"] = info_k.fy;
        payload["cx"] = info_k.cx;
        payload["cy"] = info_k.cy;
        payload["width"] = info_k.width;
        payload["height"] = info_k.height;
        payload["depth_width"] = info_k.depth_width;
        payload["depth_height"] = info_k.depth_height;
        payload["stride"] = opt.stride;
        payload["align"] = false;
        payload["depth_unit"] = "m";
        payload["max_range"] = info_k.max_range;
        payload["baseline"] = info_k.baseline;
        payload["stamp"] = static_cast<std::int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count());
        camera_info_pub.publish(payload);

        if (!opt.quiet) {
            char b[448];
            std::snprintf(b, sizeof(b),
                          "{\"camera\":\"stereo\",\"fx\":%.2f,\"fy\":%.2f,"
                          "\"cx\":%.2f,\"cy\":%.2f,\"w\":%d,\"h\":%d,"
                          "\"depth_w\":%d,\"depth_h\":%d,\"stride\":%d,"
                          "\"align\":false,\"unit\":\"m\",\"max_range\":%.1f,"
                          "\"baseline\":%.4f}",
                          info_k.fx, info_k.fy, info_k.cx, info_k.cy,
                          info_k.width, info_k.height, info_k.depth_width,
                          info_k.depth_height, opt.stride,
                          static_cast<double>(info_k.max_range), info_k.baseline);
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
                  "stereo_camera_node 正常退出 tx depth=%llu cloud=%llu image=%llu "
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

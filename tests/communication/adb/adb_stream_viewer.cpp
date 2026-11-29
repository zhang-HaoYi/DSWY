/**
 * @file adb_stream_viewer.cpp
 * @brief C14「连续解码观看」程序：屏幕流 → 解码 → 实时显示（默认 200s，可调）
 *
 * 用途（人工判据，不纳入 ctest 默认门禁）：
 * - 连续运行 > 3 分钟（默认 --duration-sec 200），肉眼判断帧连续性、180s 时限处理、
 *   长跑稳定性（重启/看门狗/降级是否可见）；
 * - 每秒打印统计行（codec / seq / fps / restarts / drops / bytes），便于记录长跑数据。
 *
 * 解码只存在于本测试程序内（库本体不解码）；
 * 解码管线（ffmpeg 子进程 / rawvideo 切帧）已抽到同目录 `adb_decode_pipe.hpp`，
 * 本程序与综合 demo `adb_demo.cpp` 共用（抽取后行为不变）：
 * - H.264/H.265：NAL payload 写入 ffmpeg 子进程 stdin
 *   （`-f h264|hevc -i pipe:0 -an -f rawvideo -pix_fmt bgr24 -`；不要加 `-fflags nobuffer`，实测该参数会让 ffmpeg 不输出任何帧），
 *   从 stdout 按 W*H*3 切帧 → cv::Mat → cv::imshow；W*H 与 screenrecord --size 一致；
 * - 子进程由共享头内的 child_pipe 直连 CreateProcessW 启动（不经 comm::ProcessPipe，
 *   后者启动 ffmpeg 时 start() 挂起）：stdout/stderr 读线程 + stdin 写线程限长写，
 *   写无进展超过 3s 判超时、stop() 先关 stdin 再 TerminateProcess 兜底，不会挂死；
 * - PNG：cv::imdecode 解 envelope payload；
 * - 未找到 OpenCV 时全部路径只统计不解码（不显示），用于无 GUI/无 OpenCV 的 smoke。
 *
 * 采集尺寸 / 显示比例（横竖屏自适应，默认开启）：
 * - 默认不再固定 720x1280：启动时取设备当前显示几何（`dumpsys window displays` 的
 *   `cur=WxH`），采集尺寸取它的同朝向等比缩小版（竖屏 720x1280 / 横屏 1280x720，长边
 *   1280）。固定竖屏尺寸会让 screenrecord 把横屏内容缩放后信箱化（实测非黑像素只剩
 *   30.71%）——即「9:16 + 大黑框 + 缩小 16:9」；缩小版与旧默认同量级，不牺牲帧率；
 * - 后台线程按 1s 轮询显示几何，旋转/尺寸变化即 stop()+start() 重启屏幕流换采集尺寸，
 *   旧 ffmpeg 管线先 stop()，新尺寸在首帧时重新 start（rawvideo 切帧尺寸随管线重建），
 *   帧队列清空避免旧尺寸帧喂进新管线；窗口按帧真实比例 resize（窗口层面缩放，不加黑边）；
 * - `--width/--height` 显式给出时保持旧的固定采集尺寸行为（不做尺寸自适应）；
 * - 统计跨重启累计；`--no-display` 的只统计语义不变。
 *
 * 设备与 adb：
 * - 序列号：--serial/-s > 环境变量 MYLIB_ADB_TEST_DEVICE；adb 路径：--adb > MYLIB_ADB_PATH > PATH；
 * - serial 含 ':' 时先 `adb connect <serial>`（同进程内完成，避免 adb server 被回收）；
 * - 无设备/无 adb 能力时打印 SKIP 并 exit 0；启动即失败且非 SKIP 条件时 exit 1。
 *
 * 线程约束（screen_stream.hpp）：stop()/start() 不得在帧回调线程内调用。本程序
 * 在回调里只把 payload 拷进有界队列，解码/停止都在主线程，故安全。
 */

#include "adb_decode_pipe.hpp"
#include "communication/adb/adb_config.hpp"
#include "communication/adb/envelope_view.hpp"
#include "communication/adb/screen_stream.hpp"
#include "communication/process_pipe.hpp"

#if defined(MYLIB_VIEWER_WITH_OPENCV)
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/highgui.hpp>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

// -----------------------------------------------------------------------------
// 参数
// -----------------------------------------------------------------------------
struct viewer_options {
    std::string serial;
    std::string adb_path;
    std::string codec_pref = "auto";          ///< auto|h264|h265|png
    int duration_sec = 200;                   ///< 默认 200s（>180s，覆盖 3 分钟时限判据）
    int stats_every_sec = 1;
    bool no_display = false;
    int width = 0;                            ///< 0 = 跟随设备显示几何（自适应）
    int height = 0;                           ///< 0 = 跟随设备显示几何（自适应）
};

std::string env_or_empty(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

void print_usage() {
    std::cout <<
        "adb_stream_viewer —— adb 屏幕流连续解码观看程序（C14）\n"
        "参数：\n"
        "  -s, --serial <serial>       设备序列号（默认 MYLIB_ADB_TEST_DEVICE）\n"
        "      --adb <path>            adb 可执行路径（默认 MYLIB_ADB_PATH > PATH）\n"
        "      --duration-sec <n>      运行秒数（默认 200；>=180 用于验证 3 分钟时限）\n"
        "      --codec auto|h264|h265|png  编码偏好（默认 auto：h264→h265→png）\n"
        "      --no-display            只统计不显示（CI 式 smoke）\n"
        "      --stats-every-sec <n>   统计行间隔秒（默认 1，0 = 不打印周期行）\n"
        "      --width/--height <n>    固定采集与解码尺寸（默认不传：跟随设备当前显示几何，\n"
        "                              取同朝向等比缩小版，竖屏 720x1280 / 横屏 1280x720；\n"
        "                              旋转自动重启换尺寸）\n"
        "  -h, --help                  打印本帮助\n";
}

bool parse_args(int argc, char** argv, viewer_options& opt, bool& help) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&](std::string& out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        if (a == "-h" || a == "--help") {
            help = true;
            continue;
        }
        std::string v;
        if (a == "-s" || a == "--serial") {
            if (!next(opt.serial)) return false;
        } else if (a == "--adb") {
            if (!next(opt.adb_path)) return false;
        } else if (a == "--codec") {
            if (!next(opt.codec_pref)) return false;
        } else if (a == "--duration-sec") {
            if (!next(v)) return false;
            opt.duration_sec = std::max(1, std::atoi(v.c_str()));
        } else if (a == "--stats-every-sec") {
            if (!next(v)) return false;
            opt.stats_every_sec = std::max(0, std::atoi(v.c_str()));
        } else if (a == "--no-display") {
            opt.no_display = true;
        } else if (a == "--width") {
            if (!next(v)) return false;
            opt.width = std::max(0, std::atoi(v.c_str()));
        } else if (a == "--height") {
            if (!next(v)) return false;
            opt.height = std::max(0, std::atoi(v.c_str()));
        } else {
            std::cout << "[viewer] 未知参数: " << a << "\n";
            return false;
        }
    }
    return true;
}

// -----------------------------------------------------------------------------
// 一次性 adb 命令（connect / devices 等）：同进程内 run 完即止
// -----------------------------------------------------------------------------
std::string run_quick(const std::string& exe, const std::vector<std::string>& args, int timeout_ms) {
    comm::ProcessPipe pipe(exe, args);
    pipe.set_max_buffer_size(4 * 1024 * 1024);
    if (!pipe.start().ok()) {
        return {};
    }
    std::string out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        std::string chunk = pipe.read_output(50);
        if (!chunk.empty()) {
            out += chunk;
        }
        if (!pipe.is_running()) {
            out += pipe.read_output(0);
            break;
        }
    }
    pipe.stop();
    return out;
}

// -----------------------------------------------------------------------------
// 帧队列（回调线程 → 主线程）
// -----------------------------------------------------------------------------
struct queued_frame {
    comm::adb::codec c = comm::adb::codec::h264;
    std::uint32_t seq = 0;
    std::uint64_t timestamp_us = 0;
    bool restart = false;
    bool keyframe = false;
    std::string payload;
};

class frame_queue {
public:
    explicit frame_queue(std::size_t cap) : cap_(cap) {}

    void push(queued_frame f) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.size() >= cap_) {
            queue_.pop_front();
            ++dropped_;
        }
        queue_.push_back(std::move(f));
        cv_.notify_one();
    }

    bool pop(queued_frame& out, int timeout_ms) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                          [this] { return !queue_.empty() || closed_; })) {
            return false;
        }
        if (queue_.empty()) return false;
        out = std::move(queue_.front());
        queue_.pop_front();
        return true;
    }

    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        cv_.notify_all();
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_.size();
    }
    std::uint64_t dropped() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return dropped_;
    }

    /// 清空待解码帧：几何重启后旧尺寸的帧不得喂进新解码管线
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.clear();
    }

private:
    std::size_t cap_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<queued_frame> queue_;
    std::uint64_t dropped_ = 0;
    bool closed_ = false;
};

// -----------------------------------------------------------------------------
// 显示：窗口按帧真实宽高比等比缩放（窗口层面缩放，画面本身不补黑边）
// -----------------------------------------------------------------------------
#if defined(MYLIB_VIEWER_WITH_OPENCV)
constexpr const char* k_window_name = "adb_stream_viewer";

/// 按帧真实宽高比调整显示窗口；比例不变则不重复 resize
/// @return 本次是否实际调整了窗口
bool fit_window_to_frame(int frame_w, int frame_h, int& window_w, int& window_h) {
    if (frame_w <= 0 || frame_h <= 0) return false;
    const adb_decode::frame_box budget = adb_decode::screen_budget();
    const adb_decode::frame_box want =
        adb_decode::fit_frame_box(frame_w, frame_h, budget.width, budget.height);
    if (want.width == window_w && want.height == window_h) return false;
    try {
        cv::resizeWindow(k_window_name, want.width, want.height);
    } catch (const cv::Exception& e) {
        std::cout << "[viewer] 调整窗口失败: " << e.what() << "\n";
        return false;
    }
    window_w = want.width;
    window_h = want.height;
    std::cout << "[viewer] 窗口按帧比例调整: 帧 " << frame_w << "x" << frame_h << " -> 窗口 "
              << window_w << "x" << window_h << "\n";
    return true;
}
#endif

} // namespace

int main(int argc, char** argv) {
    adb_decode::enable_utf8_console(); // 控制台 UTF-8：避免 GBK 代码页把中文输出显示成乱码
    std::cout.setf(std::ios::unitbuf); // 每行立刷：显示路径异常退出时也不丢摘要
    viewer_options opt;
    bool help = false;
    if (!parse_args(argc, argv, opt, help)) {
        print_usage();
        return 1;
    }
    if (help) {
        print_usage();
        return 0;
    }

    // --- 序列号 / adb 路径：参数 > 环境变量 -----------------------------------
    if (opt.serial.empty()) opt.serial = env_or_empty("MYLIB_ADB_TEST_DEVICE");
    if (opt.adb_path.empty()) opt.adb_path = env_or_empty("MYLIB_ADB_PATH");

    auto adb_resolved = comm::adb::resolve_adb_path(opt.adb_path);
    if (!adb_resolved.ok()) {
        std::cout << "[viewer] SKIP: adb 不可用（" << adb_resolved.error_string() << "）\n";
        return 0;
    }
    const std::string adb_path = adb_resolved.value();

    if (!opt.serial.empty()) {
        auto serial_ok = comm::adb::validate_serial(opt.serial);
        if (!serial_ok.ok()) {
            std::cout << "[viewer] 序列号非法: " << opt.serial << "（" << serial_ok.error_string() << "）\n";
            return 1;
        }
    }

    std::cout << "[viewer] adb=" << adb_path << " serial="
              << (opt.serial.empty() ? "<default>" : opt.serial)
              << " codec=" << opt.codec_pref << " duration=" << opt.duration_sec
              << "s display=" << (opt.no_display ? "off" : "auto") << "\n";

    // --- 含 ':' 的 serial 先 connect（仅本进程内即时使用） --------------------
    if (opt.serial.find(':') != std::string::npos) {
        const std::string out = run_quick(adb_path, {"connect", opt.serial}, 5000);
        std::string trimmed = out;
        while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r')) trimmed.pop_back();
        std::cout << "[viewer] adb connect: " << (trimmed.empty() ? "<no output>" : trimmed) << "\n";
    }

    // --- 编码偏好 -------------------------------------------------------------
    std::vector<comm::adb::codec> preference;
    if (opt.codec_pref == "h264") {
        preference = {comm::adb::codec::h264};
    } else if (opt.codec_pref == "h265") {
        preference = {comm::adb::codec::h265};
    } else if (opt.codec_pref == "png") {
        preference = {comm::adb::codec::png};
    } else if (opt.codec_pref == "auto") {
        // auto：h264 优先（模拟器普遍无 h265，先探测 h264 可显著缩短启动耗时），
        // 失败再退 h265 → PNG。库默认偏好仍为 h265→h264→png，此处只是观看程序的策略。
        preference = {comm::adb::codec::h264, comm::adb::codec::h265, comm::adb::codec::png};
    } else {
        std::cout << "[viewer] 未知 --codec 值: " << opt.codec_pref << "\n";
        return 1;
    }

    // --- ffmpeg（H.26x 解码；PNG 不需要） ------------------------------------
    const std::string ffmpeg_path = adb_decode::resolve_ffmpeg();
    const bool need_ffmpeg = (opt.codec_pref != "png");
    if (need_ffmpeg && ffmpeg_path.empty()) {
        std::cout << "[viewer] 未找到 ffmpeg（res/bin/FFMPEG/ffmpeg.exe 或 PATH），"
                     "H.26x 只统计不解码\n";
    } else if (need_ffmpeg) {
        std::cout << "[viewer] ffmpeg=" << ffmpeg_path << "\n";
    }

    // --- 屏幕流 --------------------------------------------------------------
    comm::adb::adb_config acfg;
    acfg.adb_path = adb_path;
    acfg.serial = opt.serial;
    comm::adb::screen_stream stream(acfg);

    frame_queue queue(8);
    stream.set_frame_sink([&queue](const comm::adb::frame_envelope& frame) {
        if (frame.payload.empty()) return;
        queued_frame f;
        f.c = frame.codec_type();
        f.seq = frame.seq;
        f.timestamp_us = frame.timestamp_us;
        f.restart = frame.restart();
        f.keyframe = frame.keyframe();
        f.payload.assign(frame.payload.data(), frame.payload.size());
        queue.push(std::move(f));
    });

    // --- 采集尺寸：默认跟随设备当前显示几何（横竖屏自适应） ------------------
    // 固定竖屏尺寸会让 screenrecord 把横屏内容缩放后信箱化（实测非黑像素仅 30.71%），
    // 所以默认按「显示几何的同朝向等比缩小版」采集（竖屏 720x1280 / 横屏 1280x720，
    // 长边 1280）；--width/--height 显式给出时保持旧的固定尺寸行为。
    const bool adaptive_size = !(opt.width > 0 && opt.height > 0);
    int capture_w = opt.width > 0 ? opt.width : 720;
    int capture_h = opt.height > 0 ? opt.height : 1280;
    adb_decode::display_geometry display_geom;
    if (adaptive_size) {
        display_geom = adb_decode::query_display_geometry(adb_path, opt.serial);
        if (display_geom.valid()) {
            const adb_decode::frame_box capture = adb_decode::capture_size_for_display(display_geom);
            capture_w = capture.width;
            capture_h = capture.height;
            std::cout << "[viewer] 设备显示几何 " << display_geom.to_string() << "，采集尺寸 "
                      << capture_w << "x" << capture_h << "（同朝向等比缩小，避免信箱化）\n";
        } else {
            std::cout << "[viewer] 未取得设备显示几何（dumpsys window displays），按兜底 "
                      << capture_w << "x" << capture_h << " 采集；旋转自适应不可用\n";
        }
    } else {
        std::cout << "[viewer] 固定采集尺寸 " << capture_w << "x" << capture_h
                  << "（--width/--height，尺寸自适应关闭）\n";
    }

    comm::adb::stream_config scfg;
    scfg.codec_preference = preference;
    scfg.width = capture_w;
    scfg.height = capture_h;

    const auto wall_start = std::chrono::steady_clock::now();
    auto start_res = stream.start(scfg);
    if (!start_res.ok()) {
        std::cout << "[viewer] 流启动失败: " << start_res.error_string() << "\n";
        return 1;
    }

    // 后台轮询显示几何：旋转/尺寸变化 → 重启屏幕流换采集尺寸（固定尺寸模式不启用）
    adb_decode::display_watcher geometry_watcher;
    if (adaptive_size) {
        geometry_watcher.start(adb_path, opt.serial, 900);
    }

    // --- 显示能力探测 --------------------------------------------------------
    bool display_ok = false;
#if defined(MYLIB_VIEWER_WITH_OPENCV)
    if (!opt.no_display) {
        try {
            // WINDOW_NORMAL：窗口尺寸按帧真实宽高比等比缩放（见 fit_window_to_frame）
            cv::namedWindow(k_window_name, cv::WINDOW_NORMAL);
            display_ok = true;
        } catch (const cv::Exception& e) {
            std::cout << "[viewer] 无可用 GUI（cv::namedWindow 失败）：" << e.what()
                      << "；退化为只统计\n";
            display_ok = false;
        }
    }
#else
    if (!opt.no_display) {
        std::cout << "[viewer] 构建时未找到 OpenCV：显示与 PNG 解码不可用，只统计\n";
    }
#endif

    adb_decode::h26x_pipeline h26x;
    bool h26x_started = false;
    bool decoder_dead = false;
    int decoder_w = 0; ///< 当前 ffmpeg 管线宽度（rawvideo 按此尺寸切帧）
    int decoder_h = 0; ///< 当前 ffmpeg 管线高度
    int window_w = 0;  ///< 当前显示窗口像素尺寸
    int window_h = 0;
    comm::adb::codec active_codec = preference.front();
    bool codec_known = false;

    std::uint64_t decoded_frames = 0;
    std::uint64_t png_frames = 0;
    std::uint64_t local_drops = 0;
    std::uint64_t size_restarts = 0;
    comm::adb::stream_stats accumulated{}; ///< 重启前的分段统计（start() 会清零 stats）
    int esc_key = -1;
    bool user_quit = false;
    std::string last_error;

    /// 跨几何重启累计的统计（与 demo 同口径）
    auto combined_stats = [&] {
        comm::adb::stream_stats out = accumulated;
        const comm::adb::stream_stats current = stream.stats();
        out.frames += current.frames;
        out.bytes += current.bytes;
        out.restarts += current.restarts;
        out.drops += current.drops;
        out.resyncs += current.resyncs;
        out.seq_last = current.seq_last;
        out.current_codec = current.current_codec;
        out.state = current.state;
        out.last_error = current.last_error;
        return out;
    };

    /// 旋转自适应：按新几何重启屏幕流（旧进程 stop() 收尾），解码管线在首帧时按新尺寸重建；
    /// 帧队列清空，避免旧尺寸帧喂进新管线。
    auto restart_for_geometry = [&](const adb_decode::display_geometry& geometry) -> bool {
        if (!geometry.valid()) return false;
        std::cout << "[viewer] 显示几何变化 " << display_geom.to_string() << " -> "
                  << geometry.to_string() << "，重启屏幕流与解码管线\n";
        const comm::adb::stream_stats segment = stream.stats();
        accumulated.frames += segment.frames;
        accumulated.bytes += segment.bytes;
        accumulated.restarts += segment.restarts;
        accumulated.drops += segment.drops;
        accumulated.resyncs += segment.resyncs;
        h26x.stop();
        h26x_started = false;
        decoder_dead = false;
        decoder_w = 0;
        decoder_h = 0;
        stream.stop();
        queue.clear();
        const adb_decode::frame_box capture = adb_decode::capture_size_for_display(geometry);
        comm::adb::stream_config next = scfg;
        next.width = capture.width;
        next.height = capture.height;
        auto started = stream.start(next);
        if (!started.ok()) {
            last_error = "按显示几何重启屏幕流失败: " + started.error_string();
            std::cout << "[viewer] " << last_error << "\n";
            return false;
        }
        scfg = next;
        display_geom = geometry;
        capture_w = capture.width;
        capture_h = capture.height;
        ++size_restarts;
        std::cout << "[viewer] 屏幕流已按 " << capture_w << "x" << capture_h << " 重启（几何重启累计 "
                  << size_restarts << " 次）\n";
        return true;
    };

    // 两次几何重启的最小间隔：旋转过渡期偶发中间值时不抖动重启
    const auto geometry_restart_gap = std::chrono::milliseconds(2500);
    auto last_geometry_restart = wall_start - geometry_restart_gap;

    // 诊断：把喂给 ffmpeg 的 NAL 字节原样落盘（该 dump 可直接用 ffmpeg 离线解）
    std::string dump_path = env_or_empty("MYLIB_VIEWER_NAL_DUMP");
    std::ofstream dump_file;
    if (!dump_path.empty()) {
        dump_file.open(dump_path, std::ios::binary | std::ios::trunc);
        std::cout << "[viewer] NAL dump -> " << dump_path << "\n";
    }
    auto now = [] { return std::chrono::steady_clock::now(); };

    // 每秒统计 / 主循环
    int next_stats_sec = opt.stats_every_sec > 0 ? opt.stats_every_sec : 0;
    const auto deadline = wall_start + std::chrono::seconds(opt.duration_sec);

    while (now() < deadline) {
        // 0) 旋转自适应：几何变化即换采集尺寸（限最小间隔，避免过渡期抖动重启）
        if (adaptive_size) {
            const adb_decode::display_geometry geometry = geometry_watcher.latest();
            if (geometry.valid() && geometry != display_geom &&
                now() - last_geometry_restart >= geometry_restart_gap) {
                if (!restart_for_geometry(geometry)) break;
                last_geometry_restart = now();
            }
        }

        // 1) 取帧（无帧则 5ms 超时，避免忙等）
        queued_frame frame;
        bool got = queue.pop(frame, 5);

        const double elapsed_s = std::chrono::duration<double>(now() - wall_start).count();

        if (got) {
            if (!codec_known) {
                codec_known = true;
                active_codec = frame.c;
                std::cout << "[viewer] 首帧 codec=" << comm::adb::codec_name(frame.c)
                          << " seq=" << frame.seq << " restart=" << (frame.restart ? 1 : 0)
                          << " keyframe=" << (frame.keyframe ? 1 : 0)
                          << " payload=" << frame.payload.size() << "B\n";
            }

            if (frame.c == comm::adb::codec::png) {
#if defined(MYLIB_VIEWER_WITH_OPENCV)
                cv::Mat img = cv::imdecode(
                    cv::Mat(1, static_cast<int>(frame.payload.size()), CV_8UC1,
                            const_cast<char*>(frame.payload.data())),
                    cv::IMREAD_COLOR);
                if (!img.empty()) {
                    ++decoded_frames;
                    ++png_frames;
                    if (display_ok) {
                        cv::Mat canvas = img.clone();
                        fit_window_to_frame(canvas.cols, canvas.rows, window_w, window_h);
                        cv::putText(canvas,
                                    "png seq=" + std::to_string(frame.seq) +
                                        " fps=" + std::to_string(static_cast<int>(decoded_frames / std::max(0.001, elapsed_s))) +
                                        " drop=" + std::to_string(combined_stats().drops + queue.dropped()),
                                    {8, 24}, cv::FONT_HERSHEY_SIMPLEX, 0.6, {0, 255, 0}, 2);
                        cv::imshow(k_window_name, canvas);
                        esc_key = cv::waitKey(1);
                    }
                }
#else
                ++png_frames; // 未编 OpenCV：只统计 payload 数，不解码
#endif
            } else {
                // H.26x：确保 ffmpeg 管线与当前编码一致（codec 只在信封里，不随帧变化）
                if (!h26x_started && !decoder_dead) {
                    if (ffmpeg_path.empty()) {
                        decoder_dead = true;
                    } else {
                        // rawvideo 切帧尺寸固定：必须与当前采集尺寸一致（旋转后重建管线）
                        decoder_w = capture_w;
                        decoder_h = capture_h;
                        std::cout << "[viewer] 启动 ffmpeg 解码管线: "
                                  << comm::adb::codec_name(frame.c) << " " << decoder_w << "x"
                                  << decoder_h << " bgr24\n";
                        h26x_started = h26x.start(ffmpeg_path, frame.c, decoder_w, decoder_h);
                        if (!h26x_started) {
                            decoder_dead = true;
                            decoder_w = 0;
                            decoder_h = 0;
                        }
                    }
                }
                if (h26x_started && h26x.alive()) {
                    h26x.feed(frame.payload);
                    if (dump_file.is_open()) dump_file.write(frame.payload.data(), static_cast<std::streamsize>(frame.payload.size()));
                } else if (h26x_started && !h26x.alive() && !decoder_dead) {
                    last_error = h26x.write_timeout()
                                     ? ("ffmpeg 写超时（连续 " + std::to_string(h26x.write_timeout_ms()) +
                                        "ms 无进展）")
                                     : ("ffmpeg 写入失败（write_failures=" +
                                        std::to_string(h26x.write_failures()) +
                                        " GetLastError=" + std::to_string(h26x.write_error()) + "）");
                    const std::string tail = h26x.stderr_tail();
                    if (!tail.empty()) last_error += " stderr=" + tail;
                    std::cout << "[viewer] 解码管线失效: " << last_error << "；改为只统计\n";
                    decoder_dead = true;
                    h26x.stop();
                }
            }
        }

        // 2) 排空 ffmpeg stdout（即使本轮到没有新 envelope 也要收）
        if (h26x_started && !decoder_dead) {
            const int drained = h26x.drain([&](const std::uint8_t* pixels) {
                ++decoded_frames;
#if defined(MYLIB_VIEWER_WITH_OPENCV)
                if (display_ok) {
                    cv::Mat img(decoder_h, decoder_w, CV_8UC3, const_cast<std::uint8_t*>(pixels));
                    fit_window_to_frame(decoder_w, decoder_h, window_w, window_h);
                    const auto st = combined_stats();
                    const double fps = decoded_frames / std::max(0.001, elapsed_s);
                    std::string overlay =
                        std::string("codec=") + comm::adb::codec_name(active_codec) +
                        " seq=" + std::to_string(st.seq_last) +
                        " fps=" + std::to_string(static_cast<int>(fps)) +
                        " restarts=" + std::to_string(st.restarts) +
                        " drops=" + std::to_string(st.drops + queue.dropped()) +
                        " bytes=" + std::to_string(st.bytes);
                    const double font_scale =
                        std::max(0.5, std::min(1.8, decoder_w / 1280.0 * 0.6));
                    cv::putText(img, overlay,
                                {8, static_cast<int>(std::lround(24 * font_scale / 0.6))},
                                cv::FONT_HERSHEY_SIMPLEX, font_scale, {0, 255, 0},
                                std::max(1, static_cast<int>(std::lround(2 * font_scale / 0.6))));
                    cv::imshow(k_window_name, img);
                    esc_key = cv::waitKey(1);
                }
#else
                (void)pixels;
#endif
            });
            if (drained > 0 && display_ok) {
                // 标题栏同步统计（窗口已存在）
            }
            if (display_ok && (decoded_frames % 30ull) == 0ull) {
                const auto st = combined_stats();
                try {
                    cv::setWindowTitle(
                        k_window_name,
                        std::string("adb_stream_viewer | ") + comm::adb::codec_name(active_codec) +
                            " | seq=" + std::to_string(st.seq_last) +
                            " fps=" + std::to_string(static_cast<int>(decoded_frames / std::max(0.001, elapsed_s))) +
                            " restarts=" + std::to_string(st.restarts) +
                            " drops=" + std::to_string(st.drops + queue.dropped()));
                } catch (const cv::Exception&) {
                }
            }
        }

        // 3) 周期统计行
        if (next_stats_sec > 0 && elapsed_s >= next_stats_sec) {
            const auto st = combined_stats();
            const double fps = decoded_frames / std::max(0.001, elapsed_s);
            std::cout << "[viewer] t=" << static_cast<int>(elapsed_s) << "s"
                      << " codec=" << comm::adb::codec_name(st.current_codec)
                      << " seq=" << st.seq_last
                      << " decoded=" << decoded_frames
                      << " fps=" << (fps > 0 ? std::to_string(static_cast<int>(fps)) : "0")
                      << " restarts=" << st.restarts
                      << " drops=" << (st.drops + queue.dropped())
                      << " bytes=" << st.bytes
                      << " state=" << comm::adb::stream_state_name(st.state)
                      << (st.last_error.empty() ? "" : (" last_error=" + st.last_error))
                      << "\n";
            next_stats_sec += opt.stats_every_sec;
        }

        // 4) 退出键（ESC/q）
        if (esc_key == 27 || esc_key == 'q' || esc_key == 'Q') {
            user_quit = true;
            break;
        }

        // 5) 流已 failed 且无更多帧：提前收尾（仍打印汇总）
        if (codec_known || elapsed_s > 5.0) {
            const auto st = stream.stats();
            if (st.state == comm::adb::stream_state::failed && queue.size() == 0) {
                last_error = st.last_error;
                break;
            }
        }
    }

    // --- 收尾 ----------------------------------------------------------------
    geometry_watcher.stop();
    std::cout << "[viewer] cleanup: stop h26x\n" << std::flush;
    h26x.stop();
    queue.close();
    std::cout << "[viewer] cleanup: stop stream\n" << std::flush;
    comm::adb::stream_stats total = combined_stats();
    stream.stop();
    {
        // 摘要口径与修复前一致：state/last_error 取 stop() 之后的快照（计数不受影响）
        const comm::adb::stream_stats final_snapshot = stream.stats();
        total.state = final_snapshot.state;
        total.last_error = final_snapshot.last_error;
    }
    std::cout << "[viewer] cleanup: done\n" << std::flush;

    const double total_s = std::chrono::duration<double>(now() - wall_start).count();
    const double fps = decoded_frames / std::max(0.001, total_s);

    std::cout << "=== adb_stream_viewer summary ===\n";
    std::cout << "serial=" << (opt.serial.empty() ? "<default>" : opt.serial) << "\n";
    std::cout << "codec=" << comm::adb::codec_name(total.current_codec) << "\n";
    std::cout << "frames=" << total.frames << "\n";
    std::cout << "decoded_frames=" << decoded_frames << (png_frames ? (" (png=" + std::to_string(png_frames) + ")") : "") << "\n";
    std::cout << "bytes=" << total.bytes << "\n";
    std::cout << "seq_last=" << total.seq_last << "\n";
    std::cout << "restarts=" << total.restarts << "\n";
    std::cout << "size_restarts=" << size_restarts << "\n";
    std::cout << "display=" << (display_geom.valid() ? display_geom.to_string() : "unknown") << "\n";
    std::cout << "capture=" << capture_w << "x" << capture_h << "\n";
    std::cout << "window=" << window_w << "x" << window_h << "\n";
    std::cout << "drops=" << (total.drops + queue.dropped()) << " (stream=" << total.drops
              << " queue=" << queue.dropped() << ")\n";
    std::cout << "resyncs=" << total.resyncs << "\n";
    std::cout << "geometry_polls=" << geometry_watcher.polls() << "\n";
    std::cout << "geometry_hits=" << geometry_watcher.hits() << "\n";
    std::cout << "geometry_shell_starts=" << geometry_watcher.shell_starts() << "\n";
    std::cout << "geometry_shell_restarts=" << geometry_watcher.shell_restarts() << "\n";
    std::cout << "fps=" << (fps > 0 ? std::to_string(fps) : "0") << "\n";
    std::cout << "elapsed_sec=" << total_s << "\n";
    std::cout << "state=" << comm::adb::stream_state_name(total.state) << "\n";
    if (!total.last_error.empty()) std::cout << "last_error=" << total.last_error << "\n";
    if (!h26x_started) std::cout << "decoder=off（未启动 ffmpeg 管线）\n";
    else if (decoder_dead) {
        std::cout << "decoder=dead（" << (h26x.write_timeout() ? "write-timeout" : "write-failed")
                  << "）\n";
    } else {
        std::cout << "decoder=h26x（feed_dropped=" << h26x.feed_dropped() << "）\n";
    }
    {
        const std::string dec_err = h26x.stderr_tail();
        if (!dec_err.empty()) std::cout << "ffmpeg_stderr=" << dec_err << "\n";
    }
    if (user_quit) std::cout << "exit_reason=user\n";
    else if (now() >= deadline) std::cout << "exit_reason=duration\n";
    else std::cout << "exit_reason=" << (last_error.empty() ? "stopped" : "failed") << "\n";
#if defined(MYLIB_VIEWER_WITH_OPENCV)
    if (display_ok) {
        // 显示路径收尾：显式销毁窗口再退出，避免 highgui 在进程退出时清理窗口崩溃
        try {
            cv::destroyWindow(k_window_name);
            cv::destroyAllWindows();
            cv::waitKey(1);
        } catch (const cv::Exception& e) {
            std::cout << "display_cleanup_error=" << e.what() << "\n";
        }
    }
#endif
    std::cout.flush();
    return 0;
}

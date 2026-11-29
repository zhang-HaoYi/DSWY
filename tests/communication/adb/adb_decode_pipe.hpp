/**
 * @file adb_decode_pipe.hpp
 * @brief adb 测试程序共享解码管线（header-only）：ffmpeg 子进程三管道 + rawvideo 切帧
 *
 * 来源与共享：本头由 C14 观看程序 `adb_stream_viewer.cpp` 抽出，
 * `adb_stream_viewer.cpp` 与综合 demo `adb_demo.cpp` 共同包含；抽出的行为与原实现一致，
 * 观看程序的参数、输出与「无显示 SKIP」语义不因抽取而改变。
 *
 * - H.264/H.265：NAL payload 写入 ffmpeg 子进程 stdin
 *   （`-f h264|hevc -i pipe:0 -an -f rawvideo -pix_fmt bgr24 -`；不要加 `-fflags nobuffer`，
 *   实测该参数会让 ffmpeg 不输出任何帧），从 stdout 按 W*H*3 切帧交给调用方显示；
 * - ffmpeg 定位：工作目录 / 可执行目录及其祖先的 res/bin/FFMPEG/ffmpeg.exe，再 PATH；
 *   Windows 下额外用一次 `-muxers` 探测 rawvideo 复用器（res/bin 内置精简版只有解复用器）；
 * - 子进程：Windows 直连 CreateProcessW 三管道（不经 comm::ProcessPipe，后者启动 ffmpeg
 *   时 start() 挂起）：stdout/stderr 读线程 + stdin 写线程限长写，写无进展超过 3s 判超时、
 *   stop() 先关 stdin 再 TerminateProcess 兜底，不会挂死；POSIX 沿用 comm::ProcessPipe；
 * - 采集尺寸 / 显示比例自适应：`screenrecord --size` 是固定尺寸，设备旋转后画面会被
 *   缩放并信箱化（实测横屏 1920x1080 设备上 `--size 720x1280` 的帧非黑像素仅 30.71%）。
 *   本头提供「当前显示几何」（`dumpsys window displays` 的 `cur=WxH`）查询与后台轮询，
 *   以及按帧宽高比计算窗口尺寸的纯数学工具；轮询线程用**一条常驻 adb shell**
 *   （`comm::adb::detail::adb_transport::open_shell` + `shell_session::run_batch`）执行
 *   `dumpsys`，不再每轮新建 adb 进程；重新 `start()` 屏幕流/解码管线的时机由
 *   调用方（两个测试程序）决定（见 display_watcher / fit_window_size）。
 *
 * 仅测试程序使用：库本体不解码（C14）。
 */

#pragma once

#include "communication/adb/detail/transport.hpp"
#include "communication/adb/envelope_view.hpp"
#include "communication/process_pipe.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace adb_decode {

namespace fs = std::filesystem;

/**
 * @brief 控制台按 UTF-8 输出（测试程序启动时调用一次）
 * @details Windows 控制台默认代码页是 GBK，直接 `std::cout` 写 UTF-8 中文会显示成乱码。
 *          这里只切输入/输出代码页为 UTF-8（UTF-8 字节直写控制台）；非 Windows 为空操作。
 *          注意：只影响控制台显示，不改变写入管道/重定向文件的字节（仍是 UTF-8）。
 *
 *          刻意**不调用 `std::setlocale`**：经 MSVC 设置 UTF-8 locale 后，
 *          `std::filesystem::path` 的窄串<->宽串转换改用 UTF-8 语义，非 ASCII 的 adb 路径
 *          （`--adb` / `MYLIB_ADB_PATH`，例如 `D:\tool\承重墙\adb\adb.exe`）会在
 *          库侧 `path_from_utf8` 的回退分支抛 `filesystem_error` → `std::terminate`
 *          （退出码 0xC0000409，无任何输出）。控制台输出不需要 locale 也能正确显示 UTF-8。
 */
inline void enable_utf8_console() {
#if defined(_WIN32)
    ::SetConsoleCP(CP_UTF8);
    ::SetConsoleOutputCP(CP_UTF8);
#endif
}

/// 环境变量读取（不存在返回空串）
inline std::string env_or_empty(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

// -----------------------------------------------------------------------------
// 采集尺寸 / 显示比例自适应（旋转）
//
// 采集侧根因：`screenrecord --size` 在进程生命周期内固定，设备旋转后系统把内容缩放后
// 信箱化塞进旧尺寸（实测：横屏 1920x1080 设备上 `--size 720x1280` 的帧非黑像素仅
// 30.71%，画面 720x405 居中、上下大片黑边；不传 --size 与 `--size 1920x1080` 均
// 97% 以上非黑）。因此采集尺寸取「设备当前显示区域」：横屏 1920x1080、竖屏 1080x1920，
// 采到的帧就是原生比例；设备旋转后由调用方重启屏幕流换尺寸（旧进程 stop() 收尾）。
// 显示侧只按帧真实宽高比调整窗口（窗口层面缩放），不在画布里补黑边。
// -----------------------------------------------------------------------------

/// 设备当前显示几何（宽高为像素）
struct display_geometry {
    int width = 0;
    int height = 0;

    /// 是否已取得有效几何（0x0 表示未知）
    bool valid() const noexcept { return width > 0 && height > 0; }

    bool operator==(const display_geometry& other) const noexcept {
        return width == other.width && height == other.height;
    }
    bool operator!=(const display_geometry& other) const noexcept { return !(*this == other); }

    std::string to_string() const {
        return std::to_string(width) + "x" + std::to_string(height);
    }
};

/// 解析 `adb shell dumpsys window displays` 文本里的当前显示尺寸
/// @details 首选 `cur=WxH`（窗口管理器当前显示区域，随旋转变化）；
///          回退 `init=WxH`（物理尺寸）+ `mDisplayRotation=ROTATION_N`（90/270 交换宽高）；
///          都找不到返回 {0,0}（调用方保持原尺寸并记录告警）。
inline display_geometry parse_display_geometry(const std::string& dump) {
    auto parse_after = [&dump](const char* key, int& out_w, int& out_h) -> bool {
        const std::size_t key_len = std::strlen(key);
        std::size_t pos = dump.find(key);
        while (pos != std::string::npos) {
            // 键必须位于行首/空白/分隔符之后，避免匹配到 cursor= 之类
            if (pos == 0 || std::isspace(static_cast<unsigned char>(dump[pos - 1])) != 0 ||
                dump[pos - 1] == '(' || dump[pos - 1] == ',' || dump[pos - 1] == ']') {
                break;
            }
            pos = dump.find(key, pos + 1);
        }
        if (pos == std::string::npos) return false;
        std::size_t i = pos + key_len;
        std::size_t j = i;
        while (j < dump.size() && std::isdigit(static_cast<unsigned char>(dump[j])) != 0) ++j;
        if (j == i) return false;
        const int w = std::atoi(dump.substr(i, j - i).c_str());
        if (j >= dump.size() || dump[j] != 'x') return false;
        const std::size_t k = j + 1;
        std::size_t m = k;
        while (m < dump.size() && std::isdigit(static_cast<unsigned char>(dump[m])) != 0) ++m;
        if (m == k) return false;
        const int h = std::atoi(dump.substr(k, m - k).c_str());
        if (w <= 0 || h <= 0) return false;
        out_w = w;
        out_h = h;
        return true;
    };

    display_geometry geometry;
    if (parse_after("cur=", geometry.width, geometry.height)) {
        return geometry;
    }
    int physical_w = 0;
    int physical_h = 0;
    if (parse_after("init=", physical_w, physical_h)) {
        int rotation = 0;
        static constexpr const char* kRotationKey = "mDisplayRotation=ROTATION_";
        const std::size_t rotation_pos = dump.find(kRotationKey);
        if (rotation_pos != std::string::npos) {
            rotation = std::atoi(dump.c_str() + rotation_pos + std::strlen(kRotationKey));
        }
        if (rotation == 90 || rotation == 270) {
            return display_geometry{physical_h, physical_w};
        }
        return display_geometry{physical_w, physical_h};
    }
    return display_geometry{};
}

/// 运行一次 adb 命令并收集 stdout（有界等待；失败/超时返回已收到的字节）
inline std::string run_adb_capture(const std::string& executable,
                                   const std::vector<std::string>& args, int timeout_ms) {
    if (executable.empty()) return {};
    comm::ProcessPipe pipe(executable, args);
    pipe.set_max_buffer_size(4u * 1024u * 1024u);
    if (!pipe.start().ok()) return {};
    std::string out;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1, timeout_ms));
    while (std::chrono::steady_clock::now() < deadline) {
        std::string chunk = pipe.read_output(50);
        if (!chunk.empty()) out += chunk;
        if (!pipe.is_running()) {
            out += pipe.read_output(0);
            break;
        }
    }
    pipe.stop();
    return out;
}

/// 一次性查询设备当前显示几何（阻塞；失败返回无效几何）
inline display_geometry query_display_geometry(const std::string& adb_path, const std::string& serial,
                                               int timeout_ms = 4000) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.emplace_back("-s");
        args.emplace_back(serial);
    }
    args.emplace_back("shell");
    args.emplace_back("dumpsys");
    args.emplace_back("window");
    args.emplace_back("displays");
    return parse_display_geometry(run_adb_capture(adb_path, args, timeout_ms));
}

/// 后台轮询设备显示几何：横竖屏切换 / 尺寸覆盖变化时 latest() 跟着变
/// @details 用 `comm::adb::detail::adb_transport::create` + `open_shell()` 建立**一条常驻
///          adb shell 会话**，循环里只经 shell 协议发 `dumpsys window displays`
///          （`shell_session::run_batch`），不再每轮新建 adb 进程。修复前每轮轮询都新起
///          一个 adb.exe（带设备侧 shell），1 s 一次 ⇒ 每秒 3 条 `<ProcessPipe>` INF 日志、
///          一个持续翻新的 adb 进程（用户可见的「频繁的重复创建」）；现在整轮运行只在
///          启动时创建一次常驻 shell，异常时关闭并按 1 s/2 s/4 s（上限 5 s）退避重开。
///          线程在 stop()/析构时先 close() 会话再 join，不残留 adb shell 进程；
///          会话建立失败不会让线程退出（主循环仍在读 latest()），而是退避重试直到 stop()。
class display_watcher {
public:
    display_watcher() = default;
    ~display_watcher() { stop(); }
    display_watcher(const display_watcher&) = delete;
    display_watcher& operator=(const display_watcher&) = delete;

    /// 启动轮询（adb 路径为空返回 false；几何未知时继续轮询，不报错）
    /// @param interval_ms 轮询目标周期（毫秒）：扣除 dumpsys 执行时间后补足到该周期，
    ///                    保持 ≤1 s，旋转检测延迟不劣于修复前
    bool start(const std::string& adb_path, const std::string& serial, int interval_ms = 900) {
        stop();
        if (adb_path.empty()) return false;
        adb_path_ = adb_path;
        serial_ = serial;
        interval_ms_ = std::max(200, interval_ms);
        stop_.store(false);
        thread_ = std::thread([this] { run(); });
        return true;
    }

    /// 停止轮询并等待线程退出（幂等）：先置停止位，join 后关闭常驻 shell（不在会话
    /// 使用中并发 close，避免与 run_batch 竞争）
    void stop() {
        stop_.store(true);
        if (thread_.joinable()) thread_.join();
        shell_.close();
    }

    /// 最近一次查询到的显示几何（未查得/查询失败时为无效几何）
    display_geometry latest() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return geometry_;
    }

    /// 成功查询次数（诊断用）
    std::uint64_t hits() const { return hits_.load(); }

    /// dumpsys 轮询次数（诊断用）
    std::uint64_t polls() const { return polls_.load(); }

    /// 常驻 shell 重开次数（会话启动失败/命令失败/超时后的退避重开，诊断用）
    std::uint64_t shell_restarts() const { return shell_restarts_.load(); }

    /// 常驻 shell 成功启动次数（正常应恒为 1；重开/重试会递增，诊断用）
    std::uint64_t shell_starts() const { return shell_starts_.load(); }

    /// 轮询失败次数（run_batch 返回错误，诊断用）
    std::uint64_t failures() const { return failures_.load(); }

    /// 最近一次失败描述（无失败为空）
    std::string last_error() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return last_error_;
    }

private:
    using steady_clock = std::chrono::steady_clock;

    /// 可被 stop() 打断的睡眠（50 ms 粒度；退出时不空等）
    void sleep_ms(int total_ms) const {
        for (int slept = 0; slept < total_ms && !stop_.load(); slept += 50) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(std::min(50, total_ms - slept)));
        }
    }

    /// 退避序列：0 → 1 s → 2 s → 4 s → 5 s 封顶
    static int next_backoff_ms(int current_ms) {
        if (current_ms <= 0) return 1000;
        return std::min(current_ms * 2, 5000);
    }

    void set_error(const std::string& text) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = text;
    }

    void run() {
        namespace adb_detail = comm::adb::detail;

        comm::adb::adb_config config;
        config.adb_path = adb_path_;
        config.serial = serial_;
        config.shell_ack_timeout_ms = k_ack_timeout_ms;
        // 本类自己负责「关闭 + 退避重开」，不要让库内自动重启掩盖会话抖动
        config.max_shell_restarts = 0;
        // dumpsys window displays 输出只有几十 KB；收紧上限，异常堆积时尽快失败
        config.max_output_bytes = 1u << 20;

        int backoff_ms = 0;
        while (!stop_.load()) {
            if (!transport_) {
                auto created = adb_detail::adb_transport::create(config);
                if (!created.ok()) {
                    set_error("创建 adb 传输层失败: " + created.error_string());
                    backoff_ms = next_backoff_ms(backoff_ms);
                    sleep_ms(backoff_ms);
                    continue;
                }
                transport_ = std::make_unique<adb_detail::adb_transport>(
                    std::move(created.value()));
            }

            if (!shell_.running()) {
                auto opened = transport_->open_shell();
                if (!opened.ok()) {
                    set_error("打开常驻 adb shell 失败: " + opened.error_string());
                    shell_.close();
                    shell_restarts_.fetch_add(1);
                    backoff_ms = next_backoff_ms(backoff_ms);
                    sleep_ms(backoff_ms);
                    continue;
                }
                shell_ = std::move(opened.value());
                shell_starts_.fetch_add(1);
                backoff_ms = 0; // 会话可用：退避归零
            }

            const auto poll_started = steady_clock::now();
            polls_.fetch_add(1);
            auto ran = shell_.run_batch({{"dumpsys", "window", "displays"}},
                                        k_ack_timeout_ms);
            if (!ran.ok()) {
                failures_.fetch_add(1);
                shell_restarts_.fetch_add(1);
                set_error("dumpsys window displays 失败: " + ran.error_string());
                shell_.close();
                backoff_ms = next_backoff_ms(backoff_ms);
                sleep_ms(backoff_ms);
                continue;
            }

            const display_geometry geometry = parse_display_geometry(ran.value());
            if (geometry.valid()) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    geometry_ = geometry;
                }
                hits_.fetch_add(1);
            }

            const std::uint64_t polls = polls_.load();
            if (polls % 10 == 0) {
                std::cout << "[adb] display_watcher: polls=" << polls
                          << " hits=" << hits_.load()
                          << " shell_restarts=" << shell_restarts_.load()
                          << " geometry=" << (geometry.valid() ? geometry.to_string() : "?")
                          << "\n";
            }

            // 补足到目标周期（dumpsys 已耗时从间隔里扣除），保持轮询周期 ≤1 s
            const auto elapsed_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(steady_clock::now() -
                                                                      poll_started)
                    .count();
            const int remaining_ms =
                std::max(0, interval_ms_ - static_cast<int>(elapsed_ms));
            sleep_ms(remaining_ms);
        }

        // 线程退出路径：先关会话（结束设备侧 shell），停止位保证 run_batch 不再发起
        shell_.close();
        transport_.reset();
    }

    static constexpr int k_ack_timeout_ms = 2000; ///< 单条 dumpsys 的 ack 超时

    std::string adb_path_;
    std::string serial_;
    int interval_ms_ = 900;
    mutable std::mutex mutex_;
    display_geometry geometry_;
    std::string last_error_;
    std::unique_ptr<comm::adb::detail::adb_transport> transport_;
    comm::adb::detail::shell_session shell_;
    std::atomic<std::uint64_t> hits_{0};
    std::atomic<std::uint64_t> polls_{0};
    std::atomic<std::uint64_t> shell_starts_{0};
    std::atomic<std::uint64_t> shell_restarts_{0};
    std::atomic<std::uint64_t> failures_{0};
    std::atomic<bool> stop_{true};
    std::thread thread_;
};

/// 帧尺寸与目标显示框（像素）
struct frame_box {
    int width = 0;
    int height = 0;
};

/// 按帧真实宽高比等比缩放到 (budget_w, budget_h) 内（不放大超过 1:1）
/// @details 用同一个缩放系数同时作用于宽高，所以窗口比例 = 帧比例，窗口层面缩放不会
///          产生信箱黑边。
inline frame_box fit_frame_box(int frame_w, int frame_h, int budget_w, int budget_h) {
    if (frame_w <= 0 || frame_h <= 0) return frame_box{frame_w, frame_h};
    if (budget_w <= 0 || budget_h <= 0) return frame_box{frame_w, frame_h};
    const double scale = std::min(1.0, std::min(static_cast<double>(budget_w) / frame_w,
                                            static_cast<double>(budget_h) / frame_h));
    return frame_box{std::max(1, static_cast<int>(std::lround(frame_w * scale))),
                     std::max(1, static_cast<int>(std::lround(frame_h * scale)))};
}

/// 显示预算：主屏可用区域的 85%（非 Windows 平台固定 1280x800）
inline frame_box screen_budget() {
#if defined(_WIN32)
    const int screen_w = ::GetSystemMetrics(SM_CXSCREEN);
    const int screen_h = ::GetSystemMetrics(SM_CYSCREEN);
    if (screen_w > 0 && screen_h > 0) {
        return frame_box{std::max(320, (screen_w * 85) / 100), std::max(240, (screen_h * 85) / 100)};
    }
#endif
    return frame_box{1280, 800};
}

/// 采集长边上限（像素）：与观看程序旧默认 720x1280 同量级
/// @details 采集尺寸取「设备显示几何的等比缩小版」而不是原生分辨率，原因：
///          - 比例与朝向一致 → screenrecord 不会把内容信箱化（这是用户报的 9:16 大黑框根因）；
///          - 模拟器软编码 1080p 实测只有约 28fps，720x1280 约 68fps；缩到 1280 长边可保住
///            修复前的帧率量级与显示流畅度（窗口层面再按真实比例缩放）；
///          - 需要原生时调用方可直接用显示几何（本头只给建议尺寸）。
inline constexpr int k_capture_long_side = 1280;

/// 按设备显示几何选采集尺寸：同朝向、同比例的等比缩小版本（长边 <= k_capture_long_side）
/// @return 无效几何返回 {0,0}
inline frame_box capture_size_for_display(const display_geometry& geometry) {
    if (!geometry.valid()) return frame_box{0, 0};
    const int long_side = std::max(geometry.width, geometry.height);
    const double scale = long_side > k_capture_long_side
                             ? static_cast<double>(k_capture_long_side) / long_side
                             : 1.0;
    int width = static_cast<int>(std::lround(geometry.width * scale));
    int height = static_cast<int>(std::lround(geometry.height * scale));
    width -= width % 2; // screenrecord 要求偶数宽高
    height -= height % 2;
    if (width < 2) width = 2;
    if (height < 2) height = 2;
    return frame_box{width, height};
}

// -----------------------------------------------------------------------------
// ffmpeg 定位：res/bin/FFMPEG/ffmpeg.exe（工作目录 / 可执行目录及其祖先）> PATH
// -----------------------------------------------------------------------------
inline fs::path executable_dir() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = ::GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (n > 0 && n < std::size(buf)) {
        return fs::path(std::wstring(buf, n)).parent_path();
    }
#endif
    return fs::current_path();
}

/// ffmpeg 候选：工作目录 / 可执行目录及其祖先的 res/bin/FFMPEG/ffmpeg.exe，再 PATH
inline std::vector<std::string> resolve_ffmpeg_candidates() {
    std::vector<std::string> out;
    auto push_unique = [&out](const std::string& p) {
        if (p.empty()) return;
        for (const auto& x : out) {
            if (x == p) return;
        }
        out.push_back(p);
    };
    std::vector<fs::path> roots;
    roots.push_back(fs::current_path());
    fs::path dir = executable_dir();
    for (int i = 0; i < 8 && !dir.empty(); ++i) {
        roots.push_back(dir);
        fs::path parent = dir.parent_path();
        if (parent == dir) break;
        dir = parent;
    }
    for (const auto& root : roots) {
        const fs::path candidate = root / "res" / "bin" / "FFMPEG" / "ffmpeg.exe";
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec)) {
            push_unique(candidate.string());
        }
    }
    // PATH 搜索（Windows 分隔符 ';'）
    const std::string path_env = env_or_empty("PATH");
    std::size_t begin = 0;
    while (begin <= path_env.size()) {
        const std::size_t end = path_env.find(';', begin);
        std::string item = path_env.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
        if (!item.empty()) {
            std::error_code ec;
            fs::path candidate = fs::path(item) / "ffmpeg.exe";
            if (fs::is_regular_file(candidate, ec)) {
                push_unique(candidate.string());
            }
        }
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    return out;
}

// -----------------------------------------------------------------------------
// 子进程管道（测试程序内自实现）
//
// 背景：comm::ProcessPipe 启动 ffmpeg 子进程时 start() 挂起不返回（库侧问题，
// 测试程序不改 communication core），故改为直连 CreateProcessW 三管道：
//   - stdin/stdout/stderr 三根匿名管道，父进程侧句柄不继承，子进程侧继承；
//   - stdout / stderr 各一个读线程（帧与诊断信息不与写操作争锁）；
//   - stdin 一个写线程：PeekNamedPipe 探查可用空间后限长 WriteFile，
//     连续 write_timeout_ms 无进展即判「写超时」并不再写（绝不阻塞主线程）；
//   - stop()：置停止位 → join 写线程（其末尾关闭 stdin）→ 等进程 1.5s →
//     TerminateProcess 兜底 → join 读线程；全路径有界，不会挂死。
// POSIX 平台沿用原 ProcessPipe 路径（本模块只在 Windows 上判据）。
// -----------------------------------------------------------------------------
#if defined(_WIN32)
namespace detail {

inline std::wstring to_wide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) {
        const int m = ::MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (m <= 0) return std::wstring();
        std::wstring out(static_cast<std::size_t>(m), L'\0');
        ::MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), out.data(), m);
        return out;
    }
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

/// Windows 命令行参数引用（CommandLineToArgvW 规则：反斜杠在引号前才翻倍）
inline std::wstring quote_arg(const std::wstring& arg) {
    if (arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            backslashes = 0;
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            backslashes = 0;
            out.push_back(ch);
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

class child_pipe {
public:
    child_pipe() = default;
    ~child_pipe() { stop(); }
    child_pipe(const child_pipe&) = delete;
    child_pipe& operator=(const child_pipe&) = delete;

    void set_write_timeout_ms(int ms) { write_timeout_ms_ = ms; }

    bool start(const std::string& exe, const std::vector<std::string>& args) {
        if (running_) return true;
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr;
        auto close_all = [&] {
            for (HANDLE* h : {&in_r, &in_w, &out_r, &out_w, &err_r, &err_w}) {
                if (*h) { ::CloseHandle(*h); *h = nullptr; }
            }
        };
        if (!::CreatePipe(&in_r, &in_w, &sa, 255 * 1024)) { close_all(); return false; }
        if (!::CreatePipe(&out_r, &out_w, &sa, 1024 * 1024)) { close_all(); return false; }
        if (!::CreatePipe(&err_r, &err_w, &sa, 64 * 1024)) { close_all(); return false; }
        ::SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

        std::wstring cmd = quote_arg(to_wide(exe));
        for (const auto& a : args) {
            cmd.push_back(L' ');
            cmd += quote_arg(to_wide(a));
        }
        std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
        cmd_buf.push_back(L'\0');
        const std::wstring exe_w = to_wide(exe);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in_r;
        si.hStdOutput = out_w;
        si.hStdError = err_w;
        PROCESS_INFORMATION pi{};
        const BOOL ok = ::CreateProcessW(exe_w.c_str(), cmd_buf.data(), nullptr, nullptr, TRUE,
                                         CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        ::CloseHandle(in_r);
        ::CloseHandle(out_w);
        ::CloseHandle(err_w);
        if (!ok) {
            ::CloseHandle(in_w);
            ::CloseHandle(out_r);
            ::CloseHandle(err_r);
            start_error_ = static_cast<int>(::GetLastError());
            return false;
        }
        ::CloseHandle(pi.hThread);
        process_ = pi.hProcess;
        in_w_ = in_w;
        out_r_ = out_r;
        err_r_ = err_r;
        running_ = true;
        stop_.store(false);
        out_thread_ = std::thread([this] { pump_read(out_r_, out_buf_, out_mutex_, 64ull << 20); });
        err_thread_ = std::thread([this] { pump_read(err_r_, err_buf_, err_mutex_, 8ull << 10); });
        write_thread_ = std::thread([this] { pump_write(); });
        return true;
    }

    int start_error() const { return start_error_; }

    /// 追加一个 NAL 到写队列（有界；满则丢最旧，并计入 dropped）
    void feed(const std::string& nal) {
        if (!running_ || write_failed_ || write_timeout_) return;
        std::lock_guard<std::mutex> lock(wq_mutex_);
        constexpr std::size_t kMaxQueueBytes = 24ull << 20;
        if (queued_bytes_ + nal.size() > kMaxQueueBytes && !wq_.empty()) {
            queued_bytes_ -= wq_.front().size();
            wq_.pop_front();
            ++feed_dropped_;
        }
        queued_bytes_ += nal.size();
        wq_.push_back(nal);
        wq_cv_.notify_one();
    }

    /// 取走 stdout 已到的全部字节（非阻塞）
    std::string take_output() {
        std::string out;
        std::lock_guard<std::mutex> lock(out_mutex_);
        out.swap(out_buf_);
        return out;
    }

    bool alive() {
        if (!running_ || write_failed_ || write_timeout_) return false;
        if (writing_.load()) {
            const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
            if (now_ms - last_progress_ms_.load() > write_timeout_ms_) {
                write_timeout_ = true; // 写端连续无进展 = 子进程不再读 stdin，判超时
                return false;
            }
        }
        if (process_) {
            return ::WaitForSingleObject(process_, 0) == WAIT_TIMEOUT;
        }
        return false;
    }
    bool write_failed() const { return write_failed_; }
    bool write_timeout() const { return write_timeout_; }
    int write_error() const { return write_error_.load(); }
    std::uint64_t feed_dropped() const { return feed_dropped_; }
    int write_timeout_ms() const { return write_timeout_ms_; }

    std::string stderr_tail() {
        std::lock_guard<std::mutex> lock(err_mutex_);
        std::string out = err_buf_;
        err_buf_.clear();
        return out;
    }

    void stop() {
        if (!running_) return;
        running_ = false;
        stop_.store(true);
        wq_cv_.notify_all();
        if (write_thread_.joinable()) {
            // 写线程可能阻塞在 WriteFile（子进程不读 stdin）：先取消同步 I/O 再 join，保证有界
            ::CancelSynchronousIo(static_cast<HANDLE>(write_thread_.native_handle()));
            write_thread_.join();
        }
        if (process_) {
            if (::WaitForSingleObject(process_, 1500) == WAIT_TIMEOUT) {
                ::TerminateProcess(process_, 1);
                ::WaitForSingleObject(process_, 1000);
            }
            ::CloseHandle(process_);
            process_ = nullptr;
        }
        if (out_thread_.joinable()) out_thread_.join();
        if (err_thread_.joinable()) err_thread_.join();
        if (out_r_) { ::CloseHandle(out_r_); out_r_ = nullptr; }
        if (err_r_) { ::CloseHandle(err_r_); err_r_ = nullptr; }
        {
            std::lock_guard<std::mutex> lock(wq_mutex_);
            wq_.clear();
            queued_bytes_ = 0;
        }
        {
            std::lock_guard<std::mutex> lock(out_mutex_);
            out_buf_.clear();
        }
    }

private:
    static void pump_read(HANDLE h, std::string& buf, std::mutex& m, std::size_t cap) {
        std::vector<char> chunk(64 * 1024);
        for (;;) {
            DWORD got = 0;
            if (!::ReadFile(h, chunk.data(), static_cast<DWORD>(chunk.size()), &got, nullptr) || got == 0) break;
            std::lock_guard<std::mutex> lock(m);
            if (buf.size() + got > cap) buf.clear(); // 防御：异常堆积时丢弃旧数据，保新帧
            buf.append(chunk.data(), got);
        }
    }

    bool write_all(const std::string& data) {
        // 分小块阻塞写（16KB < 管道缓冲），每块成功即刷新进度；
        // PeekNamedPipe 对只写句柄不可用（需要 GENERIC_READ），故用进度看门狗判写超时。
        constexpr std::size_t kChunk = 16u * 1024u;
        std::size_t off = 0;
        while (off < data.size()) {
            if (stop_.load()) return false;
            const DWORD n = static_cast<DWORD>(std::min<std::size_t>(kChunk, data.size() - off));
            DWORD written = 0;
            if (!::WriteFile(in_w_, data.data() + off, n, &written, nullptr) || written == 0) {
                write_error_ = static_cast<int>(::GetLastError());
                return false;
            }
            off += written;
            last_progress_ms_.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
        }
        return true;
    }

    void pump_write() {
        for (;;) {
            std::string data;
            {
                std::unique_lock<std::mutex> lock(wq_mutex_);
                wq_cv_.wait(lock, [this] { return stop_.load() || !wq_.empty(); });
                if (stop_.load()) break;
                data = std::move(wq_.front());
                wq_.pop_front();
                queued_bytes_ -= data.size();
            }
            writing_.store(true);
            last_progress_ms_.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
            const bool ok = write_all(data);
            writing_.store(false);
            if (!ok) break;
        }
        if (in_w_) {
            ::CloseHandle(in_w_); // 关 stdin = 给 ffmpeg EOF，触发正常收尾
            in_w_ = nullptr;
        }
    }

    HANDLE process_ = nullptr;
    HANDLE in_w_ = nullptr;
    HANDLE out_r_ = nullptr;
    HANDLE err_r_ = nullptr;
    std::thread out_thread_;
    std::thread err_thread_;
    std::thread write_thread_;
    std::mutex out_mutex_;
    std::mutex err_mutex_;
    std::string out_buf_;
    std::string err_buf_;
    std::mutex wq_mutex_;
    std::condition_variable wq_cv_;
    std::deque<std::string> wq_;
    std::size_t queued_bytes_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<bool> write_failed_{false};
    std::atomic<bool> write_timeout_{false};
    std::atomic<bool> writing_{false};
    std::atomic<long long> last_progress_ms_{0};
    std::uint64_t feed_dropped_ = 0;
    int write_timeout_ms_ = 3000;
    int start_error_ = 0;
    std::atomic<int> write_error_{0};
    bool running_ = false;
};
} // namespace detail

/// 探查 ffmpeg 是否带 rawvideo 输出 muxer。res/bin 内置的 ffmpeg 是精简版
/// （只有 rawvideo 解复用器，没有复用器），用它输出 rawvideo 会立刻报错退出，
/// 所以这里用一次 `-muxers` 低成本探测，挑真正能解码的 ffmpeg。
inline bool ffmpeg_has_rawvideo_muxer(const std::string& exe) {
    detail::child_pipe probe;
    probe.set_write_timeout_ms(500);
    if (!probe.start(exe, {"-hide_banner", "-muxers"})) return false;
    std::string out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool ok = false;
    while (std::chrono::steady_clock::now() < deadline) {
        out += probe.take_output();
        if (out.find("rawvideo") != std::string::npos) {
            ok = true;
            break;
        }
        if (!probe.alive()) {
            out += probe.take_output();
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    probe.stop();
    if (!ok) out += probe.stderr_tail();
    return ok || out.find("rawvideo") != std::string::npos;
}
#endif // _WIN32

/// 在候选中挑第一个能输出 rawvideo 的 ffmpeg（找不到则退回首个候选，让上层报错可见）
inline std::string resolve_ffmpeg() {
    const std::vector<std::string> candidates = resolve_ffmpeg_candidates();
#if defined(_WIN32)
    for (const auto& c : candidates) {
        if (ffmpeg_has_rawvideo_muxer(c)) return c;
    }
#endif
    return candidates.empty() ? std::string() : candidates.front();
}

// -----------------------------------------------------------------------------
// H.26x 解码管线：ffmpeg 子进程 stdin 喂 NAL，stdout 收 rawvideo bgr24
// -----------------------------------------------------------------------------
class h26x_pipeline {
public:
    /// @param log_tag 日志前缀（观看程序用 "viewer"，demo 用 "demo"；默认保持观看程序输出不变）
    explicit h26x_pipeline(std::string log_tag = "viewer") : log_tag_(std::move(log_tag)) {}
    ~h26x_pipeline() { stop(); }
    h26x_pipeline(const h26x_pipeline&) = delete;
    h26x_pipeline& operator=(const h26x_pipeline&) = delete;

    bool start(const std::string& ffmpeg_path, comm::adb::codec c, int width, int height) {
        frame_bytes_ = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u;
        const std::string demuxer = (c == comm::adb::codec::h265) ? "hevc" : "h264";
        std::vector<std::string> args{
            "-hide_banner", "-loglevel", "error",
            "-f", demuxer, "-i", "pipe:0",
            "-an", "-f", "rawvideo", "-pix_fmt", "bgr24", "-"
        };
        if (demuxer == "h264") {
            // ffmpeg 默认对输入做 5s analyzeduration 后才初始化输出（观看程序会白等 5s）；
            // 裸 h264 流不需要测码率，直接把探测压到最小。hevc 不设，避免 VPS/SPS 探测失败。
            args.insert(args.begin() + 3, {"-analyzeduration", "0", "-probesize", "32"});
        }
#if defined(_WIN32)
        write_timeout_ms_ = 3000;
        pipe_.set_write_timeout_ms(write_timeout_ms_);
        if (!pipe_.start(ffmpeg_path, args)) {
            std::cout << "[" << log_tag_ << "] ffmpeg 启动失败: " << ffmpeg_path
                      << "（CreateProcessW GetLastError=" << pipe_.start_error() << "）\n";
            return false;
        }
#else
        pipe_ = comm::ProcessPipe(ffmpeg_path, args);
        pipe_.set_max_buffer_size(64u * 1024u * 1024u);
        if (!pipe_.start().ok()) {
            std::cout << "[" << log_tag_ << "] ffmpeg 启动失败: " << ffmpeg_path << "\n";
            return false;
        }
#endif
        started_ = true;
        return true;
    }

    bool started() const { return started_; }
    bool alive() {
#if defined(_WIN32)
        return started_ && pipe_.alive();
#else
        return started_ && pipe_.is_running() && write_failures_ < 8;
#endif
    }
    std::size_t frame_bytes() const { return frame_bytes_; }
    int write_failures() const {
#if defined(_WIN32)
        return pipe_.write_failed() ? 8 : 0;
#else
        return write_failures_;
#endif
    }
    bool write_timeout() const {
#if defined(_WIN32)
        return pipe_.write_timeout();
#else
        return false;
#endif
    }
    int write_timeout_ms() const {
#if defined(_WIN32)
        return pipe_.write_timeout_ms();
#else
        return 0;
#endif
    }
    int write_error() const {
#if defined(_WIN32)
        return pipe_.write_error();
#else
        return 0;
#endif
    }
    std::uint64_t feed_dropped() const {
#if defined(_WIN32)
        return pipe_.feed_dropped();
#else
        return 0;
#endif
    }

    /// 写入一个 NAL（payload 含起始码）
    void feed(const std::string& nal) {
        if (!alive()) return;
#if defined(_WIN32)
        pipe_.feed(nal);
#else
        if (pipe_.write(nal) < 0) {
            ++write_failures_;
        }
#endif
    }

    /// 非阻塞收帧：每得到一整帧回调一次（指针仅在回调内有效）
    int drain(const std::function<void(const std::uint8_t*)>& on_frame) {
        if (!started_) return 0;
#if defined(_WIN32)
        raw_ += pipe_.take_output();
#else
        for (;;) {
            std::string chunk = pipe_.read_output(0);
            if (chunk.empty()) break;
            raw_ += chunk;
        }
#endif
        int frames = 0;
        while (raw_.size() - raw_pos_ >= frame_bytes_) {
            on_frame(reinterpret_cast<const std::uint8_t*>(raw_.data()) + raw_pos_);
            raw_pos_ += frame_bytes_;
            ++frames;
        }
        if (raw_pos_ >= (8u << 20)) {
            raw_.erase(0, raw_pos_);
            raw_pos_ = 0;
        }
        // 防御：ffmpeg 异常导致长期堆不满一帧时，避免无限增长
        if (raw_.size() - raw_pos_ > frame_bytes_ * 8) {
            raw_.clear();
            raw_pos_ = 0;
        }
        return frames;
    }

    void stop() {
        if (!started_) return;
        started_ = false;
        pipe_.stop();
        raw_.clear();
        raw_pos_ = 0;
    }

    std::string stderr_tail() {
#if defined(_WIN32)
        return pipe_.stderr_tail();
#else
        return pipe_.read_error(0);
#endif
    }

private:
#if defined(_WIN32)
    detail::child_pipe pipe_;
#else
    comm::ProcessPipe pipe_;
#endif
    std::string log_tag_;
    std::size_t frame_bytes_ = 0;
    std::string raw_;
    std::size_t raw_pos_ = 0;
    int write_failures_ = 0;
    int write_timeout_ms_ = 0;
    bool started_ = false;
};

} // namespace adb_decode

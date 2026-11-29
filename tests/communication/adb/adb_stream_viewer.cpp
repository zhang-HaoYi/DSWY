/**
 * @file adb_stream_viewer.cpp
 * @brief C14「连续解码观看」程序：屏幕流 → 解码 → 实时显示（默认 200s，可调）
 *
 * 用途（人工判据，不纳入 ctest 默认门禁）：
 * - 连续运行 > 3 分钟（默认 --duration-sec 200），肉眼判断帧连续性、180s 时限处理、
 *   长跑稳定性（重启/看门狗/降级是否可见）；
 * - 每秒打印统计行（codec / seq / fps / restarts / drops / bytes），便于记录长跑数据。
 *
 * 解码只存在于本测试程序内（库本体不解码）：
 * - H.264/H.265：NAL payload 写入 ffmpeg 子进程 stdin
 *   （`-f h264|hevc -i pipe:0 -an -f rawvideo -pix_fmt bgr24 -`；不要加 `-fflags nobuffer`，实测该参数会让 ffmpeg 不输出任何帧），
 *   从 stdout 按 W*H*3 切帧 → cv::Mat → cv::imshow；输出尺寸以
 *   `--width/--height` 为准（screenrecord --size 已按此采集）；
 * - 子进程由观看程序内 child_pipe 直连 CreateProcessW 启动（不经 comm::ProcessPipe，
 *   后者启动 ffmpeg 时 start() 挂起）：stdout/stderr 读线程 + stdin 写线程限长写，
 *   写无进展超过 3s 判超时、stop() 先关 stdin 再 TerminateProcess 兜底，不会挂死；
 * - PNG：cv::imdecode 解 envelope payload；
 * - 未找到 OpenCV 时全部路径只统计不解码（不显示），用于无 GUI/无 OpenCV 的 smoke。
 *
 * 设备与 adb：
 * - 序列号：--serial/-s > 环境变量 MYLIB_ADB_TEST_DEVICE；adb 路径：--adb > MYLIB_ADB_PATH > PATH；
 * - serial 含 ':' 时先 `adb connect <serial>`（同进程内完成，避免 adb server 被回收）；
 * - 无设备/无 adb 能力时打印 SKIP 并 exit 0；启动即失败且非 SKIP 条件时 exit 1。
 *
 * 线程约束（screen_stream.hpp）：stop()/start() 不得在帧回调线程内调用。本程序
 * 在回调里只把 payload 拷进有界队列，解码/停止都在主线程，故安全。
 */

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

#if defined(_WIN32)
#include <windows.h>
#endif

using namespace std::chrono_literals;

namespace {

namespace fs = std::filesystem;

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
    int width = 720;
    int height = 1280;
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
        "      --width/--height <n>    采集与解码尺寸（默认 720x1280）\n"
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
            opt.width = std::max(16, std::atoi(v.c_str()));
        } else if (a == "--height") {
            if (!next(v)) return false;
            opt.height = std::max(16, std::atoi(v.c_str()));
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
// ffmpeg 定位：res/bin/FFMPEG/ffmpeg.exe（工作目录 / 可执行目录及其祖先）> PATH
// -----------------------------------------------------------------------------
fs::path executable_dir() {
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
std::vector<std::string> resolve_ffmpeg_candidates() {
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

private:
    std::size_t cap_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<queued_frame> queue_;
    std::uint64_t dropped_ = 0;
    bool closed_ = false;
};

// -----------------------------------------------------------------------------
// 子进程管道（观看程序内自实现）
//
// 背景：comm::ProcessPipe 启动 ffmpeg 子进程时 start() 挂起不返回（库侧问题，
// 本任务不改 communication core），故观看程序改为直连 CreateProcessW 三管道：
//   - stdin/stdout/stderr 三根匿名管道，父进程侧句柄不继承，子进程侧继承；
//   - stdout / stderr 各一个读线程（帧与诊断信息不与写操作争锁）；
//   - stdin 一个写线程：PeekNamedPipe 探查可用空间后限长 WriteFile，
//     连续 write_timeout_ms 无进展即判「写超时」并不再写（绝不阻塞主线程）；
//   - stop()：置停止位 → join 写线程（其末尾关闭 stdin）→ 等进程 1.5s →
//     TerminateProcess 兜底 → join 读线程；全路径有界，不会挂死。
// POSIX 平台沿用原 ProcessPipe 路径（本任务只在 Windows 上判据）。
// -----------------------------------------------------------------------------
#if defined(_WIN32)
namespace {

std::wstring to_wide(const std::string& s) {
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
std::wstring quote_arg(const std::wstring& arg) {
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
} // namespace

/// 探查 ffmpeg 是否带 rawvideo 输出 muxer。res/bin 内置的 ffmpeg 是精简版
/// （只有 rawvideo 解复用器，没有复用器），用它输出 rawvideo 会立刻报错退出，
/// 所以这里用一次 `-muxers` 低成本探测，挑真正能解码的 ffmpeg。
bool ffmpeg_has_rawvideo_muxer(const std::string& exe) {
    child_pipe probe;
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
std::string resolve_ffmpeg() {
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
    ~h26x_pipeline() { stop(); }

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
            std::cout << "[viewer] ffmpeg 启动失败: " << ffmpeg_path
                      << "（CreateProcessW GetLastError=" << pipe_.start_error() << "）\n";
            return false;
        }
#else
        pipe_ = comm::ProcessPipe(ffmpeg_path, args);
        pipe_.set_max_buffer_size(64u * 1024u * 1024u);
        if (!pipe_.start().ok()) {
            std::cout << "[viewer] ffmpeg 启动失败: " << ffmpeg_path << "\n";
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
#if defined(_WIN32)
        pipe_.stop();
#else
        pipe_.stop();
#endif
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
    child_pipe pipe_;
#else
    comm::ProcessPipe pipe_;
#endif
    std::size_t frame_bytes_ = 0;
    std::string raw_;
    std::size_t raw_pos_ = 0;
    int write_failures_ = 0;
    int write_timeout_ms_ = 0;
    bool started_ = false;
};

} // namespace

int main(int argc, char** argv) {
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
    const std::string ffmpeg_path = resolve_ffmpeg();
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

    comm::adb::stream_config scfg;
    scfg.codec_preference = preference;
    scfg.width = opt.width;
    scfg.height = opt.height;

    const auto wall_start = std::chrono::steady_clock::now();
    auto start_res = stream.start(scfg);
    if (!start_res.ok()) {
        std::cout << "[viewer] 流启动失败: " << start_res.error_string() << "\n";
        return 1;
    }

    // --- 显示能力探测 --------------------------------------------------------
    bool display_ok = false;
#if defined(MYLIB_VIEWER_WITH_OPENCV)
    if (!opt.no_display) {
        try {
            cv::namedWindow("adb_stream_viewer", cv::WINDOW_AUTOSIZE);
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

    h26x_pipeline h26x;
    bool h26x_started = false;
    bool decoder_dead = false;
    comm::adb::codec active_codec = preference.front();
    bool codec_known = false;

    std::uint64_t decoded_frames = 0;
    std::uint64_t png_frames = 0;
    std::uint64_t local_drops = 0;
    // 诊断：把喂给 ffmpeg 的 NAL 字节原样落盘（该 dump 可直接用 ffmpeg 离线解）
    std::string dump_path = env_or_empty("MYLIB_VIEWER_NAL_DUMP");
    std::ofstream dump_file;
    if (!dump_path.empty()) {
        dump_file.open(dump_path, std::ios::binary | std::ios::trunc);
        std::cout << "[viewer] NAL dump -> " << dump_path << "\n";
    }
    int esc_key = -1;
    bool user_quit = false;
    std::string last_error;

    auto now = [] { return std::chrono::steady_clock::now(); };

    // 每秒统计 / 主循环
    int next_stats_sec = opt.stats_every_sec > 0 ? opt.stats_every_sec : 0;
    const auto deadline = wall_start + std::chrono::seconds(opt.duration_sec);

    while (now() < deadline) {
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
                        cv::putText(canvas,
                                    "png seq=" + std::to_string(frame.seq) +
                                        " fps=" + std::to_string(static_cast<int>(decoded_frames / std::max(0.001, elapsed_s))) +
                                        " drop=" + std::to_string(stream.stats().drops + queue.dropped()),
                                    {8, 24}, cv::FONT_HERSHEY_SIMPLEX, 0.6, {0, 255, 0}, 2);
                        cv::imshow("adb_stream_viewer", canvas);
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
                        std::cout << "[viewer] 启动 ffmpeg 解码管线: "
                                  << comm::adb::codec_name(frame.c) << " " << opt.width << "x"
                                  << opt.height << " bgr24\n";
                        h26x_started = h26x.start(ffmpeg_path, frame.c, opt.width, opt.height);
                        if (!h26x_started) {
                            decoder_dead = true;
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
                    cv::Mat img(opt.height, opt.width, CV_8UC3, const_cast<std::uint8_t*>(pixels));
                    const auto st = stream.stats();
                    const double fps = decoded_frames / std::max(0.001, elapsed_s);
                    std::string overlay =
                        std::string("codec=") + comm::adb::codec_name(active_codec) +
                        " seq=" + std::to_string(st.seq_last) +
                        " fps=" + std::to_string(static_cast<int>(fps)) +
                        " restarts=" + std::to_string(st.restarts) +
                        " drops=" + std::to_string(st.drops + queue.dropped()) +
                        " bytes=" + std::to_string(st.bytes);
                    cv::putText(img, overlay, {8, 24}, cv::FONT_HERSHEY_SIMPLEX, 0.6,
                                {0, 255, 0}, 2);
                    cv::imshow("adb_stream_viewer", img);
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
                const auto st = stream.stats();
                try {
                    cv::setWindowTitle(
                        "adb_stream_viewer",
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
            const auto st = stream.stats();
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
    std::cout << "[viewer] cleanup: stop h26x\n" << std::flush;
    h26x.stop();
    queue.close();
    std::cout << "[viewer] cleanup: stop stream\n" << std::flush;
    stream.stop();
    std::cout << "[viewer] cleanup: done\n" << std::flush;

    const auto st = stream.stats();
    const double total_s = std::chrono::duration<double>(now() - wall_start).count();
    const double fps = decoded_frames / std::max(0.001, total_s);

    std::cout << "=== adb_stream_viewer summary ===\n";
    std::cout << "serial=" << (opt.serial.empty() ? "<default>" : opt.serial) << "\n";
    std::cout << "codec=" << comm::adb::codec_name(st.current_codec) << "\n";
    std::cout << "frames=" << st.frames << "\n";
    std::cout << "decoded_frames=" << decoded_frames << (png_frames ? (" (png=" + std::to_string(png_frames) + ")") : "") << "\n";
    std::cout << "bytes=" << st.bytes << "\n";
    std::cout << "seq_last=" << st.seq_last << "\n";
    std::cout << "restarts=" << st.restarts << "\n";
    std::cout << "drops=" << (st.drops + queue.dropped()) << " (stream=" << st.drops
              << " queue=" << queue.dropped() << ")\n";
    std::cout << "resyncs=" << st.resyncs << "\n";
    std::cout << "fps=" << (fps > 0 ? std::to_string(fps) : "0") << "\n";
    std::cout << "elapsed_sec=" << total_s << "\n";
    std::cout << "state=" << comm::adb::stream_state_name(st.state) << "\n";
    if (!st.last_error.empty()) std::cout << "last_error=" << st.last_error << "\n";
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
            cv::destroyWindow("adb_stream_viewer");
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

// examples/model/log_sink.cpp
// 日志承接层实现（Windows CRT fd 级重定向 + 泵线程 + 行级日志环）。
// 机制依据见 log_sink.h 头注与 T1 检查点的句柄实测记录。

#include "log_sink.h"

#include <cstdio>
#include <cstring>

#ifdef _WIN32
#  include <fcntl.h>
#  include <io.h>
#endif

namespace app {

namespace {

constexpr size_t kMaxPendingLine = 4096;   // 单行上限（防二进制噪声撑爆环）

/// 解析缓冲：屏幕控制转义转发控制台，文本按行进日志环。
/// 规则：行首 ESC[...m（SGR 颜色）属于日志文本（UI 窗内保留着色）；
/// 行首 ESC[...J/H 等屏幕控制序列原样转发控制台（菜单清屏等 UI 指令不被吞）；
/// 行中任何字节（含 ESC）一律视为日志文本。
void pump_consume(const char* data, size_t len,
                  std::string& pending,
                  void (*sink_line)(const std::string&, void*),
                  void (*sink_raw)(const char*, size_t, void*),
                  void* ctx) {
    size_t i = 0;
    while (i < len) {
        const char c = data[i];
        if (c == '\n') {
            if (!pending.empty() && pending.back() == '\r') pending.pop_back();
            sink_line(pending, ctx);
            pending.clear();
            ++i;
            continue;
        }
        if (c == '\x1b' && pending.empty() && i + 1 < len && data[i + 1] == '[') {
            // 找 CSI 终结符（0x40..0x7E）
            size_t j = i + 2;
            while (j < len && !(static_cast<unsigned char>(data[j]) >= 0x40 &&
                                static_cast<unsigned char>(data[j]) <= 0x7E)) {
                ++j;
            }
            if (j >= len) break;   // 序列未完整，等下次读取
            const char final_byte = data[j];
            if (final_byte == 'm') {
                pending.append(data + i, j - i + 1);   // 颜色码属于日志文本
            } else {
                sink_raw(data + i, j - i + 1, ctx);    // 屏幕控制：转发控制台
            }
            i = j + 1;
            continue;
        }
        pending.push_back(c);
        ++i;
        if (pending.size() >= kMaxPendingLine) {
            sink_line(pending, ctx);
            pending.clear();
        }
    }
}

struct PumpCtx {
    log_sink* sink;
};

void sink_line_cb(const std::string& line, void* ctx) {
    static_cast<PumpCtx*>(ctx)->sink->enqueue(line);
}

}  // namespace

log_sink& log_sink::instance() {
    static log_sink g_sink;
    return g_sink;
}

void log_sink::enqueue(const std::string& line) {
    std::lock_guard<std::mutex> lock(ring_mutex_);
    ring_.push_back(line);
    while (ring_.size() > ring_cap_) ring_.pop_front();
}

void log_sink::forward_console(const char* data, size_t len) {
#ifdef _WIN32
    HANDLE h = static_cast<HANDLE>(console_report_);
    if (h == nullptr || h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, data, static_cast<DWORD>(len), &written, nullptr);
#else
    (void)data;
    (void)len;
#endif
}

bool log_sink::capturing() const { return depth_ > 0; }

void log_sink::install() {
#ifdef _WIN32
    if (installed_) return;
    HANDLE orig = GetStdHandle(STD_OUTPUT_HANDLE);
    if (orig == nullptr || orig == INVALID_HANDLE_VALUE) return;

    HANDLE keep = INVALID_HANDLE_VALUE;
    if (!DuplicateHandle(GetCurrentProcess(), orig, GetCurrentProcess(), &keep,
                         0, FALSE, DUPLICATE_SAME_ACCESS)) {
        return;
    }
    // 保活句柄先接管 PEB：此后画布 console_writer 构造期缓存到的就是保活句柄，
    // _dup2 关闭原 fd1 句柄不会波及它；VT 处理在保活句柄上再确认一次。
    SetStdHandle(STD_OUTPUT_HANDLE, keep);
    DWORD mode = 0;
    if (GetConsoleMode(keep, &mode)) {
        SetConsoleMode(keep, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    keep_handle_ = keep;
    console_report_ = keep;

    // stdout 转管道后是全缓冲，printf 的逐行进度会滞留——统一改无缓冲
    std::fflush(stdout);
    setvbuf(stdout, nullptr, _IONBF, 0);

    installed_ = true;
#endif
}

void log_sink::uninstall() {
#ifdef _WIN32
    if (!installed_) return;
    if (depth_ > 0) end_capture();
    installed_ = false;
    // 保活句柄保留给进程收尾输出（它是原 stdout 的重复句柄，功能等价）
    keep_handle_ = nullptr;
    console_report_ = nullptr;
#endif
}

void log_sink::begin_capture() {
#ifdef _WIN32
    if (!installed_ || depth_ > 0) {
        ++depth_;
        if (!installed_) --depth_;
        return;
    }
    int pipe_out[2] = {-1, -1};
    int pipe_err[2] = {-1, -1};
    if (_pipe(pipe_out, 65536, _O_BINARY) != 0) return;
    if (_pipe(pipe_err, 65536, _O_BINARY) != 0) {
        _close(pipe_out[0]);
        _close(pipe_out[1]);
        return;
    }
    saved_fd1_ = _dup(1);
    saved_fd2_ = _dup(2);
    if (saved_fd1_ < 0 || saved_fd2_ < 0) {
        if (saved_fd1_ >= 0) _close(static_cast<int>(saved_fd1_));
        if (saved_fd2_ >= 0) _close(static_cast<int>(saved_fd2_));
        _close(pipe_out[0]); _close(pipe_out[1]);
        _close(pipe_err[0]); _close(pipe_err[1]);
        return;
    }
    _dup2(pipe_out[1], 1);
    // _dup2 会把 PEB 的 STD_OUTPUT_HANDLE 改指到管道——复位回保活控制台句柄，
    // 保证画布 writer 与 resize 探测始终指向控制台
    SetStdHandle(STD_OUTPUT_HANDLE, static_cast<HANDLE>(keep_handle_));
    _dup2(pipe_err[1], 2);

    pipe_out_rd_ = pipe_out[0];
    pipe_out_wr_ = pipe_out[1];
    pipe_err_rd_ = pipe_err[0];
    pipe_err_wr_ = pipe_err[1];
    pump_running_ = true;
    pump_out_ = std::thread([this]() { pump_loop(static_cast<int>(pipe_out_rd_), true); });
    pump_err_ = std::thread([this]() { pump_loop(static_cast<int>(pipe_err_rd_), false); });
    depth_ = 1;
#endif
}

void log_sink::end_capture() {
#ifdef _WIN32
    if (!installed_ || depth_ == 0) return;
    if (--depth_ > 0) return;

    // 先恢复 fd（fd 副本关闭），再关我们持有的写端，泵线程读尽后见 EOF 退出
    if (saved_fd1_ >= 0) {
        _dup2(static_cast<int>(saved_fd1_), 1);
        SetStdHandle(STD_OUTPUT_HANDLE, static_cast<HANDLE>(keep_handle_));
        _close(static_cast<int>(saved_fd1_));
        saved_fd1_ = -1;
    }
    if (saved_fd2_ >= 0) {
        _dup2(static_cast<int>(saved_fd2_), 2);
        _close(static_cast<int>(saved_fd2_));
        saved_fd2_ = -1;
    }
    if (pipe_out_wr_ >= 0) { _close(static_cast<int>(pipe_out_wr_)); pipe_out_wr_ = -1; }
    if (pipe_err_wr_ >= 0) { _close(static_cast<int>(pipe_err_wr_)); pipe_err_wr_ = -1; }
    if (pump_out_.joinable()) pump_out_.join();
    if (pump_err_.joinable()) pump_err_.join();
    pump_running_ = false;
    if (pipe_out_rd_ >= 0) { _close(static_cast<int>(pipe_out_rd_)); pipe_out_rd_ = -1; }
    if (pipe_err_rd_ >= 0) { _close(static_cast<int>(pipe_err_rd_)); pipe_err_rd_ = -1; }

    flush_ring_to_console();
#endif
}

void log_sink::pump_loop(int read_fd, bool /*is_stdout*/) {
#ifdef _WIN32
    std::string pending;
    PumpCtx ctx{this};
    char buf[4096];
    HANDLE h = reinterpret_cast<HANDLE>(_get_osfhandle(read_fd));
    for (;;) {
        DWORD got = 0;
        const BOOL ok = ReadFile(h, buf, sizeof(buf), &got, nullptr);
        if (!ok || got == 0) break;   // 写端全关 = EOF
        pump_consume(buf, got, pending, sink_line_cb,
                     [](const char* d, size_t n, void* c) {
                         static_cast<PumpCtx*>(c)->sink->forward_console(d, n);
                     },
                     &ctx);
    }
    if (!pending.empty()) {
        if (pending.back() == '\r') pending.pop_back();
        enqueue(pending);
    }
    (void)read_fd;
#endif
}

void log_sink::flush_ring_to_console() {
    std::deque<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(ring_mutex_);
        lines.swap(ring_);
    }
    for (const auto& line : lines) {
        const std::string out = line + "\n";
        forward_console(out.data(), out.size());
    }
}

std::vector<std::string> log_sink::drain_lines() {
    std::vector<std::string> out;
    std::lock_guard<std::mutex> lock(ring_mutex_);
    out.reserve(ring_.size());
    for (auto& line : ring_) out.push_back(std::move(line));
    ring_.clear();
    return out;
}

}  // namespace app

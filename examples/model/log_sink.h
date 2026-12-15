#pragma once

/**
 * @file log_sink.h
 * @brief 日志承接层：TUI 活跃期把一切提示与错误文本泵进内存日志环（C4）
 *
 * 承接三条路径：
 * 1) LOG 宏（print() 无条件写 std::cout）——经 CRT fd 1 级重定向进管道；
 * 2) 库侧 printf / 第三方 stdout——同样走 fd 1；
 * 3) fprintf(stderr) / 第三方 stderr——走 fd 2。
 * 管道由泵线程读出：纯屏幕控制转义（清屏/光标）原样转发控制台（不吞 UI 指令），
 * 其余按行进日志环，由 UI 日志窗（terminal_console_output）消费。
 *
 * 关键约束（实测结论）：MSVC _dup2(fd1) 会关闭原 fd1 句柄并把 PEB 的
 * STD_OUTPUT_HANDLE 改指到新句柄，而 canvas 的 console_writer 是构造期缓存
 * GetStdHandle——因此 install() 先复制一份保活句柄并改写 PEB，此后任何画布
 * 首帧拿到的都是保活句柄（不被 _dup2 关闭），fd 重定向期间再把 PEB 复位回
 * 保活句柄，保证 GetConsoleScreenBufferInfo 的 resize 探测仍指向控制台。
 */

#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <Windows.h>
#endif

namespace app {

class log_sink {
public:
    static log_sink& instance();

    log_sink(const log_sink&) = delete;
    log_sink& operator=(const log_sink&) = delete;

    /// TUI 会话开始（raw 模式可用时调用）：保活句柄 + 改写 PEB + stdout 无缓冲
    void install();
    /// TUI 会话结束：兜底收口（仍在承接则先结束），保留保活句柄给进程收尾输出
    void uninstall();

    /// 画布活跃期开始：fd1/fd2 重定向到管道，泵线程接管
    void begin_capture();
    /// 画布活跃期结束：恢复 fd、停泵，并把环内日志补写控制台
    void end_capture();

    /// UI 取走日志行（清空环）
    std::vector<std::string> drain_lines();

    /// 泵线程入队（承接层内部）
    void enqueue(const std::string& line);
    /// 原样转发屏幕控制字节到控制台（承接层内部）
    void forward_console(const char* data, size_t len);

    bool installed() const { return installed_; }
    bool capturing() const;

private:
    log_sink() = default;

    void pump_loop(int read_fd, bool is_stdout);
    void flush_ring_to_console();

    mutable std::mutex ring_mutex_;
    std::deque<std::string> ring_;
    size_t ring_cap_ = 5000;

#ifndef _WIN32
    // POSIX 路径在 Windows 交付验收之外，保留占位（保持头文件自含）
#endif
    bool installed_ = false;
    int depth_ = 0;
    long long saved_fd1_ = -1;
    long long saved_fd2_ = -1;
    long long pipe_out_rd_ = -1;
    long long pipe_out_wr_ = -1;
    long long pipe_err_rd_ = -1;
    long long pipe_err_wr_ = -1;
    void* keep_handle_ = nullptr;      // 保活 stdout 句柄（HANDLE）
    void* console_report_ = nullptr;   // 报告/补写通道（同保活句柄）
    std::thread pump_out_;
    std::thread pump_err_;
    volatile bool pump_running_ = false;
};

}  // namespace app

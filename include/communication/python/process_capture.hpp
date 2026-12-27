#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


/**
 * @file process_capture.hpp
 * @brief python 子模块共享的单次命令捕获辅助（复用 comm::ProcessPipe）
 *
 * 背景：CRT 的 popen/fgetws 捕获链（comm::shell / comm::shell_w）在 ACP=936
 * 环境下会把 UTF-8 中文路径按窄字节误解，导致子进程找不到目标或输出捕获为空。
 * uv.cpp 早已切换到 comm::ProcessPipe 并稳定运行，本头把其等待、flush、drain
 * 逻辑定为公共实现，供 python 子模块各调用点与示例侧统一复用，不再新增第二套
 * Win32 进程/管道代码。
 *
 * 复用 ProcessPipe 的原因：
 * 1. 启动走宽字符 CreateProcessW（内部 utf8_to_wide），中文路径不被 ACP 误解；
 * 2. CREATE_NO_WINDOW 启动，不弹窗抢前台焦点；
 * 3. 读线程在后台持续捕获 stdout 与 stderr，绕开 CRT popen 间歇性读空的缺陷。
 *
 * 时机约束：read_output / read_error 是消费型接口（取走即清空），且读线程在进程
 * 退出后才 flush 管道剩余数据，所以必须等进程退出并确认读线程完成 flush
 *（is_running 变 false）后再取输出；提前取只能拿到部分内容。
 *
 * 2026-12-25 T2：新增 CaptureResult 与 run_capture_detailed，同时返回 stdout、
 * stderr 与退出码（超时返回 -1），供 uv 安装失败与依赖探测失败取证落盘；原
 * run_capture 保留签名并委托新实现，旧调用点零回归。
 *
 * 编排说明（STANDARDS.md §2.1 头源分离）：捕获逻辑属于可复用头，落 include 侧
 * 公共路径 include/communication/python/；src 侧 venv.cpp / uv.cpp / python.cpp
 * 与示例侧（Robot Control package_manager.h）统一引本头。
 */

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "communication/process_pipe.hpp"
#include "message/print.hpp"

namespace python::detail {

/**
 * @brief 单次子进程捕获结果（stdout / stderr / 退出码）
 */
struct CaptureResult {
    std::string stdout_text;   ///< 标准输出原文
    std::string stderr_text;   ///< 标准错误原文（uv/Python 报错与 Traceback）
    long exit_code = -1;       ///< 进程退出码；启动失败或超时为 -1
};

/**
 * @brief 启动单个子进程并捕获 stdout/stderr 与退出码（同步、有界超时、不抛异常）
 * @param executable_utf8 可执行文件 UTF-8 路径（ProcessPipe 内部转宽启动）
 * @param args 参数列表（ProcessPipe 逐个加引号转义后拼接）
 * @param timeout_ms 等待进程退出的总上限，超时打日志并标记 exit_code=-1
 * @return 含 stdout、stderr 与退出码的捕获结果；启动失败返回 exit_code=-1
 */
inline CaptureResult run_capture_detailed(const std::string& executable_utf8,
                                          const std::vector<std::string>& args,
                                          int timeout_ms = 120000) {
    CaptureResult result;
    comm::ProcessPipe pipe;
    pipe.init(executable_utf8, args);
    const comm::comm_result<void> started = pipe.start();
    if (!started.ok()) {
        print(MES::_err, "<Python> ProcessPipe 启动子进程失败: " + executable_utf8);
        return result;
    }

    // 总超时保护：避免子进程异常时无限等待；超时打日志，输出按已收到内容返回。
    const auto wait_deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(timeout_ms);
    bool timed_out = false;
    while (pipe.is_process_alive() && std::chrono::steady_clock::now() < wait_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (pipe.is_process_alive()) {
        timed_out = true;
        print(MES::_err, "<Python> 子进程执行超时，返回已收到的输出: " + executable_utf8);
    }

    // 进程退出后读线程仍需把管道剩余数据冲刷进缓冲区；ProcessPipe 在读线程
    // flush 完 stdout/stderr 后才置 is_running=false，故等待该标志即可同步，
    // 不靠固定 sleep 猜时序。超时分支进程仍存活，不等待读线程结束。
    // 等待有界且本侧未持锁，读线程检测到进程退出后自行结束，不会死锁。
    if (!timed_out) {
        const auto flush_deadline = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(2000);
        while (pipe.is_running() && std::chrono::steady_clock::now() < flush_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    // 读取阶段单独给一个短窗口，不与等待阶段的超时共用截止时间；
    // 连续多轮空读确认无残留，避免单次空读在读线程最后一次写入前提前 break。
    const auto read_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
    int empty_polls = 0;
    while (std::chrono::steady_clock::now() < read_deadline && empty_polls < 3) {
        const std::string out_chunk = pipe.read_output(0);
        const std::string err_chunk = pipe.read_error(0);
        if (out_chunk.empty() && err_chunk.empty()) {
            ++empty_polls;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        empty_polls = 0;
        result.stdout_text += out_chunk;
        result.stderr_text += err_chunk;
    }

    result.exit_code = timed_out ? -1 : static_cast<long>(pipe.get_exit_code());
    // 正常路径进程已退出；若超时则 stop 负责终止残留进程并回收句柄。
    pipe.stop();
    return result;
}

/**
 * @brief 启动单个子进程并捕获其 stdout（兼容旧调用点）
 * @param executable_utf8 可执行文件 UTF-8 路径（ProcessPipe 内部转宽启动）
 * @param args 参数列表（ProcessPipe 逐个加引号转义后拼接）
 * @param timeout_ms 等待进程退出的总上限，超时打日志并返回已收到的输出
 * @return 拼接后的 stdout 输出；启动失败返回空串
 */
inline std::string run_capture(const std::string& executable_utf8,
                               const std::vector<std::string>& args,
                               int timeout_ms = 120000) {
    return run_capture_detailed(executable_utf8, args, timeout_ms).stdout_text;
}

} // namespace python::detail

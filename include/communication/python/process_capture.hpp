#pragma once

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
 * 3. 读线程在后台持续捕获 stdout，绕开 CRT popen 间歇性读空的缺陷。
 *
 * 时机约束：read_output 是消费型接口（取走即清空），且读线程在进程退出后才
 * flush 管道剩余数据，所以必须等进程退出并留出 flush 窗口后再取输出；提前取
 * 只能拿到部分内容。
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
 * @brief 启动单个子进程并捕获其输出（同步、有界超时、不抛异常）
 * @param executable_utf8 可执行文件 UTF-8 路径（ProcessPipe 内部转宽启动）
 * @param args 参数列表（ProcessPipe 逐个加引号转义后拼接）
 * @param timeout_ms 等待进程退出的总上限，超时打日志并返回已收到的输出
 * @return 拼接后的 stdout 输出；启动失败返回空串
 */
inline std::string run_capture(const std::string& executable_utf8,
                               const std::vector<std::string>& args,
                               int timeout_ms = 120000) {
    comm::ProcessPipe pipe;
    pipe.init(executable_utf8, args);
    const comm::comm_result<void> started = pipe.start();
    if (!started.ok()) {
        print(MES::_err, "<Python> ProcessPipe 启动子进程失败: " + executable_utf8);
        return "";
    }

    // 总超时保护：避免子进程异常时无限等待；超时打日志，输出按已收到内容返回。
    const auto wait_deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(timeout_ms);
    while (pipe.is_process_alive() && std::chrono::steady_clock::now() < wait_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (pipe.is_process_alive()) {
        print(MES::_err, "<Python> 子进程执行超时，返回已收到的输出: " + executable_utf8);
    }

    // 进程退出后读线程还需一次调度把管道剩余数据冲刷进缓冲区，先留一个短窗口。
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // 读取阶段单独给一个短窗口，不与等待阶段的超时共用截止时间。
    std::string output;
    const auto read_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
    while (std::chrono::steady_clock::now() < read_deadline) {
        const std::string chunk = pipe.read_output(0);
        if (chunk.empty()) break;
        output += chunk;
    }

    // 正常路径进程已退出；若超时则 stop 负责终止残留进程并回收句柄。
    pipe.stop();
    return output;
}

} // namespace python::detail

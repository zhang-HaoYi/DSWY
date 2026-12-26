#include <debug/debug_config.hpp>
#include <debug/env.hpp>
#include <debug/test/asan_pipeline.hpp>
#include <debug/test/test_runner.h>
#include <communication/process_pipe.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace debug::test {

namespace {

constexpr const char* kAsanReportToken = "ERROR: AddressSanitizer";
constexpr const char* kInjectReportEnv = DSWY_ASAN_TEST_INJECT_REPORT;
constexpr int kWaitTimeoutMs = 600000;
constexpr int kFlushWindowMs = 50;
constexpr int kReadDeadlineMs = 2000;

bool g_asan_pipeline_installed = false;

std::string self_executable_path() {
#ifdef _WIN32
    // ProcessPipe::init 按 UTF-8 解释路径并在内部转宽字符启动；
    // 故此处必须用 GetModuleFileNameW 再转 UTF-8，避免中文路径经 ACP 误解（错误码 2）。
    wchar_t buffer[4096] = {};
    const DWORD written = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(sizeof(buffer) / sizeof(wchar_t)));
    if (written > 0 && written < sizeof(buffer) / sizeof(wchar_t)) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, buffer, -1, nullptr, 0, nullptr, nullptr);
        if (size > 1) {
            std::string result(static_cast<std::size_t>(size - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, buffer, -1, result.data(), size, nullptr, nullptr);
            return result;
        }
    }
    return std::string();
#else
    char buffer[4096] = {};
    const ssize_t written = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (written > 0) {
        return std::string(buffer, static_cast<std::size_t>(written));
    }
    return std::string();
#endif
}

bool command_line_has_asan_directive() {
#ifdef _WIN32
    const char* cmd = GetCommandLineA();
    return cmd != nullptr &&
           std::strstr(cmd, kAsanTestDirectivePrefix) != nullptr;
#else
    FILE* file = std::fopen("/proc/self/cmdline", "rb");
    if (!file) {
        return false;
    }
    std::string cmdline;
    char chunk[256];
    std::size_t n = 0;
    while ((n = std::fread(chunk, 1, sizeof(chunk), file)) > 0) {
        cmdline.append(chunk, n);
    }
    std::fclose(file);
    return cmdline.find(kAsanTestDirectivePrefix) != std::string::npos;
#endif
}

// 仅用于开态注入测试：环境变量与 ASAN-TEST 指令同时出现时，
// 让子实例直接向 stderr 写一条 ASAN 报告并以失败码退出，
// 以可复现方式验证父实例 comm::ProcessPipe 链路与 stderr 解析。
void check_injected_report() {
    std::string inject;
    if (!mylib::debug::env_on(kInjectReportEnv, inject) || inject != "1") {
        return;
    }
    if (!command_line_has_asan_directive()) {
        return;
    }
    std::fputs("ERROR: AddressSanitizer: injected report for pipeline test\n", stderr);
    std::fflush(stderr);
    std::_Exit(1);
}

struct asan_pipeline_installer {
    asan_pipeline_installer() {
        set_asan_launch_handler(&asan_run_parent_pipeline);
        g_asan_pipeline_installed = true;
        check_injected_report();
    }
};

asan_pipeline_installer g_asan_pipeline_installer;

} // namespace

bool asan_contains_report(const std::string& stderr_text) {
    return stderr_text.find(kAsanReportToken) != std::string::npos;
}

bool asan_pipeline_installed() {
    return g_asan_pipeline_installed;
}

int asan_run_parent_pipeline(const std::string& project,
                             const std::vector<std::string>& args) {
    const std::string executable = self_executable_path();
    if (executable.empty()) {
        std::cerr << "[ASAN] 无法定位自身可执行文件路径\n";
        return 1;
    }

    std::vector<std::string> child_args = args;
    child_args.push_back(std::string(kAsanTestDirectivePrefix) +
                         (project.empty() ? "test" : project));

    comm::ProcessPipe pipe;
    pipe.init(executable, child_args);
    const comm::comm_result<void> started = pipe.start();
    if (!started.ok()) {
        std::cerr << "[ASAN] comm::ProcessPipe 启动自身失败\n";
        return 1;
    }

    const auto wait_deadline = std::chrono::steady_clock::now() +
                               std::chrono::milliseconds(kWaitTimeoutMs);
    // is_running() 由 ProcessPipe 读线程在进程退出并冲刷管道后置 false，
    // 与 is_process_alive() 共同判活，避免退出码恰为 STILL_ACTIVE 时死等。
    while (pipe.is_running() && pipe.is_process_alive() &&
           std::chrono::steady_clock::now() < wait_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const bool timed_out = pipe.is_running() && pipe.is_process_alive();

    // 与 python::detail::run_capture 同口径：read_output/read_error 是消费型接口，
    // 读线程在子进程退出后才冲刷管道剩余数据，故先留 flush 窗口再循环排空。
    std::this_thread::sleep_for(std::chrono::milliseconds(kFlushWindowMs));
    std::string stdout_text;
    std::string stderr_text;
    const auto read_deadline = std::chrono::steady_clock::now() +
                               std::chrono::milliseconds(kReadDeadlineMs);
    while (std::chrono::steady_clock::now() < read_deadline) {
        const std::string out_chunk = pipe.read_output(0);
        const std::string err_chunk = pipe.read_error(0);
        if (out_chunk.empty() && err_chunk.empty()) {
            break;
        }
        stdout_text += out_chunk;
        stderr_text += err_chunk;
    }
    pipe.stop();

    if (!stdout_text.empty()) {
        std::cout << stdout_text;
    }
    if (timed_out) {
        std::cerr << "[ASAN] 子实例执行超时\n";
        return 1;
    }
    if (asan_contains_report(stderr_text)) {
        // 不把 ASAN 报告原文透传到父进程 stderr，避免外层父实例再次误判；
        // 仅输出检出结论，供 CTest 日志定位。
        std::cerr << "[ASAN] 子实例检出 AddressSanitizer 报告，测试失败\n";
        return 1;
    }
    if (!stderr_text.empty()) {
        std::cerr << stderr_text;
    }
    return static_cast<int>(pipe.get_exit_code());
}

} // namespace debug::test
/**
 * @file process.cpp
 * @brief 拉起自身常驻后台 + 就绪轮询实现
 */

#include "process.hpp"

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#include "communication/process_pipe.hpp"
#include "file/path.hpp"
#include "health.hpp"
#include "path_text.hpp"   // 路径 → 窄字符串不抛异常（T3 崩溃修复）

namespace fs = std::filesystem;

namespace gateway {

bool spawn_self_server(uint16_t port, std::string& error) {
    const fs::path exe = file::get_executable_path();
    const fs::path dir = exe.parent_path();

    // ⚠ ProcessPipe 需要窄串交给 CreateProcess：这里保留 **native（ACP）语义**，
    // 仅在转换失败时回退 UTF-8（to_native_narrow 内部处理，绝不抛异常）。
    // 注意：配置层/静态层一律 UTF-8 + u8 通道，只有这处进程接口用 native。
    comm::ProcessPipe pipe;
    pipe.init(to_native_narrow(exe),
              { "--server", "--port", std::to_string(port) },
              to_native_narrow(dir));

    auto started = pipe.start();
    if (!started) {
        error = started.error_string();
        return false;
    }

    // 就绪由调用方轮询 /health 确认；后台进程不依赖本对象存活
    pipe.detach();
    return true;
}

bool wait_until_ready(uint16_t port, int attempts, int interval_ms, std::string& detail) {
    detail.clear();
    for (int i = 1; i <= attempts; ++i) {
        const probe_report probe = probe_health(port, 800);
        if (probe.result == probe_result::healthy) {
            detail = "第 " + std::to_string(i) + "/" + std::to_string(attempts) + " 次探测就绪";
            return true;
        }
        detail = "第 " + std::to_string(i) + "/" + std::to_string(attempts) +
                 " 次探测失败：" + probe.detail;
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
    }
    detail += "（等待 " + std::to_string(attempts * interval_ms) + "ms 超时）";
    return false;
}

} // namespace gateway

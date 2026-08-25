/**
 * @file main.cpp
 * @brief ai-cli 主入口（瘦身版：仅保留"前后端区分"代码）
 *
 * 其余职责已拆分到模块目录（见下）：
 *   src/common/        共享类型与平台工具 / 日志环
 *   src/server/        服务端：training_parser(表驱动解析) / training_ipc / sysinfo / server_http
 *   src/frontend/      前端客户端交互（只读 + 只发送）
 *
 * 启动模式：
 *   ./ai_cli                        # 前端模式（默认端口 8080）
 *   ./ai_cli --server               # 后端守护进程模式
 *   ./ai_cli --server --port 9090   # 指定端口
 *   ./ai_cli --help                 # 显示帮助
 */

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <atomic>

// 需在 <windows.h> 前裁剪，避免 winsock.h 与网络库的 winsock2.h 重定义
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifdef _WIN32
#include <windows.h>
#endif

#include "src/common/common.h"
#include "src/frontend/frontend.h"
#include "src/server/server_http.h"

#include "message/print.hpp"
#include "network/network.hpp"
#include "parser/argparse/argparse.hpp"
#include "thread/pool.hpp"

// 全局运行标志（common.h 声明，此处定义；信号处理置 false 触发优雅退出）
std::atomic<bool> g_running{true};

// ==================== 信号处理 ====================

#ifdef _WIN32
static BOOL WINAPI console_handler(DWORD signal) {
    if (signal == CTRL_C_EVENT || signal == CTRL_CLOSE_EVENT) {
        g_running = false;
        return TRUE;
    }
    return FALSE;
}
#else
static void signal_handler(int /*sig*/) {
    g_running = false;
}

/// Linux 下使用 sigaction 注册信号处理（比 signal 更可靠）
static void setup_linux_signals() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}
#endif

// ==================== 主函数（仅前后端区分） ====================

int main(int argc, char* argv[]) {
    // 注册信号处理
#ifdef _WIN32
    SetConsoleCtrlHandler(console_handler, TRUE);
#else
    setup_linux_signals();
#endif

    // 初始化线程池（HTTP 服务器依赖）与网络子系统（Windows WSAStartup 等）
    thread::get_pool().init(4, false, 8);
    network::init();

    // 解析命令行参数
    parser::argparse::ArgumentParser parser("ai_cli");
    parser.set_description("ai-cli - 统一 AI 命令行工具（前端+后端架构）");

    parser.add_argument("--server", "-s")
        .set_boolean()
        .set_help("以后端服务器模式启动");
    parser.add_argument("--port", "-p")
        .set_type<int>()
        .set_default(8080)
        .set_help("HTTP 服务端口（默认 8080）");
    parser.add_argument("--persist")
        .set_boolean()
        .set_help("常驻后端：前端退出时保留后端进程（默认退出自动关闭后端）");

    parser::argparse::Args args;
    try {
        args = parser.parse_args(argc, argv);
    } catch (const std::exception& e) {
        // --help 等会抛异常退出
        std::cerr << e.what() << "\n";
        return 0;
    }

    uint16_t port = static_cast<uint16_t>(args.get_or<int>("--port", 8080));

    if (args.has("--server")) {
        return app::run_server(port);
    }
    bool persist = args.has("--persist");
    return app::run_frontend(port, persist);
}
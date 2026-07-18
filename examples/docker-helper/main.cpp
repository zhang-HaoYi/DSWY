/**
 * @file main.cpp
 * @brief docker-helper 主程序入口
 *
 * 前端+后端架构：
 * - 默认模式（前端）：检测后端、拉起后端、发送关闭指令
 * - server 模式（后端）：启动 HTTP 服务器，返回 docker-web.html
 */

#include <iostream>
#include <string>
#include <atomic>
#include <thread>
#include <chrono>
#include <filesystem>
#include <csignal>
#include <cstdlib>
#include <cstring>

#include "parser/argparse/argparse.hpp"
#include "file/path.hpp"
#include "file/file.hpp"
#include "network/network.hpp"
#include "network/api/http_server.hpp"
#include "network/api/http_client.hpp"
#include "message/print.hpp"
#include "communication/process_pipe.hpp"

namespace fs = std::filesystem;

// ==================== 全局状态 ====================

static std::atomic<bool> g_running{true};

// ==================== 信号处理 ====================

#ifdef _WIN32
#include <windows.h>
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

// ==================== 工具函数 ====================

/// 获取可执行文件所在目录
static fs::path get_exe_dir() {
    return file::get_executable_path().parent_path();
}

/// 获取资源文件路径
static fs::path get_resource_path(const std::string& relative) {
    return get_exe_dir() / "res" / relative;
}

/// 检查后端是否已运行（尝试连接 HTTP 端口）
static bool check_backend_alive(uint16_t port) {
    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 1000;
        network::api::http_client client(config);
        auto resp = client.get("/health");
        return resp.is_success();
    } catch (...) {
        return false;
    }
}

// ==================== 后端模式 ====================

/// 后端主函数：启动 HTTP 服务器
static int run_server(uint16_t port) {
    LOG_INFO("后端模式启动，监听端口: {}", port);

    // 初始化线程池
    thread::get_pool().init(4, false, 8);

    // 定位资源文件
    fs::path html_path = get_resource_path("docker-web.html");
    if (!fs::exists(html_path)) {
        LOG_ERROR("资源文件不存在: {}", html_path.string());
        return 1;
    }

    LOG_INFO("资源文件: {}", html_path.string());

    // 读取 HTML 内容
    auto result = file::read_text(html_path);
    if (!result) {
        LOG_ERROR("读取 HTML 文件失败: {}", html_path.string());
        return 1;
    }
    std::string html_content = std::move(result.value());
    LOG_INFO("HTML 文件加载成功，大小: {} 字节", html_content.size());

    // 配置 HTTP 服务器
    // 使用 0.0.0.0 而非 127.0.0.1，避免浏览器将 localhost 解析为 ::1 时连接失败
    network::api::http_server_config srv_config;
    srv_config.host = "0.0.0.0";
    srv_config.port = port;
    srv_config.server_name = "DockerHelper/1.0";

    network::api::http_server server(srv_config);

    // 注册路由：返回 HTML 页面
    server.get("/docker-web", [&html_content](const network::http::request&) -> network::http::response {
        network::http::response resp;
        resp.status_code = 200;
        resp.reason_phrase = "OK";
        resp.headers["Content-Type"] = "text/html; charset=utf-8";
        resp.headers["Cache-Control"] = "no-cache";
        resp.body = html_content;
        return resp;
    });

    // 注册健康检查路由
    server.get("/health", [](const network::http::request&) -> network::http::response {
        network::http::response resp;
        resp.status_code = 200;
        resp.reason_phrase = "OK";
        resp.headers["Content-Type"] = "text/plain";
        resp.body = "ok";
        return resp;
    });

    // 注册关闭路由
    server.post("/shutdown", [&server](const network::http::request&) -> network::http::response {
        LOG_INFO("收到关闭指令，正在停止服务器...");
        g_running = false;

        network::http::response resp;
        resp.status_code = 200;
        resp.reason_phrase = "OK";
        resp.headers["Content-Type"] = "text/plain";
        resp.body = "shutdown";
        return resp;
    });

    // 启动服务器
    if (!server.start()) {
        LOG_ERROR("HTTP 服务器启动失败");
        return 1;
    }

    LOG_INFO("HTTP 服务器已启动: http://127.0.0.1:{}/docker-web", port);
    LOG_INFO("健康检查: http://127.0.0.1:{}/health", port);
    LOG_INFO("关闭接口: POST http://127.0.0.1:{}/shutdown", port);
    LOG_INFO("按 Ctrl+C 停止服务器");

    // 等待退出信号
    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    LOG_INFO("正在关闭服务器...");
    server.stop();
    LOG_INFO("服务器已停止");

    return 0;
}

// ==================== 前端模式 ====================

/// 前端主函数：启动后端并等待用户指令
static int run_frontend(uint16_t port) {
    LOG_INFO("前端模式启动");

    // 1. 检测后端是否已运行
    if (check_backend_alive(port)) {
        LOG_INFO("后端已在运行中");
    } else {
        // 2. 拉起后端子进程
        LOG_INFO("后端未运行，正在启动...");

        fs::path exe_path = file::get_executable_path();
        fs::path work_dir = get_exe_dir();

        comm::ProcessPipe pipe;
        pipe.init(exe_path.string(), {"server", "--port", std::to_string(port)}, work_dir.string());

        auto start_result = pipe.start();
        if (!start_result) {
            LOG_ERROR("启动后端进程失败");
            return 1;
        }

        LOG_INFO("后端进程已启动，PID: 等待就绪...");

        // 等待后端启动完成
        bool backend_ready = false;
        for (int i = 0; i < 50; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (check_backend_alive(port)) {
                LOG_INFO("后端启动成功");
                backend_ready = true;
                break;
            }
        }

        if (!backend_ready) {
            LOG_ERROR("后端启动超时");
            return 1;
        }

        // 脱离后端进程，使其独立于前端运行
        pipe.detach();
        LOG_INFO("后端进程已脱离，可独立运行");
    }

    // 3. 输出访问地址与命令提示
    std::cout << "\n";
    std::cout << "==============================\n";
    std::cout << "  DockerHelper 前端已就绪\n";
    std::cout << "==============================\n";
    std::cout << "\n";
    std::cout << "  浏览器访问:\n";
    std::cout << "  http://127.0.0.1:" << port << "/docker-web\n";
    std::cout << "\n";
    std::cout << "  可用命令:\n";
    std::cout << "    quit / exit / q  - 关闭后端并退出\n";
    std::cout << "    open             - 在浏览器中打开页面\n";
    std::cout << "    status           - 查看后端运行状态\n";
    std::cout << "    help             - 显示帮助\n";
    std::cout << "\n";
    std::cout << std::flush;

    // 4. 简单控制台交互
    while (g_running) {
        std::string cmd;
        std::cout << "> ";
        if (!std::getline(std::cin, cmd)) {
            break;
        }

        if (cmd == "quit" || cmd == "exit" || cmd == "q") {
            LOG_INFO("正在发送关闭指令...");
            try {
                network::api::http_client_config config;
                config.base_url = "http://127.0.0.1:" + std::to_string(port);
                config.connect_timeout_ms = 2000;
                network::api::http_client client(config);
                auto resp = client.post("/shutdown");
                if (resp.is_success()) {
                    LOG_INFO("关闭指令已发送");
                } else {
                    LOG_WARN("关闭指令发送失败，状态码: {}", resp.status_code);
                }
            } catch (const std::exception& e) {
                LOG_ERROR("发送关闭指令异常: {}", e.what());
            }
            break;
        } else if (cmd == "open") {
            std::string url = "http://127.0.0.1:" + std::to_string(port) + "/docker-web";
#ifdef _WIN32
            system(("start " + url).c_str());
#else
            system(("xdg-open " + url + " 2>/dev/null || open " + url + " 2>/dev/null").c_str());
#endif
        } else if (cmd == "status") {
            if (check_backend_alive(port)) {
                std::cout << "后端状态: 运行中\n";
            } else {
                std::cout << "后端状态: 未运行\n";
            }
        } else if (cmd == "help") {
            std::cout << "可用命令:\n";
            std::cout << "  quit/exit/q  - 关闭后端并退出\n";
            std::cout << "  open         - 在浏览器中打开页面\n";
            std::cout << "  status       - 查看后端状态\n";
            std::cout << "  help         - 显示帮助\n";
        } else if (!cmd.empty()) {
            std::cout << "未知命令: " << cmd << " (输入 'help' 查看帮助)\n";
        }
    }

    LOG_INFO("前端退出");
    return 0;
}

// ==================== 主函数 ====================

int main(int argc, char* argv[]) {
    // 注册信号处理
#ifdef _WIN32
    SetConsoleCtrlHandler(console_handler, TRUE);
#else
    setup_linux_signals();
#endif

    // 初始化网络子系统
    network::init();

    // 解析命令行参数
    parser::argparse::ArgumentParser parser("docker-helper");
    parser.set_description("Docker 容器管理平台 - 前端+后端架构");

    parser.add_argument("server")
        .set_help("以服务器模式启动（后端）")
        .set_boolean();

    parser.add_argument("--port", "-p")
        .set_type<int>()
        .set_default(8080)
        .set_help("HTTP 服务端口（默认 8080）");

    auto args = parser.parse_args(argc, argv);

    uint16_t static_port = static_cast<uint16_t>(args.get_or("--port", 8080));

    // 根据参数决定运行模式
    if (args.has("server")) {
        return run_server(static_port);
    } else {
        return run_frontend(static_port);
    }
}

/**
 * @file aria2_daemon.cpp
 * @brief aria2c 进程管理器实现
 * @details 负责 aria2c 进程的启动、停止、检测等生命周期管理
 */

#include "communication/aria2/detail/aria2_daemon.hpp"
#include "communication/aria2/aria2_rpc.hpp"
#include "communication/shared_detail.hpp"
#include "message/print.hpp"

#include <cstdlib>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <thread>
#include <chrono>

#ifdef _WIN32
    #include <windows.h>
    #include <tlhelp32.h>
#else
    #include <unistd.h>
    #include <sys/types.h>
    #include <sys/wait.h>
    #include <signal.h>
    #include <fcntl.h>
    #include <sys/stat.h>
#endif

namespace aria2_rpc::detail {

// ======================== 自由函数 ========================

std::string find_aria2c_in_path() {
    const char* path_env = std::getenv("PATH");
    if (!path_env) return "";

    std::string path_str(path_env);
    std::istringstream iss(path_str);
    std::string path_dir;
    char sep = comm::detail::get_path_separator();

#ifdef _WIN32
    const std::string exe_name = "aria2c.exe";
#else
    const std::string exe_name = "aria2c";
#endif

    while (std::getline(iss, path_dir, sep)) {
        if (path_dir.empty()) continue;

        std::filesystem::path full_path = std::filesystem::path(path_dir) / exe_name;
        if (comm::detail::is_executable_exists(full_path)) {
            return full_path.string();
        }
    }

    return "";
}

char get_file_separator() {
#ifdef _WIN32
    return '\\';
#else
    return '/';
#endif
}

bool is_port_listening(const std::string& host, int port, int timeout_sec) {
    try {
        httplib::Client client(host, port);
        client.set_connection_timeout(timeout_sec);
        client.set_read_timeout(timeout_sec);

        auto res = client.Get("/");
        return res != nullptr;
    } catch (...) {
        return false;
    }
}

std::string read_file_content(const std::string& file_path) {
    std::ifstream file(file_path, std::ios::binary);
    if (!file.is_open()) {
        comm::detail::throw_error("无法打开文件: " + file_path);
    }

    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

// ======================== daemon_manager ========================

daemon_manager::daemon_manager(const std::string& rpc_url)
    : rpc_url_(rpc_url) {
    auto [host, port] = rpc_transport::parse_url(rpc_url);
    host_ = host;
    port_ = port;
    print(MES::_log, "daemon_manager 初始化, RPC: " + rpc_url);
}

daemon_manager::~daemon_manager() {
    if (auto_started_) {
        print(MES::_log, "daemon_manager 析构, 正在停止 aria2c 进程");
        stop();
    }
}

bool daemon_manager::detect_and_start() {
    print(MES::_log, "正在检测 aria2c 可执行文件...");

    std::string aria2c_path = find_aria2c_in_path();

    if (aria2c_path.empty()) {
        comm::detail::throw_error(
            "系统中未找到 aria2c 可执行文件。\n"
            "请安装 aria2 后重试。\n"
            "下载地址: https://github.com/aria2/aria2/releases\n"
            "安装后请确保 aria2c 在系统 PATH 中。"
        );
    }

    print(MES::_inf, "检测到 aria2c: " + aria2c_path);
    print(MES::_log, "正在启动 aria2c 进程...");

    start_aria2c(aria2c_path);
    return true;
}

void daemon_manager::stop() {
#ifdef _WIN32
    if (process_handle_ != nullptr) {
        print(MES::_log, "正在停止 aria2c 进程, PID: " + std::to_string(process_id_));

        try {
            httplib::Client client(host_, port_);
            client.set_connection_timeout(2);
            nlohmann::json req = {
                {"jsonrpc", "2.0"},
                {"method", "aria2.shutdown"},
                {"id", "shutdown"},
                {"params", nlohmann::json::array()}
            };
            client.Post("/jsonrpc", req.dump(), "application/json");
        } catch (...) {}

        if (WaitForSingleObject(process_handle_, 3000) != WAIT_OBJECT_0) {
            TerminateProcess(process_handle_, 0);
            print(MES::_war, "强制终止 aria2c 进程");
        }

        CloseHandle(process_handle_);
        process_handle_ = nullptr;
        process_id_ = 0;
        print(MES::_inf, "aria2c 进程已停止");
    }
#else
    if (process_id_ > 0) {
        print(MES::_log, "正在停止 aria2c 进程, PID: " + std::to_string(process_id_));

        try {
            httplib::Client client(host_, port_);
            client.set_connection_timeout(2);
            nlohmann::json req = {
                {"jsonrpc", "2.0"},
                {"method", "aria2.shutdown"},
                {"id", "shutdown"},
                {"params", nlohmann::json::array()}
            };
            client.Post("/jsonrpc", req.dump(), "application/json");
        } catch (...) {}

        int status;
        int retries = 30;
        while (retries-- > 0) {
            pid_t result = waitpid(process_id_, &status, WNOHANG);
            if (result == process_id_) {
                process_id_ = 0;
                print(MES::_inf, "aria2c 进程已停止");
                auto_started_ = false;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        kill(process_id_, SIGKILL);
        waitpid(process_id_, &status, 0);
        process_id_ = 0;
        print(MES::_war, "强制终止 aria2c 进程");
    }
#endif
    auto_started_ = false;
}

bool daemon_manager::is_aria2c_available() {
    return !find_aria2c_in_path().empty();
}

bool daemon_manager::is_service_running() const {
    try {
        httplib::Client client(host_, port_);
        client.set_connection_timeout(2);
        client.set_read_timeout(2);

        nlohmann::json req = {
            {"jsonrpc", "2.0"},
            {"method", "aria2.getVersion"},
            {"id", "test"},
            {"params", nlohmann::json::array()}
        };

        auto res = client.Post("/jsonrpc", req.dump(), "application/json");
        if (res && res->status == 200) {
            return true;
        }
    } catch (...) {
    }

    return false;
}

bool daemon_manager::is_process_running() const {
#ifdef _WIN32
    if (process_handle_ == nullptr) return false;

    DWORD exit_code;
    if (GetExitCodeProcess(process_handle_, &exit_code)) {
        return exit_code == STILL_ACTIVE;
    }
    return false;
#else
    if (process_id_ <= 0) return false;
    return kill(process_id_, 0) == 0;
#endif
}

void daemon_manager::start_aria2c(const std::string& aria2c_path) {
#ifdef _WIN32
    std::string cmd = "\"" + aria2c_path + "\""
                    + " --enable-rpc"
                    + " --rpc-listen-all=true"
                    + " --rpc-allow-origin-all"
                    + " --rpc-listen-port=" + std::to_string(port_)
                    + " --daemon=true";

    print(MES::_log, "启动命令: " + cmd);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    std::vector<char> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back('\0');

    if (!CreateProcessA(
        nullptr,
        cmd_buf.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi
    )) {
        DWORD error = GetLastError();
        comm::detail::throw_error("启动 aria2c 进程失败, 错误代码: " + std::to_string(error));
    }

    process_handle_ = pi.hProcess;
    process_id_ = pi.dwProcessId;
    auto_started_ = true;

    print(MES::_inf, "aria2c 进程已启动, PID: " + std::to_string(process_id_));

    CloseHandle(pi.hThread);

#else
    pid_t pid = fork();

    if (pid < 0) {
        comm::detail::throw_error("创建子进程失败");
    }

    if (pid == 0) {
        int dev_null = open("/dev/null", O_WRONLY);
        if (dev_null >= 0) {
            dup2(dev_null, STDOUT_FILENO);
            dup2(dev_null, STDERR_FILENO);
            close(dev_null);
        }

        std::string port_str = std::to_string(port_);
        const char* args[] = {
            "aria2c",
            "--enable-rpc",
            "--rpc-listen-all=true",
            "--rpc-allow-origin-all",
            "--rpc-listen-port",
            port_str.c_str(),
            "--daemon=true",
            nullptr
        };

        execvp(aria2c_path.c_str(), const_cast<char* const*>(args));
        _exit(1);
    }

    process_id_ = pid;
    auto_started_ = true;

    print(MES::_inf, "aria2c 进程已启动, PID: " + std::to_string(process_id_));

#endif

    print(MES::_log, "等待 aria2c RPC 服务就绪...");
    int max_retries = 30;
    for (int i = 0; i < max_retries; ++i) {
        if (is_process_running() && is_service_running()) {
            print(MES::_inf, "aria2c RPC 服务已就绪, 端口: " + std::to_string(port_));
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    stop();
    comm::detail::throw_error("aria2c 服务启动超时。请检查端口 " + std::to_string(port_) +
                       " 是否被占用, 或 aria2c 是否正常工作。");
}

} // namespace aria2_rpc::detail

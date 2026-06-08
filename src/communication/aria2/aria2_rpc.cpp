/**
 * @file aria2_rpc.cpp
 * @brief aria2 JSON-RPC 客户端库实现
 */

#include "communication/aria2/aria2_rpc.hpp"
#include "message/print.hpp"

#include <httplib.h>

#include <iostream>
#include <sstream>
#include <fstream>
#include <cstdlib>
#include <random>
#include <chrono>
#include <filesystem>

#ifdef _WIN32
    #include <windows.h>
    #include <tchar.h>
    #include <tlhelp32.h>
    #include <process.h>
#else
    #include <unistd.h>
    #include <sys/types.h>
    #include <sys/wait.h>
    #include <signal.h>
    #include <fcntl.h>
    #include <sys/stat.h>
#endif

namespace aria2_rpc {

namespace detail {

std::string generate_id() {
    static std::random_device rd;
    static std::mt19937 gen(rd());
    static std::uniform_int_distribution<> dis(0, 999999999);
    return std::to_string(dis(gen));
}

[[noreturn]] void throw_error(const std::string& message) {
    print(MES::_err, message);
    throw std::runtime_error(message);
}

char get_path_separator() {
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

char get_file_separator() {
#ifdef _WIN32
    return '\\';
#else
    return '/';
#endif
}

bool is_executable_exists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
}

std::string find_aria2c_in_path() {
    const char* path_env = std::getenv("PATH");
    if (!path_env) return "";
    
    std::string path_str(path_env);
    std::istringstream iss(path_str);
    std::string path_dir;
    char sep = get_path_separator();
    
#ifdef _WIN32
    const std::string exe_name = "aria2c.exe";
#else
    const std::string exe_name = "aria2c";
#endif
    
    while (std::getline(iss, path_dir, sep)) {
        if (path_dir.empty()) continue;
        
        std::filesystem::path full_path = std::filesystem::path(path_dir) / exe_name;
        if (is_executable_exists(full_path)) {
            return full_path.string();
        }
    }
    
    return "";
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

std::string base64_encode(const std::string& data) {
    static const char* chars = 
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    
    std::string result;
    result.reserve(((data.size() + 2) / 3) * 4);
    
    size_t i = 0;
    while (i < data.size()) {
        uint32_t octet_a = i < data.size() ? static_cast<unsigned char>(data[i++]) : 0;
        uint32_t octet_b = i < data.size() ? static_cast<unsigned char>(data[i++]) : 0;
        uint32_t octet_c = i < data.size() ? static_cast<unsigned char>(data[i++]) : 0;
        
        uint32_t triple = (octet_a << 16) | (octet_b << 8) | octet_c;
        
        result += chars[(triple >> 18) & 0x3F];
        result += chars[(triple >> 12) & 0x3F];
        result += chars[(triple >> 6) & 0x3F];
        result += chars[triple & 0x3F];
    }
    
    size_t mod = data.size() % 3;
    if (mod == 1) {
        result[result.size() - 1] = '=';
        result[result.size() - 2] = '=';
    } else if (mod == 2) {
        result[result.size() - 1] = '=';
    }
    
    return result;
}

std::string read_file_content(const std::string& file_path) {
    std::ifstream file(file_path, std::ios::binary);
    if (!file.is_open()) {
        throw_error("无法打开文件: " + file_path);
    }
    
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

} // namespace detail

task_status task_status::parse_from_json(const nlohmann::json& json) {
    task_status s;
    
    try {
        if (json.contains("gid")) s.gid = json["gid"].get<std::string>();
        if (json.contains("status")) s.status = json["status"].get<std::string>();
        if (json.contains("totalLength")) {
            auto val = json["totalLength"];
            s.total_length = val.is_string() ? std::stoull(val.get<std::string>()) : val.get<uint64_t>();
        }
        if (json.contains("completedLength")) {
            auto val = json["completedLength"];
            s.completed_length = val.is_string() ? std::stoull(val.get<std::string>()) : val.get<uint64_t>();
        }
        if (json.contains("downloadSpeed")) {
            auto val = json["downloadSpeed"];
            s.download_speed = val.is_string() ? std::stoull(val.get<std::string>()) : val.get<uint64_t>();
        }
        if (json.contains("uploadSpeed")) {
            auto val = json["uploadSpeed"];
            s.upload_speed = val.is_string() ? std::stoull(val.get<std::string>()) : val.get<uint64_t>();
        }
        if (json.contains("connections")) {
            auto val = json["connections"];
            s.connections = val.is_string() ? std::stoi(val.get<std::string>()) : val.get<int>();
        }
        if (json.contains("errorCode")) s.error_code = json["errorCode"].get<std::string>();
        if (json.contains("errorMessage")) s.error_message = json["errorMessage"].get<std::string>();
        if (json.contains("dir")) s.dir = json["dir"].get<std::string>();
        if (json.contains("infoHash")) s.info_hash = json["infoHash"].get<std::string>();
        
        if (json.contains("files") && json["files"].is_array()) {
            for (const auto& file : json["files"]) {
                if (file.contains("path") && file["path"].is_string()) {
                    s.files.push_back(file["path"].get<std::string>());
                } else if (file.contains("uris") && file["uris"].is_array() && !file["uris"].empty()) {
                    if (file["uris"][0].contains("uri")) {
                        s.files.push_back(file["uris"][0]["uri"].get<std::string>());
                    }
                }
            }
        }
    } catch (const nlohmann::json::exception& e) {
        detail::throw_error("解析状态 JSON 失败: " + std::string(e.what()));
    } catch (const std::exception& e) {
        detail::throw_error("解析状态数据失败: " + std::string(e.what()));
    }
    
    return s;
}

rpc_response rpc_response::parse_from_json(const nlohmann::json& json) {
    rpc_response resp;
    
    try {
        if (json.contains("jsonrpc")) resp.jsonrpc = json["jsonrpc"].get<std::string>();
        if (json.contains("result")) resp.result = json["result"];
        if (json.contains("error")) resp.error = json["error"];
        if (json.contains("id")) {
            if (json["id"].is_string()) {
                resp.id = json["id"].get<std::string>();
            } else if (json["id"].is_number()) {
                resp.id = std::to_string(json["id"].get<int>());
            }
        }
    } catch (const nlohmann::json::exception& e) {
        detail::throw_error("解析 RPC 响应 JSON 失败: " + std::string(e.what()));
    }
    
    return resp;
}

bool rpc_response::has_error() const {
    return error.has_value();
}

std::string rpc_response::get_error_message() const {
    if (!error.has_value()) return "";
    
    try {
        const auto& err = error.value();
        std::string msg = "JSON-RPC 错误";
        
        if (err.is_object()) {
            if (err.contains("code")) {
                msg += " [代码: " + std::to_string(err["code"].get<int>()) + "]";
            }
            if (err.contains("message")) {
                msg += ": " + err["message"].get<std::string>();
            }
        } else {
            msg += ": " + err.dump();
        }
        
        return msg;
    } catch (const nlohmann::json::exception&) {
        return "JSON-RPC 错误（无法解析错误信息）";
    }
}

std::pair<std::string, int> aria2_client::parse_url(const std::string& url) {
    std::string host = "localhost";
    int port = 6800;
    
    size_t pos = url.find("://");
    if (pos != std::string::npos) {
        pos += 3;
    } else {
        pos = 0;
    }
    
    size_t colon_pos = url.find(':', pos);
    size_t slash_pos = url.find('/', pos);
    
    if (colon_pos != std::string::npos && (slash_pos == std::string::npos || colon_pos < slash_pos)) {
        host = url.substr(pos, colon_pos - pos);
        size_t port_start = colon_pos + 1;
        size_t port_end = slash_pos != std::string::npos ? slash_pos : url.size();
        port = std::stoi(url.substr(port_start, port_end - port_start));
    } else if (slash_pos != std::string::npos) {
        host = url.substr(pos, slash_pos - pos);
    } else if (pos < url.size()) {
        host = url.substr(pos);
    }
    
    return {host, port};
}

aria2_client::aria2_client(const std::string& rpc_url, bool auto_start) 
    : rpc_url_(rpc_url) {
    auto [host, port] = parse_url(rpc_url);
    host_ = host;
    port_ = port;
    
    print(MES::_log, "初始化 aria2_client，RPC URL: " + rpc_url);
    
    if (is_service_running(rpc_url)) {
        print(MES::_inf, "aria2c RPC 服务已在运行，端口: " + std::to_string(port));
        return;
    }
    
    if (!auto_start) {
        detail::throw_error("RPC 服务未运行，且 auto_start 为 false。"
                          "请先启动 aria2c 服务或设置 auto_start 为 true。");
    }
    
    detect_and_start_aria2c();
}

aria2_client::~aria2_client() {
    stopping_.store(true);
    
    if (auto_started_) {
        print(MES::_log, "析构 aria2_client，正在停止由库启动的 aria2c 进程");
        stop_aria2c();
    }
}

aria2_client::aria2_client(aria2_client&& other) noexcept 
    : rpc_url_(std::move(other.rpc_url_))
    , host_(std::move(other.host_))
    , port_(other.port_)
    , auto_started_(other.auto_started_)
#ifdef _WIN32
    , process_handle_(other.process_handle_)
    , process_id_(other.process_id_)
#else
    , process_id_(other.process_id_)
#endif
{
    other.auto_started_ = false;
#ifdef _WIN32
    other.process_handle_ = nullptr;
    other.process_id_ = 0;
#else
    other.process_id_ = 0;
#endif
}

aria2_client& aria2_client::operator=(aria2_client&& other) noexcept {
    if (this != &other) {
        stopping_.store(true);
        
        if (auto_started_) {
            stop_aria2c();
        }
        
        rpc_url_ = std::move(other.rpc_url_);
        host_ = std::move(other.host_);
        port_ = other.port_;
        auto_started_ = other.auto_started_;
        
#ifdef _WIN32
        process_handle_ = other.process_handle_;
        process_id_ = other.process_id_;
        other.process_handle_ = nullptr;
        other.process_id_ = 0;
#else
        process_id_ = other.process_id_;
        other.process_id_ = 0;
#endif
        
        other.auto_started_ = false;
        stopping_.store(false);
    }
    return *this;
}

bool aria2_client::is_aria2c_available() {
    return !detail::find_aria2c_in_path().empty();
}

bool aria2_client::is_service_running(const std::string& url) {
    auto [host, port] = parse_url(url);
    
    try {
        httplib::Client client(host, port);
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

void aria2_client::detect_and_start_aria2c() {
    print(MES::_log, "正在检测 aria2c 可执行文件...");
    
    std::string aria2c_path = detail::find_aria2c_in_path();
    
    if (aria2c_path.empty()) {
        detail::throw_error(
            "系统中未找到 aria2c 可执行文件。\n"
            "请安装 aria2 后重试。\n"
            "下载地址: https://github.com/aria2/aria2/releases\n"
            "安装后请确保 aria2c 在系统 PATH 中。"
        );
    }
    
    print(MES::_inf, "检测到 aria2c: " + aria2c_path);
    print(MES::_log, "正在启动 aria2c 进程...");
    
    start_aria2c(aria2c_path);
}

void aria2_client::start_aria2c(const std::string& aria2c_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    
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
        detail::throw_error("启动 aria2c 进程失败，错误代码: " + std::to_string(error));
    }
    
    process_handle_ = pi.hProcess;
    process_id_ = pi.dwProcessId;
    auto_started_ = true;
    
    print(MES::_inf, "aria2c 进程已启动，PID: " + std::to_string(process_id_));
    
    CloseHandle(pi.hThread);
    
#else
    pid_t pid = fork();
    
    if (pid < 0) {
        detail::throw_error("创建子进程失败");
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
    
    print(MES::_inf, "aria2c 进程已启动，PID: " + std::to_string(process_id_));
    
#endif
    
    print(MES::_log, "等待 aria2c RPC 服务就绪...");
    int max_retries = 30;
    for (int i = 0; i < max_retries; ++i) {
        if (is_process_running() && is_service_running(rpc_url_)) {
            print(MES::_inf, "aria2c RPC 服务已就绪，端口: " + std::to_string(port_));
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    stop_aria2c();
    detail::throw_error("aria2c 服务启动超时。请检查端口 " + std::to_string(port_) + 
                       " 是否被占用，或 aria2c 是否正常工作。");
}

void aria2_client::stop_aria2c() {
#ifdef _WIN32
    if (process_handle_ != nullptr) {
        print(MES::_log, "正在停止 aria2c 进程，PID: " + std::to_string(process_id_));
        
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
        print(MES::_log, "正在停止 aria2c 进程，PID: " + std::to_string(process_id_));
        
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

bool aria2_client::is_process_running() const {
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

rpc_response aria2_client::send_request(const std::string& method, 
                                        const nlohmann::json& params) {
    std::lock_guard<std::mutex> lock(mutex_);
    
    nlohmann::json request = {
        {"jsonrpc", "2.0"},
        {"method", method},
        {"id", detail::generate_id()},
        {"params", params}
    };
    
    httplib::Client client(host_, port_);
    client.set_connection_timeout(10);
    client.set_read_timeout(30);
    client.set_write_timeout(10);
    
    auto res = client.Post("/jsonrpc", request.dump(), "application/json");
    
    if (!res) {
        auto err = res.error();
        detail::throw_error("HTTP 请求失败: " + httplib::to_string(err));
    }
    
    if (res->status != 200) {
        detail::throw_error("HTTP 请求返回错误状态码: " + std::to_string(res->status));
    }
    
    try {
        nlohmann::json response_json = nlohmann::json::parse(res->body);
        return rpc_response::parse_from_json(response_json);
    } catch (const nlohmann::json::exception& e) {
        detail::throw_error("解析 RPC 响应失败: " + std::string(e.what()));
    }
}

std::string aria2_client::add_uri(const std::vector<std::string>& uris,
                                  const std::map<std::string, std::string>& options) {
    if (uris.empty()) {
        detail::throw_error("add_uri: uris 参数不能为空");
    }
    
    print(MES::_log, "添加下载任务，URI 数量: " + std::to_string(uris.size()));
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(uris);
    
    if (!options.empty()) {
        params.push_back(options);
    }
    
    auto response = send_request("aria2.addUri", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    if (response.result.has_value() && response.result->is_string()) {
        std::string gid = response.result->get<std::string>();
        print(MES::_inf, "下载任务已添加，GID: " + gid);
        return gid;
    }
    
    detail::throw_error("add_uri: 无法解析返回的 GID");
}

std::string aria2_client::add_torrent(const std::string& torrent_file_path,
                                      const std::map<std::string, std::string>& options) {
    print(MES::_log, "添加 BT 任务，文件: " + torrent_file_path);
    
    std::string torrent_content = detail::read_file_content(torrent_file_path);
    std::string torrent_base64 = detail::base64_encode(torrent_content);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(torrent_base64);
    
    if (!options.empty()) {
        params.push_back(options);
    }
    
    auto response = send_request("aria2.addTorrent", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    if (response.result.has_value() && response.result->is_string()) {
        std::string gid = response.result->get<std::string>();
        print(MES::_inf, "BT 任务已添加，GID: " + gid);
        return gid;
    }
    
    detail::throw_error("add_torrent: 无法解析返回的 GID");
}

void aria2_client::pause(const std::string& gid) {
    print(MES::_log, "暂停任务，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.pause", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    print(MES::_inf, "任务已暂停，GID: " + gid);
}

void aria2_client::unpause(const std::string& gid) {
    print(MES::_log, "恢复任务，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.unpause", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    print(MES::_inf, "任务已恢复，GID: " + gid);
}

void aria2_client::remove(const std::string& gid) {
    print(MES::_log, "移除任务，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.remove", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    print(MES::_inf, "任务已移除，GID: " + gid);
}

void aria2_client::remove_download_result(const std::string& gid) {
    print(MES::_log, "移除任务记录，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.removeDownloadResult", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    print(MES::_inf, "任务记录已移除，GID: " + gid);
}

task_status aria2_client::tell_status(const std::string& gid) {
    print(MES::_log, "查询任务状态，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.tellStatus", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    if (response.result.has_value()) {
        return task_status::parse_from_json(*response.result);
    }
    
    detail::throw_error("tell_status: 无法解析返回的状态");
}

nlohmann::json aria2_client::get_global_stat() {
    print(MES::_log, "获取全局统计信息");
    
    nlohmann::json params = nlohmann::json::array();
    
    auto response = send_request("aria2.getGlobalStat", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    if (response.result.has_value()) {
        return *response.result;
    }
    
    detail::throw_error("get_global_stat: 无法解析返回的统计信息");
}

std::vector<std::string> aria2_client::tell_active() {
    nlohmann::json params = nlohmann::json::array();
    
    auto response = send_request("aria2.tellActive", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    std::vector<std::string> gids;
    if (response.result.has_value() && response.result->is_array()) {
        for (const auto& item : *response.result) {
            if (item.contains("gid")) {
                gids.push_back(item["gid"].get<std::string>());
            }
        }
    }
    
    return gids;
}

std::vector<std::string> aria2_client::tell_waiting(int offset, int num) {
    nlohmann::json params = nlohmann::json::array();
    params.push_back(offset);
    params.push_back(num);
    
    auto response = send_request("aria2.tellWaiting", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    std::vector<std::string> gids;
    if (response.result.has_value() && response.result->is_array()) {
        for (const auto& item : *response.result) {
            if (item.contains("gid")) {
                gids.push_back(item["gid"].get<std::string>());
            }
        }
    }
    
    return gids;
}

std::vector<std::string> aria2_client::tell_stopped(int offset, int num) {
    nlohmann::json params = nlohmann::json::array();
    params.push_back(offset);
    params.push_back(num);
    
    auto response = send_request("aria2.tellStopped", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    std::vector<std::string> gids;
    if (response.result.has_value() && response.result->is_array()) {
        for (const auto& item : *response.result) {
            if (item.contains("gid")) {
                gids.push_back(item["gid"].get<std::string>());
            }
        }
    }
    
    return gids;
}

} // namespace aria2_rpc

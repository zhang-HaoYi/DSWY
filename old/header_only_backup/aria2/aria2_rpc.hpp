#pragma once

/**
 * @file aria2_rpc.hpp
 * @brief aria2 JSON-RPC 客户端库（header-only）
 * @details 通过 JSON-RPC over HTTP 与 aria2 进程通信，提供下载任务管理接口
 * @version 1.0.0
 * @date 2026-02-20
 * 
 * 依赖：
 * - nlohmann-json（JSON 解析）
 * - cpp-httplib（HTTP 客户端）
 * 
 * 使用示例：
 * @code
 * #include "aria2_rpc.hpp"
 * #include <iostream>
 * 
 * int main() {
 *     try {
 *         aria2_rpc::aria2_client client;
 *         std::string gid = client.add_uri({"https://example.com/file.zip"}, {{"dir", "C:\\Downloads"}});
 *         auto task_status = client.tell_status(gid);
 *         std::cout << "状态: " << task_status.status << std::endl;
 *         client.pause(gid);
 *     } catch (const std::exception& e) {
 *         std::cerr << "错误: " << e.what() << std::endl;
 *         return 1;
 *     }
 *     return 0;
 * }
 * @endcode
 */

#include <string>
#include <vector>
#include <map>
#include <optional>
#include <mutex>
#include <memory>
#include <atomic>
#include <stdexcept>
#include <iostream>
#include <sstream>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <random>
#include <chrono>

// 第三方库头文件（必须在平台特定头文件之前）
#include <nlohmann/json.hpp>

// 平台特定头文件
#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #include <winsock2.h>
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

#include <httplib.h>

// 项目内部头文件
#include "../message/print.h"

// 检测必要的 C++17 特性
#if defined(_MSVC_LANG)
    #if _MSVC_LANG < 201703L
        #error "此库需要 C++17 或更高版本"
    #endif
#elif __cplusplus < 201703L
    #error "此库需要 C++17 或更高版本"
#endif

namespace aria2_rpc {

// 前向声明
class aria2_client;

/**
 * @brief 任务状态结构体
 */
struct task_status {
    std::string gid;                ///< 全局唯一标识符
    std::string status;             ///< "active", "waiting", "paused", "error", "complete", "removed"
    uint64_t total_length = 0;      ///< 总大小（字节），0 表示未知
    uint64_t completed_length = 0;  ///< 已完成大小
    uint64_t download_speed = 0;    ///< 下载速度（字节/秒）
    uint64_t upload_speed = 0;      ///< 上传速度（仅 BT）
    int connections = 0;            ///< 当前连接数
    std::string error_code;         ///< 错误码（若有）
    std::string error_message;      ///< 错误信息（若有）
    
    // 可选字段
    std::vector<std::string> files; ///< 文件列表
    std::string dir;                ///< 保存目录
    std::string info_hash;          ///< BT 信息哈希
    
    /**
     * @brief 从 JSON 解析状态
     * @param json nlohmann::json 对象
     * @return task_status 解析后的状态
     */
    static task_status parse_from_json(const nlohmann::json& json);
};

/**
 * @brief JSON-RPC 响应结构体
 */
struct rpc_response {
    std::string jsonrpc = "2.0";
    std::optional<nlohmann::json> result;
    std::optional<nlohmann::json> error;
    std::optional<std::string> id;
    
    /**
     * @brief 从 JSON 解析响应
     * @param json nlohmann::json 对象
     * @return rpc_response 解析后的响应
     * @throws std::runtime_error 如果 JSON 无效
     */
    static rpc_response parse_from_json(const nlohmann::json& json);
    
    /**
     * @brief 检查是否有错误
     * @return true 如果有错误
     */
    bool has_error() const { return error.has_value(); }
    
    /**
     * @brief 获取错误消息
     * @return 错误消息字符串
     */
    std::string get_error_message() const;
};

// ==================== 辅助函数 ====================

namespace detail {

/**
 * @brief 生成随机 ID
 */
inline std::string generate_id() {
    static std::random_device rd;
    static std::mt19937 gen(rd());
    static std::uniform_int_distribution<> dis(0, 999999999);
    return std::to_string(dis(gen));
}

/**
 * @brief 抛出带中文消息的运行时错误
 */
[[noreturn]] inline void throw_error(const std::string& message) {
    print(MES::_err, message);
    throw std::runtime_error(message);
}

/**
 * @brief 从环境变量获取 PATH 分隔符
 */
inline char get_path_separator() {
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

/**
 * @brief 从环境变量获取文件路径分隔符
 */
inline char get_file_separator() {
#ifdef _WIN32
    return '\\';
#else
    return '/';
#endif
}

/**
 * @brief 检查文件是否存在且可执行
 */
inline bool is_executable_exists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
}

/**
 * @brief 在系统 PATH 中查找 aria2c 可执行文件
 */
inline std::string find_aria2c_in_path() {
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

/**
 * @brief 检查端口是否被监听
 */
inline bool is_port_listening(const std::string& host, int port, int timeout_sec = 2) {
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

/**
 * @brief URL 编码（Base64 用于 torrent 文件）
 */
inline std::string base64_encode(const std::string& data) {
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
    
    // 添加填充
    size_t mod = data.size() % 3;
    if (mod == 1) {
        result[result.size() - 1] = '=';
        result[result.size() - 2] = '=';
    } else if (mod == 2) {
        result[result.size() - 1] = '=';
    }
    
    return result;
}

/**
 * @brief 读取文件内容
 */
inline std::string read_file_content(const std::string& file_path) {
    std::ifstream file(file_path, std::ios::binary);
    if (!file.is_open()) {
        throw_error("无法打开文件: " + file_path);
    }
    
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

} // namespace detail

// ==================== task_status 方法实现 ====================

inline task_status task_status::parse_from_json(const nlohmann::json& json) {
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
        
        // 解析文件列表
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

// ==================== rpc_response 方法实现 ====================

inline rpc_response rpc_response::parse_from_json(const nlohmann::json& json) {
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

inline std::string rpc_response::get_error_message() const {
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

/**
 * @brief aria2 JSON-RPC 客户端
 * 
 * 提供完整的 aria2 下载任务管理接口，支持自动检测和启动 aria2c 进程。
 * 线程安全：所有公共方法都使用互斥锁保护。
 */
class aria2_client {
public:
    /**
     * @brief 构造函数
     * @param rpc_url RPC 服务器 URL（默认 http://localhost:6800/jsonrpc）
     * @param auto_start 如果为 true 且服务未运行，自动启动 aria2c；否则仅尝试连接已有服务
     * @throws std::runtime_error 如果连接失败且 auto_start 为 false
     */
    explicit aria2_client(const std::string& rpc_url = "http://localhost:6800/jsonrpc", 
                          bool auto_start = true);
    
    /**
     * @brief 析构函数
     * @details 如果库启动了 aria2c 进程，则终止它
     */
    ~aria2_client();
    
    // 禁止拷贝，允许移动
    aria2_client(const aria2_client&) = delete;
    aria2_client& operator=(const aria2_client&) = delete;
    aria2_client(aria2_client&&) noexcept;
    aria2_client& operator=(aria2_client&&) noexcept;
    
    // ==================== 任务管理接口 ====================
    
    /**
     * @brief 添加下载任务（通过 URI）
     * @param uris 至少一个 URI，支持 HTTP/FTP/BitTorrent Metalink
     * @param options 可选参数（如 dir, out 等），以键值对形式传入
     * @return 任务 GID（字符串）
     * @throws std::runtime_error 如果添加失败
     */
    std::string add_uri(const std::vector<std::string>& uris,
                       const std::map<std::string, std::string>& options = {});
    
    /**
     * @brief 添加 BitTorrent 任务（通过 .torrent 文件路径）
     * @param torrent_file_path .torrent 文件路径
     * @param options 可选参数
     * @return 任务 GID（字符串）
     * @throws std::runtime_error 如果添加失败
     */
    std::string add_torrent(const std::string& torrent_file_path,
                           const std::map<std::string, std::string>& options = {});
    
    /**
     * @brief 暂停任务
     * @param gid 任务 GID
     * @throws std::runtime_error 如果暂停失败
     */
    void pause(const std::string& gid);
    
    /**
     * @brief 恢复任务
     * @param gid 任务 GID
     * @throws std::runtime_error 如果恢复失败
     */
    void unpause(const std::string& gid);
    
    /**
     * @brief 移除任务
     * @param gid 任务 GID
     * @throws std::runtime_error 如果移除失败
     */
    void remove(const std::string& gid);
    
    /**
     * @brief 移除已完成/出错的任务记录
     * @param gid 任务 GID
     * @throws std::runtime_error 如果移除失败
     */
    void remove_download_result(const std::string& gid);
    
    /**
     * @brief 查询任务状态
     * @param gid 任务 GID
     * @return task_status 任务状态结构体
     * @throws std::runtime_error 如果查询失败
     */
    task_status tell_status(const std::string& gid);
    
    /**
     * @brief 获取全局统计信息
     * @return nlohmann::json 统计信息 JSON
     * @throws std::runtime_error 如果获取失败
     */
    nlohmann::json get_global_stat();
    
    /**
     * @brief 获取活动任务列表
     * @return std::vector<std::string> 活动任务 GID 列表
     * @throws std::runtime_error 如果获取失败
     */
    std::vector<std::string> tell_active();
    
    /**
     * @brief 获取等待任务列表
     * @return std::vector<std::string> 等待任务 GID 列表
     * @throws std::runtime_error 如果获取失败
     */
    std::vector<std::string> tell_waiting(int offset = 0, int num = 1000);
    
    /**
     * @brief 获取停止任务列表
     * @return std::vector<std::string> 停止任务 GID 列表
     * @throws std::runtime_error 如果获取失败
     */
    std::vector<std::string> tell_stopped(int offset = 0, int num = 1000);
    
    // ==================== 实用方法 ====================
    
    /**
     * @brief 检查 aria2c 是否在系统 PATH 中
     * @return true 如果找到 aria2c
     */
    static bool is_aria2c_available();
    
    /**
     * @brief 检查 RPC 服务是否运行
     * @param url RPC 服务器 URL（可选）
     * @return true 如果服务运行
     */
    static bool is_service_running(const std::string& url = "http://localhost:6800/jsonrpc");
    
    /**
     * @brief 获取库版本
     * @return 版本字符串
     */
    static std::string version() { return "1.0.0"; }
    
private:
    // ==================== 私有方法 ====================
    
    /**
     * @brief 发送 JSON-RPC 请求
     * @param method 方法名
     * @param params 参数数组
     * @return rpc_response RPC 响应
     * @throws std::runtime_error 如果请求失败
     */
    rpc_response send_request(const std::string& method, 
                             const nlohmann::json& params = nlohmann::json::array());
    
    /**
     * @brief 检测并启动 aria2c 进程
     * @throws std::runtime_error 如果启动失败
     */
    void detect_and_start_aria2c();
    
    /**
     * @brief 启动 aria2c 进程
     * @param aria2c_path aria2c 可执行文件路径
     * @throws std::runtime_error 如果启动失败
     */
    void start_aria2c(const std::string& aria2c_path);
    
    /**
     * @brief 终止 aria2c 进程
     */
    void stop_aria2c();
    
    /**
     * @brief 检查进程是否运行
     * @return true 如果进程运行
     */
    bool is_process_running() const;
    
    /**
     * @brief 解析主机和端口
     * @param url URL 字符串
     * @return std::pair<主机, 端口>
     */
    static std::pair<std::string, int> parse_url(const std::string& url);
    
    // ==================== 私有成员 ====================
    
    std::string rpc_url_;                     ///< RPC 服务器 URL
    std::string host_;                        ///< RPC 主机
    int port_;                                ///< RPC 端口
    bool auto_started_ = false;               ///< 是否由库启动的进程
    std::mutex mutex_;                        ///< 线程安全互斥锁
    
#ifdef _WIN32
    HANDLE process_handle_ = nullptr;         ///< Windows 进程句柄
    DWORD process_id_ = 0;                    ///< Windows 进程 ID
#else
    pid_t process_id_ = 0;                    ///< Linux 进程 ID
#endif
    
    std::atomic<bool> stopping_{false};       ///< 停止标志
};

// ==================== aria2_client 实现 ====================

inline std::pair<std::string, int> aria2_client::parse_url(const std::string& url) {
    // 简单的 URL 解析：假设格式为 http://host:port/path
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

inline aria2_client::aria2_client(const std::string& rpc_url, bool auto_start) 
    : rpc_url_(rpc_url) {
    auto [host, port] = parse_url(rpc_url);
    host_ = host;
    port_ = port;
    
    print(MES::_log, "初始化 aria2_client，RPC URL: " + rpc_url);
    
    // 检查服务是否已运行
    if (is_service_running(rpc_url)) {
        print(MES::_inf, "aria2c RPC 服务已在运行，端口: " + std::to_string(port));
        return;
    }
    
    if (!auto_start) {
        detail::throw_error("RPC 服务未运行，且 auto_start 为 false。"
                          "请先启动 aria2c 服务或设置 auto_start 为 true。");
    }
    
    // 自动检测并启动
    detect_and_start_aria2c();
}

inline aria2_client::~aria2_client() {
    stopping_.store(true);
    
    if (auto_started_) {
        print(MES::_log, "析构 aria2_client，正在停止由库启动的 aria2c 进程");
        stop_aria2c();
    }
}

inline aria2_client::aria2_client(aria2_client&& other) noexcept 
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

inline aria2_client& aria2_client::operator=(aria2_client&& other) noexcept {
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

inline bool aria2_client::is_aria2c_available() {
    return !detail::find_aria2c_in_path().empty();
}

inline bool aria2_client::is_service_running(const std::string& url) {
    auto [host, port] = parse_url(url);
    
    try {
        httplib::Client client(host, port);
        client.set_connection_timeout(2);
        client.set_read_timeout(2);
        
        // 发送一个简单的 RPC 请求测试连接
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

inline void aria2_client::detect_and_start_aria2c() {
    print(MES::_log, "正在检测 aria2c 可执行文件...");
    
    // 检查系统中是否有 aria2c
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
    
    // 启动 aria2c
    start_aria2c(aria2c_path);
}

inline void aria2_client::start_aria2c(const std::string& aria2c_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    
#ifdef _WIN32
    // Windows 实现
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
    
    // 创建可修改的命令行字符串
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
    
    // 关闭线程句柄（不需要）
    CloseHandle(pi.hThread);
    
#else
    // Linux/Unix 实现
    pid_t pid = fork();
    
    if (pid < 0) {
        detail::throw_error("创建子进程失败");
    }
    
    if (pid == 0) {
        // 子进程
        // 重定向标准输出和错误到 /dev/null
        int dev_null = open("/dev/null", O_WRONLY);
        if (dev_null >= 0) {
            dup2(dev_null, STDOUT_FILENO);
            dup2(dev_null, STDERR_FILENO);
            close(dev_null);
        }
        
        // 构建参数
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
        
        // 如果 execvp 返回，说明失败
        _exit(1);
    }
    
    // 父进程
    process_id_ = pid;
    auto_started_ = true;
    
    print(MES::_inf, "aria2c 进程已启动，PID: " + std::to_string(process_id_));
    
#endif
    
    // 等待服务启动
    print(MES::_log, "等待 aria2c RPC 服务就绪...");
    int max_retries = 30;  // 最多等待 3 秒
    for (int i = 0; i < max_retries; ++i) {
        if (is_process_running() && is_service_running(rpc_url_)) {
            print(MES::_inf, "aria2c RPC 服务已就绪，端口: " + std::to_string(port_));
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    // 启动超时
    stop_aria2c();
    detail::throw_error("aria2c 服务启动超时。请检查端口 " + std::to_string(port_) + 
                       " 是否被占用，或 aria2c 是否正常工作。");
}

inline void aria2_client::stop_aria2c() {
#ifdef _WIN32
    if (process_handle_ != nullptr) {
        print(MES::_log, "正在停止 aria2c 进程，PID: " + std::to_string(process_id_));
        
        // 先尝试通过 RPC 关闭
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
        
        // 等待进程退出
        if (WaitForSingleObject(process_handle_, 3000) != WAIT_OBJECT_0) {
            // 强制终止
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
        
        // 先尝试通过 RPC 关闭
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
        
        // 等待进程退出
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
        
        // 强制终止
        kill(process_id_, SIGKILL);
        waitpid(process_id_, &status, 0);
        process_id_ = 0;
        print(MES::_war, "强制终止 aria2c 进程");
    }
#endif
    auto_started_ = false;
}

inline bool aria2_client::is_process_running() const {
#ifdef _WIN32
    if (process_handle_ == nullptr) return false;
    
    DWORD exit_code;
    if (GetExitCodeProcess(process_handle_, &exit_code)) {
        return exit_code == STILL_ACTIVE;
    }
    return false;
#else
    if (process_id_ <= 0) return false;
    
    // 发送信号 0 检查进程是否存在
    return kill(process_id_, 0) == 0;
#endif
}

inline rpc_response aria2_client::send_request(const std::string& method, 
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

inline std::string aria2_client::add_uri(const std::vector<std::string>& uris,
                                         const std::map<std::string, std::string>& options) {
    if (uris.empty()) {
        detail::throw_error("add_uri: uris 参数不能为空");
    }
    
    print(MES::_log, "添加下载任务，URI 数量: " + std::to_string(uris.size()));
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(uris);  // URI 列表
    
    if (!options.empty()) {
        params.push_back(options);  // 可选参数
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

inline std::string aria2_client::add_torrent(const std::string& torrent_file_path,
                                             const std::map<std::string, std::string>& options) {
    print(MES::_log, "添加 BT 任务，文件: " + torrent_file_path);
    
    // 读取 torrent 文件并进行 Base64 编码
    std::string torrent_content = detail::read_file_content(torrent_file_path);
    std::string torrent_base64 = detail::base64_encode(torrent_content);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(torrent_base64);  // Base64 编码的 torrent 文件
    
    if (!options.empty()) {
        params.push_back(options);  // 可选参数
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

inline void aria2_client::pause(const std::string& gid) {
    print(MES::_log, "暂停任务，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.pause", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    print(MES::_inf, "任务已暂停，GID: " + gid);
}

inline void aria2_client::unpause(const std::string& gid) {
    print(MES::_log, "恢复任务，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.unpause", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    print(MES::_inf, "任务已恢复，GID: " + gid);
}

inline void aria2_client::remove(const std::string& gid) {
    print(MES::_log, "移除任务，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.remove", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    print(MES::_inf, "任务已移除，GID: " + gid);
}

inline void aria2_client::remove_download_result(const std::string& gid) {
    print(MES::_log, "移除任务记录，GID: " + gid);
    
    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);
    
    auto response = send_request("aria2.removeDownloadResult", params);
    
    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }
    
    print(MES::_inf, "任务记录已移除，GID: " + gid);
}

inline task_status aria2_client::tell_status(const std::string& gid) {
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

inline nlohmann::json aria2_client::get_global_stat() {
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

inline std::vector<std::string> aria2_client::tell_active() {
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

inline std::vector<std::string> aria2_client::tell_waiting(int offset, int num) {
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

inline std::vector<std::string> aria2_client::tell_stopped(int offset, int num) {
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

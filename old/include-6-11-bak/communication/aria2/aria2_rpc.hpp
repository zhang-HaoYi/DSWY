#pragma once

/**
 * @file aria2_rpc.hpp
 * @brief aria2 JSON-RPC 客户端库
 * @details 通过 JSON-RPC over HTTP 与 aria2 进程通信，提供下载任务管理接口
 * 
 * 功能特点：
 * - 自动检测并启动 aria2c 进程
 * - HTTP/FTP/BT/磁力链接下载支持
 * - 任务管理（添加、暂停、恢复、删除）
 * - 下载状态监控
 * - 多线程下载
 * 
 * 依赖：
 * - nlohmann_json（vcpkg: nlohmann-json）
 * - cpp-httplib（vcpkg: httplib）
 * 
 * 使用示例：
 * @code
 * #include <mylib/aria2/aria2_rpc.hpp>
 * 
 * // 创建客户端（自动启动 aria2c）
 * aria2_rpc::aria2_client client("http://localhost:6800/jsonrpc");
 * 
 * // 添加 HTTP 下载
 * std::string gid = client.add_uri({"https://example.com/file.zip"});
 * 
 * // 添加 BT 下载
 * std::string gid2 = client.add_torrent("path/to/file.torrent");
 * 
 * // 查询状态
 * auto status = client.tell_status(gid);
 * print(MES::_inf, "下载进度: " + std::to_string(status.completed_length * 100 / status.total_length) + "%");
 * 
 * // 暂停/恢复
 * client.pause(gid);
 * client.unpause(gid);
 * 
 * // 移除任务
 * client.remove(gid);
 * @endcode
 */

#include "../../config.hpp"
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <mutex>
#include <memory>
#include <atomic>
#include <stdexcept>
#include <cstdint>

#include <nlohmann/json.hpp>

namespace aria2_rpc {

/**
 * @brief 任务状态结构体
 * @details 包含下载任务的所有状态信息
 */
struct MYLIB_API task_status {
    std::string gid;                ///< 全局唯一标识符
    std::string status;             ///< 任务状态（active/waiting/paused/error/complete/removed）
    uint64_t total_length = 0;      ///< 总大小（字节）
    uint64_t completed_length = 0;  ///< 已完成大小（字节）
    uint64_t download_speed = 0;    ///< 下载速度（字节/秒）
    uint64_t upload_speed = 0;      ///< 上传速度（仅 BT，字节/秒）
    int connections = 0;            ///< 当前连接数
    std::string error_code;         ///< 错误码
    std::string error_message;      ///< 错误信息
    
    std::vector<std::string> files; ///< 文件列表
    std::string dir;                ///< 保存目录
    std::string info_hash;          ///< BT 信息哈希
    
    /**
     * @brief 从 JSON 解析任务状态
     * @param json JSON 对象
     * @return 解析后的任务状态
     */
    static task_status parse_from_json(const nlohmann::json& json);
};

/**
 * @brief JSON-RPC 响应结构体
 * @details 封装 JSON-RPC 2.0 响应格式
 */
struct MYLIB_API rpc_response {
    std::string jsonrpc = "2.0";    ///< JSON-RPC 版本
    std::optional<nlohmann::json> result;  ///< 结果数据
    std::optional<nlohmann::json> error;   ///< 错误信息
    std::optional<std::string> id;         ///< 请求 ID
    
    /**
     * @brief 从 JSON 解析响应
     * @param json JSON 对象
     * @return 解析后的响应
     */
    static rpc_response parse_from_json(const nlohmann::json& json);
    
    /// 是否有错误
    bool has_error() const;
    
    /// 获取错误消息
    std::string get_error_message() const;
};

/**
 * @brief aria2 JSON-RPC 客户端
 * @details 提供完整的 aria2 下载任务管理接口，支持自动检测和启动 aria2c 进程
 * 
 * 该客户端会自动管理 aria2c 进程的生命周期：
 * - 构造时检测服务是否运行，未运行则自动启动
 * - 析构时停止由客户端启动的 aria2c 进程
 */
class MYLIB_API aria2_client {
public:
    /**
     * @brief 构造函数
     * @param rpc_url RPC 服务地址，默认 "http://localhost:6800/jsonrpc"
     * @param auto_start 是否自动启动 aria2c（默认 true）
     * 
     * @code
     * // 使用默认地址
     * aria2_rpc::aria2_client client;
     * 
     * // 自定义地址
     * aria2_rpc::aria2_client client("http://192.168.1.100:6800/jsonrpc");
     * 
     * // 连接已有服务（不自动启动）
     * aria2_rpc::aria2_client client("http://localhost:6800/jsonrpc", false);
     * @endcode
     */
    explicit aria2_client(const std::string& rpc_url = "http://localhost:6800/jsonrpc", 
                          bool auto_start = true);
    
    /**
     * @brief 析构函数
     * @details 自动停止由客户端启动的 aria2c 进程
     */
    ~aria2_client();
    
    // 禁止拷贝
    aria2_client(const aria2_client&) = delete;
    aria2_client& operator=(const aria2_client&) = delete;
    
    // 允许移动
    aria2_client(aria2_client&&) noexcept;
    aria2_client& operator=(aria2_client&&) noexcept;
    
    /**
     * @brief 添加 URI 下载任务
     * @param uris URI 列表（支持 HTTP/HTTPS/FTP/磁力链接）
     * @param options 可选参数（如 dir, out, split 等）
     * @return 任务 GID
     * 
     * @code
     * // 单个 URI
     * std::string gid = client.add_uri({"https://example.com/file.zip"});
     * 
     * // 多个镜像
     * std::string gid = client.add_uri({
     *     "https://mirror1.com/file.zip",
     *     "https://mirror2.com/file.zip"
     * });
     * 
     * // 指定保存目录和文件名
     * std::string gid = client.add_uri(
     *     {"https://example.com/file.zip"},
     *     {{"dir", "D:/Downloads"}, {"out", "myfile.zip"}}
     * );
     * @endcode
     */
    std::string add_uri(const std::vector<std::string>& uris,
                       const std::map<std::string, std::string>& options = {});
    
    /**
     * @brief 添加 BT 下载任务
     * @param torrent_file_path .torrent 文件路径
     * @param options 可选参数
     * @return 任务 GID
     */
    std::string add_torrent(const std::string& torrent_file_path,
                           const std::map<std::string, std::string>& options = {});
    
    /**
     * @brief 暂停任务
     * @param gid 任务 GID
     */
    void pause(const std::string& gid);
    
    /**
     * @brief 恢复任务
     * @param gid 任务 GID
     */
    void unpause(const std::string& gid);
    
    /**
     * @brief 移除任务
     * @param gid 任务 GID
     */
    void remove(const std::string& gid);
    
    /**
     * @brief 移除任务记录
     * @param gid 任务 GID
     */
    void remove_download_result(const std::string& gid);
    
    /**
     * @brief 查询任务状态
     * @param gid 任务 GID
     * @return 任务状态
     */
    task_status tell_status(const std::string& gid);
    
    /**
     * @brief 获取全局统计信息
     * @return 统计信息 JSON
     */
    nlohmann::json get_global_stat();
    
    /**
     * @brief 获取活动任务列表
     * @return GID 列表
     */
    std::vector<std::string> tell_active();
    
    /**
     * @brief 获取等待中任务列表
     * @param offset 偏移量
     * @param num 数量
     * @return GID 列表
     */
    std::vector<std::string> tell_waiting(int offset = 0, int num = 1000);
    
    /**
     * @brief 获取已停止任务列表
     * @param offset 偏移量
     * @param num 数量
     * @return GID 列表
     */
    std::vector<std::string> tell_stopped(int offset = 0, int num = 1000);
    
    /**
     * @brief 检查 aria2c 是否可用
     * @return 是否在 PATH 中找到 aria2c
     */
    static bool is_aria2c_available();
    
    /**
     * @brief 检查服务是否运行
     * @param url RPC 地址
     * @return 服务是否运行
     */
    static bool is_service_running(const std::string& url = "http://localhost:6800/jsonrpc");
    
    /**
     * @brief 获取库版本
     * @return 版本字符串
     */
    static std::string version() { return "1.0.0"; }

private:
    /// 发送 RPC 请求
    rpc_response send_request(const std::string& method, 
                             const nlohmann::json& params = nlohmann::json::array());
    /// 检测并启动 aria2c
    void detect_and_start_aria2c();
    /// 启动 aria2c 进程
    void start_aria2c(const std::string& aria2c_path);
    /// 停止 aria2c 进程
    void stop_aria2c();
    /// 检查进程是否运行
    bool is_process_running() const;
    /// 解析 URL
    static std::pair<std::string, int> parse_url(const std::string& url);
    
    std::string rpc_url_;       ///< RPC URL
    std::string host_;          ///< 主机地址
    int port_;                  ///< 端口号
    bool auto_started_ = false; ///< 是否由客户端启动
    std::mutex mutex_;          ///< 互斥锁
    
#ifdef _WIN32
    void* process_handle_ = nullptr;  ///< 进程句柄（Windows）
    uint32_t process_id_ = 0;         ///< 进程 ID
#else
    int process_id_ = 0;              ///< 进程 ID（Linux）
#endif
    
    std::atomic<bool> stopping_{false}; ///< 停止标志
};

namespace detail {

/// 生成随机 ID
std::string generate_id();
/// 抛出错误
[[noreturn]] void throw_error(const std::string& message);
/// 获取路径分隔符
char get_path_separator();
/// 获取文件分隔符
char get_file_separator();
/// 检查可执行文件是否存在
bool is_executable_exists(const std::filesystem::path& path);
/// 在 PATH 中查找 aria2c
std::string find_aria2c_in_path();
/// 检查端口是否监听
bool is_port_listening(const std::string& host, int port, int timeout_sec = 2);
/// Base64 编码
std::string base64_encode(const std::string& data);
/// 读取文件内容
std::string read_file_content(const std::string& file_path);

} // namespace detail

} // namespace aria2_rpc

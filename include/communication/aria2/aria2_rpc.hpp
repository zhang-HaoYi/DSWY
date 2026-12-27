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
 * #include <communication/aria2/aria2_rpc.hpp>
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

#include "../shared_detail.hpp"
#include "detail/aria2_types.hpp"
#include "detail/aria2_rpc_transport.hpp"
#include "detail/aria2_daemon.hpp"
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <memory>
#include <stdexcept>
#include <cstdint>

namespace aria2_rpc {

// task_status 和 rpc_response 已移至 detail/aria2_types.hpp

/**
 * @brief aria2 JSON-RPC 客户端
 * @details 提供完整的 aria2 下载任务管理接口，支持自动检测和启动 aria2c 进程
 * 
 * 该客户端会自动管理 aria2c 进程的生命周期：
 * - 构造时检测服务是否运行，未运行则自动启动
 * - 析构时停止由客户端启动的 aria2c 进程
 */
class DSWY_API aria2_client {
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
    /// 发送 RPC 请求（委托给 transport_）
    rpc_response send_request(const std::string& method, 
                             const nlohmann::json& params = nlohmann::json::array());
    
    std::unique_ptr<detail::rpc_transport> transport_;  ///< RPC 传输层
    std::unique_ptr<detail::daemon_manager> daemon_;    ///< aria2c 进程管理器
    std::string rpc_url_;                               ///< RPC URL
};

namespace detail {

/// 生成随机 ID
DSWY_API std::string generate_id();
/// 在 PATH 中查找 aria2c
DSWY_API std::string find_aria2c_in_path();
/// 获取文件分隔符
DSWY_API char get_file_separator();
/// 检查端口是否监听
DSWY_API bool is_port_listening(const std::string& host, int port, int timeout_sec = 2);
/// 读取文件内容
DSWY_API std::string read_file_content(const std::string& file_path);

// 公共工具函数委托到 comm::detail（保持向后兼容）
using comm::detail::throw_error;
using comm::detail::get_path_separator;
using comm::detail::is_executable_exists;
using comm::detail::base64_encode;

} // namespace detail

} // namespace aria2_rpc

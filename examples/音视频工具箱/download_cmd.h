/**
 * @file download_cmd.h
 * @brief 下载命令处理
 */

#pragma once

#include <string>
#include <vector>
#include <memory>

#include "task_manager.h"
#include "../../include/communication/aria2/aria2_rpc.hpp"
#include "../../include/message/progress_bar.hpp"

namespace av {

/**
 * @brief 下载选项
 */
struct DownloadOptions {
    std::vector<std::string> urls;       // URL 列表（支持镜像）
    std::string output_dir;
    std::string filename;                 // 输出文件名
    int connections = 16;                 // 连接数
    int max_concurrent = 3;               // 最大并发下载数
    bool continue_download = true;        // 断点续传
};

/**
 * @brief 下载命令处理器
 */
class DownloadCommand {
public:
    DownloadCommand();
    ~DownloadCommand() = default;

    // 检查 aria2 是否可用
    bool is_aria2_available() const;
    bool is_service_running() const;
    bool start_service();
    void stop_service();

    // 创建下载任务
    std::shared_ptr<DownloadTask> create_download_task(const DownloadOptions& options);

    // 快捷下载
    uid::UID download(
        const std::string& url,
        const std::string& output_dir = "",
        const std::string& filename = ""
    );

    uid::UID download_torrent(
        const std::string& torrent_path,
        const std::string& output_dir = ""
    );

    uid::UID download_magnet(
        const std::string& magnet_link,
        const std::string& output_dir = ""
    );

    // 任务控制
    void pause(const std::string& gid);
    void resume(const std::string& gid);
    void remove(const std::string& gid);

    // 状态查询
    aria2_rpc::task_status get_status(const std::string& gid);
    std::vector<std::string> get_active_downloads();
    std::vector<std::string> get_waiting_downloads();
    std::vector<std::string> get_stopped_downloads();

    // 全局统计
    nlohmann::json get_global_stat();

private:
    std::unique_ptr<aria2_rpc::aria2_client> aria2_client_;
    bool service_started_ = false;
};

} // namespace av

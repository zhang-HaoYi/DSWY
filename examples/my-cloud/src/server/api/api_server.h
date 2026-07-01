#pragma once

#include <string>
#include <functional>
#include <memory>
#include <thread>
#include <atomic>
#include "server/storage/storage_manager.h"

namespace mycloud {

class ApiServer {
public:
    ApiServer();
    ~ApiServer();
    
    // 初始化服务器
    bool initialize(StorageManager* storage, uint16_t port);
    
    // 启动/停止服务器
    void start();
    void stop();
    
    // 获取服务器状态
    bool is_running() const;
    uint16_t get_port() const;
    
private:
    // API 处理函数
    void handle_get_files(const std::string& path);
    void handle_upload_file(const std::string& path, const std::string& content);
    void handle_download_file(const std::string& path);
    void handle_delete_file(const std::string& path);
    void handle_create_directory(const std::string& path);
    
    StorageManager* storage_ = nullptr;
    uint16_t port_ = 8080;
    std::atomic<bool> running_{false};
    std::thread server_thread_;
};

} // namespace mycloud
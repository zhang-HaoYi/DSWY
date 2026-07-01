#include "api_server.h"
#include <iostream>
#include <sstream>

namespace mycloud {

ApiServer::ApiServer() = default;

ApiServer::~ApiServer() {
    stop();
}

bool ApiServer::initialize(StorageManager* storage, uint16_t port) {
    storage_ = storage;
    port_ = port;
    return true;
}

void ApiServer::start() {
    if (running_) return;
    
    running_ = true;
    
    // 简化的HTTP服务器实现
    // 实际应该使用 My_lib 的网络模块
    std::cout << "my-cloud-server 启动在端口 " << port_ << std::endl;
    std::cout << "访问 http://localhost:" << port_ << " 使用WebUI" << std::endl;
    
    // 模拟服务器运行
    while (running_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

void ApiServer::stop() {
    running_ = false;
    if (server_thread_.joinable()) {
        server_thread_.join();
    }
}

bool ApiServer::is_running() const {
    return running_;
}

uint16_t ApiServer::get_port() const {
    return port_;
}

void ApiServer::handle_get_files(const std::string& path) {
    if (!storage_) return;
    
    auto files = storage_->list_directory(path);
    std::cout << "获取文件列表: " << path << " (" << files.size() << " 个文件)" << std::endl;
}

void ApiServer::handle_upload_file(const std::string& path, const std::string& content) {
    if (!storage_) return;
    
    auto file_id = storage_->upload_file(path, content);
    std::cout << "上传文件: " << path << " (ID: " << file_id << ")" << std::endl;
}

void ApiServer::handle_download_file(const std::string& path) {
    if (!storage_) return;
    
    auto file = storage_->get_file_info_by_path(path);
    if (file.has_value()) {
        auto content = storage_->download_file(file->id);
        if (content.has_value()) {
            std::cout << "下载文件: " << path << " (" << content->size() << " 字节)" << std::endl;
        }
    }
}

void ApiServer::handle_delete_file(const std::string& path) {
    if (!storage_) return;
    
    auto file = storage_->get_file_info_by_path(path);
    if (file.has_value()) {
        storage_->delete_file(file->id);
        std::cout << "删除文件: " << path << std::endl;
    }
}

void ApiServer::handle_create_directory(const std::string& path) {
    if (!storage_) return;
    
    storage_->create_directory(path);
    std::cout << "创建目录: " << path << std::endl;
}

} // namespace mycloud
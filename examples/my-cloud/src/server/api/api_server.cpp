#include "api_server.h"
#include "message/api/message_api.h"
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

    LOG_INFO("my-cloud-server 启动在端口 {}", port_);
    LOG_INFO("访问 http://localhost:{} 使用WebUI", port_);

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
    LOG_INFO("获取文件列表: {} ({} 个文件)", path, files.size());
}

void ApiServer::handle_upload_file(const std::string& path, const std::string& content) {
    if (!storage_) return;

    auto file_id = storage_->upload_file(path, content);
    LOG_INFO("上传文件: {} (ID: {})", path, file_id);
}

void ApiServer::handle_download_file(const std::string& path) {
    if (!storage_) return;

    auto file = storage_->get_file_info_by_path(path);
    if (file.has_value()) {
        auto content = storage_->download_file(file->id);
        if (content.has_value()) {
            LOG_INFO("下载文件: {} ({} 字节)", path, content->size());
        }
    }
}

void ApiServer::handle_delete_file(const std::string& path) {
    if (!storage_) return;

    auto file = storage_->get_file_info_by_path(path);
    if (file.has_value()) {
        storage_->delete_file(file->id);
        LOG_INFO("删除文件: {}", path);
    }
}

void ApiServer::handle_create_directory(const std::string& path) {
    if (!storage_) return;

    storage_->create_directory(path);
    LOG_INFO("创建目录: {}", path);
}

} // namespace mycloud
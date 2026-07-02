#include "api_client.h"
#include "message/api/message_api.h"

namespace mycloud {

ApiClient::ApiClient() = default;

ApiClient::~ApiClient() = default;

bool ApiClient::initialize(const std::string& server_url) {
    server_url_ = server_url;
    connected_ = true;
    LOG_INFO("API客户端初始化: {}", server_url);
    return true;
}

std::vector<FileMetadata> ApiClient::list_files(const std::string& path) {
    LOG_INFO("请求文件列表: {}", path);
    return {};
}

bool ApiClient::upload_file(const std::string& path, const std::string& content) {
    LOG_INFO("上传文件: {} ({} 字节)", path, content.size());
    return true;
}

std::optional<std::string> ApiClient::download_file(const std::string& path) {
    LOG_INFO("下载文件: {}", path);
    return "模拟文件内容";
}

bool ApiClient::delete_file(const std::string& path) {
    LOG_INFO("删除文件: {}", path);
    return true;
}

bool ApiClient::create_directory(const std::string& path) {
    LOG_INFO("创建目录: {}", path);
    return true;
}

std::string ApiClient::get_server_url() const {
    return server_url_;
}

bool ApiClient::is_connected() const {
    return connected_;
}

} // namespace mycloud
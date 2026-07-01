#pragma once

#include <string>
#include <vector>
#include <optional>
#include "common/types.h"

namespace mycloud {

class ApiClient {
public:
    ApiClient();
    ~ApiClient();
    
    // 初始化客户端
    bool initialize(const std::string& server_url);
    
    // 文件操作
    std::vector<FileMetadata> list_files(const std::string& path);
    bool upload_file(const std::string& path, const std::string& content);
    std::optional<std::string> download_file(const std::string& path);
    bool delete_file(const std::string& path);
    bool create_directory(const std::string& path);
    
    // 服务器信息
    std::string get_server_url() const;
    bool is_connected() const;
    
private:
    std::string server_url_;
    bool connected_ = false;
};

} // namespace mycloud
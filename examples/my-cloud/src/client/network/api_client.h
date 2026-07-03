#pragma once

#include <string>
#include <vector>
#include <optional>
#include <functional>
#include <memory>
#include <future>
#include "common/types.h"
#include "network/api/http_client.hpp"

namespace mycloud {

struct ApiResult {
    bool success = false;
    std::string message;
    int status_code = 0;
};

using UploadProgressCallback = std::function<void(size_t bytes_sent, size_t total_bytes)>;
using DownloadProgressCallback = std::function<void(size_t bytes_received, int64_t total_bytes)>;

class ApiClient {
public:
    ApiClient();
    ~ApiClient();

    bool initialize(const std::string& server_url);

    std::vector<FileMetadata> list_files(const std::string& path);
    std::future<std::vector<FileMetadata>> list_files_async(const std::string& path);

    ApiResult upload_file(const std::string& path, const std::vector<uint8_t>& data,
                          UploadProgressCallback progress = nullptr);
    ApiResult upload_file_from_path(const std::string& remote_path,
                                    const std::string& local_path,
                                    UploadProgressCallback progress = nullptr);
    std::future<ApiResult> upload_file_async(const std::string& path,
                                             const std::vector<uint8_t>& data);

    std::optional<std::vector<uint8_t>> download_file(const std::string& path,
                                                       DownloadProgressCallback progress = nullptr);
    ApiResult download_file_to_path(const std::string& remote_path,
                                    const std::string& local_path,
                                    DownloadProgressCallback progress = nullptr);
    std::future<std::optional<std::vector<uint8_t>>> download_file_async(const std::string& path);

    ApiResult delete_file(const std::string& path);
    std::future<ApiResult> delete_file_async(const std::string& path);

    ApiResult create_directory(const std::string& path);
    std::future<ApiResult> create_directory_async(const std::string& path);

    ApiResult move_file(const std::string& source, const std::string& dest);
    std::future<ApiResult> move_file_async(const std::string& source, const std::string& dest);

    std::string get_server_url() const;
    bool is_connected() const;
    bool check_connection();
    std::string get_last_error() const;

private:
    // 重置 HTTP 客户端（解决连接池状态污染问题）
    void reset_http_client();

    std::vector<FileMetadata> parse_file_list_json(const std::string& json_str);
    ApiResult parse_api_result(const network::http::response& resp);
    std::string build_url(const std::string& api_path) const;

    std::unique_ptr<network::api::http_client> http_client_;
    std::string server_url_;
    std::string last_error_;
    bool connected_ = false;
};

} // namespace mycloud

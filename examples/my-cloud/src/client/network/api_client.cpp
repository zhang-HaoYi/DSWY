#include "api_client.h"
#include "message/api/message_api.h"
#include <nlohmann/json.hpp>
#include <sstream>

using json = nlohmann::json;

namespace mycloud {

ApiClient::ApiClient() = default;
ApiClient::~ApiClient() = default;

void ApiClient::reset_http_client() {
    network::api::http_client_config config;
    config.base_url = server_url_;
    config.connect_timeout_ms = 10000;
    config.read_timeout_ms = 30000;
    config.follow_redirects = true;
    config.max_redirects = 5;
    config.keep_alive = false;
    http_client_ = std::make_unique<network::api::http_client>(config);
}

bool ApiClient::initialize(const std::string& server_url) {
    server_url_ = server_url;
    while (!server_url_.empty() && server_url_.back() == '/') {
        server_url_.pop_back();
    }

    reset_http_client();
    connected_ = check_connection();
    if (connected_) {
        LOG_INFO("API客户端初始化成功: {}", server_url_);
    } else {
        LOG_ERROR("API客户端连接失败: {}", server_url_);
    }
    return connected_;
}

std::string ApiClient::build_url(const std::string& api_path) const {
    return server_url_ + api_path;
}

bool ApiClient::check_connection() {
    try {
        auto resp = http_client_->get(build_url("/api/files/"));
        connected_ = resp.is_success() || resp.status_code == 404;
        return connected_;
    } catch (const std::exception& e) {
        last_error_ = e.what();
        connected_ = false;
        return false;
    }
}

std::vector<FileMetadata> ApiClient::parse_file_list_json(const std::string& json_str) {
    std::vector<FileMetadata> files;
    try {
        auto j = json::parse(json_str);
        if (!j.is_array()) return files;

        for (const auto& item : j) {
            FileMetadata file;
            file.id = item.value("id", 0ULL);
            file.name = item.value("name", "");
            file.path = item.value("path", "");
            file.size = item.value("size", 0ULL);
            std::string type_str = item.value("type", "file");
            file.type = (type_str == "dir") ? FileType::DIRECTORY : FileType::FILE;
            file.modified_time = item.value("modified", 0ULL);
            file.created_time = item.value("created", 0ULL);
            if (file.created_time == 0) file.created_time = file.modified_time;
            file.parent_id = item.value("parent_id", 0ULL);
            file.hash = item.value("hash", "");
            files.push_back(file);
        }
    } catch (const json::exception& e) {
        LOG_ERROR("解析文件列表JSON失败: {}", e.what());
        last_error_ = e.what();
    }
    return files;
}

ApiResult ApiClient::parse_api_result(const network::http::response& resp) {
    ApiResult result;
    result.status_code = resp.status_code;
    result.success = resp.is_success();
    if (!resp.body.empty()) {
        try {
            auto j = json::parse(resp.body);
            if (j.contains("ok")) {
                result.success = j["ok"].get<bool>();
            }
            result.message = j.value("error", "");
        } catch (const json::exception&) {
            result.message = resp.body;
        }
    }
    if (result.success && result.message.empty()) {
        result.message = "操作成功";
    }
    return result;
}

std::vector<FileMetadata> ApiClient::list_files(const std::string& path) {
    if (!connected_) {
        last_error_ = "未连接到服务器";
        return {};
    }
    reset_http_client();
    try {
        auto resp = http_client_->get(build_url("/api/files" + path));
        if (resp.is_success()) {
            return parse_file_list_json(resp.body);
        }
        last_error_ = "HTTP " + std::to_string(resp.status_code);
    } catch (const std::exception& e) {
        LOG_ERROR("list_files: {}", e.what());
        last_error_ = e.what();
    }
    connected_ = false;
    return {};
}

std::future<std::vector<FileMetadata>> ApiClient::list_files_async(const std::string& path) {
    return std::async(std::launch::async, [this, path]() {
        return list_files(path);
    });
}

ApiResult ApiClient::upload_file(const std::string& path, const std::vector<uint8_t>& data,
                                  UploadProgressCallback progress) {
    if (!connected_) return {false, "未连接到服务器", 0};
    reset_http_client();
    try {
        std::string filename = path.substr(path.find_last_of('/') + 1);
        auto resp = http_client_->upload(
            build_url("/api/files" + path),
            filename,
            data.data(), data.size(),
            "file", {},
            progress
        );
        auto result = parse_api_result(resp);
        if (!result.success) last_error_ = result.message;
        return result;
    } catch (const std::exception& e) {
        last_error_ = e.what();
        return {false, e.what(), 0};
    }
}

ApiResult ApiClient::upload_file_from_path(const std::string& remote_path,
                                           const std::string& local_path,
                                           UploadProgressCallback progress) {
    if (!connected_) return {false, "未连接到服务器", 0};
    reset_http_client();
    try {
        auto resp = http_client_->upload(
            build_url("/api/files" + remote_path),
            local_path, "file", "", {}, progress
        );
        auto result = parse_api_result(resp);
        if (!result.success) last_error_ = result.message;
        return result;
    } catch (const std::exception& e) {
        last_error_ = e.what();
        return {false, e.what(), 0};
    }
}

std::future<ApiResult> ApiClient::upload_file_async(const std::string& path,
                                                    const std::vector<uint8_t>& data) {
    return std::async(std::launch::async, [this, path, data]() {
        return upload_file(path, data);
    });
}

std::optional<std::vector<uint8_t>> ApiClient::download_file(const std::string& path,
                                                             DownloadProgressCallback progress) {
    if (!connected_) {
        last_error_ = "未连接到服务器";
        return std::nullopt;
    }
    reset_http_client();
    try {
        auto resp = http_client_->get(build_url("/api/download" + path));
        if (resp.is_success()) {
            if (!resp.body_binary.empty()) {
                return resp.body_binary;
            }
            return std::vector<uint8_t>(resp.body.begin(), resp.body.end());
        }
        last_error_ = "HTTP " + std::to_string(resp.status_code);
    } catch (const std::exception& e) {
        last_error_ = e.what();
    }
    return std::nullopt;
}

ApiResult ApiClient::download_file_to_path(const std::string& remote_path,
                                           const std::string& local_path,
                                           DownloadProgressCallback progress) {
    if (!connected_) return {false, "未连接到服务器", 0};
    reset_http_client();
    try {
        auto result = http_client_->download(
            build_url("/api/download" + remote_path),
            local_path, 0, progress
        );
        return {result.success, result.success ? "下载成功" : "下载失败", result.response.status_code};
    } catch (const std::exception& e) {
        last_error_ = e.what();
        return {false, e.what(), 0};
    }
}

std::future<std::optional<std::vector<uint8_t>>> ApiClient::download_file_async(const std::string& path) {
    return std::async(std::launch::async, [this, path]() {
        return download_file(path);
    });
}

ApiResult ApiClient::delete_file(const std::string& path) {
    if (!connected_) return {false, "未连接到服务器", 0};
    reset_http_client();
    try {
        auto resp = http_client_->del(build_url("/api/files" + path));
        auto result = parse_api_result(resp);
        if (!result.success) last_error_ = result.message;
        return result;
    } catch (const std::exception& e) {
        last_error_ = e.what();
        return {false, e.what(), 0};
    }
}

std::future<ApiResult> ApiClient::delete_file_async(const std::string& path) {
    return std::async(std::launch::async, [this, path]() {
        return delete_file(path);
    });
}

ApiResult ApiClient::create_directory(const std::string& path) {
    if (!connected_) return {false, "未连接到服务器", 0};
    reset_http_client();
    try {
        auto resp = http_client_->post(build_url("/api/mkdir" + path), "", "application/json");
        auto result = parse_api_result(resp);
        if (!result.success) last_error_ = result.message;
        return result;
    } catch (const std::exception& e) {
        last_error_ = e.what();
        return {false, e.what(), 0};
    }
}

std::future<ApiResult> ApiClient::create_directory_async(const std::string& path) {
    return std::async(std::launch::async, [this, path]() {
        return create_directory(path);
    });
}

ApiResult ApiClient::move_file(const std::string& source, const std::string& dest) {
    if (!connected_) return {false, "未连接到服务器", 0};
    reset_http_client();
    try {
        json body;
        body["source"] = source;
        body["dest"] = dest;
        auto resp = http_client_->post(build_url("/api/move"), body.dump(), "application/json");
        auto result = parse_api_result(resp);
        if (!result.success) last_error_ = result.message;
        return result;
    } catch (const std::exception& e) {
        last_error_ = e.what();
        return {false, e.what(), 0};
    }
}

std::future<ApiResult> ApiClient::move_file_async(const std::string& source, const std::string& dest) {
    return std::async(std::launch::async, [this, source, dest]() {
        return move_file(source, dest);
    });
}

std::string ApiClient::get_server_url() const {
    return server_url_;
}

bool ApiClient::is_connected() const {
    return connected_;
}

std::string ApiClient::get_last_error() const {
    return last_error_;
}

} // namespace mycloud

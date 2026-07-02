#pragma once

#include <string>
#include <memory>
#include <atomic>
#include "server/storage/storage_manager.h"
#include "rhi/webui/protocol/http_server.h"

namespace mycloud {

class ApiServer {
public:
    ApiServer();
    ~ApiServer();

    bool initialize(StorageManager* storage, uint16_t port);
    void start();
    void stop();

    bool is_running() const;
    uint16_t get_port() const;

private:
    rhi::webui::http_response handle_request(const rhi::webui::http_request& req);
    rhi::webui::http_response handle_api_list(const std::string& path);
    rhi::webui::http_response handle_api_upload(const std::string& path, const std::string& body);
    rhi::webui::http_response handle_api_delete(const std::string& path);
    rhi::webui::http_response handle_api_mkdir(const std::string& path);
    rhi::webui::http_response handle_api_move(const std::string& source, const std::string& dest);
    rhi::webui::http_response handle_webui();
    std::string get_upload_path(const rhi::webui::http_request& req);

    StorageManager* storage_ = nullptr;
    uint16_t port_ = 8080;
    std::unique_ptr<rhi::webui::http_server> http_server_;
    std::atomic<bool> running_{false};
};

} // namespace mycloud
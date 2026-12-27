#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file webui_context.h
 * @brief WebUI 上下文
 * 
 * 顶层上下文，管理设备和服务器的生命周期。
 */

#include "webui_device.h"
#include "../protocol/http_server.h"
#include "../protocol/websocket_server.h"
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

class webui_context {
public:
    webui_context();
    ~webui_context();
    
    // 禁止拷贝
    webui_context(const webui_context&) = delete;
    webui_context& operator=(const webui_context&) = delete;
    
    bool initialize();
    void shutdown();
    
    webui_device* get_device() { return device_.get(); }
    bool is_valid() const { return initialized_; }
    
    // 服务器管理
    bool start_servers(uint16_t http_port = 8080, uint16_t ws_port = 8081);
    void stop_servers();
    
    // 客户端管理
    size_t get_client_count() const;
    void broadcast(const std::string& message);
    void send_to(uint32_t client_id, const std::string& message);
    
private:
    bool initialized_ = false;
    std::unique_ptr<webui_device> device_;
    std::unique_ptr<http_server> http_server_;
    std::unique_ptr<websocket_server> ws_server_;
};

// ==================== 实现 ====================

inline webui_context::webui_context() {
}

inline webui_context::~webui_context() {
    shutdown();
}

inline bool webui_context::initialize() {
    if (initialized_) return true;
    
    device_ = std::make_unique<webui_device>();
    initialized_ = true;
    return true;
}

inline void webui_context::shutdown() {
    if (!initialized_) return;
    
    stop_servers();
    device_.reset();
    initialized_ = false;
}

inline bool webui_context::start_servers(uint16_t http_port, uint16_t ws_port) {
    if (!initialized_) return false;
    
    http_server_ = std::make_unique<http_server>(http_port);
    ws_server_ = std::make_unique<websocket_server>(ws_port);
    
    http_server_->start();
    ws_server_->start();
    
    return true;
}

inline void webui_context::stop_servers() {
    if (http_server_) {
        http_server_->stop();
        http_server_.reset();
    }
    if (ws_server_) {
        ws_server_->stop();
        ws_server_.reset();
    }
}

inline size_t webui_context::get_client_count() const {
    return ws_server_ ? ws_server_->get_client_count() : 0;
}

inline void webui_context::broadcast(const std::string& message) {
    if (ws_server_) {
        ws_server_->broadcast_text(message);
    }
}

inline void webui_context::send_to(uint32_t client_id, const std::string& message) {
    if (ws_server_) {
        ws_server_->send_text(client_id, message);
    }
}

} // namespace webui
} // namespace rhi

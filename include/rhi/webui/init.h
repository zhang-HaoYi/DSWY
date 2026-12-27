#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "websocket_server.h"
#include "http_server.h"
#include "web_rhi_bridge.h"
#include "webui_context.h"
#include "webui_resources.h"
#include "../../message/print.hpp"
#include <memory>
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

static std::unique_ptr<webui_context> global_context;
static std::mutex context_mutex;

inline bool initialize() {
    std::lock_guard<std::mutex> lock(context_mutex);
    
    if (global_context) {
        print(MES::_war, "<WebUI> WebUI后端已初始化");
        return true;
    }
    
    global_context = std::make_unique<webui_context>();
    if (!global_context->initialize()) {
        global_context.reset();
        print(MES::_err, "<WebUI> WebUI后端初始化失败");
        return false;
    }
    
    print(MES::_inf, "<WebUI> WebUI后端初始化成功");
    return true;
}

inline void shutdown() {
    std::lock_guard<std::mutex> lock(context_mutex);
    
    if (global_context) {
        global_context->shutdown();
        global_context.reset();
        print(MES::_inf, "<WebUI> WebUI后端已关闭");
    }
}

inline bool is_initialized() {
    std::lock_guard<std::mutex> lock(context_mutex);
    return global_context != nullptr;
}

inline webui_context* get_context() {
    std::lock_guard<std::mutex> lock(context_mutex);
    return global_context.get();
}

inline bool start_servers(uint16_t http_port = 8080, uint16_t websocket_port = 8081) {
    auto ctx = get_context();
    if (!ctx) {
        print(MES::_err, "<WebUI> WebUI后端未初始化");
        return false;
    }
    return ctx->start_servers(http_port, websocket_port);
}

inline void stop_servers() {
    auto ctx = get_context();
    if (ctx) {
        ctx->stop_servers();
    }
}

inline void set_static_directory(const std::string& directory) {
    auto ctx = get_context();
    if (ctx) {
        ctx->set_static_directory(directory);
    }
}

inline void broadcast_command(const json& command) {
    auto ctx = get_context();
    if (ctx) {
        ctx->broadcast_command(command);
    }
}

inline void send_command(int client_id, const json& command) {
    auto ctx = get_context();
    if (ctx) {
        ctx->send_command(client_id, command);
    }
}

inline size_t get_client_count() {
    auto ctx = get_context();
    return ctx ? ctx->get_client_count() : 0;
}

inline std::vector<int> get_connected_clients() {
    auto ctx = get_context();
    return ctx ? ctx->get_connected_clients() : std::vector<int>();
}

inline void set_on_client_connected(std::function<void(int)> callback) {
    auto ctx = get_context();
    if (ctx) {
        ctx->set_on_client_connected(std::move(callback));
    }
}

inline void set_on_client_disconnected(std::function<void(int)> callback) {
    auto ctx = get_context();
    if (ctx) {
        ctx->set_on_client_disconnected(std::move(callback));
    }
}

inline void set_on_message(std::function<void(int, const std::string&)> callback) {
    auto ctx = get_context();
    if (ctx) {
        ctx->set_on_message(std::move(callback));
    }
}

struct WebUIConfig {
    uint16_t http_port = 8080;
    uint16_t websocket_port = 8081;
    std::string static_directory = "res/webui";
    bool auto_open_browser = true;
    int canvas_width = 800;
    int canvas_height = 600;
};

class WebUIManager {
public:
    static WebUIManager& instance() {
        static WebUIManager mgr;
        return mgr;
    }

    bool initialize(const WebUIConfig& config = WebUIConfig()) {
        config_ = config;
        
        if (!webui::initialize()) {
            return false;
        }
        
        auto ctx = get_context();
        if (!ctx) {
            return false;
        }
        
        ctx->set_static_directory(config_.static_directory);
        
        if (!ctx->start_servers(config_.http_port, config_.websocket_port)) {
            return false;
        }
        
        initialized_ = true;
        
        print(MES::_inf, "<WebUIManager> WebUI管理器初始化成功");
        print(MES::_inf, "  访问地址: http://localhost:" + std::to_string(config_.http_port));
        
        return true;
    }

    void shutdown() {
        if (!initialized_) return;
        
        stop_servers();
        webui::shutdown();
        
        initialized_ = false;
        print(MES::_inf, "<WebUIManager> WebUI管理器已关闭");
    }

    bool is_initialized() const {
        return initialized_;
    }

    const WebUIConfig& get_config() const {
        return config_;
    }

    webui_context* get_context() {
        return webui::get_context();
    }

    void broadcast(const json& command) {
        webui::broadcast_command(command);
    }

    void send(int client_id, const json& command) {
        webui::send_command(client_id, command);
    }

    size_t client_count() const {
        return webui::get_client_count();
    }

private:
    WebUIManager() : initialized_(false) {}
    ~WebUIManager() {
        shutdown();
    }

    WebUIManager(const WebUIManager&) = delete;
    WebUIManager& operator=(const WebUIManager&) = delete;

    bool initialized_;
    WebUIConfig config_;
};

inline bool initialize_with_config(const WebUIConfig& config = WebUIConfig()) {
    return WebUIManager::instance().initialize(config);
}

inline void shutdown_manager() {
    WebUIManager::instance().shutdown();
}

inline WebUIManager& get_manager() {
    return WebUIManager::instance();
}

}
}

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../../config.hpp"
#include "../context.h"
#include "../device.h"
#include "websocket_server.h"
#include "http_server.h"
#include "web_rhi_bridge.h"
#include "webui_resources.h"
#include "../../message/print.hpp"
#include <cstring>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <queue>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

class webui_device;

class DSWY_API webui_context : public context {
public:
    webui_context();
    ~webui_context() override;

    bool initialize() override;
    void shutdown() override;

    std::unique_ptr<device> get_device() override;

    backend_type get_backend_type() const override {
        return backend_type::webui;
    }

    bool is_valid() const override {
        return initialized_ && device_ != nullptr;
    }

    bool start_servers(uint16_t http_port = 8080, uint16_t websocket_port = 8081);
    void stop_servers();

    void set_static_directory(const std::string& directory);

    WebSocketServer* get_websocket_server() {
        return websocket_server_.get();
    }

    HttpServer* get_http_server() {
        return http_server_.get();
    }

    WebRHIBridge* get_bridge() {
        return bridge_.get();
    }

    void broadcast_command(const json& command);
    void send_command(int client_id, const json& command);

    void set_on_client_connected(std::function<void(int)> callback);
    void set_on_client_disconnected(std::function<void(int)> callback);
    void set_on_message(std::function<void(int, const std::string&)> callback);

    size_t get_client_count() const;
    std::vector<int> get_connected_clients() const;

private:
    void handle_websocket_message(int client_id, const std::string& message);
    void handle_websocket_binary(int client_id, const std::vector<uint8_t>& data);

    std::atomic<bool> initialized_;
    std::unique_ptr<WebSocketServer> websocket_server_;
    std::unique_ptr<HttpServer> http_server_;
    std::unique_ptr<WebRHIBridge> bridge_;
    std::unique_ptr<webui_device> device_;
    std::string static_directory_;

    std::function<void(int)> on_client_connected_;
    std::function<void(int)> on_client_disconnected_;
    std::function<void(int, const std::string&)> on_message_;

    mutable std::mutex mutex_;
};

class DSWY_API webui_device : public device {
public:
    explicit webui_device(webui_context* context);
    ~webui_device() override;

    std::unique_ptr<buffer> create_buffer(
        size_t size,
        buffer_type type,
        buffer_usage usage,
        memory_property properties
    ) override;

    std::unique_ptr<texture> create_texture(
        texture_type type,
        texture_format format,
        extents3d extents,
        uint32_t mip_levels,
        uint32_t array_layers,
        texture_usage usage
    ) override;

    std::unique_ptr<sampler> create_sampler(
        filter_mode mag_filter,
        filter_mode min_filter,
        address_mode address_u,
        address_mode address_v,
        address_mode address_w,
        compare_op compare_op = compare_op::never
    ) override;

    std::unique_ptr<shader> create_shader(
        const std::string& shader_code,
        const std::string& entry_point
    ) override;

    std::unique_ptr<pipeline_layout> create_pipeline_layout() override;

    std::unique_ptr<graphics_pipeline> create_graphics_pipeline(
        const graphics_pipeline_create_info& create_info,
        shader* vertex_shader,
        shader* fragment_shader,
        pipeline_layout* layout,
        render_pass* render_pass
    ) override;

    std::unique_ptr<compute_pipeline> create_compute_pipeline(
        shader* compute_shader,
        pipeline_layout* layout
    ) override;

    std::unique_ptr<command_pool> create_command_pool() override;

    std::unique_ptr<descriptor_pool> create_descriptor_pool(
        const descriptor_pool_create_info& create_info
    ) override;

    std::unique_ptr<fence> create_fence(bool signaled = false) override;
    std::unique_ptr<semaphore> create_semaphore() override;

    std::unique_ptr<swapchain> create_swapchain(
        void* window_handle,
        extents2d extents
    ) override;

    std::unique_ptr<render_pass> create_render_pass(
        const render_pass_create_info& create_info
    ) override;

    std::unique_ptr<framebuffer> create_framebuffer(
        render_pass* render_pass,
        extents2d extents
    ) override;

    backend_type get_backend_type() const override {
        return backend_type::webui;
    }

    bool supports_feature(const std::string& feature) const override;
    device_info get_device_info() const override;
    bool supports_texture_format(texture_format format) const override;

    std::unique_ptr<buffer> create_staging_buffer(
        size_t size,
        buffer_type type = buffer_type::storage,
        staging_direction direction = staging_direction::bidirectional
    ) override;
    bool upload_buffer_to_gpu(buffer* staging, const void* data, size_t size) override;
    bool download_buffer_from_gpu(buffer* staging, void* out_data, size_t size) override;

    WebRHIBridge* get_bridge() {
        return bridge_;
    }

private:
    webui_context* context_;
    WebRHIBridge* bridge_;
};

inline webui_context::webui_context()
    : initialized_(false) {
    print(MES::_log, "<WebUI_Context> WebUI上下文创建");
}

inline webui_context::~webui_context() {
    shutdown();
}

inline bool webui_context::initialize() {
    if (initialized_) {
        print(MES::_war, "<WebUI_Context> WebUI上下文已初始化");
        return true;
    }

    bridge_ = std::make_unique<WebRHIBridge>();
    
    bridge_->set_command_callback([this](const json& command) {
        broadcast_command(command);
    });

    device_ = std::make_unique<webui_device>(this);

    initialized_ = true;
    print(MES::_inf, "<WebUI_Context> WebUI上下文初始化成功");
    return true;
}

inline void webui_context::shutdown() {
    if (!initialized_) return;

    stop_servers();

    device_.reset();
    bridge_.reset();

    initialized_ = false;
    print(MES::_inf, "<WebUI_Context> WebUI上下文已关闭");
}

inline std::unique_ptr<device> webui_context::get_device() {
    if (!initialized_ || !device_) {
        return nullptr;
    }
    return std::unique_ptr<device>(new webui_device(this));
}

inline bool webui_context::start_servers(uint16_t http_port, uint16_t websocket_port) {
    if (!initialized_) {
        print(MES::_err, "<WebUI_Context> 上下文未初始化");
        return false;
    }

    http_server_ = std::make_unique<HttpServer>(http_port);
    websocket_server_ = std::make_unique<WebSocketServer>(websocket_port);

    // 设置静态文件目录
    if (!static_directory_.empty()) {
        http_server_->set_static_directory(static_directory_);
        print(MES::_log, "<WebUI_Context> 静态文件目录: " + static_directory_);
    }

    websocket_server_->set_message_callback([this](int client_id, const std::string& message) {
        handle_websocket_message(client_id, message);
    });

    websocket_server_->set_binary_callback([this](int client_id, const std::vector<uint8_t>& data) {
        handle_websocket_binary(client_id, data);
    });

    websocket_server_->set_connection_callback([this](int client_id) {
        print(MES::_inf, "<WebUI_Context> 客户端连接: " + std::to_string(client_id));
        if (on_client_connected_) {
            on_client_connected_(client_id);
        }
    });

    websocket_server_->set_disconnection_callback([this](int client_id) {
        print(MES::_inf, "<WebUI_Context> 客户端断开: " + std::to_string(client_id));
        if (on_client_disconnected_) {
            on_client_disconnected_(client_id);
        }
    });

    if (!http_server_->start()) {
        print(MES::_err, "<WebUI_Context> HTTP服务器启动失败");
        return false;
    }

    if (!websocket_server_->start()) {
        print(MES::_err, "<WebUI_Context> WebSocket服务器启动失败");
        http_server_->stop();
        return false;
    }

    print(MES::_inf, "<WebUI_Context> 服务器启动成功");
    print(MES::_inf, "  HTTP: http://localhost:" + std::to_string(http_port));
    print(MES::_inf, "  WebSocket: ws://localhost:" + std::to_string(websocket_port));
    return true;
}

inline void webui_context::stop_servers() {
    if (websocket_server_) {
        websocket_server_->stop();
        websocket_server_.reset();
    }

    if (http_server_) {
        http_server_->stop();
        http_server_.reset();
    }

    print(MES::_inf, "<WebUI_Context> 服务器已停止");
}

inline void webui_context::set_static_directory(const std::string& directory) {
    static_directory_ = directory;
    if (http_server_) {
        http_server_->set_static_directory(directory);
    }
}

inline void webui_context::broadcast_command(const json& command) {
    if (websocket_server_) {
        std::string message = command.dump();
        websocket_server_->broadcast_text(message);
    }
}

inline void webui_context::send_command(int client_id, const json& command) {
    if (websocket_server_) {
        std::string message = command.dump();
        websocket_server_->send_text(client_id, message);
    }
}

inline void webui_context::set_on_client_connected(std::function<void(int)> callback) {
    on_client_connected_ = std::move(callback);
}

inline void webui_context::set_on_client_disconnected(std::function<void(int)> callback) {
    on_client_disconnected_ = std::move(callback);
}

inline void webui_context::set_on_message(std::function<void(int, const std::string&)> callback) {
    on_message_ = std::move(callback);
}

inline size_t webui_context::get_client_count() const {
    return websocket_server_ ? websocket_server_->get_client_count() : 0;
}

inline std::vector<int> webui_context::get_connected_clients() const {
    return websocket_server_ ? websocket_server_->get_connected_clients() : std::vector<int>();
}

inline void webui_context::handle_websocket_message(int client_id, const std::string& message) {
    print(MES::_log, "<WebUI_Context> 收到消息 [客户端 " + std::to_string(client_id) + "]: " + message);
    
    if (on_message_) {
        on_message_(client_id, message);
    }
}

inline void webui_context::handle_websocket_binary(int client_id, const std::vector<uint8_t>& data) {
    print(MES::_log, "<WebUI_Context> 收到二进制数据 [客户端 " + std::to_string(client_id) + "]: " + std::to_string(data.size()) + " bytes");
}

inline webui_device::webui_device(webui_context* context)
    : context_(context)
    , bridge_(context ? context->get_bridge() : nullptr) {
    print(MES::_log, "<WebUI_Device> WebUI设备创建");
}

inline webui_device::~webui_device() {
    print(MES::_log, "<WebUI_Device> WebUI设备销毁");
}

inline std::unique_ptr<buffer> webui_device::create_buffer(
    size_t size,
    buffer_type type,
    buffer_usage usage,
    [[maybe_unused]] memory_property properties
) {
    if (!bridge_) {
        throw rhi_error("WebUI设备未初始化");
    }
    
    uint32_t buffer_id = bridge_->generate_resource_id();
    std::string target = "ARRAY_BUFFER";
    
    if (type == buffer_type::index) {
        target = "ELEMENT_ARRAY_BUFFER";
    } else if (type == buffer_type::uniform) {
        target = "UNIFORM_BUFFER";
    }
    
    std::string usage_str = "STATIC_DRAW";
    if (usage == buffer_usage::transfer_dst || usage == buffer_usage::transfer_src) {
        usage_str = "DYNAMIC_DRAW";
    }
    
    auto cmd = bridge_->create_buffer_command(buffer_id, target, size, usage_str);
    bridge_->send_command(cmd);
    
    bridge_->register_resource(buffer_id, "buffer", {
        {"size", size},
        {"type", static_cast<int>(type)},
        {"target", target}
    });
    
    return std::make_unique<webui_buffer>(buffer_id, size, type, bridge_);
}

inline std::unique_ptr<texture> webui_device::create_texture(
    texture_type type,
    texture_format format,
    extents3d extents,
    uint32_t mip_levels,
    uint32_t array_layers,
    [[maybe_unused]] texture_usage usage
) {
    if (!bridge_) {
        throw rhi_error("WebUI设备未初始化");
    }
    
    uint32_t texture_id = bridge_->generate_resource_id();
    std::string target = "TEXTURE_2D";
    
    if (type == texture_type::texture_3d) {
        target = "TEXTURE_3D";
    } else if (type == texture_type::texture_cube) {
        target = "TEXTURE_CUBE_MAP";
    }
    
    std::string format_str = bridge_->rhi_to_webgl_texture_format(format);
    
    auto cmd = bridge_->create_texture_command(texture_id, target, extents.width, extents.height, format_str, format_str, "UNSIGNED_BYTE");
    bridge_->send_command(cmd);
    
    bridge_->register_resource(texture_id, "texture", {
        {"type", static_cast<int>(type)},
        {"format", static_cast<int>(format)},
        {"width", extents.width},
        {"height", extents.height}
    });
    
    return std::make_unique<webui_texture>(texture_id, type, format, extents, mip_levels, array_layers, bridge_);
}

inline std::unique_ptr<sampler> webui_device::create_sampler(
    filter_mode mag_filter,
    filter_mode min_filter,
    address_mode address_u,
    address_mode address_v,
    address_mode address_w,
    compare_op compare_op
) {
    return std::make_unique<webui_sampler>(mag_filter, min_filter, address_u, address_v, address_w, compare_op);
}

inline std::unique_ptr<shader> webui_device::create_shader(
    const std::string& shader_code,
    const std::string& entry_point
) {
    if (!bridge_) {
        throw rhi_error("WebUI设备未初始化");
    }
    
    uint32_t shader_id = bridge_->generate_resource_id();
    
    bridge_->register_resource(shader_id, "shader", {
        {"entry_point", entry_point}
    });
    
    return std::make_unique<webui_shader>(shader_id, shader_code, entry_point, bridge_);
}

inline std::unique_ptr<pipeline_layout> webui_device::create_pipeline_layout() {
    return std::make_unique<webui_pipeline_layout>();
}

inline std::unique_ptr<graphics_pipeline> webui_device::create_graphics_pipeline(
    [[maybe_unused]] const graphics_pipeline_create_info& create_info,
    [[maybe_unused]] shader* vertex_shader,
    [[maybe_unused]] shader* fragment_shader,
    [[maybe_unused]] pipeline_layout* layout,
    [[maybe_unused]] render_pass* render_pass
) {
    if (!bridge_) {
        throw rhi_error("WebUI设备未初始化");
    }
    
    uint32_t pipeline_id = bridge_->generate_resource_id();
    
    bridge_->register_resource(pipeline_id, "graphics_pipeline", {});
    
    return std::make_unique<webui_graphics_pipeline>(pipeline_id, bridge_);
}

inline std::unique_ptr<compute_pipeline> webui_device::create_compute_pipeline(
    [[maybe_unused]] shader* compute_shader,
    [[maybe_unused]] pipeline_layout* layout
) {
    if (!bridge_) {
        throw rhi_error("WebUI设备未初始化");
    }
    
    uint32_t pipeline_id = bridge_->generate_resource_id();
    
    bridge_->register_resource(pipeline_id, "compute_pipeline", {});
    
    return std::make_unique<webui_compute_pipeline>(pipeline_id, bridge_);
}

inline std::unique_ptr<command_pool> webui_device::create_command_pool() {
    return std::make_unique<webui_command_pool>(bridge_);
}

inline std::unique_ptr<fence> webui_device::create_fence(bool signaled) {
    return std::make_unique<webui_fence>(signaled);
}

inline std::unique_ptr<semaphore> webui_device::create_semaphore() {
    return std::make_unique<webui_semaphore>();
}

inline std::unique_ptr<swapchain> webui_device::create_swapchain(
    [[maybe_unused]] void* window_handle,
    extents2d extents
) {
    return std::make_unique<webui_swapchain>(extents, bridge_);
}

inline std::unique_ptr<render_pass> webui_device::create_render_pass(
    [[maybe_unused]] const render_pass_create_info& create_info
) {
    return std::make_unique<webui_render_pass>();
}

inline std::unique_ptr<framebuffer> webui_device::create_framebuffer(
    [[maybe_unused]] render_pass* render_pass,
    extents2d extents
) {
    return std::make_unique<webui_framebuffer>(extents);
}

inline std::unique_ptr<descriptor_pool> webui_device::create_descriptor_pool(
    [[maybe_unused]] const descriptor_pool_create_info& create_info
) {
    // webui 后端无描述符池概念：规范空桩，返回空句柄
    return nullptr;
}

inline device_info webui_device::get_device_info() const {
    device_info info;
    info.backend = backend_type::webui;
    info.device_name = "WebUI (WebGL2 bridge)";
    return info;
}

inline bool webui_device::supports_texture_format(texture_format format) const {
    switch (format) {
        case texture_format::r8g8b8a8_unorm:
        case texture_format::r8g8b8a8_srgb:
        case texture_format::b8g8r8a8_unorm:
        case texture_format::b8g8r8a8_srgb:
            return true;
        default:
            return false;
    }
}

inline std::unique_ptr<buffer> webui_device::create_staging_buffer(
    size_t size,
    buffer_type type,
    [[maybe_unused]] staging_direction direction
) {
    if (!bridge_) return nullptr;
    const uint32_t buffer_id = bridge_->generate_resource_id();
    return std::make_unique<webui_buffer>(buffer_id, size, type, bridge_);
}

inline bool webui_device::upload_buffer_to_gpu(buffer* staging, const void* data, size_t size) {
    if (!staging || !data) return false;
    auto* buf = dynamic_cast<webui_buffer*>(staging);
    if (!buf || size > buf->get_size()) return false;
    void* mapped = buf->map();
    if (!mapped) return false;
    std::memcpy(mapped, data, size);
    buf->unmap();
    return true;
}

inline bool webui_device::download_buffer_from_gpu(buffer* staging, void* out_data, size_t size) {
    if (!staging || !out_data) return false;
    auto* buf = dynamic_cast<webui_buffer*>(staging);
    if (!buf || size > buf->get_size()) return false;
    return buf->readback_data(out_data, size, 0);
}

inline bool webui_device::supports_feature(const std::string& feature) const {
    static const std::vector<std::string> supported_features = {
        "webgl2",
        "instancing",
        "multiple_render_targets",
        "uniform_buffers"
    };
    
    return std::find(supported_features.begin(), supported_features.end(), feature) != supported_features.end();
}

}
}

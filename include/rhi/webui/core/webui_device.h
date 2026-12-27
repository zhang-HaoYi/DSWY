#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file webui_device.h
 * @brief WebUI 设备实现
 * 
 * 实现 WebGL 设备，管理资源创建和命令队列。
 */

#include "webui_types.h"
#include "resource_manager.h"
#include "../bridge/command_bridge.h"
#include "../bridge/command_queue.h"
#include "../resources/webui_buffer.h"
#include "../resources/webui_texture.h"
#include <memory>
#include <unordered_map>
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

class webui_device {
public:
    webui_device();
    ~webui_device();
    
    // 禁止拷贝
    webui_device(const webui_device&) = delete;
    webui_device& operator=(const webui_device&) = delete;
    
    // 资源创建
    buffer_handle create_buffer(size_t size, const std::string& target, const std::string& usage);
    texture_handle create_texture(int width, int height, const std::string& format);
    shader_handle create_shader(const std::string& type);
    pipeline_handle create_program();
    command_buffer_handle create_command_buffer();
    
    // 资源销毁
    void destroy_buffer(buffer_handle handle);
    void destroy_texture(texture_handle handle);
    void destroy_shader(shader_handle handle);
    void destroy_program(pipeline_handle handle);
    void destroy_command_buffer(command_buffer_handle handle);
    
    // 资源查询
    webui_buffer* get_buffer(buffer_handle handle);
    webui_texture* get_texture(texture_handle handle);
    size_t get_resource_count() const;
    
    // 命令队列
    command_queue& get_command_queue() { return cmd_queue_; }
    void flush_commands();
    
private:
    resource_manager resources_;
    command_bridge bridge_;
    command_queue cmd_queue_;
    
    std::unordered_map<uint32_t, std::unique_ptr<webui_buffer>> buffers_;
    std::unordered_map<uint32_t, std::unique_ptr<webui_texture>> textures_;
    uint32_t next_id_{1};
};

// ==================== 实现 ====================

inline webui_device::webui_device() {
}

inline webui_device::~webui_device() {
}

inline buffer_handle webui_device::create_buffer(size_t size, const std::string& target, const std::string& usage) {
    uint32_t id = resources_.register_resource(resource_type::buffer);
    buffers_[id] = std::make_unique<webui_buffer>(id, size, target, usage);
    return buffer_handle(id);
}

inline texture_handle webui_device::create_texture(int width, int height, const std::string& format) {
    uint32_t id = resources_.register_resource(resource_type::texture);
    textures_[id] = std::make_unique<webui_texture>(id, width, height, format);
    return texture_handle(id);
}

inline shader_handle webui_device::create_shader(const std::string& type) {
    uint32_t id = resources_.register_resource(resource_type::shader);
    return shader_handle(id);
}

inline pipeline_handle webui_device::create_program() {
    uint32_t id = resources_.register_resource(resource_type::program);
    return pipeline_handle(id);
}

inline command_buffer_handle webui_device::create_command_buffer() {
    uint32_t id = resources_.register_resource(resource_type::command_buffer);
    return command_buffer_handle(id);
}

inline void webui_device::destroy_buffer(buffer_handle handle) {
    if (handle.is_valid()) {
        buffers_.erase(handle.id());
        resources_.unregister_resource(handle.id());
    }
}

inline void webui_device::destroy_texture(texture_handle handle) {
    if (handle.is_valid()) {
        textures_.erase(handle.id());
        resources_.unregister_resource(handle.id());
    }
}

inline void webui_device::destroy_shader(shader_handle handle) {
    if (handle.is_valid()) {
        resources_.unregister_resource(handle.id());
    }
}

inline void webui_device::destroy_program(pipeline_handle handle) {
    if (handle.is_valid()) {
        resources_.unregister_resource(handle.id());
    }
}

inline void webui_device::destroy_command_buffer(command_buffer_handle handle) {
    if (handle.is_valid()) {
        resources_.unregister_resource(handle.id());
    }
}

inline webui_buffer* webui_device::get_buffer(buffer_handle handle) {
    auto it = buffers_.find(handle.id());
    return (it != buffers_.end()) ? it->second.get() : nullptr;
}

inline webui_texture* webui_device::get_texture(texture_handle handle) {
    auto it = textures_.find(handle.id());
    return (it != textures_.end()) ? it->second.get() : nullptr;
}

inline size_t webui_device::get_resource_count() const {
    return resources_.get_resource_count();
}

inline void webui_device::flush_commands() {
    auto cmds = cmd_queue_.flush();
    // 命令将通过 WebSocket 发送到前端
}

} // namespace webui
} // namespace rhi

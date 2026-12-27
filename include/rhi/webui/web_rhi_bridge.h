#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../types.h"
#include "../../config.hpp"
#include "../../message/print.hpp"
#include <nlohmann/json.hpp>
#include <vector>
#include <string>
#include <map>
#include <memory>
#include <functional>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

using json = nlohmann::json;

enum class WebRHICommand : uint32_t {
    None = 0,
    Initialize,
    CreateBuffer,
    CreateTexture,
    CreateShader,
    CreatePipeline,
    CreateVertexArray,
    DeleteBuffer,
    DeleteTexture,
    DeleteShader,
    DeletePipeline,
    DeleteVertexArray,
    BindBuffer,
    BindTexture,
    BindPipeline,
    BindVertexArray,
    BufferData,
    BufferSubData,
    TexImage2D,
    TexSubImage2D,
    Uniform1f,
    Uniform2f,
    Uniform3f,
    Uniform4f,
    Uniform1i,
    Uniform2i,
    Uniform3i,
    Uniform4i,
    UniformMatrix3fv,
    UniformMatrix4fv,
    Viewport,
    ClearColor,
    Clear,
    DrawArrays,
    DrawElements,
    DrawArraysInstanced,
    DrawElementsInstanced,
    Enable,
    Disable,
    BlendFunc,
    DepthFunc,
    CullFace,
    FrontFace,
    PolygonMode,
    ReadPixels,
    GetError,
    Finish
};

struct WebRHIResource {
    uint32_t id;
    std::string type;
    json properties;
};

class DSWY_API WebRHIBridge {
public:
    using CommandCallback = std::function<void(const json& command)>;

    WebRHIBridge();
    ~WebRHIBridge();

    void set_command_callback(CommandCallback callback);

    json create_initialize_command(int width, int height);
    json create_buffer_command(uint32_t buffer_id, const std::string& target, size_t size, const std::string& usage);
    json create_texture_command(uint32_t texture_id, const std::string& target, int width, int height, const std::string& format, const std::string& internal_format, const std::string& type);
    json create_shader_command(uint32_t shader_id, const std::string& type, const std::string& source);
    json create_program_command(uint32_t program_id, uint32_t vertex_shader_id, uint32_t fragment_shader_id);
    json create_vertex_array_command(uint32_t vao_id);
    json create_vertex_attribute_command(uint32_t vao_id, uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset);

    json bind_buffer_command(uint32_t buffer_id, const std::string& target);
    json bind_texture_command(uint32_t texture_id, const std::string& target);
    json bind_vertex_array_command(uint32_t vao_id);
    json use_program_command(uint32_t program_id);

    json buffer_data_command(uint32_t buffer_id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage);
    json buffer_sub_data_command(uint32_t buffer_id, const std::string& target, int offset, const std::vector<uint8_t>& data);
    json tex_image_2d_command(uint32_t texture_id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data);
    json tex_sub_image_2d_command(uint32_t texture_id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data);

    json uniform_command(uint32_t program_id, const std::string& name, const json& value);
    json uniform_matrix_command(uint32_t program_id, const std::string& name, const std::vector<float>& matrix, bool transpose = false);

    json viewport_command(int x, int y, int width, int height);
    json clear_color_command(float r, float g, float b, float a);
    json clear_command(const std::string& mask);
    json draw_arrays_command(const std::string& mode, int first, int count);
    json draw_elements_command(const std::string& mode, int count, const std::string& type, int offset);
    json draw_arrays_instanced_command(const std::string& mode, int first, int count, int instance_count);
    json draw_elements_instanced_command(const std::string& mode, int count, const std::string& type, int offset, int instance_count);

    json enable_command(const std::string& capability);
    json disable_command(const std::string& capability);
    json blend_func_command(const std::string& sfactor, const std::string& dfactor);
    json depth_func_command(const std::string& func);
    json cull_face_command(const std::string& mode);
    json front_face_command(const std::string& mode);
    json polygon_mode_command(const std::string& face, const std::string& mode);

    json read_pixels_command(int x, int y, int width, int height, const std::string& format, const std::string& type);
    json finish_command();

    void send_command(const json& command);

    uint32_t generate_resource_id();
    void register_resource(uint32_t id, const std::string& type, const json& properties = json());
    void unregister_resource(uint32_t id);
    WebRHIResource get_resource(uint32_t id) const;

    std::string rhi_to_webgl_primitive_topology(primitive_topology topology);
    std::string rhi_to_webgl_blend_factor(blend_factor factor);
    std::string rhi_to_webgl_blend_op(blend_op op);
    std::string rhi_to_webgl_compare_op(compare_op op);
    std::string rhi_to_webgl_cull_mode(cull_mode mode);
    std::string rhi_to_webgl_front_face(front_face face);
    std::string rhi_to_webgl_polygon_mode(polygon_mode mode);
    std::string rhi_to_webgl_texture_format(texture_format format);
    std::string rhi_to_webgl_vertex_format(vertex_format format);

private:
    CommandCallback command_callback_;
    std::map<uint32_t, WebRHIResource> resources_;
    uint32_t next_resource_id_;
    mutable std::mutex resources_mutex_;
};

inline WebRHIBridge::WebRHIBridge()
    : next_resource_id_(1) {
    print(MES::_log, "<WebRHIBridge> WebRHI桥接层创建");
}

inline WebRHIBridge::~WebRHIBridge() {
    print(MES::_log, "<WebRHIBridge> WebRHI桥接层销毁");
}

inline void WebRHIBridge::set_command_callback(CommandCallback callback) {
    command_callback_ = std::move(callback);
}

inline json WebRHIBridge::uniform_matrix_command(uint32_t program_id, const std::string& name, const std::vector<float>& matrix, bool transpose) {
    json cmd;
    cmd["command"] = "uniformMatrix";
    cmd["program"] = program_id;
    cmd["name"] = name;
    cmd["matrix"] = matrix;
    cmd["transpose"] = transpose;
    return cmd;
}

inline void WebRHIBridge::send_command(const json& command) {
    if (command_callback_) {
        command_callback_(command);
    }
}

inline uint32_t WebRHIBridge::generate_resource_id() {
    return next_resource_id_++;
}

inline void WebRHIBridge::register_resource(uint32_t id, const std::string& type, const json& properties) {
    std::lock_guard<std::mutex> lock(resources_mutex_);
    WebRHIResource resource;
    resource.id = id;
    resource.type = type;
    resource.properties = properties;
    resources_[id] = resource;
    print(MES::_log, "<WebRHIBridge> 注册资源: " + std::to_string(id) + " (" + type + ")");
}

inline void WebRHIBridge::unregister_resource(uint32_t id) {
    std::lock_guard<std::mutex> lock(resources_mutex_);
    auto it = resources_.find(id);
    if (it != resources_.end()) {
        print(MES::_log, "<WebRHIBridge> 注销资源: " + std::to_string(id) + " (" + it->second.type + ")");
        resources_.erase(it);
    }
}

inline WebRHIResource WebRHIBridge::get_resource(uint32_t id) const {
    std::lock_guard<std::mutex> lock(resources_mutex_);
    auto it = resources_.find(id);
    if (it != resources_.end()) {
        return it->second;
    }
    return WebRHIResource{};
}

}
}

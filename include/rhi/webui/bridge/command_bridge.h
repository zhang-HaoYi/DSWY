#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file command_bridge.h
 * @brief 命令桥接层
 * 
 * 将 C++ RHI 命令翻译为 WebGL JSON 命令。
 */

#include "../core/webui_types.h"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include <cstdint>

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

class command_bridge {
public:
    // 缓冲区命令
    inline json translate_buffer_create(uint32_t id, size_t size, const std::string& target, const std::string& usage);
    inline json translate_buffer_delete(uint32_t id);
    inline json translate_buffer_bind(uint32_t id, const std::string& target);
    inline json translate_buffer_data(uint32_t id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage);
    inline json translate_buffer_sub_data(uint32_t id, const std::string& target, size_t offset, const std::vector<uint8_t>& data);
    
    // 纹理命令
    inline json translate_texture_create(uint32_t id, int width, int height, const std::string& format);
    inline json translate_texture_delete(uint32_t id);
    inline json translate_texture_bind(uint32_t id, const std::string& target);
    inline json translate_tex_image_2d(uint32_t id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data);
    inline json translate_tex_sub_image_2d(uint32_t id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data);
    
    // 着色器命令
    inline json translate_shader_create(uint32_t id, const std::string& type);
    inline json translate_shader_delete(uint32_t id);
    inline json translate_shader_source(uint32_t id, const std::string& source);
    inline json translate_shader_compile(uint32_t id);
    
    // 程序命令
    inline json translate_program_create(uint32_t id);
    inline json translate_program_delete(uint32_t id);
    inline json translate_program_attach_shader(uint32_t program_id, uint32_t shader_id);
    inline json translate_program_link(uint32_t id);
    inline json translate_program_use(uint32_t id);
    
    // Uniform 命令
    inline json translate_uniform_location(uint32_t program_id, const std::string& name);
    inline json translate_uniform_1f(uint32_t location, float v0);
    inline json translate_uniform_2f(uint32_t location, float v0, float v1);
    inline json translate_uniform_3f(uint32_t location, float v0, float v1, float v2);
    inline json translate_uniform_4f(uint32_t location, float v0, float v1, float v2, float v3);
    inline json translate_uniform_1i(uint32_t location, int v0);
    inline json translate_uniform_matrix_3fv(uint32_t location, const std::vector<float>& matrix, bool transpose = false);
    inline json translate_uniform_matrix_4fv(uint32_t location, const std::vector<float>& matrix, bool transpose = false);
    
    // 顶点数组命令
    inline json translate_vertex_array_create(uint32_t id);
    inline json translate_vertex_array_delete(uint32_t id);
    inline json translate_vertex_array_bind(uint32_t id);
    inline json translate_vertex_attrib_pointer(uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset);
    
    // 绘制命令
    inline json translate_draw_arrays(const std::string& mode, int first, int count);
    inline json translate_draw_elements(const std::string& mode, int count, const std::string& type, int offset);
    inline json translate_draw_arrays_instanced(const std::string& mode, int first, int count, int instance_count);
    inline json translate_draw_elements_instanced(const std::string& mode, int count, const std::string& type, int offset, int instance_count);
    
    // 状态命令
    inline json translate_enable(const std::string& capability);
    inline json translate_disable(const std::string& capability);
    inline json translate_viewport(int x, int y, int width, int height);
    inline json translate_clear_color(float r, float g, float b, float a);
    inline json translate_clear(const std::string& mask);
    inline json translate_blend_func(const std::string& sfactor, const std::string& dfactor);
    inline json translate_depth_func(const std::string& func);
    
    // 帧缓冲命令
    inline json translate_framebuffer_create(uint32_t id);
    inline json translate_framebuffer_delete(uint32_t id);
    inline json translate_framebuffer_bind(uint32_t id);
    inline json translate_framebuffer_texture_2d(uint32_t target, uint32_t attachment, uint32_t texture_target, uint32_t texture_id, int level);
    
    // 同步命令
    inline json translate_finish();
    inline json translate_flush();
};

// ==================== 实现 ====================

// 缓冲区命令
inline json command_bridge::translate_buffer_create(uint32_t id, size_t size, const std::string& target, const std::string& usage) {
    json cmd;
    cmd["command"] = "createBuffer";
    cmd["id"] = id;
    cmd["target"] = target;
    cmd["size"] = size;
    cmd["usage"] = usage;
    return cmd;
}

inline json command_bridge::translate_buffer_delete(uint32_t id) {
    json cmd;
    cmd["command"] = "deleteBuffer";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_buffer_bind(uint32_t id, const std::string& target) {
    json cmd;
    cmd["command"] = "bindBuffer";
    cmd["id"] = id;
    cmd["target"] = target;
    return cmd;
}

inline json command_bridge::translate_buffer_data(uint32_t id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage) {
    json cmd;
    cmd["command"] = "bufferData";
    cmd["id"] = id;
    cmd["target"] = target;
    cmd["data"] = json::binary(data);
    cmd["usage"] = usage;
    return cmd;
}

inline json command_bridge::translate_buffer_sub_data(uint32_t id, const std::string& target, size_t offset, const std::vector<uint8_t>& data) {
    json cmd;
    cmd["command"] = "bufferSubData";
    cmd["id"] = id;
    cmd["target"] = target;
    cmd["offset"] = offset;
    cmd["data"] = json::binary(data);
    return cmd;
}

// 纹理命令
inline json command_bridge::translate_texture_create(uint32_t id, int width, int height, const std::string& format) {
    json cmd;
    cmd["command"] = "createTexture";
    cmd["id"] = id;
    cmd["width"] = width;
    cmd["height"] = height;
    cmd["format"] = format;
    return cmd;
}

inline json command_bridge::translate_texture_delete(uint32_t id) {
    json cmd;
    cmd["command"] = "deleteTexture";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_texture_bind(uint32_t id, const std::string& target) {
    json cmd;
    cmd["command"] = "bindTexture";
    cmd["id"] = id;
    cmd["target"] = target;
    return cmd;
}

inline json command_bridge::translate_tex_image_2d(uint32_t id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data) {
    json cmd;
    cmd["command"] = "texImage2D";
    cmd["id"] = id;
    cmd["target"] = target;
    cmd["level"] = level;
    cmd["internalFormat"] = internal_format;
    cmd["width"] = width;
    cmd["height"] = height;
    cmd["format"] = format;
    cmd["type"] = type;
    if (!data.empty()) {
        cmd["data"] = json::binary(data);
    }
    return cmd;
}

inline json command_bridge::translate_tex_sub_image_2d(uint32_t id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data) {
    json cmd;
    cmd["command"] = "texSubImage2D";
    cmd["id"] = id;
    cmd["target"] = target;
    cmd["level"] = level;
    cmd["xoffset"] = xoffset;
    cmd["yoffset"] = yoffset;
    cmd["width"] = width;
    cmd["height"] = height;
    cmd["format"] = format;
    cmd["type"] = type;
    cmd["data"] = json::binary(data);
    return cmd;
}

// 着色器命令
inline json command_bridge::translate_shader_create(uint32_t id, const std::string& type) {
    json cmd;
    cmd["command"] = "createShader";
    cmd["id"] = id;
    cmd["type"] = type;
    return cmd;
}

inline json command_bridge::translate_shader_delete(uint32_t id) {
    json cmd;
    cmd["command"] = "deleteShader";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_shader_source(uint32_t id, const std::string& source) {
    json cmd;
    cmd["command"] = "shaderSource";
    cmd["id"] = id;
    cmd["source"] = source;
    return cmd;
}

inline json command_bridge::translate_shader_compile(uint32_t id) {
    json cmd;
    cmd["command"] = "compileShader";
    cmd["id"] = id;
    return cmd;
}

// 程序命令
inline json command_bridge::translate_program_create(uint32_t id) {
    json cmd;
    cmd["command"] = "createProgram";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_program_delete(uint32_t id) {
    json cmd;
    cmd["command"] = "deleteProgram";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_program_attach_shader(uint32_t program_id, uint32_t shader_id) {
    json cmd;
    cmd["command"] = "attachShader";
    cmd["program"] = program_id;
    cmd["shader"] = shader_id;
    return cmd;
}

inline json command_bridge::translate_program_link(uint32_t id) {
    json cmd;
    cmd["command"] = "linkProgram";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_program_use(uint32_t id) {
    json cmd;
    cmd["command"] = "useProgram";
    cmd["id"] = id;
    return cmd;
}

// Uniform 命令
inline json command_bridge::translate_uniform_location(uint32_t program_id, const std::string& name) {
    json cmd;
    cmd["command"] = "getUniformLocation";
    cmd["program"] = program_id;
    cmd["name"] = name;
    return cmd;
}

inline json command_bridge::translate_uniform_1f(uint32_t location, float v0) {
    json cmd;
    cmd["command"] = "uniform1f";
    cmd["location"] = location;
    cmd["value"] = {v0};
    return cmd;
}

inline json command_bridge::translate_uniform_2f(uint32_t location, float v0, float v1) {
    json cmd;
    cmd["command"] = "uniform2f";
    cmd["location"] = location;
    cmd["value"] = {v0, v1};
    return cmd;
}

inline json command_bridge::translate_uniform_3f(uint32_t location, float v0, float v1, float v2) {
    json cmd;
    cmd["command"] = "uniform3f";
    cmd["location"] = location;
    cmd["value"] = {v0, v1, v2};
    return cmd;
}

inline json command_bridge::translate_uniform_4f(uint32_t location, float v0, float v1, float v2, float v3) {
    json cmd;
    cmd["command"] = "uniform4f";
    cmd["location"] = location;
    cmd["value"] = {v0, v1, v2, v3};
    return cmd;
}

inline json command_bridge::translate_uniform_1i(uint32_t location, int v0) {
    json cmd;
    cmd["command"] = "uniform1i";
    cmd["location"] = location;
    cmd["value"] = {v0};
    return cmd;
}

inline json command_bridge::translate_uniform_matrix_3fv(uint32_t location, const std::vector<float>& matrix, bool transpose) {
    json cmd;
    cmd["command"] = "uniformMatrix3fv";
    cmd["location"] = location;
    cmd["matrix"] = matrix;
    cmd["transpose"] = transpose;
    return cmd;
}

inline json command_bridge::translate_uniform_matrix_4fv(uint32_t location, const std::vector<float>& matrix, bool transpose) {
    json cmd;
    cmd["command"] = "uniformMatrix4fv";
    cmd["location"] = location;
    cmd["matrix"] = matrix;
    cmd["transpose"] = transpose;
    return cmd;
}

// 顶点数组命令
inline json command_bridge::translate_vertex_array_create(uint32_t id) {
    json cmd;
    cmd["command"] = "createVertexArray";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_vertex_array_delete(uint32_t id) {
    json cmd;
    cmd["command"] = "deleteVertexArray";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_vertex_array_bind(uint32_t id) {
    json cmd;
    cmd["command"] = "bindVertexArray";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_vertex_attrib_pointer(uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset) {
    json cmd;
    cmd["command"] = "vertexAttribPointer";
    cmd["index"] = index;
    cmd["size"] = size;
    cmd["type"] = type;
    cmd["normalized"] = normalized;
    cmd["stride"] = stride;
    cmd["offset"] = offset;
    return cmd;
}

// 绘制命令
inline json command_bridge::translate_draw_arrays(const std::string& mode, int first, int count) {
    json cmd;
    cmd["command"] = "drawArrays";
    cmd["mode"] = mode;
    cmd["first"] = first;
    cmd["count"] = count;
    return cmd;
}

inline json command_bridge::translate_draw_elements(const std::string& mode, int count, const std::string& type, int offset) {
    json cmd;
    cmd["command"] = "drawElements";
    cmd["mode"] = mode;
    cmd["count"] = count;
    cmd["type"] = type;
    cmd["offset"] = offset;
    return cmd;
}

inline json command_bridge::translate_draw_arrays_instanced(const std::string& mode, int first, int count, int instance_count) {
    json cmd;
    cmd["command"] = "drawArraysInstanced";
    cmd["mode"] = mode;
    cmd["first"] = first;
    cmd["count"] = count;
    cmd["instanceCount"] = instance_count;
    return cmd;
}

inline json command_bridge::translate_draw_elements_instanced(const std::string& mode, int count, const std::string& type, int offset, int instance_count) {
    json cmd;
    cmd["command"] = "drawElementsInstanced";
    cmd["mode"] = mode;
    cmd["count"] = count;
    cmd["type"] = type;
    cmd["offset"] = offset;
    cmd["instanceCount"] = instance_count;
    return cmd;
}

// 状态命令
inline json command_bridge::translate_enable(const std::string& capability) {
    json cmd;
    cmd["command"] = "enable";
    cmd["capability"] = capability;
    return cmd;
}

inline json command_bridge::translate_disable(const std::string& capability) {
    json cmd;
    cmd["command"] = "disable";
    cmd["capability"] = capability;
    return cmd;
}

inline json command_bridge::translate_viewport(int x, int y, int width, int height) {
    json cmd;
    cmd["command"] = "viewport";
    cmd["x"] = x;
    cmd["y"] = y;
    cmd["width"] = width;
    cmd["height"] = height;
    return cmd;
}

inline json command_bridge::translate_clear_color(float r, float g, float b, float a) {
    json cmd;
    cmd["command"] = "clearColor";
    cmd["r"] = r;
    cmd["g"] = g;
    cmd["b"] = b;
    cmd["a"] = a;
    return cmd;
}

inline json command_bridge::translate_clear(const std::string& mask) {
    json cmd;
    cmd["command"] = "clear";
    cmd["mask"] = mask;
    return cmd;
}

inline json command_bridge::translate_blend_func(const std::string& sfactor, const std::string& dfactor) {
    json cmd;
    cmd["command"] = "blendFunc";
    cmd["sfactor"] = sfactor;
    cmd["dfactor"] = dfactor;
    return cmd;
}

inline json command_bridge::translate_depth_func(const std::string& func) {
    json cmd;
    cmd["command"] = "depthFunc";
    cmd["func"] = func;
    return cmd;
}

// 帧缓冲命令
inline json command_bridge::translate_framebuffer_create(uint32_t id) {
    json cmd;
    cmd["command"] = "createFramebuffer";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_framebuffer_delete(uint32_t id) {
    json cmd;
    cmd["command"] = "deleteFramebuffer";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_framebuffer_bind(uint32_t id) {
    json cmd;
    cmd["command"] = "bindFramebuffer";
    cmd["id"] = id;
    return cmd;
}

inline json command_bridge::translate_framebuffer_texture_2d(uint32_t target, uint32_t attachment, uint32_t texture_target, uint32_t texture_id, int level) {
    json cmd;
    cmd["command"] = "framebufferTexture2D";
    cmd["target"] = target;
    cmd["attachment"] = attachment;
    cmd["textureTarget"] = texture_target;
    cmd["textureId"] = texture_id;
    cmd["level"] = level;
    return cmd;
}

// 同步命令
inline json command_bridge::translate_finish() {
    json cmd;
    cmd["command"] = "finish";
    return cmd;
}

inline json command_bridge::translate_flush() {
    json cmd;
    cmd["command"] = "flush";
    return cmd;
}

} // namespace webui
} // namespace rhi

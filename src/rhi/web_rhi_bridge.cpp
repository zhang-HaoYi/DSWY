#include "../../include/rhi/webui/web_rhi_bridge.h"

namespace rhi {
namespace webui {

// ==================== 命令构建函数 ====================

json WebRHIBridge::create_initialize_command(int width, int height) {
    json cmd;
    cmd["command"] = "initialize";
    cmd["width"] = width;
    cmd["height"] = height;
    return cmd;
}

json WebRHIBridge::create_buffer_command(uint32_t buffer_id, const std::string& target, size_t size, const std::string& usage) {
    json cmd;
    cmd["command"] = "createBuffer";
    cmd["id"] = buffer_id;
    cmd["target"] = target;
    cmd["size"] = size;
    cmd["usage"] = usage;
    return cmd;
}

json WebRHIBridge::create_texture_command(uint32_t texture_id, const std::string& target, int width, int height, const std::string& format, const std::string& internal_format, const std::string& type) {
    json cmd;
    cmd["command"] = "createTexture";
    cmd["id"] = texture_id;
    cmd["target"] = target;
    cmd["width"] = width;
    cmd["height"] = height;
    cmd["format"] = format;
    cmd["internalFormat"] = internal_format;
    cmd["type"] = type;
    return cmd;
}

json WebRHIBridge::create_shader_command(uint32_t shader_id, const std::string& type, const std::string& source) {
    json cmd;
    cmd["command"] = "createShader";
    cmd["id"] = shader_id;
    cmd["type"] = type;
    cmd["source"] = source;
    return cmd;
}

json WebRHIBridge::create_program_command(uint32_t program_id, uint32_t vertex_shader_id, uint32_t fragment_shader_id) {
    json cmd;
    cmd["command"] = "createProgram";
    cmd["id"] = program_id;
    cmd["vertexShader"] = vertex_shader_id;
    cmd["fragmentShader"] = fragment_shader_id;
    return cmd;
}

json WebRHIBridge::create_vertex_array_command(uint32_t vao_id) {
    json cmd;
    cmd["command"] = "createVertexArray";
    cmd["id"] = vao_id;
    return cmd;
}

json WebRHIBridge::create_vertex_attribute_command(uint32_t vao_id, uint32_t index, int size, const std::string& type, bool normalized, int stride, int offset) {
    json cmd;
    cmd["command"] = "vertexAttribPointer";
    cmd["vao"] = vao_id;
    cmd["index"] = index;
    cmd["size"] = size;
    cmd["type"] = type;
    cmd["normalized"] = normalized;
    cmd["stride"] = stride;
    cmd["offset"] = offset;
    return cmd;
}

json WebRHIBridge::bind_buffer_command(uint32_t buffer_id, const std::string& target) {
    json cmd;
    cmd["command"] = "bindBuffer";
    cmd["id"] = buffer_id;
    cmd["target"] = target;
    return cmd;
}

json WebRHIBridge::bind_texture_command(uint32_t texture_id, const std::string& target) {
    json cmd;
    cmd["command"] = "bindTexture";
    cmd["id"] = texture_id;
    cmd["target"] = target;
    return cmd;
}

json WebRHIBridge::bind_vertex_array_command(uint32_t vao_id) {
    json cmd;
    cmd["command"] = "bindVertexArray";
    cmd["id"] = vao_id;
    return cmd;
}

json WebRHIBridge::use_program_command(uint32_t program_id) {
    json cmd;
    cmd["command"] = "useProgram";
    cmd["id"] = program_id;
    return cmd;
}

json WebRHIBridge::buffer_data_command(uint32_t buffer_id, const std::string& target, const std::vector<uint8_t>& data, const std::string& usage) {
    json cmd;
    cmd["command"] = "bufferData";
    cmd["id"] = buffer_id;
    cmd["target"] = target;
    cmd["data"] = json::binary(data);
    cmd["usage"] = usage;
    return cmd;
}

json WebRHIBridge::buffer_sub_data_command(uint32_t buffer_id, const std::string& target, int offset, const std::vector<uint8_t>& data) {
    json cmd;
    cmd["command"] = "bufferSubData";
    cmd["id"] = buffer_id;
    cmd["target"] = target;
    cmd["offset"] = offset;
    cmd["data"] = json::binary(data);
    return cmd;
}

json WebRHIBridge::tex_image_2d_command(uint32_t texture_id, const std::string& target, int level, const std::string& internal_format, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data) {
    json cmd;
    cmd["command"] = "texImage2D";
    cmd["id"] = texture_id;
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

json WebRHIBridge::tex_sub_image_2d_command(uint32_t texture_id, const std::string& target, int level, int xoffset, int yoffset, int width, int height, const std::string& format, const std::string& type, const std::vector<uint8_t>& data) {
    json cmd;
    cmd["command"] = "texSubImage2D";
    cmd["id"] = texture_id;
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

json WebRHIBridge::uniform_command(uint32_t program_id, const std::string& name, const json& value) {
    json cmd;
    cmd["command"] = "uniform";
    cmd["program"] = program_id;
    cmd["name"] = name;
    cmd["value"] = value;
    return cmd;
}

json WebRHIBridge::viewport_command(int x, int y, int width, int height) {
    json cmd;
    cmd["command"] = "viewport";
    cmd["x"] = x;
    cmd["y"] = y;
    cmd["width"] = width;
    cmd["height"] = height;
    return cmd;
}

json WebRHIBridge::clear_color_command(float r, float g, float b, float a) {
    json cmd;
    cmd["command"] = "clearColor";
    cmd["r"] = r;
    cmd["g"] = g;
    cmd["b"] = b;
    cmd["a"] = a;
    return cmd;
}

json WebRHIBridge::clear_command(const std::string& mask) {
    json cmd;
    cmd["command"] = "clear";
    cmd["mask"] = mask;
    return cmd;
}

json WebRHIBridge::draw_arrays_command(const std::string& mode, int first, int count) {
    json cmd;
    cmd["command"] = "drawArrays";
    cmd["mode"] = mode;
    cmd["first"] = first;
    cmd["count"] = count;
    return cmd;
}

json WebRHIBridge::draw_elements_command(const std::string& mode, int count, const std::string& type, int offset) {
    json cmd;
    cmd["command"] = "drawElements";
    cmd["mode"] = mode;
    cmd["count"] = count;
    cmd["type"] = type;
    cmd["offset"] = offset;
    return cmd;
}

json WebRHIBridge::draw_arrays_instanced_command(const std::string& mode, int first, int count, int instance_count) {
    json cmd;
    cmd["command"] = "drawArraysInstanced";
    cmd["mode"] = mode;
    cmd["first"] = first;
    cmd["count"] = count;
    cmd["instanceCount"] = instance_count;
    return cmd;
}

json WebRHIBridge::draw_elements_instanced_command(const std::string& mode, int count, const std::string& type, int offset, int instance_count) {
    json cmd;
    cmd["command"] = "drawElementsInstanced";
    cmd["mode"] = mode;
    cmd["count"] = count;
    cmd["type"] = type;
    cmd["offset"] = offset;
    cmd["instanceCount"] = instance_count;
    return cmd;
}

json WebRHIBridge::enable_command(const std::string& capability) {
    json cmd;
    cmd["command"] = "enable";
    cmd["capability"] = capability;
    return cmd;
}

json WebRHIBridge::disable_command(const std::string& capability) {
    json cmd;
    cmd["command"] = "disable";
    cmd["capability"] = capability;
    return cmd;
}

json WebRHIBridge::blend_func_command(const std::string& sfactor, const std::string& dfactor) {
    json cmd;
    cmd["command"] = "blendFunc";
    cmd["sfactor"] = sfactor;
    cmd["dfactor"] = dfactor;
    return cmd;
}

json WebRHIBridge::depth_func_command(const std::string& func) {
    json cmd;
    cmd["command"] = "depthFunc";
    cmd["func"] = func;
    return cmd;
}

json WebRHIBridge::cull_face_command(const std::string& mode) {
    json cmd;
    cmd["command"] = "cullFace";
    cmd["mode"] = mode;
    return cmd;
}

json WebRHIBridge::front_face_command(const std::string& mode) {
    json cmd;
    cmd["command"] = "frontFace";
    cmd["mode"] = mode;
    return cmd;
}

json WebRHIBridge::polygon_mode_command(const std::string& face, const std::string& mode) {
    json cmd;
    cmd["command"] = "polygonMode";
    cmd["face"] = face;
    cmd["mode"] = mode;
    return cmd;
}

json WebRHIBridge::read_pixels_command(int x, int y, int width, int height, const std::string& format, const std::string& type) {
    json cmd;
    cmd["command"] = "readPixels";
    cmd["x"] = x;
    cmd["y"] = y;
    cmd["width"] = width;
    cmd["height"] = height;
    cmd["format"] = format;
    cmd["type"] = type;
    return cmd;
}

json WebRHIBridge::finish_command() {
    json cmd;
    cmd["command"] = "finish";
    return cmd;
}

// ==================== RHI 到 WebGL 转换函数 ====================

std::string WebRHIBridge::rhi_to_webgl_primitive_topology(primitive_topology topology) {
    switch (topology) {
        case primitive_topology::point_list: return "POINTS";
        case primitive_topology::line_list: return "LINES";
        case primitive_topology::line_strip: return "LINE_STRIP";
        case primitive_topology::triangle_list: return "TRIANGLES";
        case primitive_topology::triangle_strip: return "TRIANGLE_STRIP";
        case primitive_topology::triangle_fan: return "TRIANGLE_FAN";
        default: return "TRIANGLES";
    }
}

std::string WebRHIBridge::rhi_to_webgl_blend_factor(blend_factor factor) {
    switch (factor) {
        case blend_factor::zero: return "ZERO";
        case blend_factor::one: return "ONE";
        case blend_factor::src_color: return "SRC_COLOR";
        case blend_factor::one_minus_src_color: return "ONE_MINUS_SRC_COLOR";
        case blend_factor::dst_color: return "DST_COLOR";
        case blend_factor::one_minus_dst_color: return "ONE_MINUS_DST_COLOR";
        case blend_factor::src_alpha: return "SRC_ALPHA";
        case blend_factor::one_minus_src_alpha: return "ONE_MINUS_SRC_ALPHA";
        case blend_factor::dst_alpha: return "DST_ALPHA";
        case blend_factor::one_minus_dst_alpha: return "ONE_MINUS_DST_ALPHA";
        case blend_factor::constant_color: return "CONSTANT_COLOR";
        case blend_factor::one_minus_constant_color: return "ONE_MINUS_CONSTANT_COLOR";
        case blend_factor::constant_alpha: return "CONSTANT_ALPHA";
        case blend_factor::one_minus_constant_alpha: return "ONE_MINUS_CONSTANT_ALPHA";
        case blend_factor::src_alpha_saturate: return "SRC_ALPHA_SATURATE";
        default: return "ONE";
    }
}

std::string WebRHIBridge::rhi_to_webgl_blend_op(blend_op op) {
    switch (op) {
        case blend_op::add: return "FUNC_ADD";
        case blend_op::subtract: return "FUNC_SUBTRACT";
        case blend_op::reverse_subtract: return "FUNC_REVERSE_SUBTRACT";
        case blend_op::min: return "MIN";
        case blend_op::max: return "MAX";
        default: return "FUNC_ADD";
    }
}

std::string WebRHIBridge::rhi_to_webgl_compare_op(compare_op op) {
    switch (op) {
        case compare_op::never: return "NEVER";
        case compare_op::less: return "LESS";
        case compare_op::equal: return "EQUAL";
        case compare_op::less_or_equal: return "LEQUAL";
        case compare_op::greater: return "GREATER";
        case compare_op::not_equal: return "NOTEQUAL";
        case compare_op::greater_or_equal: return "GEQUAL";
        case compare_op::always: return "ALWAYS";
        default: return "LESS";
    }
}

std::string WebRHIBridge::rhi_to_webgl_cull_mode(cull_mode mode) {
    switch (mode) {
        case cull_mode::none: return "NONE";
        case cull_mode::front: return "FRONT";
        case cull_mode::back: return "BACK";
        default: return "BACK";
    }
}

std::string WebRHIBridge::rhi_to_webgl_front_face(front_face face) {
    switch (face) {
        case front_face::clockwise: return "CW";
        case front_face::counter_clockwise: return "CCW";
        default: return "CCW";
    }
}

std::string WebRHIBridge::rhi_to_webgl_polygon_mode(polygon_mode mode) {
    switch (mode) {
        case polygon_mode::fill: return "FILL";
        case polygon_mode::line: return "LINE";
        case polygon_mode::point: return "POINT";
        default: return "FILL";
    }
}

std::string WebRHIBridge::rhi_to_webgl_texture_format(texture_format format) {
    switch (format) {
        case texture_format::r8g8b8a8_unorm: return "RGBA";
        case texture_format::r8g8b8a8_srgb: return "RGBA";
        case texture_format::b8g8r8a8_unorm: return "BGRA";
        case texture_format::b8g8r8a8_srgb: return "BGRA";
        case texture_format::r32g32b32a32_float: return "RGBA32F";
        case texture_format::r32g32_float: return "RG32F";
        case texture_format::r32_float: return "R32F";
        // 整数格式：WebGL2 对应 R32UI / RG32UI（采样须 NEAREST）
        case texture_format::r32_uint: return "R32UI";
        case texture_format::r32g32_uint: return "RG32UI";
        default: return "RGBA";
    }
}

std::string WebRHIBridge::rhi_to_webgl_vertex_format(vertex_format format) {
    switch (format) {
        case vertex_format::float32x1: return "FLOAT";
        case vertex_format::float32x2: return "FLOAT";
        case vertex_format::float32x3: return "FLOAT";
        case vertex_format::float32x4: return "FLOAT";
        case vertex_format::int32x1: return "INT";
        case vertex_format::int32x2: return "INT";
        case vertex_format::int32x3: return "INT";
        case vertex_format::int32x4: return "INT";
        case vertex_format::uint32x1: return "UNSIGNED_INT";
        case vertex_format::uint32x2: return "UNSIGNED_INT";
        case vertex_format::uint32x3: return "UNSIGNED_INT";
        case vertex_format::uint32x4: return "UNSIGNED_INT";
        default: return "FLOAT";
    }
}

} // namespace webui
} // namespace rhi
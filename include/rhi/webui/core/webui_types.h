#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file webui_types.h
 * @brief WebUI 核心类型定义
 * 
 * 定义 handle 类型和枚举，用于安全引用资源和命令类型。
 */

#include <cstdint>
#include <atomic>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

// Handle 类型 - 用于安全引用资源
template<typename Tag>
class handle {
public:
    handle() : id_(0) {}
    explicit handle(uint32_t id) : id_(id) {}
    
    uint32_t id() const { return id_; }
    bool is_valid() const { return id_ != 0; }
    
    bool operator==(const handle& other) const { return id_ == other.id_; }
    bool operator!=(const handle& other) const { return id_ != other.id_; }
    bool operator<(const handle& other) const { return id_ < other.id_; }
    
private:
    uint32_t id_;
};

// Handle 标签类型
struct buffer_tag {};
struct texture_tag {};
struct shader_tag {};
struct program_tag {};
struct pipeline_tag {};
struct command_buffer_tag {};
struct framebuffer_tag {};
struct renderbuffer_tag {};
struct sampler_tag {};
struct vertex_array_tag {};

// 具体 handle 类型
using buffer_handle = handle<buffer_tag>;
using texture_handle = handle<texture_tag>;
using shader_handle = handle<shader_tag>;
using program_handle = handle<program_tag>;
using pipeline_handle = handle<pipeline_tag>;
using command_buffer_handle = handle<command_buffer_tag>;
using framebuffer_handle = handle<framebuffer_tag>;
using renderbuffer_handle = handle<renderbuffer_tag>;
using sampler_handle = handle<sampler_tag>;
using vertex_array_handle = handle<vertex_array_tag>;

// 资源类型枚举
enum class resource_type {
    buffer,
    texture,
    shader,
    program,
    pipeline,
    command_buffer,
    framebuffer,
    renderbuffer,
    sampler,
    vertex_array
};

// 命令类型枚举
enum class command_type : uint32_t {
    // 初始化
    initialize,
    
    // 缓冲区
    create_buffer,
    delete_buffer,
    bind_buffer,
    buffer_data,
    buffer_sub_data,
    
    // 纹理
    create_texture,
    delete_texture,
    bind_texture,
    tex_image_2d,
    tex_sub_image_2d,
    tex_parameter,
    
    // 着色器
    create_shader,
    delete_shader,
    shader_source,
    compile_shader,
    
    // 程序
    create_program,
    delete_program,
    attach_shader,
    link_program,
    use_program,
    
    // Uniform
    get_uniform_location,
    uniform_1f,
    uniform_2f,
    uniform_3f,
    uniform_4f,
    uniform_1i,
    uniform_2i,
    uniform_3i,
    uniform_4i,
    uniform_matrix_2fv,
    uniform_matrix_3fv,
    uniform_matrix_4fv,
    
    // 顶点数组
    create_vertex_array,
    delete_vertex_array,
    bind_vertex_array,
    vertex_attrib_pointer,
    enable_vertex_attrib,
    disable_vertex_attrib,
    
    // 绘制
    draw_arrays,
    draw_elements,
    draw_arrays_instanced,
    draw_elements_instanced,
    
    // 状态
    enable,
    disable,
    viewport,
    clear_color,
    clear,
    blend_func,
    depth_func,
    cull_face,
    front_face,
    
    // 帧缓冲
    create_framebuffer,
    delete_framebuffer,
    bind_framebuffer,
    framebuffer_texture_2d,
    check_framebuffer_status,
    
    // 渲染缓冲
    create_renderbuffer,
    delete_renderbuffer,
    bind_renderbuffer,
    renderbuffer_storage,
    
    // 同步
    finish,
    flush,
    
    // 批量命令
    begin_batch,
    end_batch,
};

} // namespace webui
} // namespace rhi

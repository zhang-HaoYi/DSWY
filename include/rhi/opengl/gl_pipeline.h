#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../descriptor_set.h"
#include "../types.h"
#include "gl_shader.h"
#include "gl_post.h"
#include "gl_resources.h"
#include "gl_descriptor_set.h"
#include "gl_utils.h"
#include "../../message/print.hpp"
#include "glew_init.h"
#include <memory>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // OpenGL管线布局实现
    class gl_pipeline_layout : public pipeline_layout {
    public:
        gl_pipeline_layout() {
            print(MES::_log, "<OpenGL_Pipeline_Layout> 创建管线布局");
        }

        ~gl_pipeline_layout() override {
            print(MES::_log, "<OpenGL_Pipeline_Layout> 销毁管线布局");
        }

        void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) override {
            if (set_index >= m_descriptor_sets.size()) {
                m_descriptor_sets.resize(set_index + 1, nullptr);
            }
            m_descriptor_sets[set_index] = set;
            print(MES::_log, "<OpenGL_Pipeline_Layout> 绑定描述符集: index=" + std::to_string(set_index));
        }

        descriptor_set* get_descriptor_set(uint32_t set_index = 0) const override {
            if (set_index < m_descriptor_sets.size()) {
                return m_descriptor_sets[set_index];
            }
            return nullptr;
        }

        gl_descriptor_set* get_gl_descriptor_set(uint32_t set_index = 0) const {
            if (set_index < m_descriptor_sets.size()) {
                return dynamic_cast<gl_descriptor_set*>(m_descriptor_sets[set_index]);
            }
            return nullptr;
        }

    private:
        std::vector<descriptor_set*> m_descriptor_sets;
    };

    // OpenGL图形管线实现
    class gl_graphics_pipeline : public graphics_pipeline {
    public:
        gl_graphics_pipeline([[maybe_unused]] pipeline_layout* layout,
                            [[maybe_unused]] render_pass* render_pass,
                            const graphics_pipeline_create_info& create_info,
                            gl_shader* vertex_shader = nullptr,
                            gl_shader* fragment_shader = nullptr)
            : m_create_info(create_info), m_vao_id(0), m_use_internal_vao(false),
              m_vertex_shader(vertex_shader), m_fragment_shader(fragment_shader) {
            
            print(MES::_inf, "<OpenGL_Graphics_Pipeline> 创建图形管线: " + create_info.name);

            if (m_vertex_shader) {
                print(MES::_log, "<OpenGL_Graphics_Pipeline> 关联顶点着色器");
            }
            if (m_fragment_shader) {
                print(MES::_log, "<OpenGL_Graphics_Pipeline> 关联片段着色器");
            }

            // T4 反哺：当 create_info 声明了顶点输入时，由 GL 后端按抽象描述
            // 创建内部 VAO（调用方无需 dynamic_cast 到具体后端手工配属性）。
            // 旧调用方随后调用 create_internal_vao/add_vertex_attribute 仍然安全。
            if (!create_info.vertex_input.attributes.empty()) {
                gl_post([&] {
                    glGenVertexArrays(1, &m_vao_id);
                });
                if (m_vao_id == 0) {
                    throw rhi_error("创建OpenGL VAO失败");
                }
                m_use_internal_vao = true;
            }

            print(MES::_log, "<OpenGL_Graphics_Pipeline> 图形管线创建成功");
        }

        // 按 create_info.vertex_input 将顶点属性指针绑定到当前已绑定的 ARRAY_BUFFER。
        // 由 gl_command_buffer::bind_vertex_buffer 在绑定 VBO 后调用（执行线程）。
        void apply_vertex_attributes(size_t stride_override = 0) {
            if (m_vao_id == 0) return;
            for (const auto& attr : m_create_info.vertex_input.attributes) {
                GLenum type = gl_utils::to_gl_vertex_type(attr.format);
                GLint size = gl_utils::get_vertex_component_count(attr.format);
                size_t stride = stride_override;
                if (stride == 0) {
                    for (const auto& binding : m_create_info.vertex_input.bindings) {
                        if (binding.binding == attr.binding) {
                            stride = binding.stride;
                            break;
                        }
                    }
                }
                glEnableVertexAttribArray(attr.location);
                if (attr.format == vertex_format::unorm8x4) {
                    glVertexAttribPointer(attr.location, size, type, GL_TRUE,
                                         static_cast<GLsizei>(stride),
                                         reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)));
                } else if (type == GL_FLOAT) {
                    glVertexAttribPointer(attr.location, size, type, GL_FALSE,
                                         static_cast<GLsizei>(stride),
                                         reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)));
                } else {
                    glVertexAttribIPointer(attr.location, size, type,
                                          static_cast<GLsizei>(stride),
                                          reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)));
                }
            }
        }

        ~gl_graphics_pipeline() override {
            if (m_vao_id != 0 && m_use_internal_vao) {
                gl_post([&] { glDeleteVertexArrays(1, &m_vao_id); });
                print(MES::_log, "<OpenGL_Graphics_Pipeline> 销毁图形管线: VAO ID=" + std::to_string(m_vao_id));
            }
        }

        // 创建内部VAO（可选）
        void create_internal_vao() {
            if (m_vao_id == 0) {
                gl_post([&] { glGenVertexArrays(1, &m_vao_id); });
                if (m_vao_id == 0) {
                    throw rhi_error("创建OpenGL VAO失败");
                }
                m_use_internal_vao = true;
                print(MES::_log, "<OpenGL_Graphics_Pipeline> 创建内部VAO: ID=" + std::to_string(m_vao_id));
            }
        }

        // 绑定管线状态（不绑定VAO）
        // 以下 bind/bind_state/unbind 由 gl_command_buffer::bind_graphics_pipeline
        // 在发射段内调用，已随 command_buffer 投递到执行线程（逐调用方核验），
        // 此处不重复投递。
        void bind_state() const {
            apply_pipeline_state();
        }

        // 绑定管线（包含VAO，如果存在）
        void bind() const {
            if (m_vao_id != 0 && m_use_internal_vao) {
                glBindVertexArray(m_vao_id);
            }
            apply_pipeline_state();
        }

        // 解绑管线
        static void unbind() {
            glBindVertexArray(0);
        }

        // 获取创建信息
        const graphics_pipeline_create_info& get_create_info() const {
            return m_create_info;
        }

        // 获取VAO ID
        GLuint get_vao() const {
            return m_vao_id;
        }

        // 获取着色器
        gl_shader* get_vertex_shader() const { return m_vertex_shader; }
        gl_shader* get_fragment_shader() const { return m_fragment_shader; }

        // 手动添加顶点属性（需要先创建内部VAO）
        void add_vertex_attribute(uint32_t location, int size, size_t stride, size_t offset, GLenum type = GL_FLOAT) {
            if (m_vao_id == 0) {
                create_internal_vao();
            }
            
            gl_post([&] {
            glBindVertexArray(m_vao_id);
            glEnableVertexAttribArray(location);
            if (type == GL_FLOAT) {
                glVertexAttribPointer(location, size, type, GL_FALSE, 
                                     static_cast<GLsizei>(stride),
                                     reinterpret_cast<void*>(offset));
            } else {
                glVertexAttribIPointer(location, size, type,
                                      static_cast<GLsizei>(stride),
                                      reinterpret_cast<void*>(offset));
            }
            glBindVertexArray(0);
            });
            print(MES::_log, "<OpenGL_Graphics_Pipeline> 添加顶点属性: location=" + 
                           std::to_string(location) + ", size=" + std::to_string(size));
        }

    private:
        // 配置顶点属性（仅由随 command_buffer 投递的 bind 段调用，执行线程）
        void configure_vertex_attributes() {
            const auto& vertex_input = m_create_info.vertex_input;

            // 配置顶点绑定
            for ([[maybe_unused]] const auto& binding : vertex_input.bindings) {
                // OpenGL使用一个绑定槽对应一个缓冲区
                // 这里我们只需要记录stride信息，实际绑定在绘制时进行
            }

            // 配置顶点属性
            for (const auto& attr : vertex_input.attributes) {
                glEnableVertexAttribArray(attr.location);

                GLenum type = gl_utils::to_gl_vertex_type(attr.format);
                GLint size = gl_utils::get_vertex_component_count(attr.format);

                // 查找对应的绑定描述
                uint32_t stride = 0;
                for (const auto& binding : vertex_input.bindings) {
                    if (binding.binding == attr.binding) {
                        stride = binding.stride;
                        break;
                    }
                }

                // 根据类型设置顶点属性指针
                // unorm8x4：归一化字节属性，必须走归一化顶点属性指针（normalized=GL_TRUE），
                // 不能进整数属性分支（glVertexAttribIPointer 不做归一化，语义不符）
                if (attr.format == vertex_format::unorm8x4) {
                    glVertexAttribPointer(attr.location, size, type, GL_TRUE, stride,
                                         reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)));
                } else if (type == GL_FLOAT) {
                    glVertexAttribPointer(attr.location, size, type, GL_FALSE, stride, 
                                         reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)));
                } else {
                    glVertexAttribIPointer(attr.location, size, type, stride,
                                          reinterpret_cast<void*>(static_cast<uintptr_t>(attr.offset)));
                }
            }
        }

        // 应用管线状态（仅由随 command_buffer 投递的 bind/bind_state 段调用，执行线程）
        void apply_pipeline_state() const {
            // 应用光栅化状态
            apply_rasterization_state();

            // 应用深度模板状态
            apply_depth_stencil_state();

            // 应用混合状态
            apply_color_blend_state();
        }

        // 应用光栅化状态
        void apply_rasterization_state() const {
            const auto& raster = m_create_info.rasterization;

            // 深度裁剪
            if (raster.depth_clamp_enable) {
                glEnable(GL_DEPTH_CLAMP);
            } else {
                glDisable(GL_DEPTH_CLAMP);
            }

            // 光栅化丢弃
            if (raster.rasterizer_discard_enable) {
                glEnable(GL_RASTERIZER_DISCARD);
            } else {
                glDisable(GL_RASTERIZER_DISCARD);
            }

            // 多边形模式
            glPolygonMode(GL_FRONT_AND_BACK, gl_utils::to_gl_polygon_mode(raster.polygon_mode_));
            
            if (raster.cull_mode_ == cull_mode::none) {
                glDisable(GL_CULL_FACE);
            } else {
                glEnable(GL_CULL_FACE);
                glCullFace(gl_utils::to_gl_cull_mode(raster.cull_mode_));
            }
            
            glFrontFace(raster.front_face_ == front_face::clockwise ? GL_CW : GL_CCW);

            // 深度偏移
            if (raster.depth_bias_enable) {
                glEnable(GL_POLYGON_OFFSET_FILL);
                glPolygonOffset(raster.depth_bias_slope_factor, raster.depth_bias_constant_factor);
            } else {
                glDisable(GL_POLYGON_OFFSET_FILL);
            }

            // 线宽
            glLineWidth(raster.line_width);
        }

        // 应用深度模板状态
        void apply_depth_stencil_state() const {
            const auto& depth_stencil = m_create_info.depth_stencil;

            // 深度测试
            if (depth_stencil.depth_test_enable) {
                glEnable(GL_DEPTH_TEST);
                glDepthFunc(gl_utils::to_gl_compare_op(depth_stencil.depth_compare_op));
            } else {
                glDisable(GL_DEPTH_TEST);
            }

            // 深度写入
            glDepthMask(depth_stencil.depth_write_enable ? GL_TRUE : GL_FALSE);

            // 深度边界测试
            if (depth_stencil.depth_bounds_test_enable) {
                glEnable(GL_DEPTH_BOUNDS_TEST_EXT);
                glDepthBoundsEXT(depth_stencil.min_depth_bounds, depth_stencil.max_depth_bounds);
            } else {
                glDisable(GL_DEPTH_BOUNDS_TEST_EXT);
            }

            // 模板测试
            if (depth_stencil.stencil_test_enable) {
                glEnable(GL_STENCIL_TEST);

                // 前面模板状态
                glStencilFuncSeparate(GL_FRONT,
                                     gl_utils::to_gl_compare_op(depth_stencil.front.compare_op_),
                                     depth_stencil.front.reference,
                                     depth_stencil.front.compare_mask);
            }
            if (depth_stencil.stencil_test_enable) {
                glStencilOpSeparate(GL_BACK,
                                    gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op),
                                    gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op),
                                    gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op));
                glStencilFuncSeparate(GL_BACK,
                                     gl_utils::to_gl_compare_op(depth_stencil.back.compare_op_),
                                     depth_stencil.back.reference,
                                     depth_stencil.back.compare_mask);
                glStencilOpSeparate(GL_BACK,
                                   gl_utils::to_gl_stencil_op(depth_stencil.back.fail_op),
                                   gl_utils::to_gl_stencil_op(depth_stencil.back.depth_fail_op),
                                   gl_utils::to_gl_stencil_op(depth_stencil.back.pass_op));
                glStencilMaskSeparate(GL_BACK, depth_stencil.back.write_mask);
            } else {
                glDisable(GL_STENCIL_TEST);
            }
        }

        // 应用颜色混合状态
        void apply_color_blend_state() const {
            const auto& color_blend = m_create_info.color_blend;

            // 混合常量
            glBlendColor(color_blend.blend_constants[0],
                        color_blend.blend_constants[1],
                        color_blend.blend_constants[2],
                        color_blend.blend_constants[3]);

            // 逻辑操作
            if (color_blend.logic_op_enable) {
                glEnable(GL_COLOR_LOGIC_OP);
                // 注意：OpenGL的逻辑操作需要额外设置
            } else {
                glDisable(GL_COLOR_LOGIC_OP);
            }

            // 配置每个附件的混合状态
            for (size_t i = 0; i < color_blend.attachments.size(); ++i) {
                const auto& attachment = color_blend.attachments[i];

                if (attachment.blend_enable) {
                    glEnablei(GL_BLEND, static_cast<GLuint>(i));
                    glBlendFuncSeparatei(static_cast<GLuint>(i),
                                        gl_utils::to_gl_blend_factor(attachment.src_color_blend_factor),
                                        gl_utils::to_gl_blend_factor(attachment.dst_color_blend_factor),
                                        gl_utils::to_gl_blend_factor(attachment.src_alpha_blend_factor),
                                        gl_utils::to_gl_blend_factor(attachment.dst_alpha_blend_factor));
                    glBlendEquationSeparatei(static_cast<GLuint>(i),
                                            gl_utils::to_gl_blend_op(attachment.color_blend_op),
                                            gl_utils::to_gl_blend_op(attachment.alpha_blend_op));
                } else {
                    glDisablei(GL_BLEND, static_cast<GLuint>(i));
                }

                // 颜色写入掩码
                glColorMaski(static_cast<GLuint>(i),
                            (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::r)) ? GL_TRUE : GL_FALSE,
                            (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::g)) ? GL_TRUE : GL_FALSE,
                            (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::b)) ? GL_TRUE : GL_FALSE,
                            (attachment.color_write_mask & static_cast<uint8_t>(color_component_flag::a)) ? GL_TRUE : GL_FALSE);
            }
        }

        graphics_pipeline_create_info m_create_info;
        GLuint m_vao_id;
        bool m_use_internal_vao;

    private:
        gl_shader* m_vertex_shader;
        gl_shader* m_fragment_shader;
    };

    // OpenGL计算管线实现
    class gl_compute_pipeline : public compute_pipeline {
    public:
        gl_compute_pipeline([[maybe_unused]] pipeline_layout* layout,
                            gl_shader* compute_shader = nullptr)
            : m_pipeline_layout(layout), m_compute_shader(compute_shader) {
            print(MES::_log, "<OpenGL_Compute_Pipeline> 创建计算管线");
            if (m_compute_shader) {
                print(MES::_log, "<OpenGL_Compute_Pipeline> 关联计算着色器");
            }
        }

        ~gl_compute_pipeline() override {
            print(MES::_log, "<OpenGL_Compute_Pipeline> 销毁计算管线");
        }

        gl_shader* get_compute_shader() const {
            return m_compute_shader;
        }

    private:
        pipeline_layout* m_pipeline_layout;
        gl_shader* m_compute_shader;
    };

} // namespace opengl
} // namespace rhi

#pragma once

#include "../resources.h"
#include "../types.h"
#include "gl_resources.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_utils.h"
#include "../../message/print.hpp"
#include "glew_init.h"
#include <memory>
#include <vector>
#include <functional>

namespace rhi {
namespace opengl {

    // OpenGL命令缓冲区实现
    class gl_command_buffer : public command_buffer {
    public:
        gl_command_buffer() : m_is_recording(false), m_current_pipeline(nullptr), m_current_shader(nullptr) {
            print(MES::_log, "<OpenGL_Command_Buffer> 创建命令缓冲区");
        }

        ~gl_command_buffer() override {
            print(MES::_log, "<OpenGL_Command_Buffer> 销毁命令缓冲区");
        }

        void begin() override {
            if (m_is_recording) {
                throw rhi_error("命令缓冲区已经在记录中");
            }
            m_is_recording = true;
            m_commands.clear();
            print(MES::_log, "<OpenGL_Command_Buffer> 开始记录命令");
        }

        void end() override {
            if (!m_is_recording) {
                throw rhi_error("命令缓冲区未在记录中");
            }
            m_is_recording = false;
            print(MES::_log, "<OpenGL_Command_Buffer> 结束记录命令");
        }

        void resource_barrier() override {
            glMemoryBarrier(GL_ALL_BARRIER_BITS);
        }

        void uav_barrier(buffer& /*buf*/) override {
            glMemoryBarrier(GL_ALL_BARRIER_BITS);
        }

        void transition_resource(
            [[maybe_unused]] texture& tex,
            [[maybe_unused]] resource_state old_state,
            [[maybe_unused]] resource_state new_state
        ) override {
            GLbitfield barriers = 0;
            
            switch (new_state) {
                case resource_state::shader_resource:
                    barriers |= GL_TEXTURE_FETCH_BARRIER_BIT;
                    break;
                case resource_state::unordered_access:
                    barriers |= GL_SHADER_IMAGE_ACCESS_BARRIER_BIT;
                    break;
                case resource_state::render_target:
                    barriers |= GL_FRAMEBUFFER_BARRIER_BIT;
                    break;
                case resource_state::depth_write:
                case resource_state::depth_read:
                    barriers |= GL_FRAMEBUFFER_BARRIER_BIT;
                    break;
                case resource_state::copy_source:
                case resource_state::copy_destination:
                    barriers |= GL_TEXTURE_UPDATE_BARRIER_BIT;
                    break;
                default:
                    barriers = GL_ALL_BARRIER_BITS;
                    break;
            }
            
            glMemoryBarrier(barriers);
        }

        void transition_resource(
            [[maybe_unused]] buffer& buf,
            [[maybe_unused]] resource_state old_state,
            [[maybe_unused]] resource_state new_state
        ) override {
            GLbitfield barriers = 0;
            
            switch (new_state) {
                case resource_state::vertex_and_constant_buffer:
                    barriers |= GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT;
                    break;
                case resource_state::index_buffer:
                    barriers |= GL_ELEMENT_ARRAY_BARRIER_BIT;
                    break;
                case resource_state::uniform_buffer:
                    barriers |= GL_UNIFORM_BARRIER_BIT;
                    break;
                case resource_state::shader_resource:
                case resource_state::unordered_access:
                    barriers |= GL_SHADER_STORAGE_BARRIER_BIT;
                    break;
                case resource_state::copy_source:
                case resource_state::copy_destination:
                    barriers |= GL_BUFFER_UPDATE_BARRIER_BIT;
                    break;
                default:
                    barriers = GL_ALL_BARRIER_BITS;
                    break;
            }
            
            glMemoryBarrier(barriers);
        }

        void draw(uint32_t vertex_count, uint32_t instance_count = 1) override {
            if (!m_current_pipeline) {
                throw rhi_error("未绑定图形管线");
            }

            GLenum primitive = gl_utils::to_gl_primitive(m_current_pipeline->get_create_info().input_assembly.topology);
            glDrawArraysInstanced(primitive, 0, vertex_count, instance_count);
        }

        void draw_indexed(uint32_t index_count, uint32_t instance_count = 1,
                         uint32_t first_index = 0, int32_t vertex_offset = 0,
                         uint32_t first_instance = 0) override {
            if (!m_current_pipeline) {
                throw rhi_error("未绑定图形管线");
            }

            GLenum primitive = gl_utils::to_gl_primitive(m_current_pipeline->get_create_info().input_assembly.topology);
            size_t offset = first_index * sizeof(uint32_t);
            glDrawElementsInstancedBaseVertexBaseInstance(primitive, index_count, GL_UNSIGNED_INT,
                                                         reinterpret_cast<void*>(offset),
                                                         instance_count, vertex_offset, first_instance);
        }

        void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override {
            const std::string dims_text = "(" + std::to_string(group_count_x) + "," +
                                          std::to_string(group_count_y) + "," +
                                          std::to_string(group_count_z) + ")";
            // DEBUG: dispatch 前检查 GL 状态——GL 错误会滞留到下一次 glGetError，
            // 此处消费掉绑定阶段等产生的遗留错误并转译记录（保留原有打印）
            GLenum err = glGetError();
            if (err != GL_NO_ERROR) {
                gl_record_error_text("glDispatchCompute" + dims_text + " 前检测到遗留 GL 错误: " + gl_error_string(err));
                print(MES::_war, "<GL_CmdBuf> dispatch前 GL error: 0x{:04X}", err);
            }
            print(MES::_log, "<GL_CmdBuf> glDispatchCompute({},{},{})", group_count_x, group_count_y, group_count_z);
            glDispatchCompute(group_count_x, group_count_y, group_count_z);
            err = glGetError();
            if (err != GL_NO_ERROR) {
                // 仅错误路径查询各维最大工作组数，辅助定位 0x0501（组数越界）类错误
                GLint max_groups[3] = {0, 0, 0};
                glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 0, &max_groups[0]);
                glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 1, &max_groups[1]);
                glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 2, &max_groups[2]);
                // 错误码 + 组数 + 各维上限写入线程局部错误状态，
                // 经 take_last_error 传递到 compute_shader_dispatcher 的 result.error_message
                gl_record_error_text("glDispatchCompute" + dims_text + " 失败: " + gl_error_string(err) +
                                     "；各维工作组数上限: x=" + std::to_string(max_groups[0]) +
                                     " y=" + std::to_string(max_groups[1]) +
                                     " z=" + std::to_string(max_groups[2]));
                print(MES::_err, "<GL_CmdBuf> dispatch后 GL error: 0x{:04X}", err);
            }
        }

        void copy_buffer(const buffer& src, const buffer& dst, size_t size) override {
            auto* gl_src = dynamic_cast<const gl_buffer*>(&src);
            auto* gl_dst = dynamic_cast<const gl_buffer*>(&dst);

            if (!gl_src || !gl_dst) {
                throw rhi_error("无效的缓冲区对象");
            }

            glBindBuffer(GL_COPY_READ_BUFFER, gl_src->get_gl_buffer());
            glBindBuffer(GL_COPY_WRITE_BUFFER, gl_dst->get_gl_buffer());
            glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, size);
            glBindBuffer(GL_COPY_READ_BUFFER, 0);
            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        }

        void copy_buffer_to_texture(const buffer& src, texture& dst) override {
            auto* gl_src = dynamic_cast<const gl_buffer*>(&src);
            auto* gl_dst = dynamic_cast<gl_texture*>(&dst);

            if (!gl_src || !gl_dst) {
                throw rhi_error("无效的缓冲区或纹理对象");
            }

            // 这里需要使用PBO（像素缓冲区对象）来上传纹理数据
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, gl_src->get_gl_buffer());
            glBindTexture(gl_dst->get_gl_target(), gl_dst->get_gl_texture());

            extents3d extents = gl_dst->get_extents();
            texture_format format = gl_dst->get_format();

            if (gl_dst->get_type() == texture_type::texture_2d) {
                glTexImage2D(gl_dst->get_gl_target(), 0, gl_utils::to_gl_internal_format(format),
                            extents.width, extents.height, 0,
                            gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr);
            } else if (gl_dst->get_type() == texture_type::texture_3d) {
                glTexImage3D(gl_dst->get_gl_target(), 0, gl_utils::to_gl_internal_format(format),
                            extents.width, extents.height, extents.depth, 0,
                            gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr);
            }

            glBindTexture(gl_dst->get_gl_target(), 0);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        }

        void clear_color(texture& texture, const clear_value& value) override {
            auto* gl_tex = dynamic_cast<gl_texture*>(&texture);
            if (!gl_tex) {
                throw rhi_error("无效的纹理对象");
            }

            // 对于OpenGL，我们通常使用glClearBuffer来清除帧缓冲区
            // 这里我们使用纹理清除
            float color[4] = {value.value.color[0], value.value.color[1], 
                             value.value.color[2], value.value.color[3]};
            
            // 绑定纹理到帧缓冲区并清除
            GLuint fbo;
            glGenFramebuffers(1, &fbo);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, 
                                   gl_tex->get_gl_target(), gl_tex->get_gl_texture(), 0);
            glClearBufferfv(GL_COLOR, 0, color);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(1, &fbo);
        }

        void clear_depth_stencil(texture& texture, float depth, uint32_t stencil) override {
            auto* gl_tex = dynamic_cast<gl_texture*>(&texture);
            if (!gl_tex) {
                throw rhi_error("无效的纹理对象");
            }

            GLuint fbo;
            glGenFramebuffers(1, &fbo);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                   gl_tex->get_gl_target(), gl_tex->get_gl_texture(), 0);
            glClearBufferfi(GL_DEPTH_STENCIL, 0, depth, static_cast<GLint>(stencil));
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(1, &fbo);
        }

        void begin_render_pass([[maybe_unused]] const render_pass& render_pass, 
                              [[maybe_unused]] const framebuffer& framebuffer) override {
            // OpenGL中，渲染通道的开始通常意味着绑定帧缓冲区
            // 这里我们简化实现，实际使用时需要更完整的帧缓冲区管理
            print(MES::_log, "<OpenGL_Command_Buffer> 开始渲染通道");
        }

        void end_render_pass() override {
            // OpenGL中，渲染通道的结束通常意味着解绑帧缓冲区
            print(MES::_log, "<OpenGL_Command_Buffer> 结束渲染通道");
        }

        // 扩展功能：绑定图形管线
        void bind_graphics_pipeline(gl_graphics_pipeline* pipeline) {
            m_current_pipeline = pipeline;
            if (pipeline) {
                pipeline->bind();
            }
        }

        // 扩展功能：绑定着色器
        void bind_shader(gl_shader* shader) {
            m_current_shader = shader;
            if (shader) {
                shader->use();
            }
        }

        // 扩展功能：绑定顶点缓冲区
        void bind_vertex_buffer([[maybe_unused]] uint32_t binding, gl_buffer* buffer, [[maybe_unused]] size_t offset = 0) {
            if (m_current_pipeline) {
                glBindVertexArray(m_current_pipeline->get_vao());
                glBindBuffer(GL_ARRAY_BUFFER, buffer->get_gl_buffer());
                // VAO已经配置好了属性，这里只需要绑定缓冲区
            }
        }

        // 扩展功能：绑定索引缓冲区
        void bind_index_buffer(gl_buffer* buffer) {
            if (m_current_pipeline) {
                glBindVertexArray(m_current_pipeline->get_vao());
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer->get_gl_buffer());
            }
        }

        // 扩展功能：设置视口
        void set_viewport(const viewport& vp) {
            glViewport(static_cast<GLint>(vp.x), static_cast<GLint>(vp.y),
                      static_cast<GLsizei>(vp.width), static_cast<GLsizei>(vp.height));
            glDepthRangef(vp.min_depth, vp.max_depth);
        }

        // 扩展功能：设置视口（简化版本）
        void set_viewport(float x, float y, float width, float height) {
            glViewport(static_cast<GLint>(x), static_cast<GLint>(y),
                      static_cast<GLsizei>(width), static_cast<GLsizei>(height));
        }

        // 扩展功能：设置裁剪矩形
        void set_scissor(const scissor& sc) {
            glScissor(sc.x, sc.y, sc.width, sc.height);
        }

        // 扩展功能：设置裁剪矩形（简化版本）
        void set_scissor(int x, int y, int width, int height) {
            glScissor(x, y, width, height);
        }

        // 扩展功能：清除颜色缓冲区（简化版本）
        void clear_color(float r, float g, float b, float a) {
            glClearColor(r, g, b, a);
            glClear(GL_COLOR_BUFFER_BIT);
        }

        // 扩展功能：绑定图形管线（使用shared_ptr）
        void bind_pipeline(std::shared_ptr<graphics_pipeline> pipeline) {
            auto* gl_pipeline = dynamic_cast<gl_graphics_pipeline*>(pipeline.get());
            if (gl_pipeline) {
                bind_graphics_pipeline(gl_pipeline);
            }
        }

        // 扩展功能：绑定顶点缓冲区（使用shared_ptr）
        void bind_vertex_buffer(uint32_t binding, std::shared_ptr<buffer> buffer_ptr, size_t offset) {
            auto* gl_buf = dynamic_cast<gl_buffer*>(buffer_ptr.get());
            if (gl_buf) {
                bind_vertex_buffer(binding, gl_buf, offset);
            }
        }

        // 扩展功能：绑定索引缓冲区（使用shared_ptr）
        void bind_index_buffer(std::shared_ptr<buffer> buffer_ptr, [[maybe_unused]] size_t offset, [[maybe_unused]] index_type type) {
            auto* gl_buf = dynamic_cast<gl_buffer*>(buffer_ptr.get());
            if (gl_buf) {
                bind_index_buffer(gl_buf);
            }
        }

        // 扩展功能：绑定纹理
        void bind_texture(uint32_t unit, gl_texture* texture, gl_sampler* sampler = nullptr) {
            if (texture) {
                // 图形路径同样登记镜像，避免与计算路径的纹理单元状态不一致
                const uint64_t tex_index = (uint64_t(texture->get_gl_target()) << 32) | unit;
                if (!gl_bind_cached(gl_bind_kind_texture, tex_index, texture->get_gl_texture())) {
                    texture->bind(unit);
                }
                if (sampler) {
                    if (!gl_bind_cached(gl_bind_kind_sampler, unit, sampler->get_gl_sampler())) {
                        sampler->bind(unit);
                    }
                }
            }
        }

        // 扩展功能：绑定uniform缓冲区
        void bind_uniform_buffer(uint32_t binding, gl_buffer* buffer) {
            if (buffer) {
                if (!gl_bind_cached(gl_bind_kind_uniform_buffer, binding, buffer->get_gl_buffer())) {
                    glBindBufferBase(GL_UNIFORM_BUFFER, binding, buffer->get_gl_buffer());
                }
            }
        }

        // ===== 新增：图形管线 uniform 与混合状态方法 =====

        void set_graphics_uniform_matrix4f(
            uint32_t location, const float* matrix
        ) override {
            if (m_current_shader) {
                GLuint program = m_current_shader->get_gl_program();
                glProgramUniformMatrix4fv(program, static_cast<GLint>(location),
                                         1, GL_FALSE, matrix);
            }
        }

        void set_graphics_uniform_int(
            uint32_t location, int value
        ) override {
            if (m_current_shader) {
                GLuint program = m_current_shader->get_gl_program();
                glProgramUniform1i(program, static_cast<GLint>(location), value);
            }
        }

        void bind_graphics_texture(
            uint32_t slot, texture* tex
        ) override {
            auto* gl_tex = dynamic_cast<gl_texture*>(tex);
            if (gl_tex) {
                const uint64_t tex_index = (uint64_t(gl_tex->get_gl_target()) << 32) | slot;
                if (!gl_bind_cached(gl_bind_kind_texture, tex_index, gl_tex->get_gl_texture())) {
                    glActiveTexture(GL_TEXTURE0 + slot);
                    glBindTexture(gl_tex->get_gl_target(), gl_tex->get_gl_texture());
                }
            }
        }

        void set_blend_state(
            bool enabled,
            blend_factor src_color,
            blend_factor dst_color,
            blend_factor src_alpha,
            blend_factor dst_alpha
        ) override {
            if (enabled) {
                glEnable(GL_BLEND);
                glBlendFuncSeparate(
                    gl_utils::to_gl_blend_factor(src_color),
                    gl_utils::to_gl_blend_factor(dst_color),
                    gl_utils::to_gl_blend_factor(src_alpha),
                    gl_utils::to_gl_blend_factor(dst_alpha)
                );
            } else {
                glDisable(GL_BLEND);
            }
        }

        void set_blend_color(
            float r, float g, float b, float a
        ) override {
            glBlendColor(r, g, b, a);
        }

        // ===== Phase 4c/d: 图形管线与缓冲区绑定抽象接口实现 =====

        void bind_graphics_pipeline(
            graphics_pipeline* pipeline,
            pipeline_layout* layout
        ) override {
            auto* gl_pipeline = dynamic_cast<gl_graphics_pipeline*>(pipeline);
            auto* gl_layout = dynamic_cast<gl_pipeline_layout*>(layout);
            m_current_pipeline = gl_pipeline;
            if (gl_pipeline) {
                gl_pipeline->bind();
                // 激活着色器程序
                auto* vert_shader = gl_pipeline->get_vertex_shader();
                if (vert_shader) {
                    m_current_shader = vert_shader;
                    vert_shader->use();
                }
            }
        }

        void bind_vertex_buffer(uint32_t binding, buffer& buf, size_t offset, size_t stride) override {
            auto* gl_buf = dynamic_cast<gl_buffer*>(&buf);
            if (gl_buf) {
                if (m_current_pipeline) {
                    glBindVertexArray(m_current_pipeline->get_vao());
                    glBindBuffer(GL_ARRAY_BUFFER, gl_buf->get_gl_buffer());
                }
            }
        }

        void bind_index_buffer(buffer& buf, size_t offset, index_type type) override {
            auto* gl_buf = dynamic_cast<gl_buffer*>(&buf);
            if (gl_buf) {
                if (m_current_pipeline) {
                    glBindVertexArray(m_current_pipeline->get_vao());
                    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_buf->get_gl_buffer());
                }
            }
        }

        void set_viewport(float x, float y, float width, float height, float min_depth, float max_depth) override {
            glViewport(static_cast<GLint>(x), static_cast<GLint>(y),
                      static_cast<GLsizei>(width), static_cast<GLsizei>(height));
            glDepthRangef(min_depth, max_depth);
        }

        void set_scissor(int32_t x, int32_t y, uint32_t width, uint32_t height) override {
            glScissor(x, y, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
        }

        // ===== 新增：计算管线绑定接口实现 =====

        void bind_compute_pipeline(
            compute_pipeline* pipeline,
            pipeline_layout* layout
        ) override {
            m_compute_pipeline = dynamic_cast<gl_compute_pipeline*>(pipeline);
            m_compute_layout = dynamic_cast<gl_pipeline_layout*>(layout);
            
            if (m_compute_pipeline && m_compute_pipeline->get_compute_shader()) {
                m_compute_pipeline->get_compute_shader()->use();
                m_current_shader = m_compute_pipeline->get_compute_shader();
            }
        }

        void bind_compute_descriptor_set(
            descriptor_set* set,
            uint32_t set_index = 0
        ) override {
            auto* gl_set = dynamic_cast<gl_descriptor_set*>(set);
            if (!gl_set || !m_current_shader) return;
            
            gl_set->bind(m_current_shader->get_gl_program(), m_current_shader->get_uniform_locations());
        }

        void set_compute_root_constants(
            uint32_t binding_index,
            uint32_t count,
            const void* data
        ) override {
            if (!m_current_shader || !data) return;

            const uint32_t* int_data = static_cast<const uint32_t*>(data);
            GLuint program = m_current_shader->get_gl_program();

            for (uint32_t i = 0; i < count; ++i) {
                // uniform location 由 gl_shader 跨 dispatch 持久缓存（shader 对象生命周期贯穿 dispatcher 着色器缓存），
                // 避免每 dispatch 调用 glGetUniformLocation；无效名每次仍查询驱动（get_uniform_location 仅缓存 >=0）
                GLint location = m_current_shader->get_uniform_location(
                    "push_constant_" + std::to_string(binding_index) + "_" + std::to_string(i));
                if (location >= 0) {
                    glProgramUniform1i(program, location, static_cast<GLint>(int_data[i]));
                }
            }
        }

        bool submit_and_wait() override {
            // N3 观测：与 DX12 wait_for_queue 对称记一次 fence/同步等待（glFinish）
            note_fence_wait();
            glFinish();
            return true;
        }

        // 取走并清空本线程 GL 后端记录的错误细节（dispatch 组数/绑定失败等，详见 gl_utils.h）
        std::string take_last_error() override {
            return gl_take_error_text();
        }

    private:
        bool m_is_recording;
        gl_graphics_pipeline* m_current_pipeline;
        gl_shader* m_current_shader;
        gl_compute_pipeline* m_compute_pipeline = nullptr;
        gl_pipeline_layout* m_compute_layout = nullptr;
        std::vector<std::function<void()>> m_commands;
    };

    // OpenGL命令池实现
    class gl_command_pool : public command_pool {
    public:
        gl_command_pool() {
            print(MES::_log, "<OpenGL_Command_Pool> 创建命令池");
        }

        ~gl_command_pool() override {
            print(MES::_log, "<OpenGL_Command_Pool> 销毁命令池");
        }

        std::unique_ptr<command_buffer> create_command_buffer() override {
            return std::make_unique<gl_command_buffer>();
        }
    };

} // namespace opengl
} // namespace rhi

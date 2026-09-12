#pragma once

#include "../descriptor_set.h"
#include "gl_resources.h"
#include "gl_shader.h"
#include "gl_utils.h"
#include "../../message/print.hpp"
#include "glew_init.h"
#include <memory>
#include <vector>
#include <unordered_map>

namespace rhi {
namespace opengl {

    // ==================== GL 绑定状态镜像（后端内部缓存，不暴露上层接口） ====================
    // GL 的绑定是上下文状态：glBindBufferBase/glBindTexture/glBindSampler/glBindImageTexture
    // 的设置跨 dispatch 保留（glFinish 后仍有效）。维护一份"实际已绑定"的镜像表，
    // 相同 (绑定点 → 句柄) 再次 bind 时直接跳过，减少每 dispatch 的重复驱动调用。
    // 正确性保证：所有经由本后端发出的绑定都登记到镜像；仅当镜像中该绑定点已是同一
    // 句柄时才跳过。GL 对象按句柄绑定，句柄不因缓冲内容变化而失效——池化缓冲被复用
    // （代次变化）后绑定同一句柄仍指向正确对象，镜像无需按代次失效。
    // 注意：上下文（重新）创建后必须调用 reset_gl_bind_state() 清空镜像，否则旧上下文
    // 的句柄残留可能导致"该绑而未绑"的误跳。
    enum gl_bind_kind : uint8_t {
        gl_bind_kind_uniform_buffer = 0,  // GL_UNIFORM_BUFFER 绑定点
        gl_bind_kind_storage_buffer = 1,  // GL_SHADER_STORAGE_BUFFER 绑定点
        gl_bind_kind_texture        = 2,  // 纹理单元（key 额外编码 GL 纹理目标，2D/3D 同单元可并存）
        gl_bind_kind_sampler        = 3,  // 采样器单元
        gl_bind_kind_image          = 4,  // 图像单元（glBindImageTexture）
    };

    // 绑定状态镜像表（进程级单例；同一 GL 上下文内状态一致）
    struct gl_bind_state {
        // key = (kind << 56) | (detail << 32) | index；detail 用于编码纹理目标，其余为 0
        std::unordered_map<uint64_t, GLuint> bound;
        void reset() { bound.clear(); }
    };

    inline gl_bind_state g_gl_bind_state;

    // 清空绑定镜像：GL 上下文（重新）创建后调用，防止旧上下文句柄残留导致误跳
    inline void reset_gl_bind_state() {
        g_gl_bind_state.reset();
    }

    // 查询并登记绑定：镜像命中（该绑定点已绑同一句柄）返回 true，调用方跳过真正的
    // bind 调用；未命中则先登记镜像再返回 false，调用方执行 bind 后状态与镜像一致
    inline bool gl_bind_cached(uint8_t kind, uint64_t index, GLuint handle) {
        const uint64_t key = (uint64_t(kind) << 56) | index;
        auto it = g_gl_bind_state.bound.find(key);
        if (it != g_gl_bind_state.bound.end() && it->second == handle) {
            return true;
        }
        g_gl_bind_state.bound[key] = handle;
        return false;
    }

    class gl_descriptor_set_layout : public descriptor_set_layout {
    public:
        gl_descriptor_set_layout(const descriptor_set_layout_create_info& create_info)
            : m_create_info(create_info) {
            print(MES::_log, "<OpenGL_Descriptor_Set_Layout> 创建描述符集布局");
        }
        
        ~gl_descriptor_set_layout() override {
            print(MES::_log, "<OpenGL_Descriptor_Set_Layout> 销毁描述符集布局");
        }
        
        const descriptor_set_layout_create_info& get_create_info() const override {
            return m_create_info;
        }
        
    private:
        descriptor_set_layout_create_info m_create_info;
    };

    class gl_descriptor_set : public descriptor_set {
    public:
        gl_descriptor_set(descriptor_set_layout* layout) 
            : m_layout(layout) {
            print(MES::_log, "<OpenGL_Descriptor_Set> 创建描述符集");
        }
        
        ~gl_descriptor_set() override {
            print(MES::_log, "<OpenGL_Descriptor_Set> 销毁描述符集");
        }
        
        void write(const std::vector<descriptor_write>& writes) override {
            for (const auto& write : writes) {
                binding_data data;
                data.type = write.type;
                data.binding = write.binding;
                data.array_element = write.array_element;

                if (std::holds_alternative<std::unique_ptr<buffer>*>(write.resource)) {
                    auto* buf_ptr = std::get<std::unique_ptr<buffer>*>(write.resource);
                    if (buf_ptr && *buf_ptr) {
                        data.buffer = dynamic_cast<gl_buffer*>(buf_ptr->get());
                    }
                }
                // shared_ptr 版本：用于 forward/backward 共用 GPU buffer 的场景
                // 同时保活缓冲：这是 batch 路径正确性的关键——验收时 operator 返回后其局部缓冲
                // 可能被释放，而 recorder 快照的 descriptor_set 需在批尾重放时才绑定；若只存
                // 裸指针则 data.buffer 悬垂，glBindBufferBase 绑定已销毁对象 → GL_INVALID_OPERATION(0x1282)。
                // 持有 shared_ptr 使缓冲生命周期覆盖到该 set 存活期（批内快照→批尾重放），
                // 批尾同步后 set 释放，缓冲随之释放，语义与既有同步点退役一致。
                else if (std::holds_alternative<std::shared_ptr<buffer>*>(write.resource)) {
                    auto* buf_ptr = std::get<std::shared_ptr<buffer>*>(write.resource);
                    if (buf_ptr && *buf_ptr) {
                        data.captured_buffer = *buf_ptr;   // 共享所有权，保活缓冲
                        data.buffer = dynamic_cast<gl_buffer*>(data.captured_buffer.get());
                    }
                }
                else if (std::holds_alternative<std::unique_ptr<texture>*>(write.resource)) {
                    auto* tex_ptr = std::get<std::unique_ptr<texture>*>(write.resource);
                    if (tex_ptr && *tex_ptr) {
                        data.texture = dynamic_cast<gl_texture*>(tex_ptr->get());
                    }
                }
                else if (std::holds_alternative<std::unique_ptr<sampler>*>(write.resource)) {
                    auto* samp_ptr = std::get<std::unique_ptr<sampler>*>(write.resource);
                    if (samp_ptr && *samp_ptr) {
                        data.sampler = dynamic_cast<gl_sampler*>(samp_ptr->get());
                    }
                }

                m_bindings[write.binding] = std::move(data);
            }
        }
        
        void copy_from([[maybe_unused]] const descriptor_set& src, 
                      [[maybe_unused]] const std::vector<descriptor_copy>& copies) override {
            print(MES::_war, "<OpenGL_Descriptor_Set> copy_from 在 OpenGL 中不支持");
        }
        
        descriptor_set_layout* get_layout() const override {
            return m_layout;
        }
        
        void bind(GLuint program, const std::unordered_map<std::string, GLint>& uniform_locations) {
            for (const auto& [binding, data] : m_bindings) {
                switch (data.type) {
                    case descriptor_type::uniform_buffer:
                        if (data.buffer) {
                            // 绑定前置校验（纯 C++ 检查，不新增 GL 调用）；失败细节写入错误状态
                            // 并随 dispatch 结果传播到上层 error_message（成功路径行为不变）
                            if (validate_buffer_binding("UBO", binding, data.buffer,
                                                        GL_MAX_UNIFORM_BUFFER_BINDINGS)) {
                                // 镜像命中（同绑定点已绑同一缓冲）则跳过重复 bind
                                if (!gl_bind_cached(gl_bind_kind_uniform_buffer, binding, data.buffer->get_gl_buffer())) {
                                    glBindBufferBase(GL_UNIFORM_BUFFER, binding, data.buffer->get_gl_buffer());
                                }
                            }
                        } else {
                            gl_record_error_text("bind UBO binding=" + std::to_string(binding) +
                                                 " 失败: buffer=NULL");
                            print(MES::_war, "<GL_DescSet> bind UBO binding={} buffer=NULL!", binding);
                        }
                        break;

                    case descriptor_type::storage_buffer:
                        if (data.buffer) {
                            if (validate_buffer_binding("SSBO", binding, data.buffer,
                                                        GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS)) {
                                if (!gl_bind_cached(gl_bind_kind_storage_buffer, binding, data.buffer->get_gl_buffer())) {
                                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, data.buffer->get_gl_buffer());
                                }
                            }
                        } else {
                            gl_record_error_text("bind SSBO binding=" + std::to_string(binding) +
                                                 " 失败: buffer=NULL");
                            print(MES::_war, "<GL_DescSet> bind SSBO binding={} buffer=NULL!", binding);
                        }
                        break;
                        
                    case descriptor_type::combined_image_sampler:
                        if (data.texture) {
                            // key 编码纹理目标：不同目标（2D/3D）同单元可并存，需分别记录
                            const uint64_t tex_index = (uint64_t(data.texture->get_gl_target()) << 32) | binding;
                            if (!gl_bind_cached(gl_bind_kind_texture, tex_index, data.texture->get_gl_texture())) {
                                glActiveTexture(GL_TEXTURE0 + binding);
                                glBindTexture(data.texture->get_gl_target(), data.texture->get_gl_texture());
                            }
                            if (data.sampler) {
                                if (!gl_bind_cached(gl_bind_kind_sampler, binding, data.sampler->get_gl_sampler())) {
                                    glBindSampler(binding, data.sampler->get_gl_sampler());
                                }
                            }
                        }
                        break;
                        
                    case descriptor_type::storage_image:
                        if (data.texture) {
                            // glBindImageTexture 参数固定（READ_WRITE + 纹理格式），同单元同纹理可安全跳过
                            if (!gl_bind_cached(gl_bind_kind_image, binding, data.texture->get_gl_texture())) {
                                glBindImageTexture(binding, data.texture->get_gl_texture(), 
                                                 0, GL_FALSE, 0, GL_READ_WRITE, 
                                                 gl_utils::to_gl_internal_format(data.texture->get_format()));
                            }
                        }
                        break;
                        
                    default:
                        break;
                }
            }
        }
        
        void bind_uniform_buffer(const std::string& name, gl_buffer* buffer, GLuint program) {
            GLint location = glGetUniformLocation(program, name.c_str());
            if (location >= 0) {
                GLuint block_index = glGetUniformBlockIndex(program, name.c_str());
                if (block_index != GL_INVALID_INDEX) {
                    // 绑定前置校验：失败细节写入错误状态并随 dispatch 结果传播
                    if (validate_buffer_binding("UBO", m_next_binding, buffer,
                                                GL_MAX_UNIFORM_BUFFER_BINDINGS)) {
                        glUniformBlockBinding(program, block_index, m_next_binding);
                        if (!gl_bind_cached(gl_bind_kind_uniform_buffer, m_next_binding, buffer->get_gl_buffer())) {
                            glBindBufferBase(GL_UNIFORM_BUFFER, m_next_binding, buffer->get_gl_buffer());
                        }
                        m_next_binding++;
                    }
                }
            }
        }
        
        void bind_texture(const std::string& name, gl_texture* texture, gl_sampler* sampler, GLuint program) {
            GLint location = glGetUniformLocation(program, name.c_str());
            if (location >= 0) {
                glProgramUniform1i(program, location, m_next_texture_unit);
                const uint64_t tex_index = (uint64_t(texture->get_gl_target()) << 32) | m_next_texture_unit;
                if (!gl_bind_cached(gl_bind_kind_texture, tex_index, texture->get_gl_texture())) {
                    glActiveTexture(GL_TEXTURE0 + m_next_texture_unit);
                    texture->bind(m_next_texture_unit);
                }
                if (sampler) {
                    if (!gl_bind_cached(gl_bind_kind_sampler, m_next_texture_unit, sampler->get_gl_sampler())) {
                        sampler->bind(m_next_texture_unit);
                    }
                }
                m_next_texture_unit++;
            }
        }
        
        void bind_storage_buffer(const std::string& name, gl_buffer* buffer, GLuint program) {
            GLuint block_index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name.c_str());
            if (block_index != GL_INVALID_INDEX) {
                // 绑定前置校验：失败细节写入错误状态并随 dispatch 结果传播
                if (validate_buffer_binding("SSBO", m_next_ssbo_binding, buffer,
                                            GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS)) {
                    glShaderStorageBlockBinding(program, block_index, m_next_ssbo_binding);
                    if (!gl_bind_cached(gl_bind_kind_storage_buffer, m_next_ssbo_binding, buffer->get_gl_buffer())) {
                        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, m_next_ssbo_binding, buffer->get_gl_buffer());
                    }
                    m_next_ssbo_binding++;
                }
            }
        }

    private:
        // 查询 GL 缓冲绑定点上限（进程内缓存一次，避免热路径反复 glGetIntegerv）
        static uint32_t query_max_buffer_bindings(GLenum pname) {
            static std::unordered_map<GLenum, uint32_t> cache;
            auto it = cache.find(pname);
            if (it == cache.end()) {
                GLint value = 0;
                glGetIntegerv(pname, &value);
                it = cache.emplace(pname, value > 0 ? static_cast<uint32_t>(value) : 0).first;
            }
            return it->second;
        }

        // 缓冲绑定前置校验：GL缓冲ID=0 / 缓冲大小=0 / 绑定点超上限均视为失败，
        // 返回 false 并把「绑定点 + 缓冲字节数 + 原因」写入线程局部错误状态
        // （由 gl_command_buffer::take_last_error 取走，随 dispatch 结果传播到上层）
        static bool validate_buffer_binding(const char* kind, uint32_t binding,
                                            const gl_buffer* buffer, GLenum max_binding_pname) {
            std::string problem;
            if (buffer->get_gl_buffer() == 0) {
                problem = "GL缓冲区ID=0";
            } else if (buffer->get_size() == 0) {
                problem = "缓冲区大小=0字节";
            } else if (binding >= query_max_buffer_bindings(max_binding_pname)) {
                problem = "绑定点超过 GL 上限=" +
                          std::to_string(query_max_buffer_bindings(max_binding_pname));
            }
            if (problem.empty()) {
                return true;
            }
            gl_record_error_text(std::string("bind ") + kind + " binding=" + std::to_string(binding) +
                                 " 失败: " + problem +
                                 "；缓冲区大小=" + std::to_string(buffer->get_size()) + "字节");
            return false;
        }

        struct binding_data {
            descriptor_type type;
            uint32_t binding;
            uint32_t array_element;
            gl_buffer* buffer = nullptr;                     // 指向 buffer 对应 gl_buffer（可能被转成 shared_data 捕获）
            std::shared_ptr<rhi::buffer> captured_buffer;      // shared_ptr 写入时保活缓冲（batch 批尾重放仍需存活）
            gl_texture* texture = nullptr;
            gl_sampler* sampler = nullptr;
        };
        
        descriptor_set_layout* m_layout;
        std::unordered_map<uint32_t, binding_data> m_bindings;
        uint32_t m_next_binding = 0;
        uint32_t m_next_texture_unit = 0;
        uint32_t m_next_ssbo_binding = 0;
    };

    class gl_descriptor_pool : public descriptor_pool {
    public:
        gl_descriptor_pool([[maybe_unused]] const descriptor_pool_create_info& create_info) {
            print(MES::_log, "<OpenGL_Descriptor_Pool> 创建描述符池");
        }
        
        ~gl_descriptor_pool() override {
            print(MES::_log, "<OpenGL_Descriptor_Pool> 销毁描述符池");
        }
        
        std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) override {
            return std::make_unique<gl_descriptor_set>(layout);
        }
        
        void reset() override {
            print(MES::_log, "<OpenGL_Descriptor_Pool> 重置描述符池");
        }
    };

    class gl_descriptor_manager : public descriptor_manager {
    public:
        gl_descriptor_manager() = default;
        
        void bind_resources(GLuint program) {
            for (const auto& [name, info] : m_bindings) {
                switch (info.type) {
                    case descriptor_type::uniform_buffer:
                    case descriptor_type::storage_buffer:
                        {
                            GLuint block_index;
                            if (info.type == descriptor_type::uniform_buffer) {
                                block_index = glGetUniformBlockIndex(program, name.c_str());
                                if (block_index != GL_INVALID_INDEX) {
                                    glUniformBlockBinding(program, block_index, info.binding);
                                }
                            } else {
                                block_index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name.c_str());
                                if (block_index != GL_INVALID_INDEX) {
                                    glShaderStorageBlockBinding(program, block_index, info.binding);
                                }
                            }
                        }
                        break;
                        
                    case descriptor_type::combined_image_sampler:
                    case descriptor_type::sampled_image:
                    case descriptor_type::storage_image:
                        {
                            GLint location = glGetUniformLocation(program, name.c_str());
                            if (location >= 0) {
                                glProgramUniform1i(program, location, info.binding);
                            }
                        }
                        break;
                        
                    default:
                        break;
                }
            }
        }
    };

}
}

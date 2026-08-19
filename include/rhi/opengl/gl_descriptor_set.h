#pragma once

#include "../descriptor_set.h"
#include "gl_resources.h"
#include "gl_shader.h"
#include "../../message/print.hpp"
#include "glew_init.h"
#include <memory>
#include <vector>
#include <unordered_map>

namespace rhi {
namespace opengl {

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
                else if (std::holds_alternative<std::shared_ptr<buffer>*>(write.resource)) {
                    auto* buf_ptr = std::get<std::shared_ptr<buffer>*>(write.resource);
                    if (buf_ptr && *buf_ptr) {
                        data.buffer = dynamic_cast<gl_buffer*>(buf_ptr->get());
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
                            print(MES::_log, "<GL_DescSet> bind UBO binding={} gl_handle={}", binding, data.buffer->get_gl_buffer());
                            glBindBufferBase(GL_UNIFORM_BUFFER, binding, data.buffer->get_gl_buffer());
                        } else {
                            print(MES::_war, "<GL_DescSet> bind UBO binding={} buffer=NULL!", binding);
                        }
                        break;
                        
                    case descriptor_type::storage_buffer:
                        if (data.buffer) {
                            print(MES::_log, "<GL_DescSet> bind SSBO binding={} gl_handle={}", binding, data.buffer->get_gl_buffer());
                            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, data.buffer->get_gl_buffer());
                        } else {
                            print(MES::_war, "<GL_DescSet> bind SSBO binding={} buffer=NULL!", binding);
                        }
                        break;
                        
                    case descriptor_type::combined_image_sampler:
                        if (data.texture) {
                            glActiveTexture(GL_TEXTURE0 + binding);
                            data.texture->bind(binding);
                            if (data.sampler) {
                                data.sampler->bind(binding);
                            }
                        }
                        break;
                        
                    case descriptor_type::storage_image:
                        if (data.texture) {
                            glBindImageTexture(binding, data.texture->get_gl_texture(), 
                                             0, GL_FALSE, 0, GL_READ_WRITE, 
                                             gl_utils::to_gl_internal_format(data.texture->get_format()));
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
                    glUniformBlockBinding(program, block_index, m_next_binding);
                    glBindBufferBase(GL_UNIFORM_BUFFER, m_next_binding, buffer->get_gl_buffer());
                    m_next_binding++;
                }
            }
        }
        
        void bind_texture(const std::string& name, gl_texture* texture, gl_sampler* sampler, GLuint program) {
            GLint location = glGetUniformLocation(program, name.c_str());
            if (location >= 0) {
                glProgramUniform1i(program, location, m_next_texture_unit);
                glActiveTexture(GL_TEXTURE0 + m_next_texture_unit);
                texture->bind(m_next_texture_unit);
                if (sampler) {
                    sampler->bind(m_next_texture_unit);
                }
                m_next_texture_unit++;
            }
        }
        
        void bind_storage_buffer(const std::string& name, gl_buffer* buffer, GLuint program) {
            GLuint block_index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name.c_str());
            if (block_index != GL_INVALID_INDEX) {
                glShaderStorageBlockBinding(program, block_index, m_next_ssbo_binding);
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, m_next_ssbo_binding, buffer->get_gl_buffer());
                m_next_ssbo_binding++;
            }
        }
        
    private:
        struct binding_data {
            descriptor_type type;
            uint32_t binding;
            uint32_t array_element;
            gl_buffer* buffer = nullptr;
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

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../shader_reflection.h"
#include "glew_init.h"
#include "../../message/print.hpp"
#include <string>
#include <vector>
#include <unordered_map>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    class gl_shader_reflector {
    public:
        static shader_reflection_data reflect(GLuint program) {
            shader_reflection_data data;
            
            reflect_uniforms(program, data);
            reflect_uniform_blocks(program, data);
            reflect_shader_storage_blocks(program, data);
            reflect_vertex_inputs(program, data);
            reflect_fragment_outputs(program, data);
            reflect_compute_work_group_size(program, data);
            
            return data;
        }
        
    private:
        static void reflect_uniforms(GLuint program, shader_reflection_data& data) {
            GLint uniform_count;
            glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &uniform_count);
            
            if (uniform_count <= 0) return;
            
            GLint max_name_length;
            glGetProgramiv(program, GL_ACTIVE_UNIFORM_MAX_LENGTH, &max_name_length);
            std::vector<char> name_buffer(max_name_length);
            
            for (GLint i = 0; i < uniform_count; ++i) {
                GLsizei length;
                GLint size;
                GLenum type;
                
                glGetActiveUniform(program, i, max_name_length, &length, &size, &type, name_buffer.data());
                
                GLint block_index;
                glGetActiveUniformsiv(program, 1, reinterpret_cast<GLuint*>(&i), GL_UNIFORM_BLOCK_INDEX, &block_index);
                
                if (block_index >= 0) {
                    continue;
                }
                
                std::string name(name_buffer.data());
                
                if (name.find('[') != std::string::npos) {
                    name = name.substr(0, name.find('['));
                }
                
                uniform_type uniform_type = gl_type_to_uniform_type(type);
                
                if (is_sampler_type(type)) {
                    texture_info tex_info;
                    tex_info.name = name;
                    tex_info.type = uniform_type;
                    tex_info.binding = static_cast<uint32_t>(size);
                    tex_info.array_size = static_cast<uint32_t>(size);
                    tex_info.set = 0;
                    
                    GLint location;
                    glGetActiveUniformsiv(program, 1, reinterpret_cast<GLuint*>(&i), GL_LOCATION, &location);
                    if (location >= 0) {
                        tex_info.binding = static_cast<uint32_t>(location);
                    }
                    
                    data.textures.push_back(tex_info);
                    data.texture_bindings[name] = static_cast<uint32_t>(data.textures.size() - 1);
                }
                else if (is_image_type(type)) {
                    texture_info img_info;
                    img_info.name = name;
                    img_info.type = uniform_type;
                    img_info.binding = static_cast<uint32_t>(size);
                    img_info.array_size = static_cast<uint32_t>(size);
                    img_info.set = 0;
                    
                    GLint location;
                    glGetActiveUniformsiv(program, 1, reinterpret_cast<GLuint*>(&i), GL_LOCATION, &location);
                    if (location >= 0) {
                        img_info.binding = static_cast<uint32_t>(location);
                    }
                    
                    data.images.push_back(img_info);
                }
            }
        }
        
        static void reflect_uniform_blocks(GLuint program, shader_reflection_data& data) {
            GLint block_count;
            glGetProgramiv(program, GL_ACTIVE_UNIFORM_BLOCKS, &block_count);
            
            if (block_count <= 0) return;
            
            GLint max_name_length;
            glGetProgramiv(program, GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH, &max_name_length);
            std::vector<char> name_buffer(max_name_length);
            
            for (GLint i = 0; i < block_count; ++i) {
                uniform_buffer_info block_info;
                
                GLsizei length;
                glGetActiveUniformBlockName(program, i, max_name_length, &length, name_buffer.data());
                block_info.name = std::string(name_buffer.data());
                
                GLint binding;
                glGetActiveUniformBlockiv(program, i, GL_UNIFORM_BLOCK_BINDING, &binding);
                block_info.binding = static_cast<uint32_t>(binding);
                
                GLint size;
                glGetActiveUniformBlockiv(program, i, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
                block_info.size = static_cast<uint32_t>(size);
                block_info.set = 0;
                
                GLint member_count;
                glGetActiveUniformBlockiv(program, i, GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS, &member_count);
                
                std::vector<GLint> indices(member_count);
                glGetActiveUniformBlockiv(program, i, GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES, indices.data());
                
                GLint max_member_name_length;
                glGetProgramiv(program, GL_ACTIVE_UNIFORM_MAX_LENGTH, &max_member_name_length);
                std::vector<char> member_name_buffer(max_member_name_length);
                
                for (GLint j = 0; j < member_count; ++j) {
                    uniform_member member;
                    
                    GLsizei member_length;
                    GLint member_size;
                    GLenum member_type;
                    
                    glGetActiveUniform(program, indices[j], max_member_name_length, 
                                      &member_length, &member_size, &member_type, member_name_buffer.data());
                    member.name = std::string(member_name_buffer.data());
                    
                    if (member.name.find('[') != std::string::npos) {
                        member.name = member.name.substr(0, member.name.find('['));
                    }
                    
                    member.type = gl_type_to_uniform_type(member_type);
                    member.array_size = static_cast<uint32_t>(member_size);
                    member.size = get_uniform_type_size(member.type) * member.array_size;
                    
                    GLint offset;
                    glGetActiveUniformsiv(program, 1, reinterpret_cast<GLuint*>(&indices[j]), GL_UNIFORM_OFFSET, &offset);
                    member.offset = static_cast<uint32_t>(offset);
                    
                    block_info.members.push_back(member);
                }
                
                std::sort(block_info.members.begin(), block_info.members.end(),
                         [](const uniform_member& a, const uniform_member& b) {
                             return a.offset < b.offset;
                         });
                
                data.uniform_buffers.push_back(block_info);
                data.uniform_buffer_bindings[block_info.name] = static_cast<uint32_t>(data.uniform_buffers.size() - 1);
            }
        }
        
        static void reflect_shader_storage_blocks(GLuint program, shader_reflection_data& data) {
            GLint ssbo_count = 0;
            glGetProgramInterfaceiv(program, GL_SHADER_STORAGE_BLOCK, GL_ACTIVE_RESOURCES, &ssbo_count);
            
            if (ssbo_count <= 0) return;
            
            for (GLint i = 0; i < ssbo_count; ++i) {
                storage_buffer_info ssbo_info;
                
                GLint name_length;
                glGetProgramResourceName(program, GL_SHADER_STORAGE_BLOCK, i, 256, &name_length, nullptr);
                std::vector<char> name_buffer(name_length + 1);
                glGetProgramResourceName(program, GL_SHADER_STORAGE_BLOCK, i, name_length + 1, nullptr, name_buffer.data());
                ssbo_info.name = std::string(name_buffer.data());
                
                GLint binding;
                GLenum prop = GL_BUFFER_BINDING;
                glGetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, i, 1, &prop, 1, nullptr, &binding);
                ssbo_info.binding = static_cast<uint32_t>(binding);
                
                GLint size;
                prop = GL_BUFFER_DATA_SIZE;
                glGetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, i, 1, &prop, 1, nullptr, &size);
                ssbo_info.size = static_cast<uint32_t>(size);
                ssbo_info.stride = 0;
                ssbo_info.set = 0;
                
                data.storage_buffers.push_back(ssbo_info);
                data.storage_buffer_bindings[ssbo_info.name] = static_cast<uint32_t>(data.storage_buffers.size() - 1);
            }
        }
        
        static void reflect_vertex_inputs(GLuint program, shader_reflection_data& data) {
            GLint input_count;
            glGetProgramiv(program, GL_ACTIVE_ATTRIBUTES, &input_count);
            
            if (input_count <= 0) return;
            
            GLint max_name_length;
            glGetProgramiv(program, GL_ACTIVE_ATTRIBUTE_MAX_LENGTH, &max_name_length);
            std::vector<char> name_buffer(max_name_length);
            
            for (GLint i = 0; i < input_count; ++i) {
                GLsizei length;
                GLint size;
                GLenum type;
                
                glGetActiveAttrib(program, i, max_name_length, &length, &size, &type, name_buffer.data());
                
                std::string name(name_buffer.data());
                
                if (name.substr(0, 3) == "gl_") {
                    continue;
                }
                
                vertex_input_info input_info;
                input_info.name = name;
                input_info.location = static_cast<uint32_t>(i);
                input_info.type = gl_type_to_uniform_type(type);
                input_info.component_count = get_component_count(type);
                
                data.vertex_inputs.push_back(input_info);
            }
        }
        
        static void reflect_fragment_outputs(GLuint program, shader_reflection_data& data) {
            GLint output_count = 0;
            glGetProgramInterfaceiv(program, GL_PROGRAM_OUTPUT, GL_ACTIVE_RESOURCES, &output_count);
            
            if (output_count <= 0) return;
            
            for (GLint i = 0; i < output_count; ++i) {
                GLint name_length;
                glGetProgramResourceName(program, GL_PROGRAM_OUTPUT, i, 256, &name_length, nullptr);
                std::vector<char> name_buffer(name_length + 1);
                glGetProgramResourceName(program, GL_PROGRAM_OUTPUT, i, name_length + 1, nullptr, name_buffer.data());
                
                std::string name(name_buffer.data());
                
                if (name.substr(0, 3) == "gl_") {
                    continue;
                }
                
                fragment_output_info output_info;
                output_info.name = name;
                
                GLint location;
                GLenum prop = GL_LOCATION;
                glGetProgramResourceiv(program, GL_PROGRAM_OUTPUT, i, 1, &prop, 1, nullptr, &location);
                output_info.location = static_cast<uint32_t>(location >= 0 ? location : i);
                
                GLint type;
                prop = GL_TYPE;
                glGetProgramResourceiv(program, GL_PROGRAM_OUTPUT, i, 1, &prop, 1, nullptr, &type);
                output_info.type = gl_type_to_uniform_type(static_cast<GLenum>(type));
                output_info.component_count = get_component_count(static_cast<GLenum>(type));
                
                data.fragment_outputs.push_back(output_info);
            }
        }
        
        static void reflect_compute_work_group_size(GLuint program, shader_reflection_data& data) {
            GLint work_group_size[3];
            glGetProgramiv(program, GL_COMPUTE_WORK_GROUP_SIZE, work_group_size);
            
            data.compute_work_group_size[0] = static_cast<uint32_t>(work_group_size[0]);
            data.compute_work_group_size[1] = static_cast<uint32_t>(work_group_size[1]);
            data.compute_work_group_size[2] = static_cast<uint32_t>(work_group_size[2]);
        }
        
        static uniform_type gl_type_to_uniform_type(GLenum type) {
            switch (type) {
                case GL_BOOL: return uniform_type::bool_;
                case GL_INT: return uniform_type::int_;
                case GL_UNSIGNED_INT: return uniform_type::uint;
                case GL_FLOAT: return uniform_type::float_;
                case GL_DOUBLE: return uniform_type::double_;
                case GL_FLOAT_VEC2: return uniform_type::vec2;
                case GL_FLOAT_VEC3: return uniform_type::vec3;
                case GL_FLOAT_VEC4: return uniform_type::vec4;
                case GL_INT_VEC2: return uniform_type::ivec2;
                case GL_INT_VEC3: return uniform_type::ivec3;
                case GL_INT_VEC4: return uniform_type::ivec4;
                case GL_UNSIGNED_INT_VEC2: return uniform_type::uvec2;
                case GL_UNSIGNED_INT_VEC3: return uniform_type::uvec3;
                case GL_UNSIGNED_INT_VEC4: return uniform_type::uvec4;
                case GL_DOUBLE_VEC2: return uniform_type::dvec2;
                case GL_DOUBLE_VEC3: return uniform_type::dvec3;
                case GL_DOUBLE_VEC4: return uniform_type::dvec4;
                case GL_FLOAT_MAT2: return uniform_type::mat2;
                case GL_FLOAT_MAT3: return uniform_type::mat3;
                case GL_FLOAT_MAT4: return uniform_type::mat4;
                case GL_FLOAT_MAT2x3: return uniform_type::mat2x3;
                case GL_FLOAT_MAT2x4: return uniform_type::mat2x4;
                case GL_FLOAT_MAT3x2: return uniform_type::mat3x2;
                case GL_FLOAT_MAT3x4: return uniform_type::mat3x4;
                case GL_FLOAT_MAT4x2: return uniform_type::mat4x2;
                case GL_FLOAT_MAT4x3: return uniform_type::mat4x3;
                case GL_SAMPLER_1D: return uniform_type::sampler1d;
                case GL_SAMPLER_2D: return uniform_type::sampler2d;
                case GL_SAMPLER_3D: return uniform_type::sampler3d;
                case GL_SAMPLER_CUBE: return uniform_type::sampler_cube;
                case GL_SAMPLER_2D_SHADOW: return uniform_type::sampler2d_shadow;
                case GL_SAMPLER_CUBE_SHADOW: return uniform_type::sampler_cube_shadow;
                case GL_IMAGE_1D: return uniform_type::image1d;
                case GL_IMAGE_2D: return uniform_type::image2d;
                case GL_IMAGE_3D: return uniform_type::image3d;
                case GL_IMAGE_CUBE: return uniform_type::image_cube;
                default: return uniform_type::unknown;
            }
        }
        
        static bool is_sampler_type(GLenum type) {
            switch (type) {
                case GL_SAMPLER_1D:
                case GL_SAMPLER_2D:
                case GL_SAMPLER_3D:
                case GL_SAMPLER_CUBE:
                case GL_SAMPLER_2D_SHADOW:
                case GL_SAMPLER_CUBE_SHADOW:
                case GL_SAMPLER_1D_SHADOW:
                case GL_SAMPLER_1D_ARRAY:
                case GL_SAMPLER_2D_ARRAY:
                case GL_SAMPLER_1D_ARRAY_SHADOW:
                case GL_SAMPLER_2D_ARRAY_SHADOW:
                case GL_SAMPLER_2D_MULTISAMPLE:
                case GL_SAMPLER_2D_MULTISAMPLE_ARRAY:
                case GL_SAMPLER_CUBE_MAP_ARRAY:
                case GL_SAMPLER_CUBE_MAP_ARRAY_SHADOW:
                case GL_SAMPLER_BUFFER:
                case GL_SAMPLER_2D_RECT:
                case GL_SAMPLER_2D_RECT_SHADOW:
                case GL_INT_SAMPLER_1D:
                case GL_INT_SAMPLER_2D:
                case GL_INT_SAMPLER_3D:
                case GL_INT_SAMPLER_CUBE:
                case GL_INT_SAMPLER_1D_ARRAY:
                case GL_INT_SAMPLER_2D_ARRAY:
                case GL_INT_SAMPLER_2D_MULTISAMPLE:
                case GL_INT_SAMPLER_2D_MULTISAMPLE_ARRAY:
                case GL_INT_SAMPLER_CUBE_MAP_ARRAY:
                case GL_INT_SAMPLER_BUFFER:
                case GL_INT_SAMPLER_2D_RECT:
                case GL_UNSIGNED_INT_SAMPLER_1D:
                case GL_UNSIGNED_INT_SAMPLER_2D:
                case GL_UNSIGNED_INT_SAMPLER_3D:
                case GL_UNSIGNED_INT_SAMPLER_CUBE:
                case GL_UNSIGNED_INT_SAMPLER_1D_ARRAY:
                case GL_UNSIGNED_INT_SAMPLER_2D_ARRAY:
                case GL_UNSIGNED_INT_SAMPLER_2D_MULTISAMPLE:
                case GL_UNSIGNED_INT_SAMPLER_2D_MULTISAMPLE_ARRAY:
                case GL_UNSIGNED_INT_SAMPLER_CUBE_MAP_ARRAY:
                case GL_UNSIGNED_INT_SAMPLER_BUFFER:
                case GL_UNSIGNED_INT_SAMPLER_2D_RECT:
                    return true;
                default:
                    return false;
            }
        }
        
        static bool is_image_type(GLenum type) {
            switch (type) {
                case GL_IMAGE_1D:
                case GL_IMAGE_2D:
                case GL_IMAGE_3D:
                case GL_IMAGE_CUBE:
                case GL_IMAGE_1D_ARRAY:
                case GL_IMAGE_2D_ARRAY:
                case GL_IMAGE_2D_MULTISAMPLE:
                case GL_IMAGE_2D_MULTISAMPLE_ARRAY:
                case GL_IMAGE_BUFFER:
                case GL_IMAGE_2D_RECT:
                case GL_INT_IMAGE_1D:
                case GL_INT_IMAGE_2D:
                case GL_INT_IMAGE_3D:
                case GL_INT_IMAGE_CUBE:
                case GL_INT_IMAGE_1D_ARRAY:
                case GL_INT_IMAGE_2D_ARRAY:
                case GL_INT_IMAGE_2D_MULTISAMPLE:
                case GL_INT_IMAGE_2D_MULTISAMPLE_ARRAY:
                case GL_INT_IMAGE_BUFFER:
                case GL_INT_IMAGE_2D_RECT:
                case GL_UNSIGNED_INT_IMAGE_1D:
                case GL_UNSIGNED_INT_IMAGE_2D:
                case GL_UNSIGNED_INT_IMAGE_3D:
                case GL_UNSIGNED_INT_IMAGE_CUBE:
                case GL_UNSIGNED_INT_IMAGE_1D_ARRAY:
                case GL_UNSIGNED_INT_IMAGE_2D_ARRAY:
                case GL_UNSIGNED_INT_IMAGE_2D_MULTISAMPLE:
                case GL_UNSIGNED_INT_IMAGE_2D_MULTISAMPLE_ARRAY:
                case GL_UNSIGNED_INT_IMAGE_BUFFER:
                case GL_UNSIGNED_INT_IMAGE_2D_RECT:
                    return true;
                default:
                    return false;
            }
        }
        
        static uint32_t get_component_count(GLenum type) {
            switch (type) {
                case GL_BOOL:
                case GL_INT:
                case GL_UNSIGNED_INT:
                case GL_FLOAT:
                case GL_DOUBLE:
                    return 1;
                case GL_FLOAT_VEC2:
                case GL_INT_VEC2:
                case GL_UNSIGNED_INT_VEC2:
                case GL_DOUBLE_VEC2:
                    return 2;
                case GL_FLOAT_VEC3:
                case GL_INT_VEC3:
                case GL_UNSIGNED_INT_VEC3:
                case GL_DOUBLE_VEC3:
                    return 3;
                case GL_FLOAT_VEC4:
                case GL_INT_VEC4:
                case GL_UNSIGNED_INT_VEC4:
                case GL_DOUBLE_VEC4:
                    return 4;
                default:
                    return 1;
            }
        }
    };

}
}

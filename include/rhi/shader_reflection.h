#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "types.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <optional>
#include <variant>
#include <cstdint>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    enum class uniform_type {
        unknown,
        bool_,
        int_,
        uint,
        float_,
        double_,
        vec2,
        vec3,
        vec4,
        ivec2,
        ivec3,
        ivec4,
        uvec2,
        uvec3,
        uvec4,
        dvec2,
        dvec3,
        dvec4,
        mat2,
        mat3,
        mat4,
        mat2x3,
        mat2x4,
        mat3x2,
        mat3x4,
        mat4x2,
        mat4x3,
        sampler1d,
        sampler2d,
        sampler3d,
        sampler_cube,
        sampler2d_shadow,
        sampler_cube_shadow,
        image1d,
        image2d,
        image3d,
        image_cube,
        uniform_buffer,
        shader_storage_buffer
    };

    struct uniform_member {
        std::string name;
        uniform_type type;
        uint32_t offset;
        uint32_t size;
        uint32_t array_size;
        std::vector<uniform_member> members;
    };

    struct uniform_buffer_info {
        std::string name;
        uint32_t binding;
        uint32_t size;
        uint32_t set;
        std::vector<uniform_member> members;
    };

    struct texture_info {
        std::string name;
        uniform_type type;
        uint32_t binding;
        uint32_t set;
        uint32_t array_size;
    };

    struct storage_buffer_info {
        std::string name;
        uint32_t binding;
        uint32_t set;
        uint32_t size;
        uint32_t stride;
    };

    struct vertex_input_info {
        std::string name;
        uint32_t location;
        uniform_type type;
        uint32_t component_count;
    };

    struct fragment_output_info {
        std::string name;
        uint32_t location;
        uniform_type type;
        uint32_t component_count;
    };

    struct shader_reflection_data {
        std::vector<uniform_buffer_info> uniform_buffers;
        std::vector<texture_info> textures;
        std::vector<texture_info> images;
        std::vector<storage_buffer_info> storage_buffers;
        std::vector<vertex_input_info> vertex_inputs;
        std::vector<fragment_output_info> fragment_outputs;
        
        std::unordered_map<std::string, uint32_t> uniform_buffer_bindings;
        std::unordered_map<std::string, uint32_t> texture_bindings;
        std::unordered_map<std::string, uint32_t> storage_buffer_bindings;
        
        uint32_t push_constant_size = 0;
        uint32_t compute_work_group_size[3] = {1, 1, 1};
        
        void clear() {
            uniform_buffers.clear();
            textures.clear();
            images.clear();
            storage_buffers.clear();
            vertex_inputs.clear();
            fragment_outputs.clear();
            uniform_buffer_bindings.clear();
            texture_bindings.clear();
            storage_buffer_bindings.clear();
            push_constant_size = 0;
            compute_work_group_size[0] = 1;
            compute_work_group_size[1] = 1;
            compute_work_group_size[2] = 1;
        }
        
        const uniform_buffer_info* find_uniform_buffer(const std::string& name) const {
            auto it = uniform_buffer_bindings.find(name);
            if (it != uniform_buffer_bindings.end()) {
                return &uniform_buffers[it->second];
            }
            return nullptr;
        }
        
        const texture_info* find_texture(const std::string& name) const {
            auto it = texture_bindings.find(name);
            if (it != texture_bindings.end()) {
                return &textures[it->second];
            }
            return nullptr;
        }
        
        const storage_buffer_info* find_storage_buffer(const std::string& name) const {
            auto it = storage_buffer_bindings.find(name);
            if (it != storage_buffer_bindings.end()) {
                return &storage_buffers[it->second];
            }
            return nullptr;
        }
    };

    inline uint32_t get_uniform_type_size(uniform_type type) {
        switch (type) {
            case uniform_type::bool_:
            case uniform_type::int_:
            case uniform_type::uint:
            case uniform_type::float_:
                return 4;
            case uniform_type::double_:
                return 8;
            case uniform_type::vec2:
            case uniform_type::ivec2:
            case uniform_type::uvec2:
            case uniform_type::dvec2:
                return 8;
            case uniform_type::vec3:
            case uniform_type::ivec3:
            case uniform_type::uvec3:
            case uniform_type::dvec3:
                return 12;
            case uniform_type::vec4:
            case uniform_type::ivec4:
            case uniform_type::uvec4:
            case uniform_type::dvec4:
                return 16;
            case uniform_type::mat2:
                return 16;
            case uniform_type::mat3:
                return 36;
            case uniform_type::mat4:
                return 64;
            case uniform_type::mat2x3:
            case uniform_type::mat3x2:
                return 24;
            case uniform_type::mat2x4:
            case uniform_type::mat4x2:
                return 32;
            case uniform_type::mat3x4:
            case uniform_type::mat4x3:
                return 48;
            default:
                return 0;
        }
    }

    inline uint32_t get_uniform_type_alignment(uniform_type type) {
        switch (type) {
            case uniform_type::bool_:
            case uniform_type::int_:
            case uniform_type::uint:
            case uniform_type::float_:
                return 4;
            case uniform_type::double_:
                return 8;
            case uniform_type::vec2:
            case uniform_type::ivec2:
            case uniform_type::uvec2:
            case uniform_type::dvec2:
                return 8;
            case uniform_type::vec3:
            case uniform_type::ivec3:
            case uniform_type::uvec3:
            case uniform_type::dvec3:
            case uniform_type::vec4:
            case uniform_type::ivec4:
            case uniform_type::uvec4:
            case uniform_type::dvec4:
                return 16;
            case uniform_type::mat2:
            case uniform_type::mat3:
            case uniform_type::mat4:
            case uniform_type::mat2x3:
            case uniform_type::mat2x4:
            case uniform_type::mat3x2:
            case uniform_type::mat3x4:
            case uniform_type::mat4x2:
            case uniform_type::mat4x3:
                return 16;
            default:
                return 4;
        }
    }

    inline std::string uniform_type_to_string(uniform_type type) {
        switch (type) {
            case uniform_type::bool_: return "bool";
            case uniform_type::int_: return "int";
            case uniform_type::uint: return "uint";
            case uniform_type::float_: return "float";
            case uniform_type::double_: return "double";
            case uniform_type::vec2: return "vec2";
            case uniform_type::vec3: return "vec3";
            case uniform_type::vec4: return "vec4";
            case uniform_type::ivec2: return "ivec2";
            case uniform_type::ivec3: return "ivec3";
            case uniform_type::ivec4: return "ivec4";
            case uniform_type::uvec2: return "uvec2";
            case uniform_type::uvec3: return "uvec3";
            case uniform_type::uvec4: return "uvec4";
            case uniform_type::dvec2: return "dvec2";
            case uniform_type::dvec3: return "dvec3";
            case uniform_type::dvec4: return "dvec4";
            case uniform_type::mat2: return "mat2";
            case uniform_type::mat3: return "mat3";
            case uniform_type::mat4: return "mat4";
            case uniform_type::mat2x3: return "mat2x3";
            case uniform_type::mat2x4: return "mat2x4";
            case uniform_type::mat3x2: return "mat3x2";
            case uniform_type::mat3x4: return "mat3x4";
            case uniform_type::mat4x2: return "mat4x2";
            case uniform_type::mat4x3: return "mat4x3";
            case uniform_type::sampler1d: return "sampler1D";
            case uniform_type::sampler2d: return "sampler2D";
            case uniform_type::sampler3d: return "sampler3D";
            case uniform_type::sampler_cube: return "samplerCube";
            case uniform_type::sampler2d_shadow: return "sampler2DShadow";
            case uniform_type::sampler_cube_shadow: return "samplerCubeShadow";
            case uniform_type::image1d: return "image1D";
            case uniform_type::image2d: return "image2D";
            case uniform_type::image3d: return "image3D";
            case uniform_type::image_cube: return "imageCube";
            case uniform_type::uniform_buffer: return "uniform_buffer";
            case uniform_type::shader_storage_buffer: return "shader_storage_buffer";
            default: return "unknown";
        }
    }

}

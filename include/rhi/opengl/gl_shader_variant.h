#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../shader_variant.h"
#include "gl_shader.h"
#include "gl_utils.h"
#include "../../message/print.hpp"
#include <string>
#include <vector>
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
namespace opengl {

    class gl_shader_variant_compiler {
    public:
        static std::unique_ptr<shader> compile_with_defines(
            const std::string& base_source,
            const std::vector<std::string>& defines) {
            
            std::string modified_source = inject_defines(base_source, defines);
            
            try {
                return std::make_unique<gl_shader>(modified_source, "main");
            } catch (const rhi_error& e) {
                print(MES::_err, "<GL_Shader_Variant> 编译失败: " + std::string(e.what()));
                return nullptr;
            }
        }
        
        static std::string inject_defines(const std::string& source,
                                          const std::vector<std::string>& defines) {
            if (defines.empty()) {
                return source;
            }
            
            std::string define_block;
            for (const auto& def : defines) {
                define_block += def + "\n";
            }
            
            size_t version_pos = source.find("#version");
            if (version_pos == std::string::npos) {
                return define_block + source;
            }
            
            size_t version_end = source.find('\n', version_pos);
            if (version_end == std::string::npos) {
                return source + "\n" + define_block;
            }
            
            std::string version_line = source.substr(version_pos, version_end - version_pos + 1);
            std::string rest_of_source = source.substr(version_end + 1);
            
            return version_line + "\n" + define_block + rest_of_source;
        }
        
        static std::shared_ptr<shader_variant_collection> create_variant_collection(
            const std::string& name,
            const std::string& base_source,
            const shader_variant_definition& definition) {
            
            auto compile_func = [](const std::string& src, const std::vector<std::string>& defs) 
                -> std::unique_ptr<shader> {
                return compile_with_defines(src, defs);
            };
            
            return shader_variant_manager::get_instance().create_collection(
                name, base_source, definition, compile_func);
        }
    };

    class gl_shader_variant_cache {
    public:
        gl_shader_variant_cache(const std::string& name,
                                const std::string& base_source,
                                const shader_variant_definition& definition)
            : name_(name) {
            
            collection_ = gl_shader_variant_compiler::create_variant_collection(
                name, base_source, definition);
        }
        
        gl_shader* get_shader(const shader_variant_key& key) {
            if (!collection_) return nullptr;
            
            auto* shader_ptr = collection_->get_or_compile(key);
            if (!shader_ptr) return nullptr;
            
            return dynamic_cast<gl_shader*>(shader_ptr);
        }
        
        gl_shader* get_default_shader() {
            if (!collection_) return nullptr;
            
            auto* shader_ptr = collection_->get_default();
            if (!shader_ptr) return nullptr;
            
            return dynamic_cast<gl_shader*>(shader_ptr);
        }
        
        void clear_cache() {
            if (collection_) {
                collection_->clear_cache();
            }
        }
        
        size_t get_cached_count() const {
            return collection_ ? collection_->get_cached_count() : 0;
        }
        
        const shader_variant_definition& get_definition() const {
            static shader_variant_definition empty_def;
            return collection_ ? collection_->get_definition() : empty_def;
        }
        
        std::shared_ptr<shader_variant_collection> get_collection() const {
            return collection_;
        }

    private:
        std::string name_;
        std::shared_ptr<shader_variant_collection> collection_;
    };

    inline std::string create_pbr_shader_source() {
        return R"(#version 450 core

#pragma vertex
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_texcoord;
#ifdef USE_NORMAL_MAP
layout(location = 3) in vec4 a_tangent;
#endif

out VS_OUT {
    vec3 world_pos;
    vec3 normal;
    vec2 texcoord;
    #ifdef USE_NORMAL_MAP
    mat3 tbn;
    #endif
} vs_out;

uniform mat4 u_model;
uniform mat4 u_view;
uniform mat4 u_projection;
uniform mat3 u_normal_matrix;

void main() {
    vec4 world_pos = u_model * vec4(a_position, 1.0);
    vs_out.world_pos = world_pos.xyz;
    vs_out.normal = normalize(u_normal_matrix * a_normal);
    vs_out.texcoord = a_texcoord;
    
    #ifdef USE_NORMAL_MAP
    vec3 T = normalize(u_normal_matrix * a_tangent.xyz);
    vec3 N = vs_out.normal;
    vec3 B = cross(N, T) * a_tangent.w;
    vs_out.tbn = mat3(T, B, N);
    #endif
    
    gl_Position = u_projection * u_view * world_pos;
}

#pragma fragment
in VS_OUT {
    vec3 world_pos;
    vec3 normal;
    vec2 texcoord;
    #ifdef USE_NORMAL_MAP
    mat3 tbn;
    #endif
} fs_in;

out vec4 frag_color;

uniform vec3 u_camera_pos;
uniform vec3 u_light_dir;
uniform vec3 u_light_color;
uniform float u_light_intensity;

uniform vec4 u_base_color_factor;
uniform float u_metallic_factor;
uniform float u_roughness_factor;
uniform vec3 u_emissive_factor;
uniform float u_occlusion_strength;
uniform float u_normal_scale;

#ifdef USE_BASE_COLOR_MAP
uniform sampler2D u_base_color_map;
#endif
#ifdef USE_METALLIC_MAP
uniform sampler2D u_metallic_map;
#endif
#ifdef USE_ROUGHNESS_MAP
uniform sampler2D u_roughness_map;
#endif
#ifdef USE_NORMAL_MAP
uniform sampler2D u_normal_map;
#endif
#ifdef USE_OCCLUSION_MAP
uniform sampler2D u_occlusion_map;
#endif
#ifdef USE_EMISSIVE_MAP
uniform sampler2D u_emissive_map;
#endif

const float PI = 3.14159265359;

float distribution_ggx(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float num = a2;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;
    return num / denom;
}

float geometry_schlick_ggx(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    float num = NdotV;
    float denom = NdotV * (1.0 - k) + k;
    return num / denom;
}

float geometry_smith(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    float ggx2 = geometry_schlick_ggx(NdotV, roughness);
    float ggx1 = geometry_schlick_ggx(NdotL, roughness);
    return ggx1 * ggx2;
}

vec3 fresnel_schlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

void main() {
    vec4 base_color = u_base_color_factor;
    #ifdef USE_BASE_COLOR_MAP
    base_color *= texture(u_base_color_map, fs_in.texcoord);
    #endif
    
    #if defined(ALPHA_MODE_MASK) && defined(USE_ALPHA_TEST)
    if (base_color.a < u_alpha_cutoff) discard;
    #endif
    
    float metallic = u_metallic_factor;
    #ifdef USE_METALLIC_MAP
    metallic *= texture(u_metallic_map, fs_in.texcoord).r;
    #endif
    
    float roughness = u_roughness_factor;
    #ifdef USE_ROUGHNESS_MAP
    roughness *= texture(u_roughness_map, fs_in.texcoord).g;
    #endif
    
    vec3 N = normalize(fs_in.normal);
    #ifdef USE_NORMAL_MAP
    vec3 normal_sample = texture(u_normal_map, fs_in.texcoord).rgb * 2.0 - 1.0;
    normal_sample.xy *= u_normal_scale;
    N = normalize(fs_in.tbn * normal_sample);
    #endif
    
    float occlusion = 1.0;
    #ifdef USE_OCCLUSION_MAP
    occlusion = texture(u_occlusion_map, fs_in.texcoord).r;
    occlusion = mix(1.0, occlusion, u_occlusion_strength);
    #endif
    
    vec3 emissive = u_emissive_factor;
    #ifdef USE_EMISSIVE_MAP
    emissive *= texture(u_emissive_map, fs_in.texcoord).rgb;
    #endif
    
    vec3 V = normalize(u_camera_pos - fs_in.world_pos);
    vec3 L = normalize(-u_light_dir);
    vec3 H = normalize(V + L);
    
    vec3 F0 = vec3(0.04);
    F0 = mix(F0, base_color.rgb, metallic);
    
    float NDF = distribution_ggx(N, H, roughness);
    float G = geometry_smith(N, V, L, roughness);
    vec3 F = fresnel_schlick(max(dot(H, V), 0.0), F0);
    
    vec3 numerator = NDF * G * F;
    float denominator = 4.0 * max(dot(N, V), 0.0) * max(dot(N, L), 0.0) + 0.0001;
    vec3 specular = numerator / denominator;
    
    vec3 kS = F;
    vec3 kD = vec3(1.0) - kS;
    kD *= 1.0 - metallic;
    
    float NdotL = max(dot(N, L), 0.0);
    vec3 Lo = (kD * base_color.rgb / PI + specular) * u_light_color * u_light_intensity * NdotL;
    
    vec3 ambient = vec3(0.03) * base_color.rgb * occlusion;
    vec3 color = ambient + Lo + emissive;
    
    #ifdef ALPHA_MODE_BLEND
    frag_color = vec4(color, base_color.a);
    #else
    frag_color = vec4(color, 1.0);
    #endif
}
)";
    }

}
}

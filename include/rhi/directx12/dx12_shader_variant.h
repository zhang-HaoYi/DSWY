#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../shader_variant.h"
#include "dx12_shader.h"
#include "dx12_utils.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <memory>
#include <functional>

#pragma comment(lib, "d3dcompiler.lib")

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

    using namespace Microsoft::WRL;

    class dx12_shader_variant_compiler {
    public:
        static std::unique_ptr<shader> compile_with_defines(
            const std::string& base_source,
            const std::vector<std::string>& defines) {
            
            try {
                return std::make_unique<dx12_shader>(base_source, "main");
            } catch (const rhi_error& e) {
                print(MES::_err, "<DX12_Shader_Variant> 编译失败: " + std::string(e.what()));
                return nullptr;
            }
        }
        
        static std::string inject_defines_glsl(const std::string& source,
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
        
        static std::string inject_defines_hlsl(const std::string& source,
                                                const std::vector<std::string>& defines) {
            if (defines.empty()) {
                return source;
            }
            
            std::string define_block;
            for (const auto& def : defines) {
                define_block += def + "\n";
            }
            
            size_t insert_pos = 0;
            
            size_t cbuffer_pos = source.find("cbuffer");
            size_t struct_pos = source.find("struct");
            size_t constant_pos = source.find("ConstantBuffer");
            
            if (cbuffer_pos != std::string::npos) {
                insert_pos = cbuffer_pos;
            } else if (constant_pos != std::string::npos) {
                insert_pos = constant_pos;
            } else if (struct_pos != std::string::npos) {
                insert_pos = struct_pos;
            }
            
            if (insert_pos == 0) {
                return define_block + source;
            }
            
            return source.substr(0, insert_pos) + "\n" + define_block + "\n" + source.substr(insert_pos);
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
        
        static ComPtr<ID3DBlob> compile_hlsl_with_defines(
            const std::string& hlsl_source,
            shader_stage stage,
            const std::vector<std::string>& defines,
            const std::string& entry_point = "main") {
            
            const char* target = nullptr;
            switch (stage) {
                case shader_stage::vertex: target = "vs_5_1"; break;
                case shader_stage::fragment: target = "ps_5_1"; break;
                case shader_stage::geometry: target = "gs_5_1"; break;
                case shader_stage::compute: target = "cs_5_1"; break;
                default: return nullptr;
            }
            
            std::vector<D3D_SHADER_MACRO> macros;
            for (const auto& def : defines) {
                size_t space_pos = def.find(' ');
                if (space_pos != std::string::npos) {
                    std::string name = def.substr(0, space_pos);
                    size_t value_start = def.find_first_not_of(' ', space_pos);
                    std::string value = (value_start != std::string::npos) ? def.substr(value_start) : "1";
                    
                    D3D_SHADER_MACRO macro;
                    macro.Name = _strdup(name.c_str());
                    macro.Definition = _strdup(value.c_str());
                    macros.push_back(macro);
                } else {
                    D3D_SHADER_MACRO macro;
                    macro.Name = _strdup(def.c_str());
                    macro.Definition = "1";
                    macros.push_back(macro);
                }
            }
            D3D_SHADER_MACRO null_macro = { nullptr, nullptr };
            macros.push_back(null_macro);
            
            UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
            flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
            
            ComPtr<ID3DBlob> shader_blob;
            ComPtr<ID3DBlob> error_blob;
            
            HRESULT hr = D3DCompile(
                hlsl_source.c_str(),
                hlsl_source.size(),
                nullptr,
                macros.data(),
                nullptr,
                entry_point.c_str(),
                target,
                flags,
                0,
                &shader_blob,
                &error_blob
            );
            
            for (auto& macro : macros) {
                if (macro.Name) free((void*)macro.Name);
                if (macro.Definition) free((void*)macro.Definition);
            }
            
            if (FAILED(hr)) {
                std::string error_msg;
                if (error_blob) {
                    error_msg = static_cast<const char*>(error_blob->GetBufferPointer());
                }
                print(MES::_err, "<DX12_Shader_Variant> HLSL编译失败: " + error_msg);
                return nullptr;
            }
            
            return shader_blob;
        }
    };

    class dx12_shader_variant_cache {
    public:
        dx12_shader_variant_cache(const std::string& name,
                                  const std::string& base_source,
                                  const shader_variant_definition& definition)
            : name_(name) {
            
            collection_ = dx12_shader_variant_compiler::create_variant_collection(
                name, base_source, definition);
        }
        
        dx12_shader* get_shader(const shader_variant_key& key) {
            if (!collection_) return nullptr;
            
            auto* shader_ptr = collection_->get_or_compile(key);
            if (!shader_ptr) return nullptr;
            
            return dynamic_cast<dx12_shader*>(shader_ptr);
        }
        
        dx12_shader* get_default_shader() {
            if (!collection_) return nullptr;
            
            auto* shader_ptr = collection_->get_default();
            if (!shader_ptr) return nullptr;
            
            return dynamic_cast<dx12_shader*>(shader_ptr);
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

    inline std::string create_pbr_hlsl_source() {
        return R"(
cbuffer PerFrame : register(b0) {
    float4x4 u_view;
    float4x4 u_projection;
    float3 u_camera_pos;
    float _pad0;
    float3 u_light_dir;
    float u_light_intensity;
    float3 u_light_color;
    float _pad1;
};

cbuffer PerObject : register(b1) {
    float4x4 u_model;
    float4x4 u_normal_matrix;
};

cbuffer Material : register(b2) {
    float4 u_base_color_factor;
    float u_metallic_factor;
    float u_roughness_factor;
    float u_normal_scale;
    float u_occlusion_strength;
    float3 u_emissive_factor;
    float u_alpha_cutoff;
};

#ifdef USE_BASE_COLOR_MAP
Texture2D u_base_color_map : register(t0);
SamplerState u_base_color_sampler : register(s0);
#endif

#ifdef USE_METALLIC_MAP
Texture2D u_metallic_map : register(t1);
SamplerState u_metallic_sampler : register(s1);
#endif

#ifdef USE_ROUGHNESS_MAP
Texture2D u_roughness_map : register(t2);
SamplerState u_roughness_sampler : register(s2);
#endif

#ifdef USE_NORMAL_MAP
Texture2D u_normal_map : register(t3);
SamplerState u_normal_sampler : register(s3);
#endif

#ifdef USE_OCCLUSION_MAP
Texture2D u_occlusion_map : register(t4);
SamplerState u_occlusion_sampler : register(s4);
#endif

#ifdef USE_EMISSIVE_MAP
Texture2D u_emissive_map : register(t5);
SamplerState u_emissive_sampler : register(s5);
#endif

struct VSInput {
    float3 position : ATTRIBUTE0;
    float3 normal : ATTRIBUTE1;
    float2 texcoord : ATTRIBUTE2;
#ifdef USE_NORMAL_MAP
    float4 tangent : ATTRIBUTE3;
#endif
};

struct VSOutput {
    float4 position : SV_POSITION;
    float3 world_pos : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 texcoord : TEXCOORD2;
#ifdef USE_NORMAL_MAP
    float3 tangent : TEXCOORD3;
    float3 bitangent : TEXCOORD4;
#endif
};

static const float PI = 3.14159265359;

float DistributionGGX(float3 N, float3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float num = a2;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;
    return num / denom;
}

float GeometrySchlickGGX(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    float num = NdotV;
    float denom = NdotV * (1.0 - k) + k;
    return num / denom;
}

float GeometrySmith(float3 N, float3 V, float3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    float ggx2 = GeometrySchlickGGX(NdotV, roughness);
    float ggx1 = GeometrySchlickGGX(NdotL, roughness);
    return ggx1 * ggx2;
}

float3 FresnelSchlick(float cosTheta, float3 F0) {
    return F0 + (1.0 - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}

VSOutput VSMain(VSInput input) {
    VSOutput output;
    
    float4 world_pos = mul(u_model, float4(input.position, 1.0));
    output.world_pos = world_pos.xyz;
    
    output.normal = normalize(mul((float3x3)u_normal_matrix, input.normal));
    output.texcoord = input.texcoord;
    
#ifdef USE_NORMAL_MAP
    float3 T = normalize(mul((float3x3)u_normal_matrix, input.tangent.xyz));
    float3 N = output.normal;
    float3 B = cross(N, T) * input.tangent.w;
    output.tangent = T;
    output.bitangent = B;
#endif
    
    output.position = mul(u_projection, mul(u_view, world_pos));
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET {
    float4 base_color = u_base_color_factor;
#ifdef USE_BASE_COLOR_MAP
    base_color *= u_base_color_map.Sample(u_base_color_sampler, input.texcoord);
#endif

#if defined(ALPHA_MODE_MASK) && defined(USE_ALPHA_TEST)
    if (base_color.a < u_alpha_cutoff) discard;
#endif

    float metallic = u_metallic_factor;
#ifdef USE_METALLIC_MAP
    metallic *= u_metallic_map.Sample(u_metallic_sampler, input.texcoord).r;
#endif

    float roughness = u_roughness_factor;
#ifdef USE_ROUGHNESS_MAP
    roughness *= u_roughness_map.Sample(u_roughness_sampler, input.texcoord).g;
#endif

    float3 N = normalize(input.normal);
#ifdef USE_NORMAL_MAP
    float3 normal_sample = u_normal_map.Sample(u_normal_sampler, input.texcoord).rgb * 2.0 - 1.0;
    normal_sample.xy *= u_normal_scale;
    float3x3 tbn = float3x3(input.tangent, input.bitangent, input.normal);
    N = normalize(mul(tbn, normal_sample));
#endif

    float occlusion = 1.0;
#ifdef USE_OCCLUSION_MAP
    occlusion = u_occlusion_map.Sample(u_occlusion_sampler, input.texcoord).r;
    occlusion = lerp(1.0, occlusion, u_occlusion_strength);
#endif

    float3 emissive = u_emissive_factor;
#ifdef USE_EMISSIVE_MAP
    emissive *= u_emissive_map.Sample(u_emissive_sampler, input.texcoord).rgb;
#endif

    float3 V = normalize(u_camera_pos - input.world_pos);
    float3 L = normalize(-u_light_dir);
    float3 H = normalize(V + L);

    float3 F0 = float3(0.04, 0.04, 0.04);
    F0 = lerp(F0, base_color.rgb, metallic);

    float NDF = DistributionGGX(N, H, roughness);
    float G = GeometrySmith(N, V, L, roughness);
    float3 F = FresnelSchlick(max(dot(H, V), 0.0), F0);

    float3 numerator = NDF * G * F;
    float denominator = 4.0 * max(dot(N, V), 0.0) * max(dot(N, L), 0.0) + 0.0001;
    float3 specular = numerator / denominator;

    float3 kS = F;
    float3 kD = float3(1.0, 1.0, 1.0) - kS;
    kD *= 1.0 - metallic;

    float NdotL = max(dot(N, L), 0.0);
    float3 Lo = (kD * base_color.rgb / PI + specular) * u_light_color * u_light_intensity * NdotL;

    float3 ambient = float3(0.03, 0.03, 0.03) * base_color.rgb * occlusion;
    float3 color = ambient + Lo + emissive;

#ifdef ALPHA_MODE_BLEND
    return float4(color, base_color.a);
#else
    return float4(color, 1.0);
#endif
}
)";
    }

}
}

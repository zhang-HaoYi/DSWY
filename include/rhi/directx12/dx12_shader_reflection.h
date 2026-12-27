#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// dx12_shader_reflection.h - DirectX 12 着色器反射独立封装
//
// 对齐 gl_shader_reflection.h（gl_shader_reflector）的职责：把着色器字节码
// 反射为统一 shader_reflection_data（uniform buffer / texture / storage buffer /
// 顶点输入 / 片元输出 / push constant 大小），供描述符布局、根签名等上层使用。
//
// 与 GL 的差异（DX 原生写法，RHI 抽象接口抹平）：
//   - 输入是已编译的 D3D12_SHADER_BYTECODE（HLSL 字节码），而非 GL program
//   - 用 D3DReflect + ID3D11ShaderReflection 反射 DXBC（与 dx12_pipeline.h
//     内嵌的 create_compute_root_signature 反射逻辑一致，此处收敛为独立封装）
//   - CBV（cbuffer）→ uniform_buffer_info；SRV（Texture）→ texture_info；
//     UAV（RW*）→ storage_buffer_info / images；签名（SV_*）→ vertex_inputs /
//     fragment_outputs（跳过系统值，对齐 GL 的 gl_ 前缀过滤）
//
// 依赖：d3dcompiler（D3DReflect）、d3d11shader（ID3D11ShaderReflection）

#include "../shader_reflection.h"
#include "dx12_utils.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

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

    using Microsoft::WRL::ComPtr;

    class dx12_shader_reflector {
    public:
        // 反射单个着色器阶段字节码，产出统一 shader_reflection_data
        static shader_reflection_data reflect(D3D12_SHADER_BYTECODE bytecode) {
            shader_reflection_data data;

            if (!bytecode.pShaderBytecode || bytecode.BytecodeLength == 0) {
                print(MES::_war, "<DX12_Shader_Reflector> 字节码为空，反射返回空数据");
                return data;
            }

            ComPtr<ID3D11ShaderReflection> reflector;
            HRESULT hr = D3DReflect(bytecode.pShaderBytecode, bytecode.BytecodeLength,
                                    IID_PPV_ARGS(&reflector));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Shader_Reflector> D3DReflect 失败: HR=0x" +
                      std::to_string(static_cast<unsigned long>(hr)));
                return data;
            }

            D3D11_SHADER_DESC shader_desc;
            hr = reflector->GetDesc(&shader_desc);
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Shader_Reflector> GetDesc 失败");
                return data;
            }

            // 1) 资源绑定（CBV / SRV / UAV / Sampler）
            for (UINT i = 0; i < shader_desc.BoundResources; ++i) {
                D3D11_SHADER_INPUT_BIND_DESC bind_desc;
                if (FAILED(reflector->GetResourceBindingDesc(i, &bind_desc))) continue;

                switch (bind_desc.Type) {
                    case D3D_SIT_CBUFFER:
                        reflect_constant_buffer(reflector.Get(), bind_desc, data);
                        break;
                    case D3D_SIT_TEXTURE:
                        reflect_texture(bind_desc, data);
                        break;
                    case D3D_SIT_UAV_RWTYPED:
                        reflect_image(bind_desc, data);
                        break;
                    case D3D_SIT_UAV_RWSTRUCTURED:
                    case D3D_SIT_UAV_RWBYTEADDRESS:
                    case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                        reflect_storage_buffer(bind_desc, data);
                        break;
                    case D3D_SIT_SAMPLER:
                    default:
                        // 采样器在 shader_reflection_data 中无独立槽位（与 GL 一致，
                        // 采样器并入 texture_info）；其他类型忽略
                        break;
                }
            }

            // 2) 顶点输入 / 片元输出签名（跳过 SV_ 系统值，对齐 GL 的 gl_ 过滤）
            reflect_signature_inputs(reflector.Get(), shader_desc, data);
            reflect_signature_outputs(reflector.Get(), shader_desc, data);

            return data;
        }

        // 便捷：反射一个着色器阶段并合并到已有数据（供 dx12_shader 多阶段合并）
        static void reflect_into(D3D12_SHADER_BYTECODE bytecode, shader_reflection_data& out) {
            shader_reflection_data stage_data = reflect(bytecode);

            // 追加合并（阶段之间资源名可能重复，后者追加；调用方按阶段独立资源语义使用）
            out.uniform_buffers.insert(out.uniform_buffers.end(),
                                       stage_data.uniform_buffers.begin(),
                                       stage_data.uniform_buffers.end());
            out.textures.insert(out.textures.end(),
                                stage_data.textures.begin(), stage_data.textures.end());
            out.images.insert(out.images.end(),
                              stage_data.images.begin(), stage_data.images.end());
            out.storage_buffers.insert(out.storage_buffers.end(),
                                       stage_data.storage_buffers.begin(),
                                       stage_data.storage_buffers.end());
            out.vertex_inputs.insert(out.vertex_inputs.end(),
                                     stage_data.vertex_inputs.begin(),
                                     stage_data.vertex_inputs.end());
            out.fragment_outputs.insert(out.fragment_outputs.end(),
                                        stage_data.fragment_outputs.begin(),
                                        stage_data.fragment_outputs.end());
        }

    private:
        // ---- cbuffer → uniform_buffer_info（含成员反射）----
        static void reflect_constant_buffer(ID3D11ShaderReflection* reflector,
                                            const D3D11_SHADER_INPUT_BIND_DESC& bind_desc,
                                            shader_reflection_data& data) {
            uniform_buffer_info info;
            info.name = bind_desc.Name;
            info.binding = bind_desc.BindPoint;
            info.set = 0;

            ID3D11ShaderReflectionConstantBuffer* cb =
                reflector->GetConstantBufferByName(bind_desc.Name);
            if (cb) {
                D3D11_SHADER_BUFFER_DESC buf_desc;
                if (SUCCEEDED(cb->GetDesc(&buf_desc))) {
                    info.size = buf_desc.Size;

                    for (UINT j = 0; j < buf_desc.Variables; ++j) {
                        ID3D11ShaderReflectionVariable* var = cb->GetVariableByIndex(j);
                        if (!var) continue;

                        D3D11_SHADER_VARIABLE_DESC var_desc;
                        if (FAILED(var->GetDesc(&var_desc))) continue;

                        uniform_member member;
                        member.name = var_desc.Name;
                        member.offset = var_desc.StartOffset;
                        member.size = var_desc.Size;

                        ID3D11ShaderReflectionType* type = var->GetType();
                        if (type) {
                            D3D11_SHADER_TYPE_DESC type_desc;
                            if (SUCCEEDED(type->GetDesc(&type_desc))) {
                                member.type = svt_to_uniform_type(type_desc);
                                member.array_size = type_desc.Elements > 1
                                    ? static_cast<uint32_t>(type_desc.Elements) : 1;
                            }
                        }
                        info.members.push_back(std::move(member));
                    }
                }
            }

            data.uniform_buffers.push_back(info);
            data.uniform_buffer_bindings[info.name] =
                static_cast<uint32_t>(data.uniform_buffers.size() - 1);

            // push constant 语义：单 cbuffer 时以其大小作为 push_constant_size
            // （DX12 计算路径的 cbuffer 通常即根常量，见 dx12_pipeline 根常量反射）
            if (data.uniform_buffers.size() == 1) {
                data.push_constant_size = info.size;
            }
        }

        // ---- Texture（SRV）→ texture_info ----
        static void reflect_texture(const D3D11_SHADER_INPUT_BIND_DESC& bind_desc,
                                    shader_reflection_data& data) {
            texture_info info;
            info.name = bind_desc.Name;
            info.type = uniform_type::sampler2d;  // DXBC 不区分具体纹理维度，统一 sampler
            info.binding = bind_desc.BindPoint;
            info.set = 0;
            info.array_size = bind_desc.BindCount > 1 ? bind_desc.BindCount : 1;

            data.textures.push_back(info);
            data.texture_bindings[info.name] =
                static_cast<uint32_t>(data.textures.size() - 1);
        }

        // ---- RWTexture（UAV_RWTYPED）→ images ----
        static void reflect_image(const D3D11_SHADER_INPUT_BIND_DESC& bind_desc,
                                  shader_reflection_data& data) {
            texture_info info;
            info.name = bind_desc.Name;
            info.type = uniform_type::image2d;
            info.binding = bind_desc.BindPoint;
            info.set = 0;
            info.array_size = bind_desc.BindCount > 1 ? bind_desc.BindCount : 1;

            data.images.push_back(info);
        }

        // ---- RWStructuredBuffer / RWByteAddressBuffer（UAV）→ storage_buffer_info ----
        static void reflect_storage_buffer(const D3D11_SHADER_INPUT_BIND_DESC& bind_desc,
                                           shader_reflection_data& data) {
            storage_buffer_info info;
            info.name = bind_desc.Name;
            info.binding = bind_desc.BindPoint;
            info.set = 0;
            // DXBC 反射不直接给出字节数/步长，保留 0 由描述符绑定层按实际 buffer 提供
            info.size = 0;
            info.stride = 0;

            data.storage_buffers.push_back(info);
            data.storage_buffer_bindings[info.name] =
                static_cast<uint32_t>(data.storage_buffers.size() - 1);
        }

        // ---- 输入签名 → vertex_input_info（跳过 SV_ 系统值）----
        static void reflect_signature_inputs(ID3D11ShaderReflection* reflector,
                                             const D3D11_SHADER_DESC& desc,
                                             shader_reflection_data& data) {
            for (UINT i = 0; i < desc.InputParameters; ++i) {
                D3D11_SIGNATURE_PARAMETER_DESC sig;
                if (FAILED(reflector->GetInputParameterDesc(i, &sig))) continue;

                std::string name = sig.SemanticName;
                if (name.rfind("SV_", 0) == 0) continue;  // 跳过系统值

                vertex_input_info info;
                info.name = name + (sig.SemanticIndex > 0 ? "_" + std::to_string(sig.SemanticIndex) : "");
                info.location = sig.SemanticIndex;
                info.type = component_type_to_uniform_type(sig.ComponentType);
                info.component_count = component_mask_count(sig.Mask);

                data.vertex_inputs.push_back(info);
            }
        }

        // ---- 输出签名 → fragment_output_info（跳过 SV_ 系统值）----
        static void reflect_signature_outputs(ID3D11ShaderReflection* reflector,
                                              const D3D11_SHADER_DESC& desc,
                                              shader_reflection_data& data) {
            for (UINT i = 0; i < desc.OutputParameters; ++i) {
                D3D11_SIGNATURE_PARAMETER_DESC sig;
                if (FAILED(reflector->GetOutputParameterDesc(i, &sig))) continue;

                std::string name = sig.SemanticName;
                if (name.rfind("SV_", 0) == 0) continue;  // 跳过系统值

                fragment_output_info info;
                info.name = name + (sig.SemanticIndex > 0 ? "_" + std::to_string(sig.SemanticIndex) : "");
                info.location = sig.SemanticIndex;
                info.type = component_type_to_uniform_type(sig.ComponentType);
                info.component_count = component_mask_count(sig.Mask);

                data.fragment_outputs.push_back(info);
            }
        }

        // ---- D3D_SHADER_VARIABLE_TYPE / CLASS → rhi::uniform_type ----
        static uniform_type svt_to_uniform_type(const D3D11_SHADER_TYPE_DESC& t) {
            switch (t.Class) {
                case D3D_SVC_SCALAR:
                    switch (t.Type) {
                        case D3D_SVT_BOOL: return uniform_type::bool_;
                        case D3D_SVT_INT: return uniform_type::int_;
                        case D3D_SVT_UINT: return uniform_type::uint;
                        case D3D_SVT_FLOAT: return uniform_type::float_;
                        case D3D_SVT_DOUBLE: return uniform_type::double_;
                        default: return uniform_type::unknown;
                    }
                case D3D_SVC_VECTOR:
                    switch (t.Type) {
                        case D3D_SVT_FLOAT:
                            switch (t.Columns) {
                                case 2: return uniform_type::vec2;
                                case 3: return uniform_type::vec3;
                                case 4: return uniform_type::vec4;
                                default: return uniform_type::float_;
                            }
                        case D3D_SVT_INT:
                            switch (t.Columns) {
                                case 2: return uniform_type::ivec2;
                                case 3: return uniform_type::ivec3;
                                case 4: return uniform_type::ivec4;
                                default: return uniform_type::int_;
                            }
                        case D3D_SVT_UINT:
                            switch (t.Columns) {
                                case 2: return uniform_type::uvec2;
                                case 3: return uniform_type::uvec3;
                                case 4: return uniform_type::uvec4;
                                default: return uniform_type::uint;
                            }
                        case D3D_SVT_DOUBLE:
                            switch (t.Columns) {
                                case 2: return uniform_type::dvec2;
                                case 3: return uniform_type::dvec3;
                                case 4: return uniform_type::dvec4;
                                default: return uniform_type::double_;
                            }
                        default: return uniform_type::unknown;
                    }
                case D3D_SVC_MATRIX_ROWS:
                case D3D_SVC_MATRIX_COLUMNS: {
                    // 行 x 列：对齐 get_uniform_type_size 的矩阵命名（matR x C）
                    const uint32_t r = t.Rows, c = t.Columns;
                    if (r == 2 && c == 2) return uniform_type::mat2;
                    if (r == 3 && c == 3) return uniform_type::mat3;
                    if (r == 4 && c == 4) return uniform_type::mat4;
                    if (r == 2 && c == 3) return uniform_type::mat2x3;
                    if (r == 2 && c == 4) return uniform_type::mat2x4;
                    if (r == 3 && c == 2) return uniform_type::mat3x2;
                    if (r == 3 && c == 4) return uniform_type::mat3x4;
                    if (r == 4 && c == 2) return uniform_type::mat4x2;
                    if (r == 4 && c == 3) return uniform_type::mat4x3;
                    return uniform_type::unknown;
                }
                case D3D_SVC_OBJECT:
                    return uniform_type::sampler2d;
                default:
                    return uniform_type::unknown;
            }
        }

        // ---- D3D_REGISTER_COMPONENT_TYPE → rhi::uniform_type ----
        static uniform_type component_type_to_uniform_type(D3D_REGISTER_COMPONENT_TYPE type) {
            switch (type) {
                case D3D_REGISTER_COMPONENT_FLOAT32: return uniform_type::float_;
                case D3D_REGISTER_COMPONENT_SINT32: return uniform_type::int_;
                case D3D_REGISTER_COMPONENT_UINT32: return uniform_type::uint;
                default: return uniform_type::unknown;
            }
        }

        // ---- 签名 Mask 位计数（每 bit 一组件，最多 4）----
        static uint32_t component_mask_count(BYTE mask) {
            uint32_t count = 0;
            for (uint32_t i = 0; i < 4; ++i) {
                if (mask & (1u << i)) ++count;
            }
            return count;
        }
    };

}
}

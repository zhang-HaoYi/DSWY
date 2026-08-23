#pragma once

#include "../resources.h"
#include "../descriptor_set.h"
#include "../types.h"
#include "dx12_utils.h"
#include "dx12_shader.h"
#include "dx12_resources.h"
#include "dx12_descriptor_set.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <memory>
#include <vector>
#include <unordered_map>

namespace rhi {
namespace directx12 {

    class dx12_pipeline_layout : public pipeline_layout {
    public:
        dx12_pipeline_layout(ID3D12Device* device) : m_device(device) {
            print(MES::_log, "<DX12_Pipeline_Layout> 创建管线布局");
        }

        ~dx12_pipeline_layout() override {
            print(MES::_log, "<DX12_Pipeline_Layout> 销毁管线布局");
        }

        void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) override {
            if (set_index >= m_descriptor_sets.size()) {
                m_descriptor_sets.resize(set_index + 1, nullptr);
            }
            m_descriptor_sets[set_index] = set;
            print(MES::_log, "<DX12_Pipeline_Layout> 绑定描述符集: index=" + std::to_string(set_index));
        }

        descriptor_set* get_descriptor_set(uint32_t set_index = 0) const override {
            if (set_index < m_descriptor_sets.size()) {
                return m_descriptor_sets[set_index];
            }
            return nullptr;
        }

        dx12_descriptor_set* get_dx12_descriptor_set(uint32_t set_index = 0) const {
            if (set_index < m_descriptor_sets.size()) {
                return dynamic_cast<dx12_descriptor_set*>(m_descriptor_sets[set_index]);
            }
            return nullptr;
        }

        ID3D12RootSignature* get_root_signature() const {
            return m_root_signature.Get();
        }

        void create_root_signature() {
            if (m_root_signature) return;

            D3D12_ROOT_SIGNATURE_DESC desc = {};
            desc.NumParameters = 0;
            desc.pParameters = nullptr;
            desc.NumStaticSamplers = 0;
            desc.pStaticSamplers = nullptr;
            desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ComPtr<ID3DBlob> signature_blob;
            ComPtr<ID3DBlob> error_blob;

            HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature_blob, &error_blob);
            dx12_utils::check_hresult(hr, "序列化根签名");

            hr = m_device->CreateRootSignature(0, signature_blob->GetBufferPointer(), 
                                               signature_blob->GetBufferSize(), 
                                               IID_PPV_ARGS(&m_root_signature));
            dx12_utils::check_hresult(hr, "创建根签名");
        }

        void set_root_signature(ID3D12RootSignature* root_sig) {
            m_root_signature = root_sig;
        }

    private:
        ID3D12Device* m_device;
        ComPtr<ID3D12RootSignature> m_root_signature;
        std::vector<descriptor_set*> m_descriptor_sets;
    };

    class dx12_graphics_pipeline : public graphics_pipeline {
    public:
        dx12_graphics_pipeline(ID3D12Device* device, 
                              pipeline_layout* layout,
                              render_pass* render_pass,
                              const graphics_pipeline_create_info& create_info,
                              dx12_shader* vertex_shader = nullptr,
                              dx12_shader* fragment_shader = nullptr)
            : m_device(device), m_create_info(create_info), 
              m_vertex_shader(vertex_shader), m_fragment_shader(fragment_shader) {
            
            print(MES::_inf, "<DX12_Graphics_Pipeline> 创建图形管线: " + create_info.name);

            if (m_vertex_shader) {
                print(MES::_log, "<DX12_Graphics_Pipeline> 关联顶点着色器");
            }
            if (m_fragment_shader) {
                print(MES::_log, "<DX12_Graphics_Pipeline> 关联片段着色器");
            }

            create_pipeline_state(layout, render_pass);
        }

        ~dx12_graphics_pipeline() override {
            print(MES::_log, "<DX12_Graphics_Pipeline> 销毁图形管线");
        }

        ID3D12PipelineState* get_pipeline_state() const {
            return m_pipeline_state.Get();
        }

        const graphics_pipeline_create_info& get_create_info() const {
            return m_create_info;
        }

    private:
        void create_pipeline_state(pipeline_layout* layout,
                                  [[maybe_unused]] render_pass* render_pass) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc = {};

            auto* dx12_layout = dynamic_cast<dx12_pipeline_layout*>(layout);
            if (dx12_layout) {
                dx12_layout->create_root_signature();
                pso_desc.pRootSignature = dx12_layout->get_root_signature();
            }

            if (m_vertex_shader && m_vertex_shader->has_vertex_shader()) {
                pso_desc.VS = m_vertex_shader->get_vertex_bytecode();
            }

            if (m_fragment_shader && m_fragment_shader->has_pixel_shader()) {
                pso_desc.PS = m_fragment_shader->get_pixel_bytecode();
            }

            if (m_vertex_shader && m_vertex_shader->has_geometry_shader()) {
                pso_desc.GS = m_vertex_shader->get_geometry_bytecode();
            }

            std::vector<D3D12_INPUT_ELEMENT_DESC> input_elements;
            for (const auto& attr : m_create_info.vertex_input.attributes) {
                D3D12_INPUT_ELEMENT_DESC element = {};
                element.SemanticName = "ATTRIBUTE";
                element.SemanticIndex = attr.location;
                element.Format = dx12_utils::to_dxgi_vertex_format(attr.format);
                element.InputSlot = attr.binding;
                element.AlignedByteOffset = attr.offset;
                element.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
                element.InstanceDataStepRate = 0;

                for (const auto& binding : m_create_info.vertex_input.bindings) {
                    if (binding.binding == attr.binding) {
                        if (binding.input_rate_instance) {
                            element.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
                            element.InstanceDataStepRate = 1;
                        }
                        break;
                    }
                }

                input_elements.push_back(element);
            }

            pso_desc.InputLayout.pInputElementDescs = input_elements.data();
            pso_desc.InputLayout.NumElements = static_cast<UINT>(input_elements.size());

            pso_desc.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
            pso_desc.PrimitiveTopologyType = get_primitive_topology_type(m_create_info.input_assembly.topology);

            pso_desc.RasterizerState = create_rasterizer_state();
            pso_desc.DepthStencilState = create_depth_stencil_state();
            pso_desc.BlendState = create_blend_state();
            pso_desc.SampleMask = 0xFFFFFFFF;

            pso_desc.NumRenderTargets = 1;
            if (!m_create_info.rendering.color_attachment_formats.empty()) {
                pso_desc.RTVFormats[0] = dx12_utils::to_dxgi_format(m_create_info.rendering.color_attachment_formats[0]);
            } else {
                pso_desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            }

            if (m_create_info.rendering.depth_attachment_format != texture_format::none) {
                pso_desc.DSVFormat = dx12_utils::to_dxgi_format(m_create_info.rendering.depth_attachment_format);
            } else {
                pso_desc.DSVFormat = DXGI_FORMAT_UNKNOWN;
            }

            pso_desc.SampleDesc.Count = 1;
            pso_desc.SampleDesc.Quality = 0;

            HRESULT hr = m_device->CreateGraphicsPipelineState(&pso_desc, IID_PPV_ARGS(&m_pipeline_state));
            dx12_utils::check_hresult(hr, "创建图形管线状态");

            print(MES::_inf, "<DX12_Graphics_Pipeline> 图形管线创建成功");
        }

        D3D12_PRIMITIVE_TOPOLOGY_TYPE get_primitive_topology_type(primitive_topology topology) {
            switch (topology) {
                case primitive_topology::point_list:
                case primitive_topology::line_list:
                case primitive_topology::line_strip:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
                case primitive_topology::triangle_list:
                case primitive_topology::triangle_strip:
                case primitive_topology::triangle_fan:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                case primitive_topology::patch_list:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
                default:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            }
        }

        D3D12_RASTERIZER_DESC create_rasterizer_state() {
            D3D12_RASTERIZER_DESC desc = {};
            desc.FillMode = dx12_utils::to_dx12_fill_mode(m_create_info.rasterization.polygon_mode_);
            desc.CullMode = dx12_utils::to_dx12_cull_mode(m_create_info.rasterization.cull_mode_);
            desc.FrontCounterClockwise = m_create_info.rasterization.front_face_ == front_face::counter_clockwise;
            desc.DepthBias = static_cast<INT>(m_create_info.rasterization.depth_bias_constant_factor);
            desc.DepthBiasClamp = m_create_info.rasterization.depth_bias_clamp;
            desc.SlopeScaledDepthBias = m_create_info.rasterization.depth_bias_slope_factor;
            desc.DepthClipEnable = !m_create_info.rasterization.depth_clamp_enable;
            desc.MultisampleEnable = m_create_info.multisample.rasterization_samples > 1;
            desc.AntialiasedLineEnable = FALSE;
            desc.ForcedSampleCount = 0;
            desc.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

            return desc;
        }

        D3D12_DEPTH_STENCIL_DESC create_depth_stencil_state() {
            D3D12_DEPTH_STENCIL_DESC desc = {};
            desc.DepthEnable = m_create_info.depth_stencil.depth_test_enable;
            desc.DepthWriteMask = m_create_info.depth_stencil.depth_write_enable ? 
                                   D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            desc.DepthFunc = dx12_utils::to_dx12_compare_op(m_create_info.depth_stencil.depth_compare_op);
            desc.StencilEnable = m_create_info.depth_stencil.stencil_test_enable;
            desc.StencilReadMask = static_cast<UINT8>(m_create_info.depth_stencil.front.compare_mask);
            desc.StencilWriteMask = static_cast<UINT8>(m_create_info.depth_stencil.front.write_mask);

            desc.FrontFace.StencilFailOp = dx12_utils::to_dx12_stencil_op(m_create_info.depth_stencil.front.fail_op);
            desc.FrontFace.StencilDepthFailOp = dx12_utils::to_dx12_stencil_op(m_create_info.depth_stencil.front.depth_fail_op);
            desc.FrontFace.StencilPassOp = dx12_utils::to_dx12_stencil_op(m_create_info.depth_stencil.front.pass_op);
            desc.FrontFace.StencilFunc = dx12_utils::to_dx12_compare_op(m_create_info.depth_stencil.front.compare_op_);

            desc.BackFace.StencilFailOp = dx12_utils::to_dx12_stencil_op(m_create_info.depth_stencil.back.fail_op);
            desc.BackFace.StencilDepthFailOp = dx12_utils::to_dx12_stencil_op(m_create_info.depth_stencil.back.depth_fail_op);
            desc.BackFace.StencilPassOp = dx12_utils::to_dx12_stencil_op(m_create_info.depth_stencil.back.pass_op);
            desc.BackFace.StencilFunc = dx12_utils::to_dx12_compare_op(m_create_info.depth_stencil.back.compare_op_);

            return desc;
        }

        D3D12_BLEND_DESC create_blend_state() {
            D3D12_BLEND_DESC desc = {};
            desc.AlphaToCoverageEnable = m_create_info.multisample.alpha_to_coverage_enable;
            desc.IndependentBlendEnable = TRUE;

            for (size_t i = 0; i < m_create_info.color_blend.attachments.size() && i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
                const auto& attachment = m_create_info.color_blend.attachments[i];
                desc.RenderTarget[i].BlendEnable = attachment.blend_enable;
                desc.RenderTarget[i].SrcBlend = dx12_utils::to_dx12_blend_factor(attachment.src_color_blend_factor);
                desc.RenderTarget[i].DestBlend = dx12_utils::to_dx12_blend_factor(attachment.dst_color_blend_factor);
                desc.RenderTarget[i].BlendOp = dx12_utils::to_dx12_blend_op(attachment.color_blend_op);
                desc.RenderTarget[i].SrcBlendAlpha = dx12_utils::to_dx12_blend_factor(attachment.src_alpha_blend_factor);
                desc.RenderTarget[i].DestBlendAlpha = dx12_utils::to_dx12_blend_factor(attachment.dst_alpha_blend_factor);
                desc.RenderTarget[i].BlendOpAlpha = dx12_utils::to_dx12_blend_op(attachment.alpha_blend_op);
                desc.RenderTarget[i].RenderTargetWriteMask = attachment.color_write_mask;
            }

            if (m_create_info.color_blend.attachments.empty()) {
                desc.RenderTarget[0].BlendEnable = FALSE;
                desc.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            }

            return desc;
        }

        ID3D12Device* m_device;
        graphics_pipeline_create_info m_create_info;
        dx12_shader* m_vertex_shader;
        dx12_shader* m_fragment_shader;
        ComPtr<ID3D12PipelineState> m_pipeline_state;
    };

    class dx12_compute_pipeline : public compute_pipeline {
    public:
        dx12_compute_pipeline(ID3D12Device* device, 
                             pipeline_layout* layout,
                             dx12_shader* shader)
            : m_device(device), m_shader(shader) {
            
            print(MES::_log, "<DX12_Compute_Pipeline> 创建计算管线");

            create_pipeline_state(layout);
        }

        ~dx12_compute_pipeline() override {
            print(MES::_log, "<DX12_Compute_Pipeline> 销毁计算管线");
        }

        ID3D12PipelineState* get_pipeline_state() const {
            return m_pipeline_state.Get();
        }

        ID3D12RootSignature* get_root_signature() const {
            return m_root_signature.Get();
        }

    private:
        void create_pipeline_state(pipeline_layout* layout) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc = {};

            auto* dx12_layout = dynamic_cast<dx12_pipeline_layout*>(layout);

            print(MES::_log, "<DX12_Compute_Pipeline> [DEBUG] 检查着色器: m_shader=" + 
                  std::to_string(reinterpret_cast<uintptr_t>(m_shader)));
            
            if (m_shader) {
                bool has_cs = m_shader->has_compute_shader();
                print(MES::_log, "<DX12_Compute_Pipeline> [DEBUG] has_compute_shader=" + 
                      std::to_string(has_cs));
                
                if (has_cs) {
                    pso_desc.CS = m_shader->get_compute_bytecode();
                    print(MES::_log, "<DX12_Compute_Pipeline> [DEBUG] 计算着色器字节码设置成功");

                    print(MES::_log, "<DX12_Compute_Pipeline> [DEBUG] 开始创建根签名");
                    create_compute_root_signature(dx12_layout);
                    pso_desc.pRootSignature = dx12_layout->get_root_signature();
                    print(MES::_log, "<DX12_Compute_Pipeline> [DEBUG] 根签名设置成功");
                } else {
                    print(MES::_war, "<DX12_Compute_Pipeline> [DEBUG] 着色器没有计算着色器阶段!");
                }
            } else {
                print(MES::_err, "<DX12_Compute_Pipeline> [DEBUG] m_shader 为空!");
            }

            HRESULT hr = m_device->CreateComputePipelineState(&pso_desc, IID_PPV_ARGS(&m_pipeline_state));
            dx12_utils::check_hresult(hr, "创建计算管线状态");
        }

        void create_compute_root_signature(dx12_pipeline_layout* layout) {
            print(MES::_log, "<DX12_RS> [DEBUG] 进入 create_compute_root_signature");
            print(MES::_log, "<DX12_RS> [DEBUG] m_shader=" + 
                  std::to_string(reinterpret_cast<uintptr_t>(m_shader)));
            
            if (!m_shader) {
                print(MES::_err, "<DX12_RS> [DEBUG] m_shader 为空，返回");
                return;
            }
            
            bool has_cs = m_shader->has_compute_shader();
            print(MES::_log, "<DX12_RS> [DEBUG] has_compute_shader=" + std::to_string(has_cs));
            
            if (!has_cs) {
                print(MES::_war, "<DX12_RS> [DEBUG] 没有计算着色器，返回");
                return;
            }

            print(MES::_log, "<DX12_RS> [DEBUG] 获取计算着色器字节码");
            auto bytecode = m_shader->get_compute_bytecode();
            print(MES::_log, "<DX12_RS> [DEBUG] 字节码大小=" + std::to_string(bytecode.BytecodeLength));

            ComPtr<ID3D11ShaderReflection> reflector;
            print(MES::_log, "<DX12_RS> [DEBUG] 调用 D3DReflect");
            HRESULT hr = D3DReflect(bytecode.pShaderBytecode, bytecode.BytecodeLength,
                                    IID_PPV_ARGS(&reflector));
            print(MES::_log, "<DX12_RS> [DEBUG] D3DReflect 返回 hr=0x" + 
                  std::to_string(static_cast<unsigned long>(hr)));
            dx12_utils::check_hresult(hr, "反射计算着色器");

            print(MES::_log, "<DX12_RS> [DEBUG] 调用 GetDesc");
            D3D11_SHADER_DESC shader_desc;
            reflector->GetDesc(&shader_desc);
            print(MES::_log, "<DX12_RS> [DEBUG] BoundResources=" + 
                  std::to_string(shader_desc.BoundResources));

            bool has_cbv = false;
            uint32_t cbv_register = 0;
            uint32_t cbv_size = 0;
            uint32_t max_uav_binding = 0;
            uint32_t total_uav_count = 0;

            print(MES::_log, "<DX12_RS> [DEBUG] 开始反射循环, BoundResources=" + 
                  std::to_string(shader_desc.BoundResources));
            
            for (UINT i = 0; i < shader_desc.BoundResources; i++) {
                print(MES::_log, "<DX12_RS> [DEBUG] 处理资源 " + std::to_string(i));
                D3D11_SHADER_INPUT_BIND_DESC bind_desc;
                reflector->GetResourceBindingDesc(i, &bind_desc);
                
                print(MES::_log, "<DX12_RS> [DEBUG]   Name=" + std::string(bind_desc.Name) +
                      " Type=" + std::to_string(bind_desc.Type) +
                      " BindPoint=" + std::to_string(bind_desc.BindPoint) +
                      " BindCount=" + std::to_string(bind_desc.BindCount));

                switch (bind_desc.Type) {
                    case D3D_SIT_CBUFFER: {
                        has_cbv = true;
                        cbv_register = bind_desc.BindPoint;
                        auto* cb = reflector->GetConstantBufferByName(bind_desc.Name);
                        if (cb) {
                            D3D11_SHADER_BUFFER_DESC buf_desc;
                            cb->GetDesc(&buf_desc);
                            cbv_size = buf_desc.Size;
                        }
                        print(MES::_log, "<DX12_RS> CBV: b" +
                              std::to_string(bind_desc.BindPoint) + " " + bind_desc.Name +
                              " size=" + std::to_string(cbv_size) +
                              " (= " + std::to_string(cbv_size/4) + " x32)");
                        break;
                    }
                    case D3D_SIT_UAV_RWBYTEADDRESS:
                    case D3D_SIT_UAV_RWSTRUCTURED:
                    case D3D_SIT_UAV_RWTYPED:
                    case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                        if (bind_desc.BindPoint + bind_desc.BindCount > max_uav_binding) {
                            max_uav_binding = bind_desc.BindPoint + bind_desc.BindCount;
                        }
                        total_uav_count += bind_desc.BindCount;
                        print(MES::_log, "<DX12_RS> UAV: u" +
                              std::to_string(bind_desc.BindPoint) + " (" +
                              bind_desc.Name + ") cnt=" +
                              std::to_string(bind_desc.BindCount));
                        break;
                    default:
                        print(MES::_log, "<DX12_Compute_Pipeline> 反射其他资源: type=" +
                              std::to_string(bind_desc.Type) + " " + bind_desc.Name);
                        break;
                }
            }

            print(MES::_log, "<DX12_RS> [DEBUG] 反射完成: max_uav_binding=" + 
                  std::to_string(max_uav_binding) + " has_cbv=" + std::to_string(has_cbv) +
                  " cbv_size=" + std::to_string(cbv_size));

            std::vector<D3D12_DESCRIPTOR_RANGE> ranges;
            if (max_uav_binding > 0) {
                print(MES::_log, "<DX12_RS> [DEBUG] 创建UAV描述符范围, NumDescriptors=" + 
                      std::to_string(max_uav_binding));
                D3D12_DESCRIPTOR_RANGE range = {};
                range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                range.NumDescriptors = max_uav_binding;
                range.BaseShaderRegister = 0;
                range.RegisterSpace = 0;
                range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
                ranges.push_back(range);
            } else {
                print(MES::_war, "<DX12_RS> [DEBUG] max_uav_binding=0, 不创建UAV描述符范围");
            }

            std::vector<D3D12_ROOT_PARAMETER> root_params;
            if (!ranges.empty()) {
                print(MES::_log, "<DX12_RS> [DEBUG] 添加UAV描述符表到根参数");
                D3D12_ROOT_PARAMETER param = {};
                param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                param.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(ranges.size());
                param.DescriptorTable.pDescriptorRanges = ranges.data();
                param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                root_params.push_back(param);
            }

            if (has_cbv && cbv_size > 0) {
                print(MES::_log, "<DX12_RS> [DEBUG] 添加根常量到根参数, register=b" + 
                      std::to_string(cbv_register) + " Num32BitValues=" + std::to_string(cbv_size / 4));
                D3D12_ROOT_PARAMETER param = {};
                param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
                param.Constants.ShaderRegister = cbv_register;
                param.Constants.RegisterSpace = 0;
                param.Constants.Num32BitValues = cbv_size / 4;
                param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                root_params.push_back(param);
                        print(MES::_log, "<DX12_RS> RootConst: reg=b" +
                      std::to_string(cbv_register) + " vals=" + std::to_string(cbv_size / 4));
            }

            print(MES::_log, "<DX12_RS> [DEBUG] 最终根参数数量=" + std::to_string(root_params.size()));
            print(MES::_log, "<DX12_RS> 最终根签名: params=" +
                  std::to_string(root_params.size()) +
                  " UAV_table(u0-u" + std::to_string(max_uav_binding > 0 ? max_uav_binding - 1 : 0) +
                  ",cnt=" + std::to_string(max_uav_binding) + ")" +
                  (has_cbv ? " + RootConst(b0," + std::to_string(cbv_size/4) + "vals)" : ""));

            D3D12_ROOT_SIGNATURE_DESC root_desc = {};
            root_desc.NumParameters = static_cast<UINT>(root_params.size());
            root_desc.pParameters = root_params.data();
            root_desc.NumStaticSamplers = 0;
            root_desc.pStaticSamplers = nullptr;
            root_desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

            ComPtr<ID3DBlob> signature_blob;
            ComPtr<ID3DBlob> error_blob;
            hr = D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1,
                                             &signature_blob, &error_blob);
            dx12_utils::check_hresult(hr, "序列化计算根签名");

            hr = m_device->CreateRootSignature(0, signature_blob->GetBufferPointer(),
                                               signature_blob->GetBufferSize(),
                                               IID_PPV_ARGS(&m_root_signature));
            dx12_utils::check_hresult(hr, "创建计算根签名");

            if (layout) {
                layout->set_root_signature(m_root_signature.Get());
            }

            print(MES::_log, "<DX12_RS> 根签名创建成功");
        }

        ID3D12Device* m_device;
        dx12_shader* m_shader;
        ComPtr<ID3D12PipelineState> m_pipeline_state;
        ComPtr<ID3D12RootSignature> m_root_signature;
    };

}
}

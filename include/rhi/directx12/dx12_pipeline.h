#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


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
#include <algorithm>
#include <cctype>
#include <cfloat>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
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
            // T15：每次描述符缓存 miss 都走这里；原无条件 print 每次 miss 拼串+日志（热路径日志）。
            RHI_TRACE(verbose, "<DX12_Pipeline_Layout> 绑定描述符集: index=" + std::to_string(set_index));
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

        // SRV 描述符表所在根参数索引（图形管线纹理绑定用；空根签名时无意义）
        uint32_t get_srv_table_root_index() const {
            return m_srv_table_root_index;
        }

        // SRV 描述符表容量（描述符个数）。由反射纹理槽位总数决定，至少 1；
        // 空根签名（未反射到纹理）时为 0。供测试断言「HLSL 声明 t0/t1/t2 ⇒ 3」。
        uint32_t get_srv_table_descriptor_count() const {
            return m_srv_table_descriptor_count;
        }

        // 采样器描述符表所在根参数索引（T4 反哺）
        uint32_t get_sampler_table_root_index() const {
            return m_sampler_table_root_index;
        }

        // 创建图形根签名（T4 反哺扩展）：
        //   refl 为空 ⇒ 保持旧行为：空根签名（仅允许 IA 输入布局），兼容无 uniform 的调用方。
        //   refl 非空 ⇒ 按反射数据构建：
        //     参数0 = 根常量（b0，32 位浮点槽，至少 40 槽以容纳矩阵 + vec4 + float uniform），
        //             VS/PS 全阶段可见，location 即块内的 32 位浮点偏移；
        //     参数1 = SRV 描述符表（t0 起，数量取反射 textures 总数，至少 1），供 bind_graphics_texture；
        //     参数2 = 采样器描述符表（s0，1 个描述符），供 bind_graphics_sampler 动态绑定。
        void create_root_signature(const shader_reflection_data* refl = nullptr) {
            if (m_root_signature) return;

            // 局部容器先于序列化调用存活（D3D12SerializeRootSignature 只读取指针内容）
            std::vector<D3D12_ROOT_PARAMETER> root_params;
            std::vector<D3D12_DESCRIPTOR_RANGE> srv_ranges;
            std::vector<D3D12_DESCRIPTOR_RANGE> sampler_ranges;

            if (refl) {
                // ---- 参数0：根常量（cbuffer b0，跨阶段 uniform）----
                uint32_t num_32bit = k_graphics_root_constant_float_capacity;
                for (const auto& ub : refl->uniform_buffers) {
                    if (ub.binding == 0 && ub.size > 0) {
                        num_32bit = (std::max)(num_32bit, (ub.size + 3u) / 4u);
                        break;
                    }
                }
                D3D12_ROOT_PARAMETER const_param = {};
                const_param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
                const_param.Constants.ShaderRegister = 0;
                const_param.Constants.RegisterSpace = 0;
                const_param.Constants.Num32BitValues = num_32bit;
                const_param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                root_params.push_back(const_param);

                // ---- 参数1：SRV 描述符表（纹理 t0 起）----
                // 数量 = 反射到的纹理槽位总数（至少 1）；本项目 UI 仅 t0 单纹理
                uint32_t srv_count = 0;
                for (const auto& tex : refl->textures) {
                    srv_count += (tex.array_size > 1) ? tex.array_size : 1u;
                }
                srv_count = (std::max)(1u, srv_count);

                D3D12_DESCRIPTOR_RANGE srv_range = {};
                srv_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                srv_range.NumDescriptors = srv_count;
                srv_range.BaseShaderRegister = 0;
                srv_range.RegisterSpace = 0;
                srv_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
                srv_ranges.push_back(srv_range);

                D3D12_ROOT_PARAMETER table_param = {};
                table_param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                table_param.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(srv_ranges.size());
                table_param.DescriptorTable.pDescriptorRanges = srv_ranges.data();
                table_param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                root_params.push_back(table_param);
                m_srv_table_root_index = static_cast<uint32_t>(root_params.size() - 1);
                m_srv_table_descriptor_count = srv_count;

                // ---- 参数2：采样器描述符表（s0，默认线性+CLAMP，可动态替换）----
                D3D12_DESCRIPTOR_RANGE sampler_range = {};
                sampler_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                sampler_range.NumDescriptors = 1;
                sampler_range.BaseShaderRegister = 0;
                sampler_range.RegisterSpace = 0;
                sampler_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
                sampler_ranges.push_back(sampler_range);

                D3D12_ROOT_PARAMETER sampler_param = {};
                sampler_param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                sampler_param.DescriptorTable.NumDescriptorRanges = 1;
                sampler_param.DescriptorTable.pDescriptorRanges = sampler_ranges.data();
                sampler_param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                root_params.push_back(sampler_param);
                m_sampler_table_root_index = static_cast<uint32_t>(root_params.size() - 1);

                print(MES::_log, "<DX12_Pipeline_Layout> 反射式根签名: 根常量(b0," +
                      std::to_string(num_32bit) + "x32) + SRV表(t0," +
                      std::to_string(srv_count) + ") + 采样器表(s0)");
            }

            D3D12_ROOT_SIGNATURE_DESC desc = {};
            desc.NumParameters = static_cast<UINT>(root_params.size());
            desc.pParameters = root_params.empty() ? nullptr : root_params.data();
            desc.NumStaticSamplers = 0;
            desc.pStaticSamplers = nullptr;
            desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ComPtr<ID3DBlob> signature_blob;
            ComPtr<ID3DBlob> error_blob;

            HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature_blob, &error_blob);
            if (FAILED(hr) && error_blob) {
                print(MES::_err, "<DX12_Pipeline_Layout> 根签名序列化错误: " +
                      std::string(static_cast<const char*>(error_blob->GetBufferPointer())));
            }
            dx12_utils::check_hresult(hr, "序列化根签名");

            hr = m_device->CreateRootSignature(0, signature_blob->GetBufferPointer(),
                                               signature_blob->GetBufferSize(),
                                               IID_PPV_ARGS(&m_root_signature));
            if (FAILED(hr)) {
                // 设备移除在此暴露时，真实原因发生在更早的 GPU 操作；打印诊断帮助定位
                HRESULT removed = m_device ? m_device->GetDeviceRemovedReason() : S_OK;
                print(MES::_err, std::string("<DX12_Pipeline_Layout> 创建根签名失败 HR=") +
                      dx12_utils::hresult_to_string(hr) +
                      "，设备移除原因=" + dx12_utils::hresult_to_string(removed));
            }
            dx12_utils::check_hresult(hr, "创建根签名");
        }

        void set_root_signature(ID3D12RootSignature* root_sig) {
            m_root_signature = root_sig;
        }

    private:
        ID3D12Device* m_device;
        ComPtr<ID3D12RootSignature> m_root_signature;
        std::vector<descriptor_set*> m_descriptor_sets;
        uint32_t m_srv_table_root_index = 1;  // 反射式根签名中 SRV 表参数索引（默认1）
        // 反射式根签名中 SRV 表的描述符个数（未反射到纹理时为 0，见 get_srv_table_descriptor_count）
        uint32_t m_srv_table_descriptor_count = 0;
        uint32_t m_sampler_table_root_index = 2;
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

            m_pipeline_layout = layout;
            m_pipeline_render_pass = render_pass;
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

        // T4 反哺：按动态图形状态切换 PSO（按状态签名缓存，命中零创建成本）
        ID3D12PipelineState* get_pipeline_state_for(const dynamic_graphics_state& state) {
            if (state.empty()) return m_pipeline_state.Get();
            const std::string key = make_state_key(state);
            auto it = m_dynamic_pso_cache.find(key);
            if (it != m_dynamic_pso_cache.end()) return it->second.Get();
            graphics_pipeline_create_info info = m_create_info;
            if (state.depth_stencil) info.depth_stencil = *state.depth_stencil;
            if (state.cull_mode_) info.rasterization.cull_mode_ = *state.cull_mode_;
            if (state.front_face_) info.rasterization.front_face_ = *state.front_face_;
            if (state.polygon_mode_) info.rasterization.polygon_mode_ = *state.polygon_mode_;
            if (state.line_width) info.rasterization.line_width = *state.line_width;
            auto pso = build_pipeline_state(info, m_pipeline_layout, m_pipeline_render_pass);
            ID3D12PipelineState* raw = pso.Get();
            m_dynamic_pso_cache.emplace(key, std::move(pso));
            return raw;
        }

    private:
        // 反射名规范化：转大写并剥离反射器附加的 "_<index>" 后缀，
        // 得到 D3D12 输入布局所需的 SemanticName（如 "TEXCOORD"）
        static std::string normalize_semantic_name(const std::string& refl_name, uint32_t location) {
            std::string upper;
            upper.reserve(refl_name.size());
            for (char c : refl_name) upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));

            const std::string suffix = "_" + std::to_string(location);
            if (upper.size() > suffix.size() &&
                upper.compare(upper.size() - suffix.size(), suffix.size(), suffix) == 0) {
                upper.erase(upper.size() - suffix.size());
            }
            return upper;
        }

        static std::string make_state_key(const dynamic_graphics_state& s) {
            std::string key;
            if (s.depth_stencil) {
                const auto& ds = *s.depth_stencil;
                key += "D" + std::to_string(ds.depth_test_enable) + ":" +
                       std::to_string(ds.depth_write_enable) + ":" +
                       std::to_string(static_cast<int>(ds.depth_compare_op)) + ":" +
                       std::to_string(ds.stencil_test_enable) + ":" +
                       std::to_string(static_cast<int>(ds.front.compare_op_)) + ":" +
                       std::to_string(static_cast<int>(ds.front.fail_op)) + ":" +
                       std::to_string(static_cast<int>(ds.front.pass_op)) + ":" +
                       std::to_string(static_cast<int>(ds.front.depth_fail_op)) + ":" +
                       std::to_string(ds.front.reference) + ":" +
                       std::to_string(ds.front.compare_mask) + ":" +
                       std::to_string(ds.front.write_mask) + ";";
            }
            if (s.cull_mode_) key += "C" + std::to_string(static_cast<int>(*s.cull_mode_)) + ";";
            if (s.front_face_) key += "F" + std::to_string(static_cast<int>(*s.front_face_)) + ";";
            if (s.polygon_mode_) key += "P" + std::to_string(static_cast<int>(*s.polygon_mode_)) + ";";
            if (s.line_width) key += "W" + std::to_string(*s.line_width) + ";";
            if (s.point_size) key += "S" + std::to_string(*s.point_size) + ";";
            return key;
        }

        void create_pipeline_state(pipeline_layout* layout, render_pass* render_pass) {
            m_pipeline_state = build_pipeline_state(m_create_info, layout, render_pass);
            print(MES::_inf, "<DX12_Graphics_Pipeline> 图形管线创建成功");
        }

        ComPtr<ID3D12PipelineState> build_pipeline_state(
            const graphics_pipeline_create_info& info,
            pipeline_layout* layout,
            [[maybe_unused]] render_pass* render_pass) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc = {};

            // ===== 合并 VS+PS 反射（供根签名与输入布局共用）=====
            shader_reflection_data refl;
            if (m_vertex_shader && m_vertex_shader->has_vertex_shader()) {
                dx12_shader_reflector::reflect_into(m_vertex_shader->get_vertex_bytecode(), refl);
            }
            if (m_fragment_shader && m_fragment_shader->has_pixel_shader()) {
                dx12_shader_reflector::reflect_into(m_fragment_shader->get_pixel_bytecode(), refl);
            }
            const bool has_refl = !refl.uniform_buffers.empty() || !refl.textures.empty() ||
                                  !refl.vertex_inputs.empty();

            auto* dx12_layout = dynamic_cast<dx12_pipeline_layout*>(layout);
            if (dx12_layout) {
                dx12_layout->create_root_signature(has_refl ? &refl : nullptr);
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

            // ===== 输入布局语义名：按 VS 输入签名顺序与 attributes 顺序对齐 =====
            // 注意：HLSL 语义 POSITION0/TEXCOORD0/COLOR0 的 SemanticIndex 全为 0，
            // 无法按 location 建唯一映射 ⇒ 按声明顺序 zip（attributes 以 location 升序
            // 推入，与 VS 输入签名顺序一致）。vector 存活到 CreateGraphicsPipelineState，
            // SemanticName 指针安全。
            std::vector<std::pair<std::string, UINT>> semantic_by_order;
            semantic_by_order.reserve(refl.vertex_inputs.size());
            for (const auto& vin : refl.vertex_inputs) {
                semantic_by_order.emplace_back(normalize_semantic_name(vin.name, vin.location),
                                               vin.location);
            }

            std::vector<D3D12_INPUT_ELEMENT_DESC> input_elements;
            size_t attr_index = 0;
            for (const auto& attr : info.vertex_input.attributes) {
                D3D12_INPUT_ELEMENT_DESC element = {};
                // 优先用反射语义名（POSITION/TEXCOORD/COLOR + SemanticIndex），
                // 越界回退 "TEXCOORD"+location（D3D 语义匹配大小写不敏感）
                if (attr_index < semantic_by_order.size()) {
                    element.SemanticName = semantic_by_order[attr_index].first.c_str();
                    element.SemanticIndex = semantic_by_order[attr_index].second;
                } else {
                    element.SemanticName = "TEXCOORD";
                    element.SemanticIndex = attr.location;
                }
                ++attr_index;
                element.Format = dx12_utils::to_dxgi_vertex_format(attr.format);
                element.InputSlot = attr.binding;
                element.AlignedByteOffset = attr.offset;
                element.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
                element.InstanceDataStepRate = 0;

                for (const auto& binding : info.vertex_input.bindings) {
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
            pso_desc.PrimitiveTopologyType = get_primitive_topology_type(info.input_assembly.topology);

            pso_desc.RasterizerState = create_rasterizer_state(info);
            pso_desc.DepthStencilState = create_depth_stencil_state(info);
            pso_desc.BlendState = create_blend_state(info);
            pso_desc.SampleMask = 0xFFFFFFFF;

            pso_desc.NumRenderTargets = 1;
            if (!info.rendering.color_attachment_formats.empty()) {
                pso_desc.RTVFormats[0] = dx12_utils::to_dxgi_format(info.rendering.color_attachment_formats[0]);
            } else {
                pso_desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            }

            if (info.rendering.depth_attachment_format != texture_format::none) {
                pso_desc.DSVFormat = dx12_utils::to_dxgi_format(info.rendering.depth_attachment_format);
            } else {
                pso_desc.DSVFormat = DXGI_FORMAT_UNKNOWN;
            }

            pso_desc.SampleDesc.Count = 1;
            pso_desc.SampleDesc.Quality = 0;

            ComPtr<ID3D12PipelineState> pso;
            HRESULT hr = m_device->CreateGraphicsPipelineState(&pso_desc, IID_PPV_ARGS(&pso));
            dx12_utils::check_hresult(hr, "创建图形管线状态");
            return pso;
        }

        D3D12_PRIMITIVE_TOPOLOGY_TYPE get_primitive_topology_type(primitive_topology topology) {
            switch (topology) {
                case primitive_topology::point_list:
                    return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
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

        D3D12_RASTERIZER_DESC create_rasterizer_state(const graphics_pipeline_create_info& info) {
            D3D12_RASTERIZER_DESC desc = {};
            desc.FillMode = dx12_utils::to_dx12_fill_mode(info.rasterization.polygon_mode_);
            desc.CullMode = dx12_utils::to_dx12_cull_mode(info.rasterization.cull_mode_);
            desc.FrontCounterClockwise = info.rasterization.front_face_ == front_face::counter_clockwise;
            desc.DepthBias = static_cast<INT>(info.rasterization.depth_bias_constant_factor);
            desc.DepthBiasClamp = info.rasterization.depth_bias_clamp;
            desc.SlopeScaledDepthBias = info.rasterization.depth_bias_slope_factor;
            desc.DepthClipEnable = !info.rasterization.depth_clamp_enable;
            desc.MultisampleEnable = info.multisample.rasterization_samples > 1;
            desc.AntialiasedLineEnable = FALSE;
            desc.ForcedSampleCount = 0;
            desc.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

            return desc;
        }

        D3D12_DEPTH_STENCIL_DESC create_depth_stencil_state(const graphics_pipeline_create_info& info) {
            D3D12_DEPTH_STENCIL_DESC desc = {};
            desc.DepthEnable = info.depth_stencil.depth_test_enable;
            desc.DepthWriteMask = info.depth_stencil.depth_write_enable ? 
                                   D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            desc.DepthFunc = dx12_utils::to_dx12_compare_op(info.depth_stencil.depth_compare_op);
            desc.StencilEnable = info.depth_stencil.stencil_test_enable;
            desc.StencilReadMask = static_cast<UINT8>(info.depth_stencil.front.compare_mask);
            desc.StencilWriteMask = static_cast<UINT8>(info.depth_stencil.front.write_mask);

            desc.FrontFace.StencilFailOp = dx12_utils::to_dx12_stencil_op(info.depth_stencil.front.fail_op);
            desc.FrontFace.StencilDepthFailOp = dx12_utils::to_dx12_stencil_op(info.depth_stencil.front.depth_fail_op);
            desc.FrontFace.StencilPassOp = dx12_utils::to_dx12_stencil_op(info.depth_stencil.front.pass_op);
            desc.FrontFace.StencilFunc = dx12_utils::to_dx12_compare_op(info.depth_stencil.front.compare_op_);

            desc.BackFace.StencilFailOp = dx12_utils::to_dx12_stencil_op(info.depth_stencil.back.fail_op);
            desc.BackFace.StencilDepthFailOp = dx12_utils::to_dx12_stencil_op(info.depth_stencil.back.depth_fail_op);
            desc.BackFace.StencilPassOp = dx12_utils::to_dx12_stencil_op(info.depth_stencil.back.pass_op);
            desc.BackFace.StencilFunc = dx12_utils::to_dx12_compare_op(info.depth_stencil.back.compare_op_);

            return desc;
        }

        D3D12_BLEND_DESC create_blend_state(const graphics_pipeline_create_info& info) {
            D3D12_BLEND_DESC desc = {};
            desc.AlphaToCoverageEnable = info.multisample.alpha_to_coverage_enable;
            desc.IndependentBlendEnable = TRUE;

            for (size_t i = 0; i < info.color_blend.attachments.size() && i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
                const auto& attachment = info.color_blend.attachments[i];
                desc.RenderTarget[i].BlendEnable = attachment.blend_enable;
                desc.RenderTarget[i].SrcBlend = dx12_utils::to_dx12_blend_factor(attachment.src_color_blend_factor);
                desc.RenderTarget[i].DestBlend = dx12_utils::to_dx12_blend_factor(attachment.dst_color_blend_factor);
                desc.RenderTarget[i].BlendOp = dx12_utils::to_dx12_blend_op(attachment.color_blend_op);
                desc.RenderTarget[i].SrcBlendAlpha = dx12_utils::to_dx12_blend_factor(attachment.src_alpha_blend_factor);
                desc.RenderTarget[i].DestBlendAlpha = dx12_utils::to_dx12_blend_factor(attachment.dst_alpha_blend_factor);
                desc.RenderTarget[i].BlendOpAlpha = dx12_utils::to_dx12_blend_op(attachment.alpha_blend_op);
                desc.RenderTarget[i].RenderTargetWriteMask = attachment.color_write_mask;
            }

            if (info.color_blend.attachments.empty()) {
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
        pipeline_layout* m_pipeline_layout = nullptr;
        render_pass* m_pipeline_render_pass = nullptr;
        std::unordered_map<std::string, ComPtr<ID3D12PipelineState>> m_dynamic_pso_cache;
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

        // 【P6-B R2】DXIL（DXC cs_6_2 native fp16 编译产物）不被 d3dcompiler 的
        // D3DReflect 支持（实测 E_INVALIDARG）⇒ 走 DXC 容器反射
        // （IDxcContainerReflection → DXIL part → ID3D12ShaderReflection）提取与
        // D3DReflect 路径同构的布局字段（UAV 上界 / cbuffer register+size）。
        // 成功填充并返回 true；任何一步失败返回 false（调用方按原错误上抛）。
        // 仅 DSWY_RHI_FP16_HAS_DXC 构建可用；fxc 字节码路径不触达（行为零变化）。
        // T16：DXC 1.10 的 cs_6_10 / dx/linalg 产物同为 DXIL 容器，沿本路径反射；
        // 是否选择 cs_6_10 由 dx12_shader 的 _sm610 标记决定，本函数不感知 profile。
        bool try_dxc_reflect_compute(const D3D12_SHADER_BYTECODE& bytecode,
                                     bool& has_cbv, uint32_t& cbv_register,
                                     uint32_t& cbv_size, uint32_t& max_uav_binding,
                                     uint32_t& total_uav_count) {
#ifdef DSWY_RHI_FP16_HAS_DXC
            auto& dxc_rt = rhi::dxc::load();
            if (!dxc_rt.create) return false;
            IDxcContainerReflection* container = nullptr;
            if (FAILED(dxc_rt.create(CLSID_DxcContainerReflection,
                                     IID_PPV_ARGS(&container))) || !container) {
                return false;
            }
            bool ok = false;
            do {
                // 本机 SDK IDxcContainerReflection::Load 收 IDxcBlob*（非 (ptr,size) 旧式）——
                // 栈上最小 IDxcBlob 视图零拷贝包装既有字节码（COM 约定：客户端只 Release
                // 不 delete；栈对象 AddRef/Release 恒 1/0 安全）
                struct byte_blob_view : IDxcBlob {
                    const void* data;
                    SIZE_T size;
                    byte_blob_view(const void* d, SIZE_T s) : data(d), size(s) {}
                    LPVOID GetBufferPointer() override {
                        return const_cast<LPVOID>(data);
                    }
                    SIZE_T GetBufferSize() override { return size; }
                    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override {
                        return E_NOTIMPL;
                    }
                    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
                    ULONG STDMETHODCALLTYPE Release() override { return 0; }
                } blob_view(bytecode.pShaderBytecode, bytecode.BytecodeLength);
                if (FAILED(container->Load(&blob_view))) {
                    break;
                }
                UINT32 part_count = 0;
                if (FAILED(container->GetPartCount(&part_count))) break;
                // DXIL part fourcc = 'DXIL'（dxcapi.h DXC_PART_DXIL；本地定义防旧 SDK 缺枚举）
                constexpr UINT32 kDxilPart =
                    static_cast<UINT32>('D') | (static_cast<UINT32>('X') << 8) |
                    (static_cast<UINT32>('I') << 16) | (static_cast<UINT32>('L') << 24);
                UINT32 dxil_index = 0;
                bool found = false;
                for (UINT32 i = 0; i < part_count; ++i) {
                    UINT32 kind = 0;
                    if (SUCCEEDED(container->GetPartKind(i, &kind)) && kind == kDxilPart) {
                        dxil_index = i;
                        found = true;
                        break;
                    }
                }
                if (!found) break;
                ID3D12ShaderReflection* reflector = nullptr;
                if (FAILED(container->GetPartReflection(dxil_index,
                                                        IID_PPV_ARGS(&reflector))) || !reflector) {
                    break;
                }
                D3D12_SHADER_DESC desc{};
                if (FAILED(reflector->GetDesc(&desc))) {
                    reflector->Release();
                    break;
                }
                for (UINT i = 0; i < desc.BoundResources; ++i) {
                    D3D12_SHADER_INPUT_BIND_DESC bd{};
                    if (FAILED(reflector->GetResourceBindingDesc(i, &bd))) continue;
                    switch (bd.Type) {
                        case D3D_SIT_CBUFFER: {
                            has_cbv = true;
                            cbv_register = bd.BindPoint;
                            auto* cb = reflector->GetConstantBufferByName(bd.Name);
                            if (cb) {
                                D3D12_SHADER_BUFFER_DESC bdesc{};
                                if (SUCCEEDED(cb->GetDesc(&bdesc))) cbv_size = bdesc.Size;
                            }
                            print(MES::_log, "<DX12_RS> [DXC] CBV: b" +
                                  std::to_string(cbv_register) + " " + bd.Name +
                                  " size=" + std::to_string(cbv_size));
                            break;
                        }
                        case D3D_SIT_UAV_RWBYTEADDRESS:
                        case D3D_SIT_UAV_RWSTRUCTURED:
                        case D3D_SIT_UAV_RWTYPED:
                        case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                            if (bd.BindPoint + bd.BindCount > max_uav_binding) {
                                max_uav_binding = bd.BindPoint + bd.BindCount;
                            }
                            total_uav_count += bd.BindCount;
                            print(MES::_log, "<DX12_RS> [DXC] UAV: u" +
                                  std::to_string(bd.BindPoint) + " (" + bd.Name +
                                  ") cnt=" + std::to_string(bd.BindCount));
                            break;
                        default:
                            break;
                    }
                }
                reflector->Release();
                ok = true;
            } while (false);
            container->Release();
            return ok;
#else
            (void)bytecode; (void)has_cbv; (void)cbv_register;
            (void)cbv_size; (void)max_uav_binding; (void)total_uav_count;
            return false;
#endif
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

            bool has_cbv = false;
            uint32_t cbv_register = 0;
            uint32_t cbv_size = 0;
            uint32_t max_uav_binding = 0;
            uint32_t total_uav_count = 0;

            ComPtr<ID3D11ShaderReflection> reflector;
            print(MES::_log, "<DX12_RS> [DEBUG] 调用 D3DReflect");
            HRESULT hr = D3DReflect(bytecode.pShaderBytecode, bytecode.BytecodeLength,
                                    IID_PPV_ARGS(&reflector));
            print(MES::_log, "<DX12_RS> [DEBUG] D3DReflect 返回 hr=0x" + 
                  std::to_string(static_cast<unsigned long>(hr)));

            if (FAILED(hr)) {
                // 【P6-B R2】DXIL（DXC cs_6_2 native fp16 产物）不被 D3DReflect
                // 支持（实测 E_INVALIDARG）⇒ 走 DXC 容器反射提取同构布局字段；
                // 仍失败才按原错误上抛（fxc 路径 D3DReflect 恒成功 ⇒ 行为零变化）
                const bool ok = try_dxc_reflect_compute(bytecode, has_cbv, cbv_register,
                                                        cbv_size, max_uav_binding,
                                                        total_uav_count);
                if (!ok) {
                    dx12_utils::check_hresult(hr, "反射计算着色器");
                }
            } else {

            print(MES::_log, "<DX12_RS> [DEBUG] 调用 GetDesc");
            D3D11_SHADER_DESC shader_desc;
            reflector->GetDesc(&shader_desc);
            print(MES::_log, "<DX12_RS> [DEBUG] BoundResources=" + 
                  std::to_string(shader_desc.BoundResources));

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
            }  // D3DReflect 成功分支结束（FAILED 走 DXC fallback）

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

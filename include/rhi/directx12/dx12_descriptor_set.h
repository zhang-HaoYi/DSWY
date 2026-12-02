#pragma once

#include "../descriptor_set.h"
#include "dx12_resources.h"
#include "dx12_staging_buffer.h"
#include "dx12_texture_staging.h"
#include "dx12_shader.h"
#include "../../message/print.hpp"
// R3：本头的逐 dispatch / 逐 submit 热路径日志改走 RHI_TRACE（方案 §6 R3）。
// 包含序规则（硬性）：本头【自己直接无条件】包含宏层头 rhi_debug_config.h ——
// 不得依赖任何重头间接带入（statistics.h 一类根本不包含 debug_macros.h）。
// 关闭态该宏层头不拉 print.hpp，且所有 RHI_TRACE 展开为 ((void)0)。
#include "rhi/debug/rhi_debug_config.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <memory>
#include <algorithm>
#include <vector>
#include <map>

namespace rhi {
namespace directx12 {

    using namespace Microsoft::WRL;

    class dx12_descriptor_set_layout : public descriptor_set_layout {
    public:
        dx12_descriptor_set_layout(ID3D12Device* device, const descriptor_set_layout_create_info& create_info)
            : m_device(device), m_create_info(create_info) {
            
            RHI_TRACE(info, "<DX12_Descriptor_Set_Layout> 创建描述符集布局");

            count_descriptor_types();
        }

        ~dx12_descriptor_set_layout() override {
            RHI_TRACE(info, "<DX12_Descriptor_Set_Layout> 销毁描述符集布局");
        }

        const descriptor_set_layout_create_info& get_create_info() const override {
            return m_create_info;
        }

        uint32_t get_cbv_srv_uav_count() const { return m_cbv_srv_uav_count; }
        uint32_t get_sampler_count() const { return m_sampler_count; }

    private:
        void count_descriptor_types() {
            m_cbv_srv_uav_count = 0;
            m_sampler_count = 0;

            for (const auto& binding : m_create_info.bindings) {
                switch (binding.type) {
                    case descriptor_type::uniform_buffer:
                    case descriptor_type::storage_buffer:
                    case descriptor_type::sampled_image:
                    case descriptor_type::storage_image:
                    case descriptor_type::uniform_texel_buffer:
                    case descriptor_type::storage_texel_buffer:
                        m_cbv_srv_uav_count += binding.count;
                        break;
                    case descriptor_type::combined_image_sampler:
                        m_cbv_srv_uav_count += binding.count;
                        m_sampler_count += binding.count;
                        break;
                    case descriptor_type::input_attachment:
                        m_cbv_srv_uav_count += binding.count;
                        break;
                }
            }
        }

        ID3D12Device* m_device;
        descriptor_set_layout_create_info m_create_info;
        uint32_t m_cbv_srv_uav_count = 0;
        uint32_t m_sampler_count = 0;
    };

    class dx12_descriptor_set : public descriptor_set {
    public:
        dx12_descriptor_set(ID3D12Device* device, descriptor_set_layout* layout)
            : m_device(device), m_layout(layout) {
            
            RHI_TRACE(info, "<DX12_Descriptor_Set> 创建描述符集");

            auto* dx12_layout = dynamic_cast<dx12_descriptor_set_layout*>(layout);
            if (dx12_layout) {
                create_descriptor_heaps(dx12_layout);
            } else {
                create_descriptor_heaps_from_generic(layout);
            }
        }

        ~dx12_descriptor_set() override {
            RHI_TRACE(info, "<DX12_Descriptor_Set> 销毁描述符集");
        }

        void write(const std::vector<descriptor_write>& writes) override {
            RHI_TRACE(verbose, "<DX12_DS> write 被调用, 写入数量=" + std::to_string(writes.size()));
            for (const auto& write : writes) {
                binding_data data;
                data.type = write.type;
                data.binding = write.binding;
                data.array_element = write.array_element;
                data.raw = write.raw;

                if (std::holds_alternative<std::unique_ptr<buffer>*>(write.resource)) {
                    auto* buf_ptr = std::get<std::unique_ptr<buffer>*>(write.resource);
                    if (buf_ptr && *buf_ptr) {
                        data.buffer = dynamic_cast<dx12_buffer*>(buf_ptr->get());
                        if (!data.buffer) {
                            data.staging_buffer = dynamic_cast<dx12_staging_buffer*>(buf_ptr->get());
                            RHI_TRACE(verbose, "<DX12_DS> 绑定 staging_buffer 到 binding=" + std::to_string(write.binding));
                        } else {
                            RHI_TRACE(verbose, "<DX12_DS> 绑定 dx12_buffer 到 binding=" + std::to_string(write.binding));
                        }
                    }
                }
                // shared_ptr 版本：用于 forward/backward 共用 GPU buffer 的场景
                else if (std::holds_alternative<std::shared_ptr<buffer>*>(write.resource)) {
                    auto* buf_ptr = std::get<std::shared_ptr<buffer>*>(write.resource);
                    if (buf_ptr && *buf_ptr) {
                        data.buffer = dynamic_cast<dx12_buffer*>(buf_ptr->get());
                        if (!data.buffer) {
                            data.staging_buffer = dynamic_cast<dx12_staging_buffer*>(buf_ptr->get());
                            RHI_TRACE(verbose, "<DX12_DS> 绑定 staging_buffer(shared) 到 binding=" + std::to_string(write.binding));
                        } else {
                            RHI_TRACE(verbose, "<DX12_DS> 绑定 dx12_buffer(shared) 到 binding=" + std::to_string(write.binding));
                        }
                    }
                }
                else if (std::holds_alternative<std::unique_ptr<texture>*>(write.resource)) {
                    auto* tex_ptr = std::get<std::unique_ptr<texture>*>(write.resource);
                    if (tex_ptr && *tex_ptr) {
                        data.texture = dynamic_cast<dx12_texture*>(tex_ptr->get());
                        if (!data.texture) {
                            data.texture_view = dynamic_cast<dx12_texture_view*>(tex_ptr->get());
                        }
                    }
                }
                else if (std::holds_alternative<std::unique_ptr<sampler>*>(write.resource)) {
                    auto* samp_ptr = std::get<std::unique_ptr<sampler>*>(write.resource);
                    if (samp_ptr && *samp_ptr) {
                        data.sampler = dynamic_cast<dx12_sampler*>(samp_ptr->get());
                    }
                }

                m_bindings[write.binding] = std::move(data);
            }

            update_descriptor_heaps();
        }

        void copy_from([[maybe_unused]] const descriptor_set& src,
                      [[maybe_unused]] const std::vector<descriptor_copy>& copies) override {
            RHI_TRACE(info, "<DX12_Descriptor_Set> copy_from 暂未实现");
        }

        descriptor_set_layout* get_layout() const override {
            return m_layout;
        }

        ID3D12DescriptorHeap* get_cbv_srv_uav_heap() const {
            return m_cbv_srv_uav_heap.Get();
        }

        ID3D12DescriptorHeap* get_sampler_heap() const {
            return m_sampler_heap.Get();
        }

        D3D12_GPU_DESCRIPTOR_HANDLE get_cbv_srv_uav_gpu_handle() const {
            if (m_cbv_srv_uav_heap) {
                return m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart();
            }
            return {};
        }

        D3D12_GPU_DESCRIPTOR_HANDLE get_sampler_gpu_handle() const {
            if (m_sampler_heap) {
                return m_sampler_heap->GetGPUDescriptorHandleForHeapStart();
            }
            return {};
        }

        void bind_to_command_list(ID3D12GraphicsCommandList* cmd_list, 
                                   uint32_t root_param_offset = 0,
                                   bool is_compute = false) {
            if (m_cbv_srv_uav_heap) {
                ID3D12DescriptorHeap* heaps[] = { m_cbv_srv_uav_heap.Get() };
                cmd_list->SetDescriptorHeaps(1, heaps);

                if (is_compute) {
                    cmd_list->SetComputeRootDescriptorTable(root_param_offset, 
                        m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart());
                } else {
                    cmd_list->SetGraphicsRootDescriptorTable(root_param_offset,
                        m_cbv_srv_uav_heap->GetGPUDescriptorHandleForHeapStart());
                }
            }

            if (m_sampler_heap) {
                if (is_compute) {
                    cmd_list->SetComputeRootDescriptorTable(root_param_offset + 1,
                        m_sampler_heap->GetGPUDescriptorHandleForHeapStart());
                } else {
                    cmd_list->SetGraphicsRootDescriptorTable(root_param_offset + 1,
                        m_sampler_heap->GetGPUDescriptorHandleForHeapStart());
                }
            }
        }

    private:
        // TODO(Task 9 延后)：描述符堆增量分配/池化——当前每个 set 独立创建 shader-visible 堆，
        // 对齐原生模型应为 device 级大堆 + 槽位增量分配（ring allocator）+ 视图缓存表；
        // 现先落地"绑定资源未变化跳过堆重写"的脏检查，堆池化留待后续迭代。
        void create_descriptor_heaps(dx12_descriptor_set_layout* layout) {
            uint32_t cbv_srv_uav_count = layout->get_cbv_srv_uav_count();
            uint32_t sampler_count = layout->get_sampler_count();

            if (cbv_srv_uav_count > 0) {
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                heap_desc.NumDescriptors = cbv_srv_uav_count;
                heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                heap_desc.NodeMask = 0;

                HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap));
                if (FAILED(hr)) {
                    RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败");
                }

                m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }

            if (sampler_count > 0) {
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
                heap_desc.NumDescriptors = sampler_count;
                heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                heap_desc.NodeMask = 0;

                HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_heap));
                if (FAILED(hr)) {
                    RHI_TRACE(info, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败");
                }

                m_sampler_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            }
        }

        void create_descriptor_heaps_from_generic(descriptor_set_layout* layout) {
            if (!layout) {
                RHI_TRACE(info, "<DX12_Descriptor_Set> 布局为空");
                return;
            }

            const auto& layout_info = layout->get_create_info();
            uint32_t cbv_srv_uav_count = 0;
            uint32_t sampler_count = 0;

            for (const auto& binding : layout_info.bindings) {
                switch (binding.type) {
                    case descriptor_type::uniform_buffer:
                    case descriptor_type::storage_buffer:
                    case descriptor_type::sampled_image:
                    case descriptor_type::storage_image:
                    case descriptor_type::uniform_texel_buffer:
                    case descriptor_type::storage_texel_buffer:
                        cbv_srv_uav_count += binding.count;
                        break;
                    case descriptor_type::combined_image_sampler:
                        cbv_srv_uav_count += binding.count;
                        sampler_count += binding.count;
                        break;
                    case descriptor_type::input_attachment:
                        cbv_srv_uav_count += binding.count;
                        break;
                    default:
                        break;
                }
            }

            RHI_TRACE(info, "<DX12_Descriptor_Set> 从通用布局创建描述符堆: CBV_SRV_UAV=" + 
                  std::to_string(cbv_srv_uav_count) + ", Sampler=" + std::to_string(sampler_count));

            if (cbv_srv_uav_count > 0) {
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                heap_desc.NumDescriptors = cbv_srv_uav_count;
                heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                heap_desc.NodeMask = 0;

                HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap));
                if (FAILED(hr)) {
                    RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败");
                } else {
                    RHI_TRACE(info, "<DX12_Descriptor_Set> CBV_SRV_UAV描述符堆创建成功");
                }

                m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }

            if (sampler_count > 0) {
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
                heap_desc.NumDescriptors = sampler_count;
                heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                heap_desc.NodeMask = 0;

                HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_heap));
                if (FAILED(hr)) {
                    RHI_TRACE(info, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败");
                }

                m_sampler_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            }
        }

        void update_descriptor_heaps() {
            // 视图缓存脏检查：若所有绑定的资源与上次 update 完全一致（典型：训练循环
            // 重复绑定同一批 buffer），跳过整个堆重写——Create*View 是较重的驱动调用，
            // 绑定资源未变化时堆内容无需重建
            const uint64_t fp = compute_binding_fingerprint();
            if (fp == m_last_update_fingerprint) {
                RHI_TRACE(verbose, "<DX12_DS> 绑定资源未变化，跳过描述符堆重写");
                return;
            }
            m_last_update_fingerprint = fp;

            uint32_t cbv_srv_uav_index = 0;
            uint32_t sampler_index = 0;
            uint32_t storage_buf_created = 0;
            uint32_t storage_buf_skipped = 0;

            // 按 binding 排序后遍历，确保描述符在堆中的位置与着色器绑定顺序一致
            std::vector<std::pair<uint32_t, binding_data>> sorted_bindings(m_bindings.begin(), m_bindings.end());
            std::sort(sorted_bindings.begin(), sorted_bindings.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });

            for (const auto& [binding, data] : sorted_bindings) {
                switch (data.type) {
                    case descriptor_type::uniform_buffer:
                        if (data.buffer && m_cbv_srv_uav_heap) {
                            D3D12_CONSTANT_BUFFER_VIEW_DESC cbv_desc = {};
                            cbv_desc.BufferLocation = data.buffer->get_gpu_address();
                            cbv_desc.SizeInBytes = static_cast<UINT>(data.buffer->get_size());

                            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart();
                            handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment;

                            m_device->CreateConstantBufferView(&cbv_desc, handle);
                            invalidate_uav_slot(cbv_srv_uav_index);  // V6：非 UAV 视图占用该槽，作废缓存
                            cbv_srv_uav_index++;
                        }
                        break;

                    case descriptor_type::storage_buffer:
                        if (m_cbv_srv_uav_heap) {
                            ID3D12Resource* gpu_resource = nullptr;
                            D3D12_GPU_VIRTUAL_ADDRESS gpu_address = 0;
                            size_t buffer_size = 0;

                            if (data.buffer) {
                                gpu_resource = data.buffer->get_resource();
                                gpu_address = data.buffer->get_gpu_address();
                                buffer_size = data.buffer->get_size();
                                RHI_TRACE(verbose, "<DX12_DS> storage_buffer from dx12_buffer: binding=" +
                                      std::to_string(binding) + " size=" + std::to_string(buffer_size));
                            } else if (data.staging_buffer) {
                                gpu_resource = data.staging_buffer->get_gpu_buffer();
                                gpu_address = data.staging_buffer->get_gpu_address();
                                buffer_size = data.staging_buffer->get_size();
                                RHI_TRACE(verbose, "<DX12_DS> storage_buffer from staging_buffer: binding=" +
                                      std::to_string(binding) + " size=" + std::to_string(buffer_size));
                            } else {
                                RHI_TRACE(info, "<DX12_DS> storage_buffer 无效: binding=" +
                                      std::to_string(binding) + " buffer=nullptr staging=nullptr");
                            }

                            if (gpu_resource && gpu_address) {
                                // 【V6】UAV 视图按槽位缓存 (资源, 偏移, 尺寸, raw)：
                                // 任一绑定变化触发整段重建时，未变资源的槽跳过 Create*View
                                //（视图内容只由资源描述决定，与 binding 序号无关）。
                                const UINT uav_slot = cbv_srv_uav_index;
                                const bool view_reusable = uav_slot_reusable(
                                    uav_slot, /*kind=*/1, gpu_resource,
                                    /*disc=*/static_cast<uint64_t>(buffer_size), data.raw);
                                if (view_reusable) {
                                    cbv_srv_uav_index++;
                                    break;
                                }
                                D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {};
                                uav_desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                                uav_desc.Buffer.FirstElement = 0;
                                if (data.raw) {
                                    // RWByteAddressBuffer：raw 视图按字节寻址 ——
                                    // StructureByteStride 必须为 0；D3D12_BUFFER_UAV_FLAG_RAW
                                    // 要求 Format=R32_TYPELESS（用 UNKNOWN 驱动直接移除设备）；
                                    // 该格式下 NumElements 按 4 字节单元计（调试层实测：
                                    // 2048 字节缓冲 ⇒ 上限 512，不是 2048 字节本身）
                                    uav_desc.Format = DXGI_FORMAT_R32_TYPELESS;
                                    uav_desc.Buffer.NumElements = static_cast<UINT>(buffer_size / 4);
                                    uav_desc.Buffer.StructureByteStride = 0;
                                    uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
                                } else {
                                    // RWStructuredBuffer<float> 匹配的 UAV 描述符
                                    uav_desc.Format = DXGI_FORMAT_UNKNOWN;
                                    uav_desc.Buffer.NumElements = static_cast<UINT>(buffer_size / 4);
                                    uav_desc.Buffer.StructureByteStride = sizeof(float);
                                    uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
                                }

                                D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart();
                                handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment;

                                m_device->CreateUnorderedAccessView(gpu_resource, nullptr, &uav_desc, handle);
                                remember_uav_slot(uav_slot, /*kind=*/1, gpu_resource,
                                                  static_cast<uint64_t>(buffer_size), data.raw);
                                cbv_srv_uav_index++;
                                storage_buf_created++;
                                RHI_TRACE(verbose, "<DX12_DS> UAV创建成功: binding=" +
                                      std::to_string(binding) + " index=" + std::to_string(cbv_srv_uav_index - 1) +
                                      " NumElements=" + std::to_string(uav_desc.Buffer.NumElements) +
                                      (data.raw ? " (raw)" : ""));
                            } else {
                                storage_buf_skipped++;
                                invalidate_uav_slot(cbv_srv_uav_index);
                                RHI_TRACE(info, "<DX12_DS> UAV跳过! binding=" +
                                      std::to_string(binding) + " res=" +
                                      (gpu_resource ? "valid" : "NULL") +
                                      " addr=" + (gpu_address ? "valid" : "ZERO"));
                            }
                        }
                        break;

                    case descriptor_type::sampled_image:
                    case descriptor_type::combined_image_sampler:
                        if (data.texture && m_cbv_srv_uav_heap) {
                            D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc = {};
                            srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                            srv_desc.Format = dx12_utils::to_dxgi_format(data.texture->get_format());
                            srv_desc.ViewDimension = get_srv_dimension(data.texture->get_type());
                            srv_desc.Texture2D.MipLevels = data.texture->get_mip_levels();

                            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart();
                            handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment;

                            m_device->CreateShaderResourceView(data.texture->get_resource(), &srv_desc, handle);
                            invalidate_uav_slot(cbv_srv_uav_index);  // V6
                            cbv_srv_uav_index++;
                        }

                        if (data.sampler && m_sampler_heap) {
                            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_sampler_heap->GetCPUDescriptorHandleForHeapStart();
                            handle.ptr += sampler_index * m_sampler_increment;

                            m_device->CreateSampler(&data.sampler->get_desc(), handle);
                            sampler_index++;
                        }
                        break;

                    case descriptor_type::storage_image:
                        if (m_cbv_srv_uav_heap) {
                            ID3D12Resource* tex_resource = nullptr;
                            texture_format tex_format = texture_format::r8g8b8a8_unorm;

                            if (data.texture) {
                                tex_resource = data.texture->get_resource();
                                tex_format = data.texture->get_format();
                            } else if (data.texture_view) {
                                tex_resource = data.texture_view->get_resource();
                                tex_format = data.texture_view->get_format();
                            }

                            if (tex_resource) {
                                // 【V6】纹理 UAV 同样按槽位缓存（资源 + 格式；MipSlice 恒 0）
                                const UINT uav_slot = cbv_srv_uav_index;
                                const uint64_t tex_disc =
                                    static_cast<uint64_t>(dx12_utils::to_dxgi_format(tex_format));
                                if (uav_slot_reusable(uav_slot, /*kind=*/2, tex_resource, tex_disc, false)) {
                                    cbv_srv_uav_index++;
                                    break;
                                }
                                D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {};
                                uav_desc.Format = dx12_utils::to_dxgi_format(tex_format);
                                uav_desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                                uav_desc.Texture2D.MipSlice = 0;

                                D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart();
                                handle.ptr += cbv_srv_uav_index * m_cbv_srv_uav_increment;

                                m_device->CreateUnorderedAccessView(tex_resource, nullptr, &uav_desc, handle);
                                remember_uav_slot(uav_slot, /*kind=*/2, tex_resource, tex_disc, false);
                                cbv_srv_uav_index++;
                            } else {
                                invalidate_uav_slot(cbv_srv_uav_index);
                            }
                        }
                        break;

                    default:
                        break;
                }
            }

            if (storage_buf_skipped > 0) {
                RHI_TRACE(info, "<DX12_DS> UAV跳过统计: 创建=" +
                      std::to_string(storage_buf_created) + " 跳过=" +
                      std::to_string(storage_buf_skipped));
            }
        }

        // 【V6】UAV 视图槽位缓存：kind 1=buffer UAV / 2=texture UAV / 0=空或非 UAV。
        // 判定「资源/偏移(FirstElement 恒0)/尺寸(字节数或格式)/raw 未变」则跳过重建。
        // 残余风险（与 V5 描述符缓存同类、已接受）：同地址+同尺寸+同 raw 的对象被
        // 分配器复用时无法鉴别——由池退役清缓存纪律（P2-1）兜底
        struct uav_view_slot {
            uint8_t kind = 0;
            const void* resource = nullptr;
            uint64_t disc = 0;
            bool raw = false;
        };
        bool uav_slot_reusable(UINT slot, uint8_t kind, const void* resource,
                               uint64_t disc, bool raw) const {
            if (slot >= m_uav_view_slots.size()) return false;
            const uav_view_slot& s = m_uav_view_slots[slot];
            return s.kind == kind && s.resource == resource && s.disc == disc && s.raw == raw;
        }
        void remember_uav_slot(UINT slot, uint8_t kind, const void* resource,
                               uint64_t disc, bool raw) {
            if (slot >= m_uav_view_slots.size()) m_uav_view_slots.resize(slot + 1);
            m_uav_view_slots[slot] = {kind, resource, disc, raw};
        }
        void invalidate_uav_slot(UINT slot) {
            if (slot < m_uav_view_slots.size()) m_uav_view_slots[slot] = uav_view_slot{};
        }

        // 绑定资源指纹：对全部绑定（binding、类型、资源指针、raw 标志）做滚动哈希，
        // 用于判断本次 write 的资源集合与上次 update 是否一致
        //（raw 必须参与：同资源不同 raw ⇒ UAV 视图类型不同，跳过重建会留下陈旧视图）
        uint64_t compute_binding_fingerprint() const {
            uint64_t h = 0;
            for (const auto& [binding, d] : m_bindings) {
                const void* res_ptr = d.buffer
                    ? static_cast<const void*>(d.buffer)
                    : d.staging_buffer ? static_cast<const void*>(d.staging_buffer)
                    : d.texture ? static_cast<const void*>(d.texture)
                    : d.texture_view ? static_cast<const void*>(d.texture_view)
                    : d.sampler ? static_cast<const void*>(d.sampler)
                    : nullptr;
                h = h * 1315423911ull
                  + (static_cast<uint64_t>(binding) << 8)
                  + static_cast<uint64_t>(d.type)
                  + (d.raw ? 0x9E3779B97F4A7C15ull : 0)
                  + (reinterpret_cast<uint64_t>(res_ptr) >> 4);
            }
            return h;
        }

        D3D12_SRV_DIMENSION get_srv_dimension(texture_type type) {
            switch (type) {
                case texture_type::texture_2d:
                    return D3D12_SRV_DIMENSION_TEXTURE2D;
                case texture_type::texture_3d:
                    return D3D12_SRV_DIMENSION_TEXTURE3D;
                case texture_type::texture_cube:
                    return D3D12_SRV_DIMENSION_TEXTURECUBE;
                default:
                    return D3D12_SRV_DIMENSION_TEXTURE2D;
            }
        }

        D3D12_UAV_DIMENSION get_uav_dimension(texture_type type) {
            switch (type) {
                case texture_type::texture_2d:
                    return D3D12_UAV_DIMENSION_TEXTURE2D;
                case texture_type::texture_3d:
                    return D3D12_UAV_DIMENSION_TEXTURE3D;
                default:
                    return D3D12_UAV_DIMENSION_TEXTURE2D;
            }
        }

        struct binding_data {
            descriptor_type type;
            uint32_t binding;
            uint32_t array_element;
            dx12_buffer* buffer = nullptr;
            dx12_staging_buffer* staging_buffer = nullptr;
            dx12_texture* texture = nullptr;
            dx12_texture_view* texture_view = nullptr;
            dx12_sampler* sampler = nullptr;
            // 来自 descriptor_write::raw：storage_buffer 建 raw UAV（RWByteAddressBuffer）
            bool raw = false;
        };

        ID3D12Device* m_device;
        descriptor_set_layout* m_layout;
        std::map<uint32_t, binding_data> m_bindings; // 使用有序容器保证描述符按绑定序号写入堆，匹配 shader register 顺序

        ComPtr<ID3D12DescriptorHeap> m_cbv_srv_uav_heap;
        ComPtr<ID3D12DescriptorHeap> m_sampler_heap;
        UINT m_cbv_srv_uav_increment = 0;
        UINT m_sampler_increment = 0;
        // 最近一次 update 的资源指纹（视图缓存脏检查用）
        uint64_t m_last_update_fingerprint = 0;
        // 【V6】UAV 视图按槽位缓存：资源不变（含尺寸/raw/格式）时跳过 Create*View 重建
        std::vector<uav_view_slot> m_uav_view_slots;
    };

    class dx12_descriptor_pool : public descriptor_pool {
    public:
        dx12_descriptor_pool(ID3D12Device* device, const descriptor_pool_create_info& create_info)
            : m_device(device), m_create_info(create_info) {
            
            RHI_TRACE(info, "<DX12_Descriptor_Pool> 创建描述符池");
        }

        ~dx12_descriptor_pool() override {
            RHI_TRACE(info, "<DX12_Descriptor_Pool> 销毁描述符池");
        }

        std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) override {
            return std::make_unique<dx12_descriptor_set>(m_device, layout);
        }

        void reset() override {
            RHI_TRACE(info, "<DX12_Descriptor_Pool> 重置描述符池");
        }

    private:
        ID3D12Device* m_device;
        descriptor_pool_create_info m_create_info;
    };

    class dx12_descriptor_manager : public descriptor_manager {
    public:
        dx12_descriptor_manager() = default;

        void create_descriptor_sets(ID3D12Device* device, 
                                     descriptor_pool* pool,
                                     const shader_reflection_data& reflection) {
            initialize(reflection);

            descriptor_set_layout_create_info layout_info;
            layout_info.set_index = 0;

            for (const auto& [name, info] : m_bindings) {
                descriptor_binding binding;
                binding.binding = info.binding;
                binding.type = info.type;
                binding.count = info.count;
                binding.stage_flags = 0xFFFFFFFF;
                layout_info.bindings.push_back(binding);
            }

            m_layout = std::make_unique<dx12_descriptor_set_layout>(device, layout_info);
            m_descriptor_set = std::unique_ptr<dx12_descriptor_set>(
                dynamic_cast<dx12_descriptor_set*>(pool->allocate(m_layout.get()).release())
            );
        }

        dx12_descriptor_set* get_descriptor_set() const {
            return m_descriptor_set.get();
        }

    private:
        std::unique_ptr<dx12_descriptor_set_layout> m_layout;
        std::unique_ptr<dx12_descriptor_set> m_descriptor_set;
    };

}
}

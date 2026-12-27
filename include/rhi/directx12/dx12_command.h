#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../types.h"
#include "../../debug/env.hpp"  // T3：统一 env 解析 dswy::debug::env_on
#include "dx12_utils.h"
#include "dx12_resources.h"
#include "dx12_pipeline.h"
#include "dx12_context.h"
#include "dx12_staging_buffer.h"
#include "dx12_texture_staging.h"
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
#include <vector>
#include <functional>
#include <algorithm>
#include <cstdlib>
#include <mutex>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// 本地兼容读取（别名区）：历史无前缀旧键 RHI_DX12_LEGACY_PER_BARRIERS
namespace rhi {
namespace compat {
inline bool dx12_legacy_per_barriers_env() {
    return dswy::debug::env_on_compat(DSWY_RHI_DX12_LEGACY_PER_BARRIERS,
                                      RHI_DX12_LEGACY_PER_BARRIERS);
}
} // namespace compat
} // namespace rhi

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

    // ==================== V6 UAV 屏障聚合开关（进程级，默认开） ====================
    // 开：同录制段内多次 uav_barrier 聚合去重，flush 时一次 ResourceBarrier(N) 发射。
    // 关（RHI_DX12_LEGACY_PER_BARRIERS=1）：旧行为逐条立即发射——批量 vs 逐条 A/B 数值对拍用。
    // 语义等价性：UAV 屏障只需严格位于「写者 dispatch 之后、读者 dispatch 之前」；
    // flush 点全部选在下一次资源访问（dispatch/draw/copy/transition/clear/end…）之前，
    // 段内相对顺序不变，GL 后端不受影响。
    inline bool dx12_batch_uav_barriers = !::rhi::compat::dx12_legacy_per_barriers_env();

    class dx12_command_buffer : public command_buffer {
    public:
        dx12_command_buffer(ID3D12Device* device, ID3D12CommandAllocator* allocator,
                           dx12_context* context = nullptr,
                           std::function<void()> on_destroy = {},
                           D3D12_COMMAND_LIST_TYPE list_type = D3D12_COMMAND_LIST_TYPE_DIRECT)
            : m_device(device), m_allocator(allocator), m_context(context),
              m_on_destroy(std::move(on_destroy)),
              m_list_type(list_type),
              m_is_recording(false),
              m_current_pipeline(nullptr), m_current_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST) {
            
            RHI_TRACE(info, "<DX12_Command_Buffer> 创建命令缓冲区, 列表类型=" +
                  std::string(list_type == D3D12_COMMAND_LIST_TYPE_DIRECT ? "DIRECT" :
                              list_type == D3D12_COMMAND_LIST_TYPE_COMPUTE ? "COMPUTE" : "COPY"));

            // L2-A：命令列表类型参数化（DIRECT/COMPUTE/COPY）。COPY 列表仅承载
            // copy/barrier 命令（上传/读回路径）；图形与计算列表走 DIRECT/COMPUTE。
            HRESULT hr = device->CreateCommandList(0, m_list_type,
                                                   allocator, nullptr,
                                                   IID_PPV_ARGS(&m_command_list));
            if (FAILED(hr) && device) {
                HRESULT rsn = device->GetDeviceRemovedReason();
                RHI_TRACE(info, "<DX12_Command_Buffer> CreateCommandList hr=0x" +
                      std::to_string(static_cast<unsigned long long>(hr)) +
                      " removed_reason=0x" + std::to_string(static_cast<unsigned long long>(rsn)));
            }
            dx12_utils::check_hresult(hr, "创建命令列表");

            m_command_list->Close();
        }

        ~dx12_command_buffer() override {
            // 归还命令分配器到命令池（多分配器复用：每个 buffer 独立 allocator，
            // 避免多帧并行录制时共享 allocator 的 Reset 冲突）
            if (m_on_destroy) {
                m_on_destroy();
            }
            RHI_TRACE(info, "<DX12_Command_Buffer> 销毁命令缓冲区");
        }

        void begin() override {
            if (m_is_recording) {
                throw rhi_error("命令缓冲区已经在记录中");
            }
            // V6：上一段录制必然经 end() flush（防御性清空，防跳过 end 的残留）
            m_pending_uav_barriers_.clear();
            // T2b：新录制段重新从表堆 0 号槽开始分配。
            // 前提（如实）：上一段录制提交的 GPU 工作已完成——即上一段走的是
            // submit_and_wait()，或走 submit_deferred() 后调用方已 wait_deferred()
            // 等到对应 fence 值。本函数不查询 fence 状态，对 deferred 提交路径
            // 不成立：若上一段 submit_deferred() 后未等待就 begin()，游标回 0 会
            // 重写仍在途 GPU 读取的槽位（先提交的 draw 读到后绑的贴图）。
            // 该局限已登记在 docs/rhi_dev_log.md 的 T2b 已知限制节；
            // 调用方使用 deferred 提交时必须先 wait_deferred() 再 begin()。
            m_srv_table_cursor = 0;
            // T2c-a：三元组缓存随录制段失效（段内槽位不跨段复用）
            m_srv_table_cache.clear();

            // 重置命令分配器（上一次提交的命令必须已完成）
            HRESULT hr = m_allocator->Reset();
            if (FAILED(hr)) {
                RHI_TRACE(info, "<DX12_Command_Buffer> 重置命令分配器失败, HR=0x" +
                      std::to_string(static_cast<unsigned long>(hr)));
                throw rhi_error("重置命令分配器失败: HR=0x" + 
                                std::to_string(static_cast<unsigned long>(hr)));
            }

            // 重置命令列表（绑定到分配器，初始 PSO 为 nullptr）
            hr = m_command_list->Reset(m_allocator.Get(), nullptr);
            if (FAILED(hr)) {
                RHI_TRACE(info, "<DX12_Command_Buffer> 重置命令列表失败, HR=0x" +
                      std::to_string(static_cast<unsigned long>(hr)));
                throw rhi_error("重置命令列表失败: HR=0x" +
                                std::to_string(static_cast<unsigned long>(hr)));
            }

            m_is_recording = true;
            RHI_TRACE(info, "<DX12_Command_Buffer> 开始记录命令");
        }

        void end() override {
            if (!m_is_recording) {
                throw rhi_error("命令缓冲区未在记录中");
            }

            flush_uav_barriers();  // V6：关单前发射聚合屏障
            m_command_list->Close();
            m_is_recording = false;
            // T2c-a：段末清空三元组缓存（下次 begin() 亦清，双保险防跨段误用）
            m_srv_table_cache.clear();
            RHI_TRACE(info, "<DX12_Command_Buffer> 结束记录命令");
        }

        void resource_barrier() override {
            flush_uav_barriers();  // V6：保持与后续屏障的相对顺序
            m_command_list->ResourceBarrier(0, nullptr);
        }

        void transition_resource(
            texture& tex,
            resource_state old_state,
            resource_state new_state
        ) override {
            flush_uav_barriers();  // V6：状态转换前先发射聚合 UAV 屏障（顺序不变）
            auto* dx12_tex = dynamic_cast<dx12_texture*>(&tex);
            if (!dx12_tex) {
                throw rhi_error("无效的纹理对象");
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            barrier.Transition.pResource = dx12_tex->get_resource();
            barrier.Transition.StateBefore = to_dx12_resource_state(old_state);
            barrier.Transition.StateAfter = to_dx12_resource_state(new_state);
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

            m_command_list->ResourceBarrier(1, &barrier);
        }

        void transition_resource(
            buffer& buf,
            resource_state old_state,
            resource_state new_state
        ) override {
            flush_uav_barriers();  // V6
            auto* dx12_buf = dynamic_cast<dx12_buffer*>(&buf);
            if (!dx12_buf) {
                throw rhi_error("无效的缓冲区对象");
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            barrier.Transition.pResource = dx12_buf->get_resource();
            barrier.Transition.StateBefore = to_dx12_resource_state(old_state);
            barrier.Transition.StateAfter = to_dx12_resource_state(new_state);
            barrier.Transition.Subresource = 0;

            m_command_list->ResourceBarrier(1, &barrier);
        }

        D3D12_RESOURCE_STATES to_dx12_resource_state(resource_state state) {
            switch (state) {
                case resource_state::undefined:
                case resource_state::common:
                    return D3D12_RESOURCE_STATE_COMMON;
                case resource_state::vertex_and_constant_buffer:
                    return D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
                case resource_state::index_buffer:
                    return D3D12_RESOURCE_STATE_INDEX_BUFFER;
                case resource_state::uniform_buffer:
                    return D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
                case resource_state::render_target:
                    return D3D12_RESOURCE_STATE_RENDER_TARGET;
                case resource_state::depth_write:
                    return D3D12_RESOURCE_STATE_DEPTH_WRITE;
                case resource_state::depth_read:
                    return D3D12_RESOURCE_STATE_DEPTH_READ;
                case resource_state::shader_resource:
                    return D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | 
                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                case resource_state::unordered_access:
                    return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                case resource_state::copy_source:
                    return D3D12_RESOURCE_STATE_COPY_SOURCE;
                case resource_state::copy_destination:
                    return D3D12_RESOURCE_STATE_COPY_DEST;
                default:
                    return D3D12_RESOURCE_STATE_COMMON;
            }
        }

        void transition_resource(ID3D12Resource* resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            flush_uav_barriers();  // V6
            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            barrier.Transition.pResource = resource;
            barrier.Transition.StateBefore = from;
            barrier.Transition.StateAfter = to;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

            m_command_list->ResourceBarrier(1, &barrier);
        }

        void draw(uint32_t vertex_count, uint32_t instance_count = 1) override {
            flush_uav_barriers();  // V6：绘制读资源前发射聚合屏障
            m_command_list->DrawInstanced(vertex_count, instance_count, 0, 0);
        }

        void draw_indexed(uint32_t index_count, uint32_t instance_count = 1,
                         uint32_t first_index = 0, int32_t vertex_offset = 0,
                         uint32_t first_instance = 0) override {
            flush_uav_barriers();  // V6
            RHI_TRACE(verbose, "<DX12_Cmd> draw_indexed: idx=" +
                  std::to_string(index_count) + " pipeline=" +
                  std::to_string(static_cast<int>(m_current_pipeline != nullptr)));
            m_command_list->DrawIndexedInstanced(index_count, instance_count, 
                                                  first_index, vertex_offset, first_instance);
        }

        void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override {
            t15_prof::scope_timer __t15_di(t15_prof::enabled() ? &t15_prof::c().cmd_disp_ns : nullptr);
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().cmd_disp_calls, 1);
            flush_uav_barriers();  // V6：本 dispatch 读写前发射聚合屏障（夹在上一写者与本读者之间）
            RHI_TRACE(verbose, "<DX12_Command_Buffer> [DEBUG] 执行 Dispatch: (" + 
                  std::to_string(group_count_x) + "," + 
                  std::to_string(group_count_y) + "," + 
                  std::to_string(group_count_z) + ")");
            m_command_list->Dispatch(group_count_x, group_count_y, group_count_z);
        }

        void copy_buffer(const buffer& src, const buffer& dst, size_t size) override {
            flush_uav_barriers();  // V6：拷贝读源前发射聚合屏障
            auto* dx12_src = dynamic_cast<const dx12_buffer*>(&src);
            auto* dx12_dst = dynamic_cast<const dx12_buffer*>(&dst);

            if (!dx12_src || !dx12_dst) {
                throw rhi_error("无效的缓冲区对象");
            }

            m_command_list->CopyBufferRegion(dx12_dst->get_resource(), 0, 
                                            dx12_src->get_resource(), 0, size);
        }

        void copy_buffer_to_texture(const buffer& src, texture& dst) override {
            flush_uav_barriers();  // V6
            auto* dx12_src = dynamic_cast<const dx12_buffer*>(&src);
            auto* dx12_dst = dynamic_cast<dx12_texture*>(&dst);

            if (!dx12_src || !dx12_dst) {
                throw rhi_error("无效的缓冲区或纹理对象");
            }

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = dx12_dst->get_resource();
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            m_command_list->ResourceBarrier(1, &barrier);

            extents3d extents = dx12_dst->get_extents();
            D3D12_TEXTURE_COPY_LOCATION dst_loc = {};
            dst_loc.pResource = dx12_dst->get_resource();
            dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst_loc.SubresourceIndex = 0;

            D3D12_TEXTURE_COPY_LOCATION src_loc = {};
            src_loc.pResource = dx12_src->get_resource();
            src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src_loc.PlacedFootprint.Offset = 0;
            src_loc.PlacedFootprint.Footprint.Format = dx12_utils::to_dxgi_format(dx12_dst->get_format());
            src_loc.PlacedFootprint.Footprint.Width = extents.width;
            src_loc.PlacedFootprint.Footprint.Height = extents.height;
            src_loc.PlacedFootprint.Footprint.Depth = extents.depth;
            src_loc.PlacedFootprint.Footprint.RowPitch = extents.width * 4;

            m_command_list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);

            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
            m_command_list->ResourceBarrier(1, &barrier);
        }

        void clear_color(texture& texture, const clear_value& value) override {
            flush_uav_barriers();  // V6
            auto* dx12_tex = dynamic_cast<dx12_texture*>(&texture);
            if (!dx12_tex) {
                throw rhi_error("无效的纹理对象");
            }

            if (!dx12_tex->has_rtv()) {
                throw rhi_error("纹理没有 RTV 描述符，无法清除颜色");
            }

            D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle = dx12_tex->get_rtv_handle();
            float color[4] = {value.value.color[0], value.value.color[1], 
                             value.value.color[2], value.value.color[3]};
            m_command_list->ClearRenderTargetView(rtv_handle, color, 0, nullptr);
        }

        void clear_depth_stencil(texture& texture, float depth, uint32_t stencil) override {
            flush_uav_barriers();  // V6
            auto* dx12_tex = dynamic_cast<dx12_texture*>(&texture);
            if (!dx12_tex) {
                throw rhi_error("无效的纹理对象");
            }

            if (!dx12_tex->has_dsv()) {
                throw rhi_error("纹理没有 DSV 描述符，无法清除深度模板");
            }

            D3D12_CPU_DESCRIPTOR_HANDLE dsv_handle = dx12_tex->get_dsv_handle();
            m_command_list->ClearDepthStencilView(dsv_handle, 
                                                  D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                                                  depth, static_cast<UINT8>(stencil), 0, nullptr);
        }

        void begin_render_pass([[maybe_unused]] const render_pass& render_pass,
                               const framebuffer& framebuffer) override {
            flush_uav_barriers();  // V6
            // T4 反哺：按附件化帧缓冲区绑定 RTV/DSV
            if (auto* dx_fb = dynamic_cast<const dx12_framebuffer*>(&framebuffer)) {
                if (dx_fb->color_attachment_count() > 0) {
                    D3D12_CPU_DESCRIPTOR_HANDLE rtv = dx_fb->get_rtv_handle(0);
                    if (dx_fb->has_dsv()) {
                        D3D12_CPU_DESCRIPTOR_HANDLE dsv = dx_fb->get_dsv_handle();
                        set_render_targets(1, &rtv, FALSE, &dsv);
                    } else {
                        set_render_targets(1, &rtv, FALSE, nullptr);
                    }
                }
            }
            RHI_TRACE(info, "<DX12_Command_Buffer> 开始渲染通道");
        }

        void end_render_pass() override {
            flush_uav_barriers();  // V6
            RHI_TRACE(info, "<DX12_Command_Buffer> 结束渲染通道");
        }

        ID3D12GraphicsCommandList* get_command_list() const {
            // V6：外部经裸列表录制资源命令（staging 上传/转换等）前先发射聚合屏障，
            // 防止 pending UAV 屏障被裸录制「越过」延后到 end() 才发射
            flush_uav_barriers();
            return m_command_list.Get();
        }

        void set_pipeline_state(ID3D12PipelineState* pso) {
            m_command_list->SetPipelineState(pso);
        }

        void set_graphics_root_signature(ID3D12RootSignature* root_signature) {
            m_command_list->SetGraphicsRootSignature(root_signature);
        }

        void set_primitive_topology(D3D12_PRIMITIVE_TOPOLOGY topology) {
            m_current_primitive_topology = topology;
            m_command_list->IASetPrimitiveTopology(topology);
        }

        void set_vertex_buffers(uint32_t start_slot, const D3D12_VERTEX_BUFFER_VIEW* views, uint32_t count) {
            m_command_list->IASetVertexBuffers(start_slot, count, views);
        }

        void set_index_buffer(const D3D12_INDEX_BUFFER_VIEW* view) {
            m_command_list->IASetIndexBuffer(view);
        }

        void set_viewport(const D3D12_VIEWPORT* viewports, uint32_t count) {
            m_command_list->RSSetViewports(count, viewports);
        }

        void set_scissor_rects(const D3D12_RECT* rects, uint32_t count) {
            m_command_list->RSSetScissorRects(count, rects);
        }

        void set_render_targets(uint32_t num_rtvs, const D3D12_CPU_DESCRIPTOR_HANDLE* rtv_handles,
                               BOOL single_handle_to_descriptor_range,
                               const D3D12_CPU_DESCRIPTOR_HANDLE* dsv_handle) {
            m_command_list->OMSetRenderTargets(num_rtvs, rtv_handles, 
                                               single_handle_to_descriptor_range, dsv_handle);
        }

        void bind_graphics_pipeline(dx12_graphics_pipeline* pipeline, dx12_pipeline_layout* layout = nullptr) {
            m_current_pipeline = pipeline;
            if (pipeline) {
                m_command_list->SetPipelineState(pipeline->get_pipeline_state());
                
                if (layout && layout->get_root_signature()) {
                    m_command_list->SetGraphicsRootSignature(layout->get_root_signature());
                    // 同步 SRV 描述符表根参数索引（反射式根签名布局）
                    m_srv_table_root_index = layout->get_srv_table_root_index();
                }

                D3D12_PRIMITIVE_TOPOLOGY topology = dx12_utils::to_dx12_primitive(
                    pipeline->get_create_info().input_assembly.topology);
                m_command_list->IASetPrimitiveTopology(topology);
            }
        }

        void bind_vertex_buffer(uint32_t slot, dx12_buffer* buffer, size_t offset = 0) {
            D3D12_VERTEX_BUFFER_VIEW view = {};
            view.BufferLocation = buffer->get_gpu_address() + offset;
            view.SizeInBytes = static_cast<UINT>(buffer->get_size() - offset);
            view.StrideInBytes = static_cast<UINT>(buffer->get_size() / 3);

            m_command_list->IASetVertexBuffers(slot, 1, &view);
        }

        void bind_index_buffer(dx12_buffer* buffer, size_t offset = 0, index_type type = index_type::uint32) {
            D3D12_INDEX_BUFFER_VIEW view = {};
            view.BufferLocation = buffer->get_gpu_address() + offset;
            view.SizeInBytes = static_cast<UINT>(buffer->get_size() - offset);
            view.Format = dx12_utils::to_dxgi_index_format(type);

            m_command_list->IASetIndexBuffer(&view);
        }

        void clear_render_target_view(D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle, const float color[4]) {
            flush_uav_barriers();  // V6
            m_command_list->ClearRenderTargetView(rtv_handle, color, 0, nullptr);
        }

        void upload_staging_buffer(dx12_staging_buffer* staging_buffer) {
            if (!staging_buffer) return;
            flush_uav_barriers();  // V6：上传拷贝前发射聚合屏障
            staging_buffer->upload_to_gpu(m_command_list.Get());
        }

        void download_staging_buffer(dx12_staging_buffer* staging_buffer) {
            if (!staging_buffer) return;
            flush_uav_barriers();  // V6：读回拷贝前发射聚合屏障
            staging_buffer->download_from_gpu(m_command_list.Get());
        }

        void upload_texture_staging(dx12_texture_staging* texture_staging) {
            if (!texture_staging) return;
            flush_uav_barriers();  // V6
            texture_staging->upload_to_gpu(m_command_list.Get());
        }

        void download_texture_staging(dx12_texture_staging* texture_staging) {
            if (!texture_staging) return;
            flush_uav_barriers();  // V6
            texture_staging->download_from_gpu(m_command_list.Get());
        }

        void transition_texture_to_uav(dx12_texture_staging* texture_staging) {
            if (!texture_staging) return;
            flush_uav_barriers();  // V6
            texture_staging->transition_to_unordered_access(m_command_list.Get());
        }

        void transition_texture_from_uav(dx12_texture_staging* texture_staging,
                                          D3D12_RESOURCE_STATES target_state) {
            if (!texture_staging) return;
            flush_uav_barriers();  // V6
            texture_staging->transition_from_unordered_access(m_command_list.Get(), target_state);
        }

        void transition_texture_to_shader_resource(dx12_texture_staging* texture_staging) {
            if (!texture_staging) return;
            flush_uav_barriers();  // V6
            texture_staging->transition_to_shader_resource(m_command_list.Get());
        }

        void texture_uav_barrier(dx12_texture_staging* texture_staging) {
            if (!texture_staging) return;
            // 该路径直接向列表发射（非聚合入口）——先 flush 保持聚合屏障在前的相对顺序
            flush_uav_barriers();  // V6
            texture_staging->uav_barrier(m_command_list.Get());
        }

        void uav_barrier(dx12_staging_buffer* staging_buffer) {
            if (!staging_buffer) return;
            // V6：staging GPU 缓冲并入聚合路径（同一 ResourceBarrier(N) 池）
            uav_barrier(staging_buffer->get_gpu_buffer());
        }

        void uav_barrier(dx12_buffer* buffer) {
            if (!buffer) return;
            uav_barrier(buffer->get_resource());
        }

        void uav_barrier(ID3D12Resource* resource) {
            if (!resource) return;
            t15_prof::scope_timer __t15_ba(t15_prof::enabled() ? &t15_prof::c().cmd_bar_ns : nullptr);
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().cmd_bar_calls, 1);

            if (!dx12_batch_uav_barriers) {
                // 旧行为（RHI_DX12_LEGACY_PER_BARRIERS=1 / A-B 对照）：逐条立即发射
                D3D12_RESOURCE_BARRIER barrier = {};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                barrier.UAV.pResource = resource;
                m_command_list->ResourceBarrier(1, &barrier);
                return;
            }
            // V6 聚合：同录制段收集去重（T1 同段去重思路），flush 时一次 ResourceBarrier(N)
            for (const auto& b : m_pending_uav_barriers_) {
                if (b.UAV.pResource == resource) return;  // 同资源重复屏障合一
            }
            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            barrier.UAV.pResource = resource;
            m_pending_uav_barriers_.push_back(barrier);
        }

        void uav_barrier(buffer& buf) override {
            if (auto* dx12_buf = dynamic_cast<dx12_buffer*>(&buf)) {
                uav_barrier(dx12_buf);
            } else if (auto* staging = dynamic_cast<dx12_staging_buffer*>(&buf)) {
                uav_barrier(staging->get_gpu_buffer());
            }
        }

        void copy_buffer_region(ID3D12Resource* dst, UINT64 dst_offset,
                                ID3D12Resource* src, UINT64 src_offset, UINT64 size) {
            flush_uav_barriers();  // V6：拷贝读源前发射聚合屏障
            m_command_list->CopyBufferRegion(dst, dst_offset, src, src_offset, size);
        }

        void bind_compute_pipeline(dx12_compute_pipeline* pipeline, dx12_pipeline_layout* layout) {
            t15_prof::scope_timer __t15_bp(t15_prof::enabled() ? &t15_prof::c().cmd_bindp_ns : nullptr);
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().cmd_bindp_calls, 1);
            if (pipeline) {
                m_command_list->SetPipelineState(pipeline->get_pipeline_state());
                if (layout && layout->get_root_signature()) {
                    m_command_list->SetComputeRootSignature(layout->get_root_signature());
                }
            }
        }

        void bind_compute_descriptor_set(dx12_descriptor_set* desc_set) {
            t15_prof::scope_timer __t15_bs(t15_prof::enabled() ? &t15_prof::c().cmd_binds_ns : nullptr);
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().cmd_binds_calls, 1);
            if (desc_set) {
                ID3D12DescriptorHeap* heaps[] = { desc_set->get_cbv_srv_uav_heap() };
                if (heaps[0]) {
                    m_command_list->SetDescriptorHeaps(1, heaps);
                    m_command_list->SetComputeRootDescriptorTable(0,
                        desc_set->get_cbv_srv_uav_gpu_handle());
                }
            }
        }

        void set_compute_root_constants_override(uint32_t root_param_index,
                                         uint32_t num_values,
                                         const void* data) {
            m_command_list->SetComputeRoot32BitConstants(
                root_param_index, num_values, data, 0);
        }

        bool submit_and_wait_with_timeout(DWORD timeout_ms = 5000) {
            if (m_is_recording || !m_context) {
                RHI_TRACE(info, "<DX12_Command_Buffer> 提交失败: 命令正在记录或上下文无效");
                return false;
            }
            if (t15_prof::enabled()) {
                t15_prof::add(t15_prof::c().cmd_submit_calls, 1);
                t15_prof::print_delta("dx12_rec");
            }

            ID3D12CommandList* cmd_lists[] = { m_command_list.Get() };
            RHI_TRACE(verbose, "<DX12_Cmd> submit: 提交命令列表执行");
            m_context->get_command_queue()->ExecuteCommandLists(1, cmd_lists);

            // 等待 GPU 完成所有已提交的命令
            if (!m_context->wait_for_gpu(timeout_ms)) {
                RHI_TRACE(info, "<DX12_Command_Buffer> 提交命令并等待GPU完成失败");
                return false;
            }

            RHI_TRACE(verbose, "<DX12_Cmd> submit: GPU 已完成命令执行");
            RHI_TRACE(verbose, "<DX12_Command_Buffer> 提交命令并等待GPU完成");
            return true;
        }

        // ===== 新增：基类接口实现（跨后端统一接口） =====

        void bind_compute_pipeline(
            compute_pipeline* pipeline,
            pipeline_layout* layout
        ) override {
            auto* dx12_pipeline = dynamic_cast<dx12_compute_pipeline*>(pipeline);
            auto* dx12_layout = dynamic_cast<dx12_pipeline_layout*>(layout);
            bind_compute_pipeline(dx12_pipeline, dx12_layout);
        }

        void bind_compute_descriptor_set(
            descriptor_set* set,
            uint32_t set_index = 0
        ) override {
            t15_prof::scope_timer __t15_bs(t15_prof::enabled() ? &t15_prof::c().cmd_binds_ns : nullptr);
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().cmd_binds_calls, 1);
            auto* dx12_set = dynamic_cast<dx12_descriptor_set*>(set);
            if (dx12_set) {
                ID3D12DescriptorHeap* heaps[] = { dx12_set->get_cbv_srv_uav_heap() };
                if (heaps[0]) {
                    RHI_TRACE(verbose, "<DX12_Command_Buffer> [DEBUG] 设置描述符堆, set_index=" + 
                          std::to_string(set_index));
                    RHI_TRACE(verbose, "<DX12_Command_Buffer> [DEBUG] 描述符堆句柄=" + 
                          std::to_string(reinterpret_cast<uintptr_t>(heaps[0])));
                    m_command_list->SetDescriptorHeaps(1, heaps);
                    
                    D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle = dx12_set->get_cbv_srv_uav_gpu_handle();
                    RHI_TRACE(verbose, "<DX12_Command_Buffer> [DEBUG] GPU句柄偏移=" + 
                          std::to_string(gpu_handle.ptr));
                    m_command_list->SetComputeRootDescriptorTable(set_index, gpu_handle);
                } else {
                    RHI_TRACE(info, "<DX12_Command_Buffer> [DEBUG] 描述符堆为空!");
                }
            } else {
                RHI_TRACE(info, "<DX12_Command_Buffer> [DEBUG] 描述符集动态转换失败!");
            }
        }

        void set_compute_root_constants(
            uint32_t binding_index,
            uint32_t count,
            const void* data
        ) override {
            t15_prof::scope_timer __t15_co(t15_prof::enabled() ? &t15_prof::c().cmd_const_ns : nullptr);
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().cmd_const_calls, 1);
            RHI_TRACE(verbose, "<DX12_Command_Buffer> [DEBUG] 设置根常量: binding_index=" + 
                  std::to_string(binding_index) + " count=" + std::to_string(count));
            if (data && count > 0) {
                const uint32_t* values = static_cast<const uint32_t*>(data);
                for (uint32_t i = 0; i < count; ++i) {
                    RHI_TRACE(verbose, "<DX12_Command_Buffer> [DEBUG]   常量[" + 
                          std::to_string(i) + "] = " + std::to_string(values[i]));
                }
            }
            m_command_list->SetComputeRoot32BitConstants(
                binding_index, count, data, 0);
        }

        bool submit_and_wait() override {
            return submit_and_wait_with_timeout(5000);
        }

        // ===== T2-A：延迟提交（提交不等待）—— 真异步 =====
        // ExecuteCommandLists 后只 Signal 登记完成点，CPU 不阻塞；
        // wait_deferred 按返回的 fence 值精确等待（提交时刻前缀，非 wait_for_gpu 全卡等待）。
        bool submit_deferred(uint64_t& out_token) override {
            out_token = k_deferred_invalid_token;
            if (m_is_recording || !m_context) {
                RHI_TRACE(info, "<DX12_Command_Buffer> 延迟提交失败: 命令正在记录或上下文无效");
                return false;
            }
            ID3D12CommandList* cmd_lists[] = { m_command_list.Get() };
            m_context->get_command_queue()->ExecuteCommandLists(1, cmd_lists);
            const UINT64 value = m_context->signal_direct_no_wait();
            if (value == 0) {
                RHI_TRACE(info, "<DX12_Command_Buffer> 延迟提交失败: Signal 未登记完成点");
                return false;
            }
            out_token = static_cast<uint64_t>(value);
            return true;
        }

        bool wait_deferred(uint64_t token) override {
            if (token == k_deferred_invalid_token || token == k_deferred_completed_token) {
                return true;  // 无待等（0/哨兵由 dispatcher 层先行过滤，此处防御性放行）
            }
            if (!m_context) return false;
            // 5s 超时与 submit_and_wait 一致；超时即返回 false 并由 m_context 打印明细
            return m_context->wait_for_direct_fence_value(static_cast<UINT64>(token), 5000);
        }

        // ===== Phase 4c/d: 图形管线与缓冲区绑定抽象接口实现 =====

        void bind_graphics_pipeline(
            graphics_pipeline* pipeline,
            pipeline_layout* layout
        ) override {
            auto* dx12_pipeline = dynamic_cast<dx12_graphics_pipeline*>(pipeline);
            auto* dx12_layout = dynamic_cast<dx12_pipeline_layout*>(layout);
            m_current_pipeline = dx12_pipeline;
            m_dynamic_state = dynamic_graphics_state{};  // 新管线重置动态状态覆盖
            if (dx12_pipeline) {
                m_command_list->SetPipelineState(dx12_pipeline->get_pipeline_state());
                if (dx12_layout && dx12_layout->get_root_signature()) {
                    m_command_list->SetGraphicsRootSignature(dx12_layout->get_root_signature());
                    // 同步 SRV / 采样器描述符表根参数索引（反射式根签名布局）
                    m_srv_table_root_index = dx12_layout->get_srv_table_root_index();
                    m_sampler_table_root_index = dx12_layout->get_sampler_table_root_index();
                }
                const primitive_topology topo = m_primitive_topology
                    ? *m_primitive_topology
                    : dx12_pipeline->get_create_info().input_assembly.topology;
                m_command_list->IASetPrimitiveTopology(dx12_utils::to_dx12_primitive(topo));
            }
        }

        void bind_vertex_buffer(uint32_t binding, buffer& buf, size_t offset, size_t stride) override {
            auto* dx12_buf = dynamic_cast<dx12_buffer*>(&buf);
            if (dx12_buf) {
                RHI_TRACE(verbose, "<DX12_Cmd> bind_vertex: gpuAddr=" +
                      std::to_string(static_cast<long long>(dx12_buf->get_gpu_address())) +
                      " size=" + std::to_string(dx12_buf->get_size()) +
                      " stride=" + std::to_string(stride));
                D3D12_VERTEX_BUFFER_VIEW view = {};
                view.BufferLocation = dx12_buf->get_gpu_address() + offset;
                view.SizeInBytes = static_cast<UINT>(dx12_buf->get_size() - offset);
                view.StrideInBytes = static_cast<UINT>(stride > 0 ? stride : sizeof(float) * 8);
                m_command_list->IASetVertexBuffers(binding, 1, &view);
            }
        }

        void bind_index_buffer(buffer& buf, size_t offset, index_type type) override {
            auto* dx12_buf = dynamic_cast<dx12_buffer*>(&buf);
            if (dx12_buf) {
                D3D12_INDEX_BUFFER_VIEW view = {};
                view.BufferLocation = dx12_buf->get_gpu_address() + offset;
                view.SizeInBytes = static_cast<UINT>(dx12_buf->get_size() - offset);
                view.Format = dx12_utils::to_dxgi_index_format(type);
                m_command_list->IASetIndexBuffer(&view);
            }
        }

        void set_viewport(float x, float y, float width, float height, float min_depth, float max_depth) override {
            D3D12_VIEWPORT viewport = {};
            viewport.TopLeftX = x;
            viewport.TopLeftY = y;
            viewport.Width = width;
            viewport.Height = height;
            viewport.MinDepth = min_depth;
            viewport.MaxDepth = max_depth;
            m_command_list->RSSetViewports(1, &viewport);
        }

        void set_scissor(int32_t x, int32_t y, uint32_t width, uint32_t height) override {
            D3D12_RECT rect = {};
            rect.left = x;
            rect.top = y;
            rect.right = x + static_cast<LONG>(width);
            rect.bottom = y + static_cast<LONG>(height);
            m_command_list->RSSetScissorRects(1, &rect);
        }

        // ===== UI 渲染所需方法（跨后端统一接口）=====

        // T4 反哺：location = 根参数 0（b0 根常量块）内的 32 位浮点偏移
        void set_graphics_uniform_matrix4f(
            uint32_t location, const float* matrix
        ) override {
            if (matrix) {
                m_command_list->SetGraphicsRoot32BitConstants(
                    k_graphics_root_constant_param, 16, matrix, location);
            }
        }

        void set_graphics_uniform_int(
            uint32_t location, int value
        ) override {
            m_command_list->SetGraphicsRoot32BitConstants(
                k_graphics_root_constant_param, 1, &value, location);
        }

        void set_graphics_uniform_float(
            uint32_t location, float value
        ) override {
            m_command_list->SetGraphicsRoot32BitConstants(
                k_graphics_root_constant_param, 1, &value, location);
        }

        void set_graphics_uniform_vec4(
            uint32_t location, const float* values
        ) override {
            if (values) {
                m_command_list->SetGraphicsRoot32BitConstants(
                    k_graphics_root_constant_param, 4, values, location);
            }
        }

        void bind_graphics_texture(
            uint32_t slot, texture* tex
        ) override {
            (void)slot;
            auto* dx12_tex = dynamic_cast<dx12_texture*>(tex);
            if (!dx12_tex) return;

            ID3D12DescriptorHeap* heap = dx12_tex->get_srv_heap();
            if (!heap) return;
            D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle = dx12_tex->get_srv_gpu_handle();

            // 采样前状态转换（COMMON/COPY_DEST → SHADER_RESOURCE），幂等
            const D3D12_RESOURCE_STATES sr_state =
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            if (dx12_tex->get_state() != sr_state) {
                transition_resource(dx12_tex->get_resource(), dx12_tex->get_state(), sr_state);
                dx12_tex->set_state(sr_state);
            }

            ID3D12DescriptorHeap* sampler_heap = m_context ? m_context->get_sampler_table_heap() : nullptr;
            ID3D12DescriptorHeap* heaps[2] = {heap, sampler_heap};
            m_command_list->SetDescriptorHeaps(sampler_heap ? 2 : 1, heaps);
            m_command_list->SetGraphicsRootDescriptorTable(m_srv_table_root_index, gpu_handle);
            if (sampler_heap) {
                m_command_list->SetGraphicsRootDescriptorTable(
                    m_sampler_table_root_index, m_context->get_sampler_table_gpu_handle(0));
            }
        }

        // ===== T2b：多贴图绑定（三槽 t0/t1/t2）=====
        // 与单贴图路径的差异只在「描述符从哪来」：单贴图直接指向该纹理自己的 1 描述符
        // 堆；多贴图必须让 t0..t(N-1) 落在同一堆的连续槽位，故改走设备级共享表堆
        // （dx12_context 持有，容量 k_srv_table_capacity，先例 m_dsv_heap）：
        //   ① 逐槽 CopyDescriptorsSimple(1) 把各纹理自己的 SRV 拷进表堆的连续槽；
        //   ② SetDescriptorHeaps 一次（整段录制只需要一个 shader-visible 堆）；
        //   ③ SetGraphicsRootDescriptorTable 指向该段起始槽 ⇒ t0 起连续 N 槽。
        //
        // 槽位分配（环形游标 m_srv_table_cursor）：
        //   CopyDescriptorsSimple 是设备侧 CPU 立即拷贝，而 GPU 在 ExecuteCommandLists
        //   之后才读堆 ⇒ 同一次录制里第二次绑同一槽会覆盖第一次的内容，先录的 draw
        //   会读到后绑的贴图。故每次绑定从游标处取一段连续 span 槽并前移，span 的
        //   口径是 first_slot + n（不是 n：DX12 从段起点 base 起把 t0..t(first_slot-1)
        //   也占掉做占位），录满一圈（capacity 槽）才回绕，回绕时打印告警。
        //   容量 64 时 span = 3 的三槽材质只能绑 21 次；容量现为 256（T2c-a 复算扩容）。
        //
        // 三元组缓存表槽（2026-10-27 方案 §5 登记的退路，T2c-a 落地）：
        //   同一段录制内，多个材质经常共用同一组 (base, sphere, toon) 贴图。命中缓存
        //   时直接复用已拷好的那一段槽位，既不重复拷贝也不消耗新的 span ⇒ 实际占用
        //   槽数 = 该段内不同贴图组合的个数，而不是材质数。缓存按录制段失效（begin
        //   清空），故不会跨段引用被覆写的槽位。
        //
        // 槽位契约（与 resources.h 默认实现一致）：textures[i] 落到 first_slot + i 槽。
        // DX12 的描述符表把 t0 起连续 srv_count 个槽整体映射到表堆的一段，故要落到
        // first_slot 就必须从段起点 base 起先把 t0..t(first_slot-1) 填成占位描述符，
        // 再把本批纹理写进 base + first_slot + i。这样同一调用在 GL（默认实现逐槽
        // bind_graphics_texture(first_slot + i)）与 DX12 上落到同一组槽位。
        //
        // 空指针槽位：拷「本批第一个有效 SRV」占位（不得留未初始化槽，否则着色器
        // 采样到非法描述符）。整批无一有效 SRV ⇒ 退回默认实现（逐槽旧接口）。
        void bind_graphics_texture_table(
            uint32_t first_slot, texture* const* textures, uint32_t count
        ) override {
            if (!textures || count == 0 || !m_context || !m_device) {
                // 无上下文/无设备（纯 COPY/COMPUTE 列表或未绑定 context）⇒ 默认实现
                command_buffer::bind_graphics_texture_table(first_slot, textures, count);
                return;
            }

            ID3D12DescriptorHeap* heap = m_context->get_srv_table_heap();
            const UINT capacity = m_context->srv_table_capacity();
            if (!heap || capacity == 0) {
                // 表堆不可用 ⇒ 逐槽退化为旧接口（行为与旧路径逐位一致）
                command_buffer::bind_graphics_texture_table(first_slot, textures, count);
                return;
            }

            const uint32_t n = (std::min)(count, capacity);
            if (n == 0) return;

            // first_slot 必须能整段放进表堆（t0..t(first_slot+n-1) 共 first_slot + n 槽）。
            // 放不下就退回默认实现逐槽绑，绝不做「静默绑到 t0」这类错位。
            if (first_slot >= capacity || first_slot + n > capacity) {
                RHI_TRACE(info, "<DX12_Command_Buffer> 表绑定槽位越界，退回逐槽旧接口: first_slot=" +
                      std::to_string(first_slot) + " count=" + std::to_string(n) +
                      " capacity=" + std::to_string(capacity));
                command_buffer::bind_graphics_texture_table(first_slot, textures, count);
                return;
            }

            // 占位描述符：整批里第一个有效 SRV（用于填充空指针槽位与 t0 起的低位槽）
            D3D12_CPU_DESCRIPTOR_HANDLE placeholder{};
            for (uint32_t i = 0; i < n; ++i) {
                auto* t = dynamic_cast<dx12_texture*>(textures[i]);
                if (!t) continue;
                D3D12_CPU_DESCRIPTOR_HANDLE src = t->get_srv_cpu_handle();
                if (src.ptr != 0) { placeholder = src; break; }
            }
            if (placeholder.ptr == 0) {
                // 整批无可用 SRV（全空或全部未就绪）⇒ 旧路径逐槽处理
                command_buffer::bind_graphics_texture_table(first_slot, textures, count);
                return;
            }

            // 三元组缓存：本段内同一 (first_slot, n, 纹理指针序列) 复用同一段槽位
            const uint64_t cache_key = make_srv_table_cache_key(first_slot, textures, n);
            const uint32_t cached_base = find_srv_table_cache(cache_key);
            if (cached_base != k_srv_table_cache_miss) {
                m_command_list->SetDescriptorHeaps(1, &heap);
                D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle = m_context->get_srv_table_gpu_handle();
                gpu_handle.ptr += static_cast<UINT64>(cached_base) *
                                  m_context->get_srv_table_descriptor_size();
                m_command_list->SetGraphicsRootDescriptorTable(
                    m_srv_table_root_index, gpu_handle);
                return;
            }

            // 环形分配：本批占用 span = first_slot + n 个连续槽（t0 起整体映射，
            // 故含低位占位槽）。不足则回绕到 0（并告警），保证整段连续。
            const uint32_t span = first_slot + n;
            if (m_srv_table_cursor + span > capacity) {
                RHI_TRACE(info, "<DX12_Command_Buffer> 共享 SRV 表堆回绕: cursor=" +
                      std::to_string(m_srv_table_cursor) + " need=" + std::to_string(span) +
                      " capacity=" + std::to_string(capacity) +
                      "（本次录制内已绑定次数过多，先录的 draw 可能读到后绑贴图）");
                m_srv_table_cursor = 0;
            }
            const uint32_t base = m_srv_table_cursor;

            // t0..t(first_slot-1)：本批不涉及的低位槽位，用占位描述符填满，不留未初始化槽
            for (uint32_t slot = 0; slot < first_slot; ++slot) {
                m_device->CopyDescriptorsSimple(
                    1, m_context->get_srv_table_cpu_handle(base + slot), placeholder,
                    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }
            // t(first_slot)..t(first_slot+n-1)：本批纹理按 first_slot + i 落槽
            for (uint32_t i = 0; i < n; ++i) {
                auto* t = dynamic_cast<dx12_texture*>(textures[i]);
                D3D12_CPU_DESCRIPTOR_HANDLE src = placeholder;
                if (t) {
                    D3D12_CPU_DESCRIPTOR_HANDLE candidate = t->get_srv_cpu_handle();
                    if (candidate.ptr != 0) src = candidate;
                }
                m_device->CopyDescriptorsSimple(
                    1, m_context->get_srv_table_cpu_handle(base + first_slot + i), src,
                    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }
            m_srv_table_cursor = base + span;
            remember_srv_table_cache(cache_key, base);

            // 表堆始终从 0 号槽起，故 t0 对应 base 槽 ⇒ GPU 句柄按 base 偏移
            D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle = m_context->get_srv_table_gpu_handle();
            gpu_handle.ptr += static_cast<UINT64>(base) *
                              m_context->get_srv_table_descriptor_size();

            ID3D12DescriptorHeap* sampler_heap = m_context ? m_context->get_sampler_table_heap() : nullptr;
            ID3D12DescriptorHeap* heaps[2] = {heap, sampler_heap};
            m_command_list->SetDescriptorHeaps(sampler_heap ? 2 : 1, heaps);
            m_command_list->SetGraphicsRootDescriptorTable(
                m_srv_table_root_index, gpu_handle);
            if (sampler_heap) {
                m_command_list->SetGraphicsRootDescriptorTable(
                    m_sampler_table_root_index, m_context->get_sampler_table_gpu_handle(0));
            }
        }

        // ===== UI 出图链路便捷封装（里程碑A）=====
        // 回缓冲「当前跟踪态 → RENDER_TARGET」+ 清色 + 设为渲染目标。
        // 状态取自 dx12_context 的回缓冲状态跟踪（首帧 COMMON，后续帧 PRESENT），
        // 与驱动实际状态严格一致，避免非法转换触发设备移除。
        //
        // 【T9 深度扩展】use_depth 默认 false ⇒ 现有三个调用方零改动、行为逐位不变。
        // 传 true 时（仅当调用方已开深度测试且 PSO 的 depth_attachment_format 与
        // 深度资源格式一致）：
        //   ① ensure_backbuffer_depth()：确保深度附件存在（尺寸跟随回缓冲）；
        //   ② 按上下文跟踪状态发起 一次 COMMON→DEPTH_WRITE 转换（重复转换 = 非法屏障）；
        //   ③ ClearDepthStencilView(1.0f, 0) 清深度；
        //   ④ set_render_targets(1, &rtv, FALSE, &dsv) 绑上深度视图。
        // end_ui_render_pass 不动深度状态（深度跨帧保持 DEPTH_WRITE，每帧只清不重建）。
        void begin_ui_render_pass(ID3D12Resource* backbuffer, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                                  const float clear_color[4], bool use_depth = false) {
            if (!backbuffer) return;
            const UINT frame = m_context ? m_context->get_current_frame_index() : 0;
            RHI_TRACE(verbose, "<DX12_Cmd> begin_ui_render_pass: frame=" +
                  std::to_string(frame) +
                  " backbuffer=" +
                  std::to_string(static_cast<long long>(reinterpret_cast<uintptr_t>(backbuffer))) +
                  " rtv.ptr=" + std::to_string(static_cast<long long>(rtv.ptr)) +
                  " has_clear=" + std::to_string(static_cast<int>(clear_color != nullptr)) +
                  " use_depth=" + std::to_string(static_cast<int>(use_depth)));
            const D3D12_RESOURCE_STATES before =
                m_context ? m_context->get_backbuffer_state(frame) : D3D12_RESOURCE_STATE_COMMON;
            transition_resource(backbuffer, before, D3D12_RESOURCE_STATE_RENDER_TARGET);
            if (m_context) m_context->set_backbuffer_state(frame, D3D12_RESOURCE_STATE_RENDER_TARGET);
            if (clear_color) {
                clear_render_target_view(rtv, clear_color);
            }

            // ===== T9：深度分支 =====
            if (use_depth && m_context) {
                if (!m_context->ensure_backbuffer_depth()) {
                    RHI_TRACE(info, "<DX12_Cmd> begin_ui_render_pass: 深度附件不可用，本次按无深度渲染");
                    set_render_targets(1, &rtv, FALSE, nullptr);
                    return;
                }
                ID3D12Resource* depth_res = m_context->get_backbuffer_depth();
                const D3D12_RESOURCE_STATES depth_before = m_context->get_backbuffer_depth_state();
                if (depth_res && depth_before != D3D12_RESOURCE_STATE_DEPTH_WRITE) {
                    // 唯一一次状态转换（COMMON→DEPTH_WRITE）；之后跨帧保持，不重复转换
                    transition_resource(depth_res, depth_before, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                    m_context->set_backbuffer_depth_state(D3D12_RESOURCE_STATE_DEPTH_WRITE);
                }
                // 清深度（1.0 = 远平面；DSV 格式为 D32_FLOAT，纯深度无模板 ⇒ 只清深度位）
                flush_uav_barriers();
                m_command_list->ClearDepthStencilView(
                    m_context->get_backbuffer_depth_dsv(),
                    D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
                const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_context->get_backbuffer_depth_dsv();
                set_render_targets(1, &rtv, FALSE, &dsv);
                return;
            }

            set_render_targets(1, &rtv, FALSE, nullptr);
        }

        // 渲染目标 PRESENT 归还（供 swapchain::present），并更新跟踪状态
        //
        // 【T9 深度扩展】开深度时（use_depth=true 的那一趟）必须先解绑 DSV：
        // D3D12 规定「回缓冲要转 PRESENT 状态时，深度视图不得仍绑定在 OM 上」
        // —— 交换链 Present 会对回缓冲做内部拷贝，DSV 仍绑定 ⇒ 驱动侧状态不一致
        // ⇒ 进程退出/Present 阶段偶发 0xC0000005（无深度时不需要，因为本就没绑 DSV）。
        // 解绑用 OMSetRenderTargets(1, &rtv, FALSE, nullptr)（rtv 仍绑，颜色附件不变）。
        void end_ui_render_pass(ID3D12Resource* backbuffer) {
            if (!backbuffer) return;
            // T9：解绑深度视图（仅当本趟确实绑过深度时）
            if (m_context && m_context->has_backbuffer_depth() &&
                m_context->get_backbuffer_depth_state() == D3D12_RESOURCE_STATE_DEPTH_WRITE) {
                // 用当前 RTV 解绑 DSV：颜色附件保持绑定不变
                D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_context->get_current_rtv_handle();
                set_render_targets(1, &rtv, FALSE, nullptr);
            }
            transition_resource(backbuffer, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                D3D12_RESOURCE_STATE_PRESENT);
            if (m_context) {
                m_context->set_backbuffer_state(m_context->get_current_frame_index(),
                                                D3D12_RESOURCE_STATE_PRESENT);
            }
        }

        void set_blend_state(
            bool enabled,
            blend_factor src_color,
            blend_factor dst_color,
            blend_factor src_alpha,
            blend_factor dst_alpha
        ) override {
            // DX12: 混合状态在 PSO 创建时预设
            // 此方法记录混合状态供后续 PSO 切换时重建
            m_blend_enabled = enabled;
            m_blend_src_color = src_color;
            m_blend_dst_color = dst_color;
            m_blend_src_alpha = src_alpha;
            m_blend_dst_alpha = dst_alpha;
        }

        void set_blend_color(
            float r, float g, float b, float a
        ) override {
            const float blend_factor[4] = {r, g, b, a};
            m_command_list->OMSetBlendFactor(blend_factor);
        }

        // ===== T4 反哺：动态状态 / 拓扑 / 采样器 / 默认帧边界 =====

        void set_primitive_topology(primitive_topology topology) override {
            m_primitive_topology = topology;
            m_current_primitive_topology = dx12_utils::to_dx12_primitive(topology);
            m_command_list->IASetPrimitiveTopology(m_current_primitive_topology);
        }

        void set_dynamic_graphics_state(const dynamic_graphics_state& state) override {
            if (state.depth_stencil) m_dynamic_state.depth_stencil = state.depth_stencil;
            if (state.cull_mode_) m_dynamic_state.cull_mode_ = state.cull_mode_;
            if (state.front_face_) m_dynamic_state.front_face_ = state.front_face_;
            if (state.polygon_mode_) m_dynamic_state.polygon_mode_ = state.polygon_mode_;
            if (state.line_width) m_dynamic_state.line_width = state.line_width;
            if (state.point_size) m_dynamic_state.point_size = state.point_size;
            if (m_dynamic_state.empty() || !m_current_pipeline) return;
            // DX12 深度/剔除/模板/光栅化状态固化在 PSO 中：按合并后的状态切换 PSO
            m_command_list->SetPipelineState(
                m_current_pipeline->get_pipeline_state_for(m_dynamic_state));
            m_command_list->IASetPrimitiveTopology(m_current_primitive_topology);
        }

        void bind_graphics_sampler(uint32_t slot, sampler* samp) override {
            if (!m_context) return;
            auto* dx12_samp = dynamic_cast<dx12_sampler*>(samp);
            const UINT table_slot = 1u + (slot % (m_context->sampler_table_capacity() - 1));
            if (dx12_samp) {
                m_context->set_sampler_desc(table_slot, dx12_samp->get_desc());
            }
            ID3D12DescriptorHeap* srv_heap = m_context->get_srv_table_heap();
            ID3D12DescriptorHeap* sampler_heap = m_context->get_sampler_table_heap();
            if (!srv_heap || !sampler_heap) return;
            ID3D12DescriptorHeap* heaps[2] = {srv_heap, sampler_heap};
            m_command_list->SetDescriptorHeaps(2, heaps);
            m_command_list->SetGraphicsRootDescriptorTable(
                m_sampler_table_root_index, m_context->get_sampler_table_gpu_handle(table_slot));
        }

        bool begin_default_render_pass(const float* clear_color, bool clear,
                                       bool use_depth) override {
            if (!m_context) return false;
            ID3D12Resource* backbuffer = m_context->get_current_render_target();
            if (!backbuffer) return false;
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_context->get_current_rtv_handle();
            begin_ui_render_pass(backbuffer, rtv, clear ? clear_color : nullptr, use_depth);
            return true;
        }

        void clear_framebuffer_attachment(const framebuffer& fb, uint32_t attachment,
                                          const clear_value& value) override {
            auto* dx_fb = dynamic_cast<const dx12_framebuffer*>(&fb);
            if (!dx_fb) return;
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = dx_fb->get_rtv_handle(attachment);
            if (rtv.ptr != 0) {
                clear_render_target_view(rtv, value.value.color);
            }
        }

        bool end_default_render_pass() override {
            if (!m_context) return false;
            ID3D12Resource* backbuffer = m_context->get_current_render_target();
            if (backbuffer) end_ui_render_pass(backbuffer);
            return true;
        }

    private:
        ID3D12Device* m_device;
        ComPtr<ID3D12CommandAllocator> m_allocator;
        dx12_context* m_context;
        std::function<void()> m_on_destroy;  ///< 销毁回调（归还命令分配器到命令池）
        ComPtr<ID3D12GraphicsCommandList> m_command_list;
        D3D12_COMMAND_LIST_TYPE m_list_type;   ///< 命令列表类型（DIRECT/COMPUTE/COPY，L2-A）
        bool m_is_recording;
        dx12_graphics_pipeline* m_current_pipeline;
        D3D12_PRIMITIVE_TOPOLOGY m_current_primitive_topology;
        uint32_t m_srv_table_root_index = 1;  // 当前根签名中 SRV 描述符表参数索引（绑定管线时同步）
        uint32_t m_sampler_table_root_index = 2; // 采样器描述符表参数索引
        std::optional<primitive_topology> m_primitive_topology; // 动态拓扑覆盖
        dynamic_graphics_state m_dynamic_state; // 动态图形状态累计覆盖（绑定新管线时重置）
        // T2b：共享 SRV 表堆的环形分配游标（每次表绑定占一段连续槽，begin() 复位）
        uint32_t m_srv_table_cursor = 0;
        // T2c-a：三元组缓存表槽（同一录制段内 (first_slot, n, 纹理指针序列) → 表堆基槽）。
        // 缓存按录制段失效：begin() 与 end() 都清空，避免跨段引用被覆写的槽位。
        struct srv_table_cache_entry {
            uint64_t key;
            uint32_t base;
        };
        std::vector<srv_table_cache_entry> m_srv_table_cache;
        static constexpr uint32_t k_srv_table_cache_miss = 0xFFFFFFFFu;

        /// 三元组缓存键：first_slot + n + 各槽纹理指针（指针本身即 SRV 身份，
        /// 同一纹理对象在同一段录制内不会换 SRV）。
        static uint64_t make_srv_table_cache_key(uint32_t first_slot,
                                                 texture* const* textures,
                                                 uint32_t n) {
            uint64_t h = 1469598103934665603ull;   // FNV-1a 64 位偏移基
            const auto mix = [&h](uint64_t v) {
                for (int b = 0; b < 8; ++b) {
                    h ^= (v >> (b * 8)) & 0xFFull;
                    h *= 1099511628211ull;
                }
            };
            mix(static_cast<uint64_t>(first_slot) << 32 | n);
            for (uint32_t i = 0; i < n; ++i) {
                mix(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(textures[i])));
            }
            return h;
        }

        /// 查缓存：命中返回已分配的表堆基槽，未命中返回 k_srv_table_cache_miss
        uint32_t find_srv_table_cache(uint64_t key) const {
            for (const auto& e : m_srv_table_cache) {
                if (e.key == key) return e.base;
            }
            return k_srv_table_cache_miss;
        }

        /// 登记缓存（只在真正新分配一段槽位后调用）
        void remember_srv_table_cache(uint64_t key, uint32_t base) {
            m_srv_table_cache.push_back(srv_table_cache_entry{key, base});
        }
        // 混合状态缓存（DX12 PSO 动态切换用）
        bool m_blend_enabled = false;
        blend_factor m_blend_src_color = blend_factor::src_alpha;
        blend_factor m_blend_dst_color = blend_factor::one_minus_src_alpha;
        blend_factor m_blend_src_alpha = blend_factor::one;
        blend_factor m_blend_dst_alpha = blend_factor::one_minus_src_alpha;
        // V6：聚合中的 UAV 屏障（同录制段收集去重，flush_uav_barriers 一次发射 N 条）。
        // mutable：flush 为 const 友好（get_command_list() 等 const 访问点也先发射）
        mutable std::vector<D3D12_RESOURCE_BARRIER> m_pending_uav_barriers_;

        // V6：发射聚合 UAV 屏障——所有会访问资源的录制点之前调用，
        // 保证「写者 dispatch 之后、读者 dispatch/拷贝/转换之前」的相对顺序不变
        void flush_uav_barriers() const {
            if (m_pending_uav_barriers_.empty()) return;
            m_command_list->ResourceBarrier(static_cast<UINT>(m_pending_uav_barriers_.size()),
                                            m_pending_uav_barriers_.data());
            m_pending_uav_barriers_.clear();
        }
    };

    class dx12_command_pool : public command_pool {
    public:
        dx12_command_pool(ID3D12Device* device, dx12_context* context = nullptr,
                          D3D12_COMMAND_LIST_TYPE list_type = D3D12_COMMAND_LIST_TYPE_DIRECT)
            : m_device(device), m_context(context), m_list_type(list_type) {
            RHI_TRACE(info, "<DX12_Command_Pool> 创建命令池, 列表类型=" +
                  std::string(list_type == D3D12_COMMAND_LIST_TYPE_DIRECT ? "DIRECT" :
                              list_type == D3D12_COMMAND_LIST_TYPE_COMPUTE ? "COMPUTE" : "COPY"));
        }

        ~dx12_command_pool() override {
            std::lock_guard<std::mutex> lk(m_allocator_mutex);
            RHI_TRACE(info, "<DX12_Command_Pool> 销毁命令池，回收 " +
                  std::to_string(m_allocator_pool.size()) + " 个命令分配器");
        }

        // 创建命令缓冲区：从池中复用空闲 ID3D12CommandAllocator（每个 buffer 独占，
        // 避免多帧并行录制时共享 allocator 的 Reset 冲突；分配器在 command_buffer
        // 析构时归还池内复用）
        std::unique_ptr<command_buffer> create_command_buffer() override {
            return create_command_buffer_of_type(m_list_type);
        }

        // L2-A：按目标队列类型创建命令缓冲区（DIRECT/COMPUTE/COPY）。
        // COPY 列表仅承载复制/屏障命令（上传/读回走 COPY 队列专用）。
        // T5：allocator 池加锁——多帧并发 create/归还（V2 每帧独立 recorder）会对
        // 同一 m_allocator_pool 做 pop_back/push_back，无锁即数据竞争。
        std::unique_ptr<command_buffer> create_command_buffer_of_type(D3D12_COMMAND_LIST_TYPE list_type) {
            ComPtr<ID3D12CommandAllocator> allocator;
            {
                std::lock_guard<std::mutex> lk(m_allocator_mutex);
                if (!m_allocator_pool.empty()) {
                    allocator = std::move(m_allocator_pool.back());
                    m_allocator_pool.pop_back();
                }
            }
            if (!allocator) {
                HRESULT hr = m_device->CreateCommandAllocator(list_type,
                                                              IID_PPV_ARGS(&allocator));
                dx12_utils::check_hresult(hr, "创建命令分配器");
            }

            // 归还回调：command_buffer 析构时把 allocator 归还池（生命周期：池必须
            // 比其创建的 buffer 存活更久——device 生命周期约束保证这一点）。
            // T5：归还同样在锁内（多帧并发析构路径）。
            auto self = this;
            return std::make_unique<dx12_command_buffer>(
                m_device, allocator.Get(), m_context,
                [self, allocator]() {
                    std::lock_guard<std::mutex> lk(self->m_allocator_mutex);
                    self->m_allocator_pool.push_back(allocator);
                },
                list_type);
        }

        // 空闲分配器数量（诊断/测试用）
        size_t free_allocator_count() const {
            std::lock_guard<std::mutex> lk(m_allocator_mutex);
            return m_allocator_pool.size();
        }

        // 预分配命令分配器（可选：提前建好 N 个避免运行时创建开销）
        void preallocate(size_t count) {
            for (size_t i = 0; i < count; ++i) {
                ComPtr<ID3D12CommandAllocator> allocator;
                HRESULT hr = m_device->CreateCommandAllocator(m_list_type,
                                                              IID_PPV_ARGS(&allocator));
                dx12_utils::check_hresult(hr, "预分配命令分配器");
                std::lock_guard<std::mutex> lk(m_allocator_mutex);
                m_allocator_pool.push_back(std::move(allocator));
            }
        }

    private:
        ID3D12Device* m_device;
        dx12_context* m_context;
        D3D12_COMMAND_LIST_TYPE m_list_type;    ///< 命令池默认命令列表类型（L2-A）
        // T5：allocator 池互斥（取用 / 归还 / 诊断读 / 预分配；多帧并发录制）
        mutable std::mutex m_allocator_mutex;
        std::vector<ComPtr<ID3D12CommandAllocator>> m_allocator_pool;  ///< 空闲命令分配器池
    };

}
}

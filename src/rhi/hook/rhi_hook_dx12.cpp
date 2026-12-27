// ==============================================================================
// rhi_hook_dx12.cpp - DX12 present 前整帧回读（平台专属，#if 门控）
// ==============================================================================
// 平台头（d3d12.h / dxgi1_6.h）只在本 TU 且只在 Windows + 开启态出现，
// 不污染 rhi::hook 公共头的依赖面。参考实现：
//   include/rhi/directx12/dx12_texture_staging.h （download_from_gpu / footprint / map）
//   include/rhi/directx12/dx12_context.h         （present / readback_pixel_debug）
//
// 资源状态纪律：回缓冲在 present 调用点通常处于 PRESENT（或跟踪态）。这里
//   PRESENT → COPY_SOURCE → PRESENT 成对屏障，提交后 wait_for_gpu 再 Map；
//   结束按 get_backbuffer_state(frame) 把跟踪态写回，不改渲染语义。
// 失败一律软失败（status=failed / unsupported），不抛异常、不破坏 present。
// ==============================================================================

#include "rhi/hook/rhi_hook.h"

#if DSWY_RHI_HOOK_ENABLE && (defined(_WIN32) || defined(_WIN64))

#include "rhi/hook/rhi_hook_types.h"
#include "rhi/hook/dx12_present_hook.h"
#include "rhi/directx12/dx12_context.h"   // dx12_context：复用现有后端抽象
#include "frame_buffer_pool.h"            // runtime MemoryToken + BufferPool 租借

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>

namespace rhi {
namespace hook {

    using Microsoft::WRL::ComPtr;

    frame_capture capture_frame_dx12(context* ctx, uint64_t frame_number) {
        frame_capture out;
        out.backend = backend_type::directx12;
        out.frame_number = frame_number;
        out.status = capture_status::unsupported;

        auto* dx12_ctx = dynamic_cast<directx12::dx12_context*>(ctx);
        if (dx12_ctx == nullptr || !dx12_ctx->is_valid()) {
            return out; // 无 DX12 上下文 → 软失败
        }

        ID3D12Device* device = dx12_ctx->get_dx12_device();
        ID3D12CommandQueue* queue = dx12_ctx->get_command_queue();
        ID3D12Resource* back_buffer = dx12_ctx->get_current_render_target();
        if (device == nullptr || queue == nullptr || back_buffer == nullptr) {
            return out;
        }

        const D3D12_RESOURCE_DESC tex_desc = back_buffer->GetDesc();
        const uint32_t width = static_cast<uint32_t>(tex_desc.Width);
        const uint32_t height = static_cast<uint32_t>(tex_desc.Height);
        if (width == 0 || height == 0) {
            return out;
        }

        // D3D12_PLACED_SUBRESOURCE_FOOTPRINT：求对齐后的行距与总字节数
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
        UINT64 total_bytes = 0;
        device->GetCopyableFootprints(&tex_desc, 0, 1, 0, &footprint, nullptr, nullptr, &total_bytes);
        const UINT row_pitch = footprint.Footprint.RowPitch;
        if (row_pitch == 0 || total_bytes == 0) {
            return out;
        }

        const UINT frame_index = dx12_ctx->get_current_frame_index();
        const D3D12_RESOURCE_STATES tracked_state = dx12_ctx->get_backbuffer_state(frame_index);

        // READBACK 堆资源（COPY_DEST 初始态）
        D3D12_RESOURCE_DESC rb_desc = {};
        rb_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rb_desc.Width = total_bytes;
        rb_desc.Height = 1;
        rb_desc.DepthOrArraySize = 1;
        rb_desc.MipLevels = 1;
        rb_desc.SampleDesc.Count = 1;
        rb_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES rb_heap = {};
        rb_heap.Type = D3D12_HEAP_TYPE_READBACK;
        rb_heap.CreationNodeMask = 1;
        rb_heap.VisibleNodeMask = 1;
        ComPtr<ID3D12Resource> readback;
        if (FAILED(device->CreateCommittedResource(&rb_heap, D3D12_HEAP_FLAG_NONE, &rb_desc,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)))) {
            out.status = capture_status::failed;
            return out;
        }

        // 一次性命令列表：PRESENT(跟踪态) → COPY_SOURCE → 复制 → 还原
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> cmd_list;
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                    IID_PPV_ARGS(&allocator))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                    allocator.Get(), nullptr, IID_PPV_ARGS(&cmd_list)))) {
            out.status = capture_status::failed;
            return out;
        }

        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = back_buffer;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = tracked_state;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        cmd_list->ResourceBarrier(1, &barrier);

        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = back_buffer;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = readback.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint = footprint.Footprint;
        cmd_list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.StateAfter = tracked_state;
        cmd_list->ResourceBarrier(1, &barrier);
        cmd_list->Close();

        ID3D12CommandList* lists[] = { cmd_list.Get() };
        queue->ExecuteCommandLists(1, lists);
        if (!dx12_ctx->wait_for_gpu()) {
            out.status = capture_status::failed;
            return out;
        }
        dx12_ctx->set_backbuffer_state(frame_index, tracked_state); // 跟踪态不变

        // Map → 逐行 memcpy（跨过对齐 padding）→ 归还租借，拷入自有 vector
        const size_t tight_pitch = static_cast<size_t>(width) * 4u; // 回缓冲固定 RGBA8/BGRA8
        detail::frame_buffer_lease lease(tight_pitch * height);
        if (!lease) {
            out.status = capture_status::failed;
            return out;
        }
        D3D12_RANGE read_range = { 0, total_bytes };
        void* mapped = nullptr;
        if (FAILED(readback->Map(0, &read_range, &mapped))) {
            out.status = capture_status::failed;
            return out;
        }
        auto* bytes = static_cast<uint8_t*>(lease.data());
        const auto* src_bytes = static_cast<const uint8_t*>(mapped);
        for (uint32_t row = 0; row < height; ++row) {
            std::memcpy(bytes + static_cast<size_t>(row) * tight_pitch,
                        src_bytes + static_cast<size_t>(row) * row_pitch,
                        tight_pitch);
        }
        readback->Unmap(0, nullptr);

        out.pixels.assign(bytes, bytes + tight_pitch * height);
        out.width = width;
        out.height = height;
        out.status = capture_status::ok;
        return out;
    }

    present_hook make_dx12_hook() {
        return present_hook(&capture_frame_dx12);
    }

} // namespace hook
} // namespace rhi

#endif // DSWY_RHI_HOOK_ENABLE && Windows

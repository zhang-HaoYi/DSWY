// compute_context_vram.cpp - 神经网络分支显存监控实现（GPU 专属 TU）
//
// 职责：compute_context::query_vram / release_vram_monitor 的实现。
// 仅本 TU include 重量级 RHI 头（gl_vram_monitor.h / dx12_vram_monitor.h），
// 避免 compute_context.h 的 CPU 侧包含者（tensor_router 等）被拖入 GL/DX 依赖。
//
// 链路（搬自旧分支 gpu 路径的显存监控思路，经 RHI vram_monitor 实现）：
//   GL 后端：GL_NVX_gpu_memory_info → DXGI 回退 → 不可用返回 false
//   DX12 后端：DXGI 1.4 QueryVideoMemoryInfo → 不可用返回 false

#include "AI/neural_network/compute/compute_context.h"

#include "rhi/opengl/gl_vram_monitor.h"

#ifdef _WIN32
#include "rhi/directx12/dx12_vram_monitor.h"
#endif

namespace AI::neural_network::compute {

// 查询当前显存使用（惰性创建监控器；支持 GL 和 DX12 后端）
bool compute_context::query_vram(vram_info& out) {
    if (!initialized_) return false;

    if (backend_ == rhi::backend_type::opengl) {
        if (!vram_mon_) {
            vram_mon_ = new rhi::opengl::gl_vram_monitor();
        }
        auto* mon = static_cast<rhi::opengl::gl_vram_monitor*>(vram_mon_);
        if (mon->query_usage(out.total_bytes, out.used_bytes)) {
            out.usage_pct = (out.total_bytes > 0)
                ? static_cast<int>(out.used_bytes * 100 / out.total_bytes)
                : -1;
            return true;
        }
        return false;
    }

#ifdef _WIN32
    if (backend_ == rhi::backend_type::directx12) {
        if (!vram_mon_) {
            vram_mon_ = new rhi::directx12::dx12_vram_monitor();
        }
        auto* mon = static_cast<rhi::directx12::dx12_vram_monitor*>(vram_mon_);
        if (mon->query_usage(out.total_bytes, out.used_bytes)) {
            out.usage_pct = (out.total_bytes > 0)
                ? static_cast<int>(out.used_bytes * 100 / out.total_bytes)
                : -1;
            return true;
        }
        return false;
    }
#endif

    return false;
}

// 释放监控器（上下文关闭前调用）
void compute_context::release_vram_monitor() {
    if (!vram_mon_) return;

    if (backend_ == rhi::backend_type::opengl) {
        delete static_cast<rhi::opengl::gl_vram_monitor*>(vram_mon_);
    }
#ifdef _WIN32
    else if (backend_ == rhi::backend_type::directx12) {
        delete static_cast<rhi::directx12::dx12_vram_monitor*>(vram_mon_);
    }
#endif
    // Unknown backend: cannot safely delete (no type info); leak is
    // preferable to UB. This path should never be reached in practice.
    vram_mon_ = nullptr;
}

} // namespace AI::neural_network::compute

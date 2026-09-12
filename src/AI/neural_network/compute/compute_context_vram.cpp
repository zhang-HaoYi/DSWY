// compute_context_vram.cpp - 神经网络分支显存监控实现（GPU 专属 TU）
//
// 职责：compute_context::query_vram / release_vram_monitor 的实现。
// 仅本 TU include 重量级 RHI GL 头（gl_vram_monitor.h → glew/dxgi），
// 避免 compute_context.h 的 CPU 侧包含者（tensor_router 等）被拖入 GL 依赖。
//
// 链路（搬自旧分支 gpu 路径的显存监控思路，经 RHI gl_vram_monitor 实现）：
//   GL 后端：GL_NVX_gpu_memory_info → DXGI 回退 → 不可用返回 false
//   DX12 后端：真实查询暂挂起，当前返回 false

#include "AI/neural_network/compute/compute_context.h"

#include "rhi/opengl/gl_vram_monitor.h"

namespace AI::neural_network::compute {

// 查询当前显存使用（惰性创建监控器；仅 GL 后端支持）
bool compute_context::query_vram(vram_info& out) {
    if (!initialized_ || backend_ != rhi::backend_type::opengl) return false;
    if (!vram_mon_) {
        vram_mon_ = new rhi::opengl::gl_vram_monitor();
    }
    auto* mon = static_cast<rhi::opengl::gl_vram_monitor*>(vram_mon_);
    return mon->query_usage(out.total_bytes, out.used_bytes);
}

// 释放监控器（GL 上下文关闭前调用）
void compute_context::release_vram_monitor() {
    if (vram_mon_) {
        delete static_cast<rhi::opengl::gl_vram_monitor*>(vram_mon_);
        vram_mon_ = nullptr;
    }
}

} // namespace AI::neural_network::compute

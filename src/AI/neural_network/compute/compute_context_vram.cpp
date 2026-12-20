// compute_context_vram.cpp - 神经网络分支 GPU 专属 TU 实现
//
// 职责：
// - compute_context::query_vram / release_vram_monitor（显存监控）
// - compute_context::setup_buffer_pool / release_buffer_pool / create_gpu_buffer（R2 池化）
// 仅本 TU include 重量级 RHI 头（gl_vram_monitor / gl_buffer_pool / dx12_*），
// 避免 compute_context.h 的 CPU 侧包含者（tensor_router 等）被拖入 GL/DX 依赖。
//
// 链路（显存监控，搬自旧分支 gpu 路径）：
//   GL 后端：GL_NVX_gpu_memory_info → DXGI 回退 → 不可用返回 false
//   DX12 后端：DXGI 1.4 QueryVideoMemoryInfo → 不可用返回 false

#include "AI/neural_network/compute/compute_context.h"

#include "rhi/buffer_pool.h"
#include "rhi/opengl/gl_buffer_pool.h"
#include "rhi/opengl/gl_vram_monitor.h"

#ifdef _WIN32
#include "rhi/directx12/dx12_context.h"
#include "rhi/directx12/dx12_staging_buffer.h"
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

// ── R2：后端缓冲池 + dispatcher 池联动 ──
// 与 src/ai_network_gpu/gpu_backend.cpp 的 set_pool_linkage 接法同型：
//   advance     — 每批 submit 推进提交序号
//   retire_all  — 单算子 submit_and_wait 后全量退役
//   retire_batch — 批尾退役 seq-1 及以前并返回退役数
//                 （0 ⇒ 无失效 ⇒ end_batch_submit 可保留描述符缓存）
// 池未创建时三回调保持为空 ⇒ end_batch_submit 走保守 clear（与改前一致）。
void compute_context::setup_buffer_pool() {
    if (!dispatcher_) return;

    if (backend_ == rhi::backend_type::opengl) {
        buffer_pool_ = std::make_shared<rhi::opengl::gl_buffer_pool>();
    }
#ifdef _WIN32
    else if (backend_ == rhi::backend_type::directx12) {
        auto* dx12_ctx = dynamic_cast<rhi::directx12::dx12_context*>(context_.get());
        if (dx12_ctx && dx12_ctx->get_dx12_device()) {
            buffer_pool_ = std::make_shared<rhi::directx12::dx12_buffer_pool>(
                dx12_ctx->get_dx12_device());
        } else {
            print(MES::_war,
                  "<NN_Compute> DX12 上下文无可用设备，缓冲池未创建（描述符缓存保守 clear）");
        }
    }
#endif

    if (!buffer_pool_) return;

    auto pool = buffer_pool_;
    dispatcher_->set_pool_linkage(
        [pool]() { pool->advance_submit_seq(); },
        // T5：退役水位 = min(当前提交序号, 在途帧 epoch 水位)——多帧在飞时不放行
        // 仍被活动帧句柄引用的缓冲（方案 §5 风险）；无活动帧（V1/训练）时水位=序号，
        // 与旧口径逐字一致。
        [pool]() { pool->retire_until(pool->retire_watermark()); },
        [pool]() -> size_t {
            const uint64_t cap = pool->retire_watermark();
            if (cap > 0) return pool->retire_until(cap - 1);
            return 0;
        },
        // T7 P1-1：池纪元入描述符缓存完整键（物理驱逐后缓存 miss 重建）
        [pool]() -> uint64_t { return pool->generation(); });
    print(MES::_log, "<NN_Compute> 缓冲池已接入 dispatcher 池联动: {}",
          pool->stats_summary());
}

// T2：每桶空闲驻留预算（DX12）。GL 池无对应驻留字节预算调优面，返回 false；
// 池未接入时同样返回 false（调用方忽略即可，不影响既有行为）。
bool compute_context::set_buffer_pool_bucket_budget(size_t bytes) {
#ifdef _WIN32
    if (backend_ == rhi::backend_type::directx12 && buffer_pool_) {
        if (auto* p = dynamic_cast<rhi::directx12::dx12_buffer_pool*>(buffer_pool_.get())) {
            p->set_bucket_vram_budget(bytes);
            return true;
        }
    }
#endif
    (void)bytes;
    return false;
}

// 退役并释放缓冲池。调用方（shutdown）须保证：
//   ① dispatcher 已 reset（联动回调不再持有 pool）
//   ② GL/DX 上下文尚未销毁（池析构要 glDeleteBuffers / 释放 COM）
// 仍被用户 GpuTensor 持有的缓冲：其 shared_ptr 删除器捕获 pool（enable_shared_from_this），
// 池对象存活至最后引用释放；正常训练 teardown 时张量先于 context 死亡。
void compute_context::release_buffer_pool() {
    if (!buffer_pool_) return;
    buffer_pool_->retire_until(~uint64_t{0});  // pending 全部放行
    buffer_pool_.reset();
}

// ── R2：优先池 acquire；池空/未接入回退直接创建 ──
// 池路径与 gpu_backend::create_buffer 同型：acquire 前仅退役「更早批次确认完成」
// 的缓冲（seq-1 及以前）；本批/在途缓冲仍 pending，不会被复用。
// 返回的 shared_ptr 自定义删除器归还池（非 delete）。
std::shared_ptr<rhi::buffer> compute_context::create_gpu_buffer(size_t size_bytes) {
    if (!device_) return nullptr;

    if (buffer_pool_) {
        // 批处理安全：仅退役更早批次确认完成的缓冲；批内复用禁止（见 gpu_backend 注释）
        // T5：以在途帧 epoch 水位封顶（多帧在飞时不放行他帧仍持有的缓冲）
        const uint64_t cap = buffer_pool_->retire_watermark();
        if (cap > 0) {
            buffer_pool_->retire_until(cap - 1);
        }
        // T10.2（G3）：池现在只产出 rhi 通用句柄 buffer_handle（无 AI 类型），
        // 本 NN 路径只用底层 rhi::buffer，句柄本身随作用域释放
        auto handle = buffer_pool_->acquire(size_bytes);
        if (handle.buffer) return handle.buffer;
        // 池 acquire 失败（OOM 等）：告警已由池打出，此处回退直接创建尝试一次
        print(MES::_war, "<NN_Compute> 缓冲池 acquire 失败（{}B），回退直接创建", size_bytes);
    }

    return device_->create_staging_buffer(
        size_bytes,
        rhi::buffer_type::storage,
        rhi::staging_direction::bidirectional);
}

} // namespace AI::neural_network::compute

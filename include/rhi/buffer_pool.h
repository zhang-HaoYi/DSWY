// buffer_pool.h - RHI 显存缓冲池抽象接口
//
// 背景：训练路径每次 dispatch 都会新建 default+upload+readback 三块显存并
// 即时释放，无任何复用，是 GL 训练性能瓶颈之一。本接口将缓冲生命周期管理
// 收敛到池：
//   - acquire      ：优先复用池内空闲缓冲，池空时才真正向 GPU 申请显存
//   - release      ：归还缓冲进入 pending 延迟退役队列（标记当前提交序号），
//                    而不是立即销毁，防止 GPU 尚未读完就被复用
//   - retire_until ：确认 submit_seq 及以前的提交已完成，才把对应缓冲退回
//                    空闲表（可复用），并控制池驻留显存上限
//   - 代次标记     ：每个池化缓冲带代次计数，每次复用 +1，配合延迟退役
//                    从两个维度防止"GPU 未读完即复用"的竞态
//
// 后端实现：
//   - OpenGL: include/rhi/opengl/gl_buffer_pool.h（已实现）
//   - DX12  : include/rhi/directx12/dx12_staging_buffer.h 中 dx12_buffer_pool
//             （精确尺寸分组 + pending 延迟退役，GPU 完成确认由调用方联动）

#pragma once

#include <cstdint>
#include <memory>
#include <string>

// gpu_tensor 是 AI 网络层在 RHI 缓冲之上的语义封装（shared_ptr<rhi::buffer> +
// 元素计数 + 主机镜像），池化接口直接复用该类型以保持 AI 网络路径 API 不变
#include "AI/network/gpu/gpu_backend.h"

namespace rhi {

// 显存缓冲池抽象接口
class buffer_pool {
public:
    virtual ~buffer_pool() = default;

    // 获取一块至少 size_bytes 字节的 GPU 缓冲
    // 优先命中对应分桶的空闲表；池空时由后端实现新建（GL: glGenBuffers+glBufferData）
    virtual AI::network::gpu::gpu_tensor acquire(size_t size_bytes) = 0;

    // 显式归还缓冲到池：进入 pending 延迟退役队列并标记当前提交序号
    // 注：通过 gpu_tensor 析构（shared_ptr 最后引用释放）也会触发同样的归还路径
    virtual void release(AI::network::gpu::gpu_tensor buf) = 0;

    // 确认 submit_seq 及以前标记的提交均已由 GPU 完成
    // 实现应把对应 pending 缓冲退回空闲表供 acquire 复用；超出驻留上限的
    // 缓冲在此处物理回收（GL: glDeleteBuffers）
    // 返回本次实际退役（pending→free）的缓冲数：0 = 无退役 ⇒ 句柄/地址未因
    // 本次调用失效（供 P2-1 描述符缓存「无退役则保留」判据）。
    virtual size_t retire_until(uint64_t submit_seq) = 0;

    // 当前提交序号（每次 GPU 提交完成后由 advance_submit_seq 递增）
    virtual uint64_t current_submit_seq() const = 0;

    // 推进提交序号：在每次 dispatch submit 完成后调用
    void advance_submit_seq() { ++m_submit_seq; }

    // 缓冲池健康统计摘要（供训练每 epoch 健康输出融合；后端无关）。
    // 默认空串：未实现统计的后端（DX12 未落地池化/无池）返回空，调用方省略。
    virtual std::string stats_summary() { return {}; }

protected:
    uint64_t m_submit_seq = 0;
};

} // namespace rhi

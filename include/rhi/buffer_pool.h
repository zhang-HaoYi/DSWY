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
//   - OpenGL: include/rhi/opengl/gl_buffer_pool.h（2 幂分桶 + LRU + 溢出卸载）
//   - DX12  : include/rhi/directx12/dx12_staging_buffer.h 中 dx12_buffer_pool
//             （2 幂分桶 + pending 延迟退役 + LRU 驻留上限/空闲总数上限/OOM 救援，
//             GPU 完成确认由调用方联动；device 缓冲无 GL release_storage 语义，
//             LRU 卸载即物理 delete 释放 ID3D12Resource）

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "resources.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

// ===== T10.2（G3）：池化缓冲的 RHI 通用句柄 =====
// 去 AI 依赖：本头不再 include / 引用 AI 层类型；池按「句柄」收发缓冲，
// AI 网络层（gpu_tensor / gpu_buffer）只在自己的调用点做句柄适配。
//
// 语义：
//   - buffer      ：底层 rhi::buffer；自定义删除器（池实现内部）在最后引用释放时
//                   把缓冲归还池（进 pending 延迟退役队列），而非直接销毁；
//   - element_count：以 4 字节元素（float）计的容量 = 请求字节数 / 4，纯标量口径，
//                   与后端/AI dtype 无关（fp16 存储等场景由调用方自行换算）；
//   - size_bytes()：element_count * 4，便于调用方复用同一口径；
//   - 空句柄（buffer == nullptr）表示 acquire 失败（OOM），调用方应回退。
struct buffer_handle {
    std::shared_ptr<buffer> buffer;
    size_t element_count = 0;

    size_t size_bytes() const { return element_count * sizeof(float); }  // 4 字节元素口径
    explicit operator bool() const { return buffer != nullptr; }
    void reset() {
        buffer.reset();
        element_count = 0;
    }
};

// 显存缓冲池抽象接口
class buffer_pool {
public:
    virtual ~buffer_pool() = default;

    // 获取一块至少 size_bytes 字节的 GPU 缓冲
    // 优先命中对应分桶的空闲表；池空时由后端实现新建（GL: glGenBuffers+glBufferData）
    virtual buffer_handle acquire(size_t size_bytes) = 0;

    // 显式归还缓冲到池：进入 pending 延迟退役队列并标记当前提交序号
    // 注：通过 buffer_handle 析构（shared_ptr 最后引用释放）也会触发同样的归还路径
    virtual void release(buffer_handle buf) = 0;

    // 确认 submit_seq 及以前标记的提交均已由 GPU 完成
    // 实现应把对应 pending 缓冲退回空闲表供 acquire 复用；超出驻留上限的
    // 缓冲在此处物理回收（GL: glDeleteBuffers）
    // T5：多帧在飞时调用方须以 retire_watermark() 封顶本参数（见 epoch_begin 注释），
    // 否则可能放行仍被活动帧句柄引用的缓冲。
    // 返回本次实际退役（pending→free）的缓冲数：0 = 无退役 ⇒ 句柄/地址未因
    // 本次调用失效（供 P2-1 描述符缓存「无退役则保留」判据）。
    virtual size_t retire_until(uint64_t submit_seq) = 0;

    // 当前提交序号（每次 GPU 提交完成后由 advance_submit_seq 递增）
    virtual uint64_t current_submit_seq() const = 0;

    // 推进提交序号：在每次 dispatch submit 完成后调用
    void advance_submit_seq() { ++m_submit_seq; }

    // ==================== T5：在途帧 epoch（多帧在飞的退役水位） ====================
    // 问题（方案 §5 风险原文）：池按全局 submit_seq 退役，多帧在飞时会放行「仍被
    // 他帧 router/句柄引用」的缓冲（retire_all/retire_batch 拿到的是全局当前序号，
    // GPU 全量同步只证明「提交完成」，不证明「没有活着的帧还持有句柄」）。
    //
    // 口径：帧入口 epoch_begin() 登记「本帧开始时的提交序号 start_seq」，帧出口
    // epoch_end() 撤销。任何 pending 缓冲的 stamp s 都在它被 release 的那一刻打上
    // 当前全局序号；放行条件 = s < min(活动帧 start_seq)：
    //   · 持有性：帧 F 活跃于 stamp 时刻 ⇒ F.start_seq ≤ s ⇒ 水位 > s 时 F 必已结束
    //     （且帧出口在结束前已 drop 全部句柄），活动帧（start>s）在 stamp 后才启动，
    //     不可能持有该缓冲 ⇒ 无 use-after-recycle；
    //   · GPU 完成：能推进到「水位 > s」意味着所有 start ≤ s 的帧都已结束，而每帧
    //     出口都有 end_batch_submit / wait（Signal+Wait）全量同步 ⇒ 其 GPU 工作完成。
    // 无活动帧（V1 / 训练单帧路径，从不调 epoch_begin）时水位 = UINT64_MAX ⇒
    // retire 口径与旧实现逐字一致（C1「V1/训练行为不变」）。
    // 注意与 generation() 区分：generation 是物理驱逐纪元（描述符缓存假命中防线），
    // 本值是在途帧水位（回收放行防线），两者互不替代。
    uint64_t epoch_begin() {
        uint64_t start_seq = m_submit_seq.load(std::memory_order_acquire);
        uint64_t token = 0;
        {
            std::lock_guard<std::mutex> lk(m_epoch_mutex);
            token = ++m_epoch_seq;
            m_active_epochs_.push_back({token, start_seq});
            uint64_t wm = UINT64_MAX;
            for (const auto& e : m_active_epochs_) {
                if (e.start_seq < wm) wm = e.start_seq;
            }
            m_epoch_watermark.store(wm, std::memory_order_release);
        }
        return token;
    }

    // 帧出口：撤销一个活动 epoch（按 token；重复/未知 token 静默忽略）
    void epoch_end(uint64_t token) {
        std::lock_guard<std::mutex> lk(m_epoch_mutex);
        for (auto it = m_active_epochs_.begin(); it != m_active_epochs_.end(); ++it) {
            if (it->token == token) {
                m_active_epochs_.erase(it);
                break;
            }
        }
        uint64_t wm = UINT64_MAX;
        for (const auto& e : m_active_epochs_) {
            if (e.start_seq < wm) wm = e.start_seq;
        }
        m_epoch_watermark.store(wm, std::memory_order_release);
    }

    // 有效退役水位 = min(当前提交序号, 在途帧水位)：
    // retire 调用方一律先取本值再 retire_until(...)，即可同时满足
    // 「GPU 已确认 ≤ 该序号的提交完成」与「无活动帧仍持有该序号段的句柄」。
    uint64_t retire_watermark() const {
        const uint64_t wm = m_epoch_watermark.load(std::memory_order_acquire);
        const uint64_t seq = m_submit_seq.load(std::memory_order_acquire);
        return (wm < seq) ? wm : seq;
    }

    // 活动帧数（观测/测试用）
    size_t active_epoch_count() const {
        std::lock_guard<std::mutex> lk(m_epoch_mutex);
        return m_active_epochs_.size();
    }

    // 池纪元（非虚，T7 P1-1 描述符缓存假命中防线）：
    // 实现每次【物理驱逐】（delete 空闲缓冲——LRU 超预算 / 空闲总数超限 / OOM 跨桶救援）
    // 递增 m_generation_；描述符缓存完整键混入该值（经 set_pool_linkage 的 generation
    // 回调查询），命中要求纪元一致——驱逐发生后全部调度器的缓存条目一律 miss 重建，
    // 消除「兄弟调度器缓存持悬垂资源地址、同址同桶复用时假命中」窗口。
    // 语义约束：仅物理 delete 递增；pending→free 的放行复用不递增（资源地址未变，
    // 不破坏单调度器「free 转移必伴随本调度器清空」不变式——清空判据仍由
    // retire_until 返回值驱动，本值只做增量防线）。GL 池当前不推进（恒 0，
    // GL 行为零变化）。非虚方法：不改动本接口任何虚函数签名。
    uint64_t generation() const { return m_generation_; }

    // 缓冲池健康统计摘要（供训练每 epoch 健康输出融合；后端无关）。
    // 默认空串：未实现统计的后端（DX12 未落地池化/无池）返回空，调用方省略。
    virtual std::string stats_summary() { return {}; }

protected:
    // 原子化（2026-11-01 池加锁配套）：advance 在提交线程、读取在推理/退役线程，
    // 普通 uint64_t 是数据竞争；对齐 64 位原子读改写在目标平台零额外开销。
    std::atomic<uint64_t> m_submit_seq{0};
    // 池纪元计数（见 generation() 注释）：实现于物理驱逐点递增
    std::atomic<uint64_t> m_generation_{0};

    // ===== T5：在途帧 epoch 状态（见 epoch_begin 注释）=====
    struct inflight_epoch {
        uint64_t token = 0;
        uint64_t start_seq = 0;
    };
    mutable std::mutex m_epoch_mutex;                 // 保护下两行（帧并发 begin/end）
    std::vector<inflight_epoch> m_active_epochs_;
    uint64_t m_epoch_seq = 0;                         // token 单调分配
    // 活动帧 start_seq 最小值（无活动帧 = UINT64_MAX）；retire 水位读它
    std::atomic<uint64_t> m_epoch_watermark{UINT64_MAX};
};

} // namespace rhi

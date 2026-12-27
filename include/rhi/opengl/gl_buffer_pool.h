// gl_buffer_pool.h - OpenGL 显存缓冲池实现
//
// 设计要点：
//   - 2 幂分桶：按请求字节数向上取整到最近的 2 幂（最小 1KB）作为桶大小，
//     每个桶维护一条空闲 free list，同尺寸请求稳定复用，跨尺寸不互借
//   - 延迟退役：release 不立即销毁，而是进入 pending 队列并标记当前提交序号；
//     retire_until(submit_seq) 确认该序号及以前的提交已由 GPU 完成后才把
//     缓冲退回空闲表（可复用）；桶超驻留预算时按 LRU 释放最久未用的（release_storage
//     释放 VRAM 保留 GL 句柄，数据以调用方主机镜像为准），热缓冲保留 VRAM 复用零替换
//     （消除存储替换残留导致的驱动显存爬升），仅空闲对象总数超上限（驱动元数据
//     开销）时才物理回收（glDeleteBuffers）
//   - 代次标记：每个池化缓冲带代次计数，每次复用 +1，与延迟退役共同防止
//     "GPU 未读完即复用"；代次可通过 get_generation 查询用于诊断与测试
//   - 生命周期：归还路径挂在 shared_ptr<rhi::buffer> 自定义删除器上——
//     gpu_tensor 析构（最后引用释放）即自动回池，无需显式调用 release
//   - 显存溢出模式（VRAM 卸载）：RHI 初始化后由 gl_vram_monitor 获取真实
//     VRAM 容量（NVX 扩展 → DXGI 回退，不硬编码）。acquire 时查询显存使用率，
//     达到溢出阈值（85%）时本次获取的缓冲进入溢出模式：新建缓冲构造后立即
//     释放 VRAM（数据驻留调用方主机镜像），使用时由 upload/download
//     路径 ensure_storage 重新分配；溢出缓冲在 retire_until 确认（GPU 已完成）
//     回池时再次释放 VRAM，留足空间。使用率回落（<80%，带滞回）后退出溢出模式。
//     注意：释放点必须在 retire_until 而非 retire_raw——pending 期间缓冲仍可能
//     被「已录制未执行」的批命令引用，提前释放 VRAM 会破坏数据有效性。
//     不可获取显存信息时（扩展与 DXGI 均不可用）整体退化为原有行为。
//   - 池加锁（2026-11-01）：acquire（推理线程）与 gpu_tensor 删除器归还
//     （retire_raw，可能任意线程）并发触碰 free/pending/代次/LRU 表，互斥保护；
//     提交序号（基类 m_submit_seq）为原子。溢出状态转移收敛为纯函数
//     next_overflow_state（采样失败 pct<0 状态保持——防 monitor 失败脉冲
//     借 85/80 滞回自激振荡），单测直接驱动，无需真实显存/上下文。
//
// 依赖 GL 上下文：gl_buffer 构造/析构使用 glGenBuffers/glBufferData/glDeleteBuffers，
// 必须在 GL 上下文激活期间使用（与 gpu_device_manager 生命周期一致）。

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../buffer_pool.h"
#include "gl_resources.h"
#include "gl_vram_monitor.h"
#include <deque>
#include <unordered_map>
#include <vector>
#include <string>
#include <algorithm>
#include <cstdint>
#include <mutex>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

// OpenGL 显存缓冲池
class gl_buffer_pool : public rhi::buffer_pool,
                       public std::enable_shared_from_this<gl_buffer_pool> {
public:
    gl_buffer_pool() = default;

    ~gl_buffer_pool() override {
        // 池销毁：物理回收全部未归还缓冲（glDeleteBuffers 由 gl_buffer 析构完成）
        for (auto& [key, list] : m_free) {
            for (rhi::buffer* b : list) delete b;
        }
        for (auto& e : m_pending) {
            delete e.buf;
        }
        m_free.clear();
        m_pending.clear();
    }

    // ---- rhi::buffer_pool 接口实现 ----

    rhi::buffer_handle acquire(size_t size_bytes) override {
        // 池加锁：与 retire_raw（删除器线程归还）互斥。update_overflow_state
        // （虚，测试可覆写）在锁内执行——覆写实现不得重入本池加锁接口（自死锁）
        std::lock_guard<std::mutex> lock(m_mutex);

        // T10.2（G3）：池只产出 RHI 通用句柄；主机镜像/元素计数由调用方（AI 层）自备
        rhi::buffer_handle t;
        t.element_count = size_bytes / sizeof(float);

        rhi::buffer* raw = obtain_raw(size_bytes);
        if (!raw) {
            // 显存分配失败（GL_OUT_OF_MEMORY）：返回空 buffer 并显式告警，不得静默继续
            print(MES::_war, "<GL_Buffer_Pool> acquire 失败：{} 字节显存分配 OOM，返回空 buffer",
                  size_bytes);
            return t;
        }
        // 自定义删除器：最后引用析构时归还池（进 pending），而非 glDeleteBuffers
        // 捕获 shared_ptr 保证池生命周期不短于任何在途缓冲
        std::shared_ptr<gl_buffer_pool> self = shared_from_this();
        t.buffer = std::shared_ptr<rhi::buffer>(raw, [self](rhi::buffer* b) {
            self->retire_raw(b);
        });
        return t;
    }

    void release(rhi::buffer_handle buf) override {
        // 显式归还：与 buffer_handle 析构触发的删除器语义一致
        // （若仍有其他副本共享 buffer，仅在最后引用释放时真正回池）
        if (buf.buffer) {
            buf.buffer.reset();
        }
    }

    size_t retire_until(uint64_t submit_seq) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        size_t retired = 0;
        while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) {
            rhi::buffer* buf = m_pending.front().buf;
            m_pending.pop_front();
            ++retired;

            size_t key = bucket_key(buf->get_size());
            auto& free_list = m_free[key];
            // 溢出缓冲（GPU 已确认完成、回池可复用）直接释放 VRAM（数据在调用方主机镜像；
            // release_storage 幂等）。不能在 retire_raw 提前释放：pending 期间缓冲仍
            // 可能被「已录制未执行」的批命令引用，提前释放会破坏数据有效性。
            if (buf->is_overflow()) {
                buf->release_storage();
            }
            free_list.push_back(buf);

            // LRU 卸载（驻留预算控制）：该桶「有 VRAM」的空闲数超预算时，释放最久
            // 未用的（保留 GL 句柄，数据以调用方主机镜像为准）——热缓冲保留 VRAM 复用
            // 零替换（消除存储替换残留），冷缓冲卸载不占显存。对比旧实现「超限即释放
            // 刚回池的」（反 LRU，热缓冲反复释放→重分配 → 每轮 ~84 次存储替换残留）。
            const size_t cap = max_resident_for_bucket(key);
            size_t resident = 0;
            for (auto* b : free_list) if (!b->is_storage_released()) ++resident;
            while (resident > cap) {
                rhi::buffer* oldest = nullptr;
                uint64_t oldest_use = UINT64_MAX;
                for (auto* b : free_list) {
                    if (b->is_storage_released()) continue;
                    auto it = m_last_use.find(b);
                    const uint64_t u = (it == m_last_use.end()) ? 0 : it->second;
                    if (u < oldest_use) { oldest_use = u; oldest = b; }
                }
                if (!oldest) break;
                oldest->release_storage();
                --resident;
            }

            // 对象总数上限（max_total_free）：池内空闲对象总数超限才物理 delete。
            // 此时对象必已 release_storage（无 VRAM 挂账），delete 不产生 churn 泄漏。
            if (free_count_unlocked() > m_max_total_free) {
                rhi::buffer* victim = free_list.back();
                free_list.pop_back();
                victim->release_storage();  // 确保 delete 时无 VRAM 挂账
                m_generation.erase(victim);
                m_last_use.erase(victim);
                delete victim;
            }
        }
        return retired;
    }

    uint64_t current_submit_seq() const override { return m_submit_seq; }

    // 清空池内全部缓冲并复位统计（测试隔离 / 重建用）
    // 注：仍在用户侧存活的缓冲不受影响（其删除器持有池 shared_ptr，归还时正常入队）
    void reset() {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& [key, list] : m_free) {
            for (rhi::buffer* b : list) delete b;
        }
        for (auto& e : m_pending) {
            delete e.buf;
        }
        m_free.clear();
        m_pending.clear();
        m_generation.clear();
        m_last_use.clear();
        m_held_per_bucket.clear();  // [临时诊断]
        m_created_count = 0;
        m_reused_count = 0;
        m_submit_seq = 0;
        m_use_seq = 0;
        m_overflow_active = false;
        m_last_log_pct = -1;
    }

    // ---- 诊断/测试访问器 ----

    // 累计新建的 GL 缓冲对象数（池空时通过 glGenBuffers+glBufferData 创建）
    size_t created_count() const { return m_created_count; }
    // 累计命中空闲表复用的次数
    size_t reused_count() const { return m_reused_count; }
    // 当前空闲表缓冲总数（可复用）
    size_t free_count() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return free_count_unlocked();
    }
    // 当前 pending 延迟退役队列长度（未确认，不可复用）
    size_t pending_count() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_pending.size();
    }
    // 查询缓冲代次（未池化的缓冲返回 0）
    uint32_t get_generation(const rhi::buffer* buf) const {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_generation.find(buf);
        return it == m_generation.end() ? 0u : it->second;
    }

    // [临时诊断] 打印缓冲池统计：累计 created/reused、pending/free 队列长度、
    // 各桶空闲 buffer 数、显存使用率（NVX/DXGI 查询）。label 用于区分调用点。
    // 用于定位 GL 训练显存泄漏：若 created_count 每轮单调增长，说明有 buffer
    // 从未回池（引用计数/生命周期问题）。定位后可保留或移除。
    void dump_stats(const std::string& label) {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::string buckets;
        for (const auto& [key, list] : m_free) {
            if (!list.empty())
                buckets += std::to_string(key / 1024) + "K:" + std::to_string(list.size()) + " ";
        }
        // [临时诊断] 按桶 held（池外存活）直方图：找出每轮净增的对象尺寸分布
        std::string held;
        for (const auto& [key, n] : m_held_per_bucket) {
            if (n > 0) held += std::to_string(key / 1024) + "K:" + std::to_string(n) + " ";
        }
        size_t total = 0, used = 0;
        int pct = -1;
        if (m_vram.query_usage(total, used) && total > 0) {
            pct = static_cast<int>((used > total ? total : used) * 100 / total);
        }
        print(MES::_inf,
              "[POOL-DUMP][{}] created={} reused={} pending={} free={} | buckets[{}] | held[{}] | vram={}% (used {}MB/total {}MB)",
              label, m_created_count, m_reused_count, m_pending.size(), free_count_unlocked(),
              buckets, held, pct, used >> 20, total >> 20);
    }

    // 紧凑统计摘要（供训练每 epoch 健康输出融合）：created/reused/pending/free + 显存使用率
    std::string stats_summary() override {
        std::lock_guard<std::mutex> lock(m_mutex);
        size_t total = 0, used = 0;
        int pct = -1;
        if (m_vram.query_usage(total, used) && total > 0) {
            pct = static_cast<int>((used > total ? total : used) * 100 / total);
        }
        std::string s = "created=" + std::to_string(m_created_count)
            + " reused=" + std::to_string(m_reused_count)
            + " pending=" + std::to_string(m_pending.size())
            + " free=" + std::to_string(free_count_unlocked());
        if (pct >= 0) s += " vram=" + std::to_string(pct) + "%";
        return s;
    }

private:
    // 2 幂分桶：返回 >= size_bytes 的最小 2 幂（最小桶 1KB）
    static size_t bucket_key(size_t size_bytes) {
        size_t key = 1024;
        while (key < size_bytes) key <<= 1;
        return key;
    }

    // 池内取缓冲：空闲表命中则复用（代次 +1），否则新建 gl_buffer
    rhi::buffer* obtain_raw(size_t size_bytes) {
        // 溢出模式检查：显存使用率接近爆时，本次获取的缓冲进入溢出模式
        // （进入/退出/进行中的告警日志在 update_overflow_state 内节流输出）
        update_overflow_state();

        size_t key = bucket_key(size_bytes);
        auto& free_list = m_free[key];
        if (!free_list.empty()) {
            // 热优先：优先复用「有 VRAM」的缓冲（零替换，消除存储替换残留）；
            // 已卸载的（storage_released）最后用，复用前 ensure_storage 重分配
            auto it = free_list.end();
            for (auto i = free_list.begin(); i != free_list.end(); ++i) {
                if (!(*i)->is_storage_released()) { it = i; break; }
            }
            rhi::buffer* buf = (it != free_list.end()) ? *it : free_list.back();
            if (it != free_list.end()) free_list.erase(it); else free_list.pop_back();
            ++m_generation[buf];
            ++m_reused_count;
            ++m_use_seq;
            m_last_use[buf] = m_use_seq;
            // 溢出模式下复用缓冲同样标记溢出（回池时释放 VRAM）；
            // 非溢出模式清除历史溢出标记（恢复 VRAM 驻留）
            buf->set_overflow(m_overflow_active);
            // 非溢出模式复用：若存储已被释放（普通模式 LRU 卸载的对象，
            // 或历史溢出标记残留），立即 ensure_storage 重新分配 VRAM，
            // 避免无 VRAM buffer 被 dispatch 绑定（绑定后读到的数据无效）。
            // 溢出模式跳过：溢出缓冲本就不驻留 VRAM，由 upload/download 路径按需分配
            if (!buf->is_overflow() && buf->is_storage_released()) {
                if (!buf->ensure_storage()) {
                    print(MES::_err, "<GL_Buffer_Pool> 复用缓冲重新分配显存失败: "
                          "GL_OUT_OF_MEMORY (桶 {} 字节)", key);
                    free_list.push_back(buf);  // OOM 为瞬态：退回空闲表待下次复用
                    return nullptr;            // acquire 侧转为空 buffer + 告警
                }
            }
            ++m_held_per_bucket[key];  // [临时诊断] 池外存活计数
            return buf;
        }
        // 池空：glGenBuffers + glBufferData 新建
        // T3：分配失败显式检测——glBufferData 返回 GL_OUT_OF_MEMORY 时打印显式错误
        // 日志并返回 nullptr（acquire 侧转为空 buffer + 告警），不得静默继续
        while (glGetError() != GL_NO_ERROR) {}  // 清空历史错误队列
        auto* buf = new gl_buffer(key, rhi::buffer_type::storage,
                                  rhi::buffer_usage::storage_buffer,
                                  rhi::memory_property::host_visible);
        if (glGetError() == GL_OUT_OF_MEMORY) {
            print(MES::_err, "<GL_Buffer_Pool> glBufferData 显存分配失败: GL_OUT_OF_MEMORY "
                  "(请求 {} 字节, 桶 {} 字节)", size_bytes, key);
            delete buf;
            return nullptr;
        }
        m_generation[buf] = 1;
        ++m_created_count;
        ++m_use_seq;
        m_last_use[buf] = m_use_seq;
        ++m_held_per_bucket[key];  // [临时诊断] 池外存活计数
        // 溢出模式：构造后立即释放 VRAM（数据驻留调用方主机镜像，使用时上传再分配），
        // 使新建缓冲不自驻显存、留足空间
        if (m_overflow_active) {
            buf->set_overflow(true);
            buf->release_storage();
        }
        return buf;
    }

    // 归还底层缓冲到 pending 延迟退役队列（标记当前提交序号）
    void retire_raw(rhi::buffer* raw) {
        // 删除器可能在任意线程触发（最后一个 gpu_tensor 引用在哪释放就在哪跑），
        // 与 acquire 侧并发 ⇒ 入口自加锁
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pending.push_back({raw, m_submit_seq});
        --m_held_per_bucket[bucket_key(raw->get_size())];  // [临时诊断] 池外存活计数
    }

    // ===== 显存溢出模式（VRAM 卸载）=====

protected:
    // 查询当前显存使用率（0-100 整数百分比）；返回 -1 表示无法获取
    // virtual：测试子类可覆写以脚本化驱动溢出路径（无需真实显存/上下文）
    virtual int vram_usage_pct() {
        size_t total = 0, used = 0;
        if (!m_vram.query_usage(total, used) || total == 0) return -1;
        const size_t u = (used > total) ? total : used;
        return static_cast<int>(u * 100 / total);
    }

    // 刷新溢出模式状态：按当前使用率决定进入/退出，并节流打印告警日志
    // （使用率首次 >=85% 打印进入；回落 <80% 打印退出；进行中变化 >=5% 再打，
    //   避免每次 acquire 刷屏）
    // 转移判定收敛在纯函数 next_overflow_state（单测直接驱动，语义见其注释）
    // protected + virtual：允许测试子类覆写以确定性驱动溢出路径（行为对正常用户无影响）
    virtual void update_overflow_state() {
        const int pct = vram_usage_pct();
        const bool before = m_overflow_active;
        const bool after = next_overflow_state(before, pct);
        if (after == before) {
            // 状态未变：溢出模式进行中告警日志节流（使用率较上次日志变化 >=5% 再打）。
            // pct<0（采样失败）亦落此分支：状态保持，不进不退——防失败脉冲借
            // 85/80 滞回自激振荡（2026-11-01 假告警事故）
            if (after && pct >= 0 && pct >= m_last_log_pct + k_log_step_pct) {
                m_last_log_pct = pct;
                print(MES::_war, "<rhi_buffer> vram已使用{}% 溢出模式进行中", pct);
            }
            return;
        }
        m_overflow_active = after;
        if (after) {
            m_last_log_pct = pct;
            print(MES::_war, "<rhi_buffer> vram已使用{}% 显存使用率超阈值({}%)，"
                  "缓冲池进入溢出模式：新缓冲驻留主机内存，使用时上传、用完释放",
                  pct, k_overflow_pct);
        } else {
            m_last_log_pct = -1;
            print(MES::_war, "<rhi_buffer> vram已使用{}% 显存使用率回落({}%)，退出溢出模式",
                  pct, k_exit_pct);
        }
    }

    // 溢出阈值：显存使用率 >= 85% 时新缓冲进入溢出模式（不自驻 VRAM）
    static constexpr int k_overflow_pct = 85;
    // 退出阈值：显存使用率回落 < 80% 时退出溢出模式（带滞回，防抖动）
    static constexpr int k_exit_pct = 80;
    // 日志节流：溢出模式进行中，使用率较上次日志变化 >= 5% 才再次打印
    static constexpr int k_log_step_pct = 5;

public:
    // ===== 溢出模式状态机（纯函数，公开供单测直接驱动）=====
    // 转移语义（2026-11-01 显存假告警事故后收紧）：
    //   pct < 0（采样失败/不可得）→ 状态保持：既不进入也不退出。
    //     事故链：monitor 在无当前 GL 上下文的线程采样失败，被旧实现伪装成
    //     used=total=100% ⇒ 误入溢出模式；下次真实采样又回落退出 ⇒ 85/80
    //     滞回被失败脉冲自激振荡。采样失败必须中性处理。
    //   未激活 + pct >= k_overflow_pct → 进入；
    //   激活中 + pct <  k_exit_pct     → 退出；80..84 滞回带内保持原状态。
    static bool next_overflow_state(bool active, int pct) {
        if (pct < 0) return active;
        if (!active) return pct >= k_overflow_pct;
        return pct >= k_exit_pct;
    }

protected:
    // 当前是否处于溢出模式（protected：测试子类可覆写 update_overflow_state 后强制）
    bool m_overflow_active = false;
    // 上次告警日志的使用率（-1 表示未打印过）
    int m_last_log_pct = -1;

private:

    // 池状态互斥（2026-11-01 池加锁）：保护 free/pending/代次/LRU/统计计数/溢出状态。
    // 持锁方：acquire / retire_until / reset / dump_stats / stats_summary / 诊断访问器；
    // retire_raw（gpu_tensor 删除器，可能任意线程）在入口自加锁。
    // 注意：update_overflow_state 在锁内执行，其测试覆写实现不得重入本池加锁接口。
    mutable std::mutex m_mutex;

    // free_count 的无锁内部版（供已持锁路径使用，防自死锁）
    size_t free_count_unlocked() const {
        size_t n = 0;
        for (auto& [key, list] : m_free) n += list.size();
        return n;
    }

    // LRU 驻留预算：该桶最多保留（占有 VRAM）的空闲缓冲数。
    // 按字节预算分配：小桶（1K/2K/4K）峰值需求大但字节少，近乎全保留（复用零替换）；
    // 大桶按 64MB/桶 预算限制驻留，超出的在 retire_until 时 LRU 卸载（release_storage
    // 释放 VRAM 保留对象，数据以调用方主机镜像为准）。至少保留 2 块热驻留避免抖动。
    size_t max_resident_for_bucket(size_t key) const {
        const size_t budget = k_bucket_vram_budget / key;
        return std::max<size_t>(2, budget);
    }
    // 每桶 VRAM 驻留预算（字节）：驻留 = 各桶 min(活跃峰值, 预算)，总量受控
    static constexpr size_t k_bucket_vram_budget = 64u * 1024u * 1024u;

    // pending 延迟退役队列：release_seq 为归还时的提交序号
    struct pending_entry {
        rhi::buffer* buf;
        uint64_t release_seq;
    };

    // 分桶空闲表：key = 桶大小字节（2 幂）
    std::unordered_map<size_t, std::vector<rhi::buffer*>> m_free;
    std::deque<pending_entry> m_pending;
    // 代次标记：防止 GPU 未读完即复用
    std::unordered_map<const rhi::buffer*, uint32_t> m_generation;
    // [临时诊断] 池外存活（用户侧持有）缓冲按桶计数：acquire +1，retire -1
    std::unordered_map<size_t, size_t> m_held_per_bucket;
    // LRU 时间戳：acquire 时单调递增记录，retire 卸载时选择最久未用的释放
    uint64_t m_use_seq = 0;
    std::unordered_map<const rhi::buffer*, uint64_t> m_last_use;

    size_t m_created_count = 0;
    size_t m_reused_count = 0;
    // 池内空闲对象总数上限：控制 GL 对象总数（对象本身无 VRAM，但有驱动元数据
    // 开销，如 NVIDIA 驱动为每个 buffer 对象维护 bookkeeping）。
    // 仅当空闲对象总数超限时才物理 delete（delete 前对象已 release_storage，
    // 无 VRAM 挂账，不产生 churn 泄漏）；正常训练稳态 ~700 对象，远低于此上限
    size_t m_max_total_free = 2048;

    // 显存查询器（NVX → DXGI 回退；不可用时溢出管理整体退化）
    gl_vram_monitor m_vram;
};

} // namespace opengl
} // namespace rhi

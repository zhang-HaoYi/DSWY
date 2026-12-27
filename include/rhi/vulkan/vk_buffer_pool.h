#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// include/rhi/vulkan/vk_buffer_pool.h — Vulkan 显存缓冲池（T4c）
//
// T10.2（G3）后 buffer_pool.h 已去 AI 依赖：本池与 GL/DX12 池同款收/发
// rhi::buffer_handle（不再使用 AI::network::gpu::gpu_tensor）。设计对齐 gl_buffer_pool
//（2 幂分桶 + LRU 驻留预算 + pending 延迟退役 + 溢出状态机），vk 落地差异：
//   - 溢出/驻留控制走 vk_buffer::release_storage（销毁 VkBuffer+VkDeviceMemory、
//     保留 C++ 对象身份）——vk 具备 GL 同款「保对象释放 VRAM」语义；
//   - 物理驱逐（delete）发生在：空闲对象总数超上限、OOM 跨桶救援；
//     每次物理驱逐递增池纪元 m_generation_（buffer_pool.h 语义：仅物理 delete
//     递增；release_storage 卸载与 pending→free 放行不递增）；
//   - 监视器 used 口径 = 本后端自分配跟踪（见 vk_vram_monitor.h 头注）。
//
// 触发链路（C4，对齐 GL 调用方路径）：
//   update_overflow_state()（acquire→obtain_raw 内驱动，采样 vk_vram_monitor）
//     → 溢出激活：新建缓冲 initial_storage_released + set_overflow(true)
//     → 使用期：device::upload_buffer_to_gpu / download_buffer_from_gpu /
//       buffer::map/readback_data 均先 ensure_storage()（按需重分配 VRAM）
//     → 回池确认（retire_until，GPU 已完成）：is_overflow() → release_storage()
//     → 使用率回落（<80% 滞回）退出溢出模式，复用时 ensure_storage 恢复驻留。
//
// 手册：docs/开发手册/rhi/vulkan/vk_buffer_pool.md（C12 同批产出）
// ============================================================================

#if defined(DSWY_RHI_HAS_VULKAN)

#include "../buffer_pool.h"
#include "vk_resources.h"
#include "vk_utils.h"
#include "vk_vram_monitor.h"
#include "../../message/print.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace vulkan {

    /// Vulkan 显存缓冲池
    class vk_buffer_pool : public rhi::buffer_pool,
                           public std::enable_shared_from_this<vk_buffer_pool> {
    public:
        explicit vk_buffer_pool(std::shared_ptr<vk_gpu_core> core)
            : m_core(std::move(core)), m_vram(m_core) {
            if (!m_core || m_core->device == VK_NULL_HANDLE) {
                throw rhi_error("vk_buffer_pool: Vulkan 设备无效");
            }
        }

        ~vk_buffer_pool() override {
            // 池销毁：物理回收全部未归还缓冲（vk_buffer 析构释放 Vk 对象；
            // 调用方契约：池先于 context/device 销毁）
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
            // （虚，测试可覆写）在锁内执行——覆写实现不得重入本池加锁接口
            std::lock_guard<std::mutex> lock(m_mutex);

            // T10.2（G3）：池只产出 RHI 通用句柄（不再携带 AI 侧主机镜像/host_data）
            rhi::buffer_handle t;
            t.element_count = size_bytes / sizeof(float);

            rhi::buffer* raw = obtain_raw(size_bytes);
            if (!raw) {
                // 显存分配失败（VK_ERROR_OUT_OF_DEVICE_MEMORY 等）：返回空
                // buffer 并显式告警，不得静默继续
                print(MES::_war, "<VK_Buffer_Pool> acquire 失败：{} 字节显存分配失败，返回空 buffer",
                      size_bytes);
                return t;
            }
            std::shared_ptr<vk_buffer_pool> self = shared_from_this();
            t.buffer = std::shared_ptr<rhi::buffer>(raw, [self](rhi::buffer* b) {
                self->retire_raw(b);
            });
            return t;
        }

        void release(rhi::buffer_handle buf) override {
            if (buf.buffer) {
                buf.buffer.reset();   // 最后引用释放时经删除器回池
            }
        }

        size_t retire_until(uint64_t submit_seq) override {
            std::lock_guard<std::mutex> lock(m_mutex);
            size_t retired = 0;
            while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) {
                rhi::buffer* buf = m_pending.front().buf;
                m_pending.pop_front();
                ++retired;

                const size_t key = bucket_key(buf->get_size());
                auto& free_list = m_free[key];
                // 溢出缓冲（GPU 已确认完成、回池可复用）直接释放 VRAM（数据在
                // host_data；release_storage 幂等）。释放点必须在 retire_until
                // 而非 retire_raw——pending 期间仍可能被「已录制未执行」的批命令
                // 引用（同 GL 注释）。
                if (buf->is_overflow()) {
                    buf->release_storage();
                }
                free_list.push_back(buf);

                // LRU 驻留预算：该桶「有 VRAM」的空闲数超预算时按 LRU 卸载
                // （release_storage 释放 VRAM 保留对象，复用零对象 churn）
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

                // 空闲对象总数超限：物理 delete（对象已 release_storage，无 VRAM
                // 挂账 ⇒ delete 不产生 churn 泄漏；物理驱逐递增池纪元）
                if (free_count_unlocked() > m_max_total_free) {
                    rhi::buffer* victim = free_list.back();
                    free_list.pop_back();
                    victim->release_storage();   // 确保 delete 时无 VRAM 挂账
                    m_generation.erase(victim);
                    m_last_use.erase(victim);
                    delete victim;
                    ++m_evicted_count;
                    m_generation_.fetch_add(1, std::memory_order_relaxed);
                }
            }
            return retired;
        }

        uint64_t current_submit_seq() const override { return m_submit_seq; }

        // ---- 统计摘要（AI 训练每 epoch 健康输出融合；对齐 DX12 关键字口径） ----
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
                + " free=" + std::to_string(free_count_unlocked())
                + " evicted=" + std::to_string(m_evicted_count);
            if (pct >= 0) s += " vram=" + std::to_string(pct) + "%";
            return s;
        }

        // ---- 测试隔离 ----
        // 清空池内全部缓冲并复位统计（测试隔离 / 重建用）。
        // 注：仍在用户侧存活的缓冲不受影响（删除器持池 shared_ptr，归还时正常入队）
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
            m_held_per_bucket.clear();
            m_created_count = 0;
            m_reused_count = 0;
            m_evicted_count = 0;
            m_submit_seq = 0;
            m_use_seq = 0;
            m_overflow_active = false;
            m_last_log_pct = -1;
            m_generation_.store(0, std::memory_order_relaxed);
        }

        // ---- 诊断/测试访问器 ----

        size_t created_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_created_count;
        }
        size_t reused_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_reused_count;
        }
        /// 物理驱逐（delete）累计数
        size_t evicted_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_evicted_count;
        }
        size_t free_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return free_count_unlocked();
        }
        size_t pending_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_pending.size();
        }
        /// 池内空闲+pending 缓冲总字节（2 幂桶大小口径，对齐 dx12 total_bytes）
        size_t total_bytes() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            size_t n = 0;
            for (auto& [key, list] : m_free) n += key * list.size();
            for (auto& e : m_pending) n += bucket_key(e.buf->get_size());
            return n;
        }
        /// 查询缓冲代次（未池化返回 0）
        uint32_t get_generation(const rhi::buffer* buf) const {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_generation.find(buf);
            return it == m_generation.end() ? 0u : it->second;
        }
        /// 桶内「有 VRAM」（未 release）的空闲缓冲数——溢出/LRU 断言口径
        size_t resident_free_count(size_t bucket) const {
            std::lock_guard<std::mutex> lock(m_mutex);
            size_t n = 0;
            auto it = m_free.find(bucket);
            if (it != m_free.end()) {
                for (auto* b : it->second) if (!b->is_storage_released()) ++n;
            }
            return n;
        }

        /// 测试钩子：每桶 VRAM 驻留预算（字节）
        void set_bucket_vram_budget(size_t bytes) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_bucket_vram_budget = bytes;
        }
        /// 测试钩子：空闲对象总数上限（超限物理驱逐）
        void set_max_total_free(size_t n) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_max_total_free = n;
        }

        /// OOM 跨桶紧急驱逐：从最久未用开始物理回收全部桶的空闲缓冲，
        /// 直到累计释放字节 ≥ target_bytes。
        /// 返回 {驱逐对象数, 累计释放字节}。与 dx12_buffer_pool 同名钩子同语义
        /// （请求桶 free 恒空 ⇒ 必须清到其它桶才是真救援）。
        /// 公开版自加锁；obtain_raw（已持锁）走 emergency_evict_bucket_unlocked。
        std::pair<size_t, size_t> emergency_evict_bucket(size_t target_bytes) {
            std::lock_guard<std::mutex> lock(m_mutex);
            return emergency_evict_bucket_unlocked(target_bytes);
        }

        /// 已持锁版本（obtain_raw 的 OOM 救援路径内部调用；未持锁时勿用）
        std::pair<size_t, size_t> emergency_evict_bucket_unlocked(size_t target_bytes) {
            size_t evicted = 0, bytes = 0;
            // 收集全部空闲对象（按 LRU 时间戳升序），跨桶驱逐
            struct cand { rhi::buffer* buf; uint64_t use; size_t key; };
            std::vector<cand> all;
            for (auto& [key, list] : m_free) {
                for (auto* b : list) {
                    auto it = m_last_use.find(b);
                    const uint64_t u = (it == m_last_use.end()) ? 0 : it->second;
                    all.push_back({b, u, key});
                }
            }
            std::sort(all.begin(), all.end(), [](const cand& a, const cand& b) {
                return a.use < b.use;
            });
            for (auto& c : all) {
                if (bytes >= target_bytes) break;
                auto list_it = m_free.find(c.key);
                if (list_it == m_free.end()) continue;
                auto& vec = list_it->second;
                auto pos = std::find(vec.begin(), vec.end(), c.buf);
                if (pos == vec.end()) continue;
                vec.erase(pos);
                c.buf->release_storage();          // 确保 delete 无 VRAM 挂账
                m_generation.erase(c.buf);
                m_last_use.erase(c.buf);
                bytes += c.key;
                delete c.buf;
                ++evicted;
                ++m_evicted_count;
                m_generation_.fetch_add(1, std::memory_order_relaxed);
            }
            return {evicted, bytes};
        }

        // ---- 溢出模式状态机（纯函数，公开供单测直接驱动；语义同 GL） ----
        //   pct < 0（采样失败/不可得）→ 状态保持（防失败脉冲借滞回自激振荡）
        //   未激活 + pct >= 85 → 进入；激活中 + pct < 80 → 退出；带内保持
        static bool next_overflow_state(bool active, int pct) {
            if (pct < 0) return active;
            if (!active) return pct >= k_overflow_pct;
            return pct >= k_exit_pct;
        }

    protected:
        /// 查询当前显存使用率（0-100）；-1 = 无法获取。virtual：测试子类可
        /// 覆写以脚本化驱动溢出路径（无需真实显存贴边）
        virtual int vram_usage_pct() {
            size_t total = 0, used = 0;
            if (!m_vram.query_usage(total, used) || total == 0) return -1;
            const size_t u = (used > total) ? total : used;
            return static_cast<int>(u * 100 / total);
        }

        /// 刷新溢出模式状态（阈值/节流日志语义同 gl_buffer_pool）
        virtual void update_overflow_state() {
            const int pct = vram_usage_pct();
            const bool before = m_overflow_active;
            const bool after = next_overflow_state(before, pct);
            if (after == before) {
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

        static constexpr int k_overflow_pct = 85;
        static constexpr int k_exit_pct = 80;
        static constexpr int k_log_step_pct = 5;

        /// 当前是否处于溢出模式（protected：测试子类可强制）
        bool m_overflow_active = false;
        int m_last_log_pct = -1;

    private:
        static size_t bucket_key(size_t size_bytes) {
            size_t key = 1024;
            while (key < size_bytes) key <<= 1;
            return key;
        }

        /// 池内取缓冲：空闲表命中复用（代次 +1），否则新建
        rhi::buffer* obtain_raw(size_t size_bytes) {
            update_overflow_state();

            const size_t key = bucket_key(size_bytes);
            auto& free_list = m_free[key];
            if (!free_list.empty()) {
                // 热优先：优先复用「有 VRAM」的缓冲（零替换）；已卸载的最后用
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
                // 溢出模式下复用同样标记溢出（回池时释放 VRAM）；非溢出模式
                // 清除历史溢出标记（恢复 VRAM 驻留）
                buf->set_overflow(m_overflow_active);
                // 非溢出模式复用：存储已释放（LRU 卸载/历史残留）→ ensure 重分配，
                // 避免无 VRAM 缓冲被绑定（数值一致性防线；溢出模式跳过——由
                // upload/download 路径按需分配）
                if (!buf->is_overflow() && buf->is_storage_released()) {
                    if (!buf->ensure_storage()) {
                        print(MES::_err, "<VK_Buffer_Pool> 复用缓冲重新分配显存失败 "
                              "(桶 {} 字节)", key);
                        free_list.push_back(buf);   // OOM 瞬态：退回空闲表
                        return nullptr;
                    }
                }
                ++m_held_per_bucket[key];
                return buf;
            }

            // 池空：新建。溢出模式下构造即不分配 VRAM（initial_storage_released，
            // 免「先分配再释放」churn，终态与 GL 路径一致）。
            rhi::buffer* buf = nullptr;
            try {
                buf = new vk_buffer(m_core, key, rhi::buffer_type::storage,
                                    rhi::buffer_usage::storage_buffer,
                                    rhi::memory_property::host_visible |
                                    rhi::memory_property::host_coherent,
                                    /*initial_storage_released=*/m_overflow_active);
            } catch (const std::exception& e) {
                print(MES::_err, "<VK_Buffer_Pool> 新建缓冲失败: {} (请求 {} 字节, 桶 {} 字节)",
                      e.what(), size_bytes, key);
                // OOM 跨桶救援后重试一次（请求桶 free 恒空 ⇒ 必须清其它桶；
                // 已持池锁 ⇒ 走 _unlocked 版，防自死锁）
                const auto rescued = emergency_evict_bucket_unlocked(key);
                if (rescued.first == 0) return nullptr;
                try {
                    buf = new vk_buffer(m_core, key, rhi::buffer_type::storage,
                                        rhi::buffer_usage::storage_buffer,
                                        rhi::memory_property::host_visible |
                                        rhi::memory_property::host_coherent,
                                        m_overflow_active);
                } catch (const std::exception& e2) {
                    print(MES::_err, "<VK_Buffer_Pool> 救援后仍失败: {}", e2.what());
                    return nullptr;
                }
            }
            m_generation[buf] = 1;
            ++m_created_count;
            ++m_use_seq;
            m_last_use[buf] = m_use_seq;
            ++m_held_per_bucket[key];
            if (m_overflow_active) {
                // 构造时已按 m_overflow_active 决定是否分配；此处兜底置标记
                // （构造路径 initial_storage_released 已等价，保持语义显式）
                buf->set_overflow(true);
            }
            return buf;
        }

        /// 归还底层缓冲到 pending 延迟退役队列（删除器可能任意线程，入口自加锁）
        void retire_raw(rhi::buffer* raw) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_pending.push_back({raw, m_submit_seq});
            --m_held_per_bucket[bucket_key(raw->get_size())];
        }

        size_t free_count_unlocked() const {
            size_t n = 0;
            for (auto& [key, list] : m_free) n += list.size();
            return n;
        }

        /// 每桶 VRAM 驻留预算：驻留 = min(活跃峰值, 预算)，至少保留 2 块热驻留
        size_t max_resident_for_bucket(size_t key) const {
            const size_t budget = m_bucket_vram_budget / key;
            return std::max<size_t>(2, budget);
        }

        struct pending_entry {
            rhi::buffer* buf;
            uint64_t release_seq;
        };

        mutable std::mutex m_mutex;
        std::shared_ptr<vk_gpu_core> m_core;

        std::unordered_map<size_t, std::vector<rhi::buffer*>> m_free;
        std::deque<pending_entry> m_pending;
        std::unordered_map<const rhi::buffer*, uint32_t> m_generation;
        std::unordered_map<size_t, size_t> m_held_per_bucket;
        uint64_t m_use_seq = 0;
        std::unordered_map<const rhi::buffer*, uint64_t> m_last_use;

        size_t m_created_count = 0;
        size_t m_reused_count = 0;
        size_t m_evicted_count = 0;
        size_t m_max_total_free = 2048;                 // 空闲对象总数上限
        size_t m_bucket_vram_budget = 64ull * 1024 * 1024;  // 每桶驻留预算

        vk_vram_monitor m_vram;
    };

} // namespace vulkan
} // namespace rhi

#endif // DSWY_RHI_HAS_VULKAN

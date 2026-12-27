#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../descriptor_set.h"
#include "dx12_resources.h"
#include "dx12_staging_buffer.h"
#include "dx12_texture_staging.h"
#include "dx12_shader.h"
#include "../../debug/env.hpp"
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
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <mutex>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// 本地兼容读取（别名区）：历史无前缀旧键 MYLIB_T15_PROF
namespace rhi {
namespace compat {
inline bool dx12_t15_prof_env_enabled() {
    std::string v;
    if (dswy::debug::env_on(DSWY_RHI_T15_PROF, v)) return v == "1";
    if (dswy::debug::env_on(MYLIB_T15_PROF, v)) return v == "1";
    return false;
}
} // namespace compat
} // namespace rhi

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

    using namespace Microsoft::WRL;

    // ==================== T15 描述符/录制成本打点（env DSWY_RHI_T15_PROF=1，兼容旧键 MYLIB_T15_PROF；默认关） ====================
    // 仅用于归因：dx12_descriptor_set 的 新建描述符堆 / update_descriptor_heaps / bind 成本，
    // 以及 dx12_command 的逐 dispatch 录制调用（SetPipelineState / SetDescriptorHeaps /
    // SetComputeRootDescriptorTable / SetComputeRoot32BitConstants / Dispatch / UAV barrier）。
    // 关闭态只多一次 static bool 判断，不改任何行为；增量在 dx12_command 的 submit 前向
    // stderr 打印一行（[t15-prof][dx12_rec]），累计在进程退出时打印（[t15-prof][dx12_desc_total]）。
    // 仅精确 "1" 开启（仿 DSWY_V3_* 惯例：其余值与未设一律关）。
    namespace t15_prof {
        // T15 退出累计：std::atexit 显式登记（不使用带析构的 inline reporter，避免未被
        // ODR-use 时析构不登记，以及依赖静态析构次序的 UB）；计数/互斥对象用 new 分配后
        // 不释放（故意泄漏），退出期只读 POD 原子量，不触碰任何可能已销毁的静态对象。
        inline void flush_at_exit();
        // 无缓存的环境判定（测试/诊断可反复求值）：规范键已设置时以其为准，否则旧键回退
        inline bool env_enabled() {
            return ::rhi::compat::dx12_t15_prof_env_enabled();
        }
        inline bool enabled() {
            static const bool e = []() {
                const bool on = env_enabled();
                if (on) std::atexit(flush_at_exit);
                return on;
            }();
            return e;
        }
        inline uint64_t now_ns() {
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        }
        struct counters {
            std::atomic<uint64_t> sets_created{0}, heaps_created{0}, heap_create_ns{0};
            std::atomic<uint64_t> slab_allocs{0}, slab_new{0};
            std::atomic<uint64_t> write_calls{0}, write_ns{0};
            std::atomic<uint64_t> update_calls{0}, update_rebuilds{0}, update_skips{0};
            std::atomic<uint64_t> update_sort_ns{0}, update_views_ns{0}, update_total_ns{0};
            std::atomic<uint64_t> cbv_views{0}, srv_views{0}, uav_views{0}, sampler_views{0};
            std::atomic<uint64_t> view_skips{0};
            std::atomic<uint64_t> bind_to_cl_calls{0}, bind_to_cl_ns{0};
            std::atomic<uint64_t> cmd_bindp_calls{0}, cmd_bindp_ns{0};
            std::atomic<uint64_t> cmd_binds_calls{0}, cmd_binds_ns{0};
            std::atomic<uint64_t> cmd_const_calls{0}, cmd_const_ns{0};
            std::atomic<uint64_t> cmd_disp_calls{0}, cmd_disp_ns{0};
            std::atomic<uint64_t> cmd_bar_calls{0}, cmd_bar_ns{0};
            std::atomic<uint64_t> cmd_submit_calls{0};
            // 上一打印点快照（增量打印用；单线程 bench 归因）
            uint64_t p_sets=0, p_heaps=0, p_heap_ns=0, p_writes=0, p_write_ns=0, p_upd=0,
                     p_reb=0, p_skip=0, p_sort_ns=0, p_views_ns=0, p_upd_ns=0,
                     p_cbv=0, p_srv=0, p_uav=0, p_samp=0, p_vskip=0,
                     p_bindc=0, p_bindn=0, p_bp=0, p_bpn=0, p_bs=0, p_bsn=0,
                     p_co=0, p_con=0, p_di=0, p_din=0, p_ba=0, p_ban=0, p_slaba=0, p_slabn=0;
        };
        inline counters& c() { static counters* inst = new counters; return *inst; }
        inline std::mutex& print_mutex() {
            static std::mutex* m = new std::mutex;
            return *m;
        }
        inline void add(std::atomic<uint64_t>& a, uint64_t v) {
            a.fetch_add(v, std::memory_order_relaxed);
        }
        struct scope_timer {
            uint64_t t0 = 0;
            std::atomic<uint64_t>* dst;
            explicit scope_timer(std::atomic<uint64_t>* d) : dst(d) {
                if (enabled()) t0 = now_ns(); else dst = nullptr;
            }
            ~scope_timer() {
                if (dst) dst->fetch_add(now_ns() - t0, std::memory_order_relaxed);
            }
        };
        inline uint64_t take(std::atomic<uint64_t>& a, uint64_t& p) {
            const uint64_t v = a.load(std::memory_order_relaxed);
            const uint64_t r = v - p;
            p = v;
            return r;
        }
        inline void print_delta(const char* tag) {
            if (!enabled()) return;
            std::lock_guard<std::mutex> lk(print_mutex());
            auto& s = c();
            const unsigned long long sets=take(s.sets_created,s.p_sets), heaps=take(s.heaps_created,s.p_heaps),
                heap_ns=take(s.heap_create_ns,s.p_heap_ns), writes=take(s.write_calls,s.p_writes),
                write_ns=take(s.write_ns,s.p_write_ns), upd=take(s.update_calls,s.p_upd),
                reb=take(s.update_rebuilds,s.p_reb), skip=take(s.update_skips,s.p_skip),
                sort_ns=take(s.update_sort_ns,s.p_sort_ns), views_ns=take(s.update_views_ns,s.p_views_ns),
                upd_ns=take(s.update_total_ns,s.p_upd_ns), cbv=take(s.cbv_views,s.p_cbv),
                srv=take(s.srv_views,s.p_srv), uav=take(s.uav_views,s.p_uav),
                samp=take(s.sampler_views,s.p_samp), vskip=take(s.view_skips,s.p_vskip),
                bindc=take(s.bind_to_cl_calls,s.p_bindc), bindn=take(s.bind_to_cl_ns,s.p_bindn),
                bp=take(s.cmd_bindp_calls,s.p_bp), bpn=take(s.cmd_bindp_ns,s.p_bpn),
                bs=take(s.cmd_binds_calls,s.p_bs), bsn=take(s.cmd_binds_ns,s.p_bsn),
                co=take(s.cmd_const_calls,s.p_co), con=take(s.cmd_const_ns,s.p_con),
                di=take(s.cmd_disp_calls,s.p_di), din=take(s.cmd_disp_ns,s.p_din),
                ba=take(s.cmd_bar_calls,s.p_ba), ban=take(s.cmd_bar_ns,s.p_ban),
                slaba=take(s.slab_allocs,s.p_slaba), slabn=take(s.slab_new,s.p_slabn);
            std::fprintf(stderr,
                "[t15-prof][%s] sets=%llu heaps=%llu heap_ns=%llu slab_alloc=%llu slab_new=%llu writes=%llu write_ns=%llu "
                "upd=%llu rebuild=%llu skip=%llu sort_ns=%llu views_ns=%llu upd_ns=%llu "
                "views(cbv=%llu srv=%llu uav=%llu samp=%llu skip=%llu) bindcl=%llu/%lluns "
                "cmd(bindp=%llu/%lluns binds=%llu/%lluns const=%llu/%lluns disp=%llu/%lluns bar=%llu/%lluns)\n",
                tag, sets, heaps, heap_ns, slaba, slabn, writes, write_ns, upd, reb, skip, sort_ns, views_ns, upd_ns,
                cbv, srv, uav, samp, vskip, bindc, bindn,
                bp, bpn, bs, bsn, co, con, di, din, ba, ban);
            std::fflush(stderr);
        }
        // 退出累计：直接读原子总量（不减 p_，与每次 submit 前的增量口径区分），格式同
        // print_delta；与 print_delta 共用永不析构的打印互斥。
        inline void print_total(const char* tag) {
            std::lock_guard<std::mutex> lk(print_mutex());
            auto& s = c();
            const unsigned long long sets=s.sets_created.load(std::memory_order_relaxed),
                heaps=s.heaps_created.load(std::memory_order_relaxed),
                heap_ns=s.heap_create_ns.load(std::memory_order_relaxed),
                writes=s.write_calls.load(std::memory_order_relaxed),
                write_ns=s.write_ns.load(std::memory_order_relaxed),
                upd=s.update_calls.load(std::memory_order_relaxed),
                reb=s.update_rebuilds.load(std::memory_order_relaxed),
                skip=s.update_skips.load(std::memory_order_relaxed),
                sort_ns=s.update_sort_ns.load(std::memory_order_relaxed),
                views_ns=s.update_views_ns.load(std::memory_order_relaxed),
                upd_ns=s.update_total_ns.load(std::memory_order_relaxed),
                cbv=s.cbv_views.load(std::memory_order_relaxed),
                srv=s.srv_views.load(std::memory_order_relaxed),
                uav=s.uav_views.load(std::memory_order_relaxed),
                samp=s.sampler_views.load(std::memory_order_relaxed),
                vskip=s.view_skips.load(std::memory_order_relaxed),
                bindc=s.bind_to_cl_calls.load(std::memory_order_relaxed),
                bindn=s.bind_to_cl_ns.load(std::memory_order_relaxed),
                bp=s.cmd_bindp_calls.load(std::memory_order_relaxed),
                bpn=s.cmd_bindp_ns.load(std::memory_order_relaxed),
                bs=s.cmd_binds_calls.load(std::memory_order_relaxed),
                bsn=s.cmd_binds_ns.load(std::memory_order_relaxed),
                co=s.cmd_const_calls.load(std::memory_order_relaxed),
                con=s.cmd_const_ns.load(std::memory_order_relaxed),
                di=s.cmd_disp_calls.load(std::memory_order_relaxed),
                din=s.cmd_disp_ns.load(std::memory_order_relaxed),
                ba=s.cmd_bar_calls.load(std::memory_order_relaxed),
                ban=s.cmd_bar_ns.load(std::memory_order_relaxed),
                slaba=s.slab_allocs.load(std::memory_order_relaxed),
                slabn=s.slab_new.load(std::memory_order_relaxed);
            std::fprintf(stderr,
                "[t15-prof][%s] sets=%llu heaps=%llu heap_ns=%llu slab_alloc=%llu slab_new=%llu writes=%llu write_ns=%llu "
                "upd=%llu rebuild=%llu skip=%llu sort_ns=%llu views_ns=%llu upd_ns=%llu "
                "views(cbv=%llu srv=%llu uav=%llu samp=%llu skip=%llu) bindcl=%llu/%lluns "
                "cmd(bindp=%llu/%lluns binds=%llu/%lluns const=%llu/%lluns disp=%llu/%lluns bar=%llu/%lluns)\n",
                tag, sets, heaps, heap_ns, slaba, slabn, writes, write_ns, upd, reb, skip, sort_ns, views_ns, upd_ns,
                cbv, srv, uav, samp, vskip, bindc, bindn,
                bp, bpn, bs, bsn, co, con, di, din, ba, ban);
            std::fflush(stderr);
        }
        inline void flush_at_exit() {
            if (!enabled()) return;
            print_total("dx12_desc_total");
        }
    }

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

    // ==================== T15：共享 shader-visible 描述符堆（slab）池 ====================
    // 打点结论（DSWY_RHI_T15_PROF）：compute_shader 用通用 layout（descriptor_set_layout_impl）
    // ⇒ 每个 set 走 create_descriptor_heaps_from_generic，各自 CreateDescriptorHeap 一次
    //（实测约 0.28 ms/次），缓存清空时逐 set Release（约 0.13 ms/次）；而训练每 epoch 有
    //数百个 (shader, 绑定内容) 组合 miss。故改为 device 级大堆 + 连续槽位分配：
    //  · 一个 slab 容纳 4096 个 CBV/SRV/UAV 描述符（128 KB），首个 slab 用满才再建；
    //  · set 构造时从 slab 申请连续槽位，析构时归还（归还时合并相邻空闲块）；
    //  · set 的 GPU 句柄 = slab 堆首 GPU 句柄 + 槽偏移 * increment；CPU 句柄同理；
    //  · slab 由 shared_ptr 保活（pool 与 set 共享）：set 可以晚于 pool 析构；
    //  · 回退：DSWY_RHI_DESC_HEAP_POOL=0（精确 "0"，每次读 env；兼容旧键 DSWY_RHI_DESC_HEAP_POOL）⇒ 旧「每 set 独立堆」。
    // 生命周期（T18 修订）：槽位仅在 set 析构时归还；set 由批内 entry.set / 描述符缓存 /
    // 本线程绑定态持有。同步批与单算子路径在 GPU 完成后才释放 set；deferred 路径 pending
    // 期间由 compute_shader_dispatcher 的 s.ctx 保活批内 set 直至 wait 完成，缓存清理只丢
    // 缓存引用，不会释放/复用仍在 GPU 命令列表引用的槽位。
    inline bool dx12_desc_heap_pool_enabled() {
        std::string v;
        return !(dswy::debug::env_on(DSWY_RHI_DESC_HEAP_POOL, v) && v == "0");
    }

    class dx12_descriptor_heap_slab {
    public:
        dx12_descriptor_heap_slab(ID3D12Device* device, uint32_t capacity)
            : m_capacity(capacity) {
            D3D12_DESCRIPTOR_HEAP_DESC desc = {};
            desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            desc.NumDescriptors = capacity;
            desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            desc.NodeMask = 0;
            if (device && SUCCEEDED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_heap)))) {
                m_increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                m_valid = true;
                if (t15_prof::enabled()) t15_prof::add(t15_prof::c().slab_new, 1);
            }
        }
        bool valid() const { return m_valid; }
        ID3D12DescriptorHeap* heap() const { return m_heap.Get(); }
        UINT increment() const { return m_increment; }
        uint32_t capacity() const { return m_capacity; }
        uint32_t allocate(uint32_t count) {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (!m_valid || count == 0) return UINT32_MAX;
            for (size_t i = 0; i < m_free.size(); ++i) {
                if (m_free[i].second >= count) {
                    const uint32_t off = m_free[i].first;
                    if (m_free[i].second == count) m_free.erase(m_free.begin() + static_cast<long long>(i));
                    else { m_free[i].first += count; m_free[i].second -= count; }
                    return off;
                }
            }
            if (m_next + count <= m_capacity) {
                const uint32_t off = m_next;
                m_next += count;
                return off;
            }
            // 碎片整理只在确实放不下时做一次（排序+合并相邻空闲块），避免每次 release 都排序
            // （缓存清空时逐 set 归还会退化为 O(n² log n)，实测 4096 条清空 ~53ms）。
            if (m_free.size() > 1) {
                coalesce_free_locked();
                for (size_t i = 0; i < m_free.size(); ++i) {
                    if (m_free[i].second >= count) {
                        const uint32_t off = m_free[i].first;
                        if (m_free[i].second == count) m_free.erase(m_free.begin() + static_cast<long long>(i));
                        else { m_free[i].first += count; m_free[i].second -= count; }
                        return off;
                    }
                }
            }
            return UINT32_MAX;
        }
        void release(uint32_t offset, uint32_t count) {
            if (count == 0) return;
            std::lock_guard<std::mutex> lk(m_mutex);
            // T15：O(1) 归还（不排序/不合并）；合并推迟到 allocate 找不到足够块时。
            m_free.emplace_back(offset, count);
        }
    private:
        void coalesce_free_locked() {
            std::sort(m_free.begin(), m_free.end());
            std::vector<std::pair<uint32_t, uint32_t>> merged;
            merged.reserve(m_free.size());
            for (const auto& r : m_free) {
                if (!merged.empty() && merged.back().first + merged.back().second == r.first) {
                    merged.back().second += r.second;
                } else {
                    merged.push_back(r);
                }
            }
            m_free.swap(merged);
        }
        ComPtr<ID3D12DescriptorHeap> m_heap;
        UINT m_increment = 0;
        uint32_t m_capacity = 0;
        uint32_t m_next = 0;
        bool m_valid = false;
        std::mutex m_mutex;
        std::vector<std::pair<uint32_t, uint32_t>> m_free;
    };

    class dx12_descriptor_heap_pool {
    public:
        explicit dx12_descriptor_heap_pool(ID3D12Device* device) : m_device(device) {}
        static constexpr uint32_t k_slab_capacity = 4096;
        // 申请 count 个连续描述符槽位；成功返回 slab（非空）并写出槽偏移
        std::shared_ptr<dx12_descriptor_heap_slab> acquire(uint32_t count, uint32_t& offset) {
            if (count == 0) return nullptr;
            std::lock_guard<std::mutex> lk(m_mutex);
            for (auto& s : m_slabs) {
                if (!s || !s->valid()) continue;
                const uint32_t off = s->allocate(count);
                if (off != UINT32_MAX) { offset = off; return s; }
            }
            const uint32_t cap = std::max<uint32_t>(k_slab_capacity, count);
            auto s = std::make_shared<dx12_descriptor_heap_slab>(m_device, cap);
            if (!s->valid()) return nullptr;
            const uint32_t off = s->allocate(count);
            if (off == UINT32_MAX) return nullptr;
            m_slabs.push_back(s);
            offset = off;
            return s;
        }
    private:
        ID3D12Device* m_device = nullptr;
        std::mutex m_mutex;
        std::vector<std::shared_ptr<dx12_descriptor_heap_slab>> m_slabs;
    };

    class dx12_descriptor_set : public descriptor_set {
    public:
        dx12_descriptor_set(ID3D12Device* device, descriptor_set_layout* layout,
                            dx12_descriptor_heap_pool* heap_pool = nullptr)
            : m_device(device), m_layout(layout), m_heap_pool(heap_pool) {
            
            RHI_TRACE(info, "<DX12_Descriptor_Set> 创建描述符集");
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().sets_created, 1);

            auto* dx12_layout = dynamic_cast<dx12_descriptor_set_layout*>(layout);
            if (dx12_layout) {
                create_descriptor_heaps(dx12_layout);
            } else {
                create_descriptor_heaps_from_generic(layout);
            }
        }

        ~dx12_descriptor_set() override {
            // T15：归还共享描述符堆槽位（未启用池化/回退路径时 m_cbv_slab 为空，走整堆释放）
            if (m_cbv_slab) {
                m_cbv_slab->release(m_cbv_slab_offset, m_cbv_slab_count);
                m_cbv_slab.reset();
            }
            RHI_TRACE(info, "<DX12_Descriptor_Set> 销毁描述符集");
        }

        void write(const std::vector<descriptor_write>& writes) override {
            t15_prof::scope_timer __t15_write(t15_prof::enabled() ? &t15_prof::c().write_ns : nullptr);
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().write_calls, 1);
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
            if (m_cbv_slab) return m_cbv_slab->heap();
            return m_cbv_srv_uav_heap.Get();
        }

        ID3D12DescriptorHeap* get_sampler_heap() const {
            return m_sampler_heap.Get();
        }

        D3D12_GPU_DESCRIPTOR_HANDLE get_cbv_srv_uav_gpu_handle() const {
            if (m_cbv_slab && m_cbv_slab->heap()) {
                D3D12_GPU_DESCRIPTOR_HANDLE h = m_cbv_slab->heap()->GetGPUDescriptorHandleForHeapStart();
                h.ptr += static_cast<UINT64>(m_cbv_slab_offset) * m_cbv_srv_uav_increment;
                return h;
            }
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
            t15_prof::scope_timer __t15_bind(t15_prof::enabled() ? &t15_prof::c().bind_to_cl_ns : nullptr);
            if (t15_prof::enabled()) t15_prof::add(t15_prof::c().bind_to_cl_calls, 1);
            if (ID3D12DescriptorHeap* cbv_heap = get_cbv_srv_uav_heap()) {
                ID3D12DescriptorHeap* heaps[] = { cbv_heap };
                cmd_list->SetDescriptorHeaps(1, heaps);

                if (is_compute) {
                    cmd_list->SetComputeRootDescriptorTable(root_param_offset, 
                        get_cbv_srv_uav_gpu_handle());
                } else {
                    cmd_list->SetGraphicsRootDescriptorTable(root_param_offset,
                        get_cbv_srv_uav_gpu_handle());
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
        bool has_cbv_heap() const { return m_cbv_slab || m_cbv_srv_uav_heap; }
        // 槽 index 对应的 CPU 描述符句柄：共享 slab 基址 + (槽偏移 + index) * increment
        D3D12_CPU_DESCRIPTOR_HANDLE cbv_cpu_handle(uint32_t index) const {
            D3D12_CPU_DESCRIPTOR_HANDLE h = {};
            if (m_cbv_slab && m_cbv_slab->heap()) {
                h = m_cbv_slab->heap()->GetCPUDescriptorHandleForHeapStart();
                h.ptr += (static_cast<UINT64>(m_cbv_slab_offset) + index) * m_cbv_srv_uav_increment;
            } else if (m_cbv_srv_uav_heap) {
                h = m_cbv_srv_uav_heap->GetCPUDescriptorHandleForHeapStart();
                h.ptr += index * m_cbv_srv_uav_increment;
            }
            return h;
        }

        // T15：CBV/SRV/UAV 堆获取——优先共享 slab 池（DSWY_RHI_DESC_HEAP_POOL 缺省开），
        // 池化不可用/失败/回退时落到旧的「每 set 独立 shader-visible 堆」。
        void acquire_cbv_heap(uint32_t count) {
            if (count == 0) return;
            if (m_heap_pool && dx12_desc_heap_pool_enabled()) {
                uint32_t off = UINT32_MAX;
                auto slab = m_heap_pool->acquire(count, off);
                if (slab && off != UINT32_MAX) {
                    m_cbv_slab = slab;
                    m_cbv_slab_offset = off;
                    m_cbv_slab_count = count;
                    m_cbv_srv_uav_increment = slab->increment();
                    if (t15_prof::enabled()) t15_prof::add(t15_prof::c().slab_allocs, 1);
                    return;
                }
            }
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            heap_desc.NumDescriptors = count;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            heap_desc.NodeMask = 0;
            HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_cbv_srv_uav_heap));
            if (FAILED(hr)) {
                RHI_TRACE(info, "<DX12_Descriptor_Set> 创建CBV_SRV_UAV描述符堆失败");
            } else if (t15_prof::enabled()) {
                t15_prof::add(t15_prof::c().heaps_created, 1);
            }
            m_cbv_srv_uav_increment = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }

        // TODO(Task 9 延后)：描述符堆增量分配/池化——当前每个 set 独立创建 shader-visible 堆，
        // 对齐原生模型应为 device 级大堆 + 槽位增量分配（ring allocator）+ 视图缓存表；
        // 现先落地"绑定资源未变化跳过堆重写"的脏检查，堆池化留待后续迭代。
        // （T15：上面 acquire_cbv_heap 已接入共享 slab 池；sampler 堆仍每 set 独立。）
        void create_descriptor_heaps(dx12_descriptor_set_layout* layout) {
            const uint64_t __t15_h0 = t15_prof::enabled() ? t15_prof::now_ns() : 0;
            struct __t15_heap_scope {
                uint64_t t0;
                ~__t15_heap_scope() {
                    if (t0) t15_prof::add(t15_prof::c().heap_create_ns, t15_prof::now_ns() - t0);
                }
            } __t15_hs{__t15_h0};
            uint32_t cbv_srv_uav_count = layout->get_cbv_srv_uav_count();
            uint32_t sampler_count = layout->get_sampler_count();

            acquire_cbv_heap(cbv_srv_uav_count);

            if (sampler_count > 0) {
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
                heap_desc.NumDescriptors = sampler_count;
                heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                heap_desc.NodeMask = 0;

                HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_heap));
                if (FAILED(hr)) {
                    RHI_TRACE(info, "<DX12_Descriptor_Set> 创建Sampler描述符堆失败");
                } else if (t15_prof::enabled()) {
                    t15_prof::add(t15_prof::c().heaps_created, 1);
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

            acquire_cbv_heap(cbv_srv_uav_count);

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
            const bool __t15_on = t15_prof::enabled();
            const uint64_t __t15_t0 = __t15_on ? t15_prof::now_ns() : 0;
            // 视图缓存脏检查：若所有绑定的资源与上次 update 完全一致（典型：训练循环
            // 重复绑定同一批 buffer），跳过整个堆重写——Create*View 是较重的驱动调用，
            // 绑定资源未变化时堆内容无需重建
            const uint64_t fp = compute_binding_fingerprint();
            if (fp == m_last_update_fingerprint) {
                if (__t15_on) {
                    t15_prof::add(t15_prof::c().update_calls, 1);
                    t15_prof::add(t15_prof::c().update_skips, 1);
                    t15_prof::add(t15_prof::c().update_total_ns, t15_prof::now_ns() - __t15_t0);
                }
                RHI_TRACE(verbose, "<DX12_DS> 绑定资源未变化，跳过描述符堆重写");
                return;
            }
            m_last_update_fingerprint = fp;
            if (__t15_on) {
                t15_prof::add(t15_prof::c().update_calls, 1);
                t15_prof::add(t15_prof::c().update_rebuilds, 1);
            }

            uint32_t cbv_srv_uav_index = 0;
            uint32_t sampler_index = 0;
            uint32_t storage_buf_created = 0;
            uint32_t storage_buf_skipped = 0;

            // 按 binding 排序后遍历，确保描述符在堆中的位置与着色器绑定顺序一致
            std::vector<std::pair<uint32_t, binding_data>> sorted_bindings(m_bindings.begin(), m_bindings.end());
            std::sort(sorted_bindings.begin(), sorted_bindings.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
            const uint64_t __t15_t1 = __t15_on ? t15_prof::now_ns() : 0;
            if (__t15_on) t15_prof::add(t15_prof::c().update_sort_ns, __t15_t1 - __t15_t0);

            for (const auto& [binding, data] : sorted_bindings) {
                switch (data.type) {
                    case descriptor_type::uniform_buffer:
                        if (data.buffer && has_cbv_heap()) {
                            D3D12_CONSTANT_BUFFER_VIEW_DESC cbv_desc = {};
                            cbv_desc.BufferLocation = data.buffer->get_gpu_address();
                            cbv_desc.SizeInBytes = static_cast<UINT>(data.buffer->get_size());

                            D3D12_CPU_DESCRIPTOR_HANDLE handle = cbv_cpu_handle(cbv_srv_uav_index);

                            m_device->CreateConstantBufferView(&cbv_desc, handle);
                            if (__t15_on) t15_prof::add(t15_prof::c().cbv_views, 1);
                            invalidate_uav_slot(cbv_srv_uav_index);  // V6：非 UAV 视图占用该槽，作废缓存
                            cbv_srv_uav_index++;
                        }
                        break;

                    case descriptor_type::storage_buffer:
                        if (has_cbv_heap()) {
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
                                    if (__t15_on) t15_prof::add(t15_prof::c().view_skips, 1);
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

                                D3D12_CPU_DESCRIPTOR_HANDLE handle = cbv_cpu_handle(cbv_srv_uav_index);

                                m_device->CreateUnorderedAccessView(gpu_resource, nullptr, &uav_desc, handle);
                                if (__t15_on) t15_prof::add(t15_prof::c().uav_views, 1);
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
                        if (data.texture && has_cbv_heap()) {
                            D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc = {};
                            srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                            srv_desc.Format = dx12_utils::to_dxgi_format(data.texture->get_format());
                            srv_desc.ViewDimension = get_srv_dimension(data.texture->get_type());
                            srv_desc.Texture2D.MipLevels = data.texture->get_mip_levels();

                            D3D12_CPU_DESCRIPTOR_HANDLE handle = cbv_cpu_handle(cbv_srv_uav_index);

                            m_device->CreateShaderResourceView(data.texture->get_resource(), &srv_desc, handle);
                            if (__t15_on) t15_prof::add(t15_prof::c().srv_views, 1);
                            invalidate_uav_slot(cbv_srv_uav_index);  // V6
                            cbv_srv_uav_index++;
                        }

                        if (data.sampler && m_sampler_heap) {
                            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_sampler_heap->GetCPUDescriptorHandleForHeapStart();
                            handle.ptr += sampler_index * m_sampler_increment;

                            m_device->CreateSampler(&data.sampler->get_desc(), handle);
                            if (__t15_on) t15_prof::add(t15_prof::c().sampler_views, 1);
                            sampler_index++;
                        }
                        break;

                    case descriptor_type::storage_image:
                        if (has_cbv_heap()) {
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
                                    if (__t15_on) t15_prof::add(t15_prof::c().view_skips, 1);
                                    cbv_srv_uav_index++;
                                    break;
                                }
                                D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {};
                                uav_desc.Format = dx12_utils::to_dxgi_format(tex_format);
                                uav_desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                                uav_desc.Texture2D.MipSlice = 0;

                                D3D12_CPU_DESCRIPTOR_HANDLE handle = cbv_cpu_handle(cbv_srv_uav_index);

                                m_device->CreateUnorderedAccessView(tex_resource, nullptr, &uav_desc, handle);
                                if (__t15_on) t15_prof::add(t15_prof::c().uav_views, 1);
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
            if (__t15_on) {
                const uint64_t __t15_t2 = t15_prof::now_ns();
                t15_prof::add(t15_prof::c().update_views_ns, __t15_t2 - __t15_t1);
                t15_prof::add(t15_prof::c().update_total_ns, __t15_t2 - __t15_t0);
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
        // T15：共享 slab 池（非空时 m_cbv_srv_uav_heap 为空，堆由 slab 提供）
        dx12_descriptor_heap_pool* m_heap_pool = nullptr;
        std::shared_ptr<dx12_descriptor_heap_slab> m_cbv_slab;
        uint32_t m_cbv_slab_offset = 0;
        uint32_t m_cbv_slab_count = 0;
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
            : m_device(device), m_create_info(create_info),
              m_heap_pool(std::make_shared<dx12_descriptor_heap_pool>(device)) {
            
            RHI_TRACE(info, "<DX12_Descriptor_Pool> 创建描述符池");
        }

        ~dx12_descriptor_pool() override {
            RHI_TRACE(info, "<DX12_Descriptor_Pool> 销毁描述符池");
        }

        std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) override {
            return std::make_unique<dx12_descriptor_set>(m_device, layout, m_heap_pool.get());
        }

        void reset() override {
            RHI_TRACE(info, "<DX12_Descriptor_Pool> 重置描述符池");
        }

    private:
        ID3D12Device* m_device;
        descriptor_pool_create_info m_create_info;
        // T15：共享描述符堆池（slab）；set 持有 slab 的 shared_ptr，可晚于 pool 析构
        std::shared_ptr<dx12_descriptor_heap_pool> m_heap_pool;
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

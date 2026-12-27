#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file dx12_perf_timeline.h
 * @brief DX12 侧的 perf_timeline 实现（QUERY_HEAP_TYPE_TIMESTAMP）
 *
 * ## 形态
 *
 * 与 include/rhi/directx12/ 其它文件一致：header-only（dswy_rhi_dx12 只有
 * dx12_backend_register.cpp 一个 TU）。本头只依赖 d3d12.h + wrl + windows.h，
 * 不包含 dx12_device.h / dx12_context.h / message：设备与队列由外部显式
 * bind() 或经惰性解析钩子取到，使本头能被独立 TU（探针/测试）直接包含，
 * 不拖入整条 DX12 头链。
 *
 * ## 实现要点（query heap + EndQuery + ResolveQueryData + GetTimestampFrequency）
 *
 * - CreateQueryHeap(D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2×k_max_slots)：
 *   一个 mark 占 begin/end 两个 query；READBACK heap 的读回缓冲接
 *   ResolveQueryData；ID3D12CommandQueue::GetTimestampFrequency 取频率换算毫秒。
 * - begin_mark / end_mark 各在本设施自有的直接命令列表上记一次 EndQuery，
 *   并立即 ExecuteCommandLists 到应用同一个 DIRECT 队列：时间戳因此落在队列
 *   真实执行序列中对应调用的位置，语义 = 调用点（节点边界）打点。
 *   本设施不需要应用命令列表处于录制态——它自带 allocator/list，Reset→EndQuery
 *   →Close→Execute 全在一次调用内闭环，也不与应用的 open list 冲突（D3D12 允许
 *   多列表并行录制）。
 * - 取回只在 collect()：一条命令列表 ResolveQueryData → Signal → CPU 等待（唯一
 *   允许阻塞的点）→ Map 读回算差值。节点内绝不等待。
 *   一次等待足够：所有提交（含 Resolve 列表）都进同一条 DIRECT 队列，Signal
 *   排在这些 ExecuteCommandLists 之后，故 fence 值达成 ⇒ 此前提交的每个列表都
 *   已在 GPU 侧执行完。submit_query 本身不 Signal（每帧仅 end_frame/collect
 *   两次 Signal），因此不存在「每 query 一次 Signal」的膨胀。
 * - 帧内/帧间安全（allocator 复用铁律）：每个 query 一个独立 allocator +
 *   command list（池长 = k_query_capacity = k_max_slots×2，begin 用
 *   query=2*slot、end 用 query=2*slot+1，索引即 query 索引，不做整除/取模），
 *   帧内每个 query 至多使用一次、绝不重复 Reset；跨帧复用由
 *   m_list_seq / m_fenced_seq 提交序号水位把守：submit_query 在 Reset 前若发现
 *   该 allocator 上次提交的序号 > m_fenced_seq（尚未被 fence 确认完成），先
 *   signal+wait 把它等到 GPU 侧完成再 Reset；begin_frame() 若发现仍有未被确认的
 *   在飞提交同样先收敛（converge_in_flight），再复位账本。于是任何时刻被 Reset 的
 *   allocator 都不可能还有在飞命令引用它（D3D12 明确禁止这种 Reset）。
 *
 * ## 粒度约束（如实，不伪造）
 *
 * v3 GPU 路径当前每个节点 submit_and_wait，故本设施只能在节点边界打点：它给出
 * 「节点之间」的 GPU 时间轴，不是算子内部的细粒度分段。每个 mark 额外引入一次
 * 单命令列表提交（微秒级），属观测者效应，报告里须标注。
 *
 * ## 不可用时的行为（绝不伪造数据）
 *
 * 未 bind / bind 失败（设备或队列为空、query heap 建不出、GetTimestampFrequency
 * 失败）⇒ available() = false，backend_name() 带上原因，所有打点安全空转。
 * 本设施不会因为「应用命令列表不在录制态」而失效——它自带列表。
 */

#include "../debug/perf_timeline.h"

#if DSWY_PERF_TIMELINE

#include <d3d12.h>
#include <wrl/client.h>
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

// 外部提供设备/队列的最小契约（把 dx12_device.h 的依赖挡在本头之外）
struct dx12_timeline_target {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
};

// 惰性解析钩子：由 register_backend() 装入（幂等、零静态初始化）；缺省 null =
// 不解析 = 未 bind = 不可用（安全方向）。返回 true 时填好 device/queue。
using dx12_timeline_resolver_fn = bool (*)(dx12_timeline_target& target);

class dx12_perf_timeline final : public debug::perf_timeline {
public:
    // 每帧最大 mark 数（一个 mark = begin/end 两个 query）
    static constexpr std::uint32_t k_max_slots = 128;
    // query 总数 = timestamp 槽数 = allocator/list 池长度。
    // 每个 query 独占一个 allocator + command list（begin 用 2*slot、end 用
    // 2*slot+1，索引即 query 索引）：这样任何一次 Reset 都只作用于「本帧
    // 已用过（或从未用过）的那一个」allocator，与其它 query 的在飞提交互不相干。
    static constexpr std::uint32_t k_query_capacity = k_max_slots * 2;
    static constexpr std::uint32_t k_readback_bytes =
        static_cast<std::uint32_t>(k_query_capacity * sizeof(std::uint64_t));
    static constexpr DWORD k_default_timeout_ms = 5000;

    dx12_perf_timeline() = default;
    ~dx12_perf_timeline() override {
        // 析构前尽力收敛在飞工作（失败无妨：句柄随对象释放，设备存活期由驱动持有）
        if (m_bound) {
            converge_in_flight();
            release_gpu_objects();
        }
        if (m_wait_event) {
            ::CloseHandle(m_wait_event);
            m_wait_event = nullptr;
        }
    }

    dx12_perf_timeline(const dx12_perf_timeline&) = delete;
    dx12_perf_timeline& operator=(const dx12_perf_timeline&) = delete;

    // ===== 显式绑定（幂等；重复绑定同一目标无副作用）=====
    // 调用方：register_backend() 的惰性解析钩子，或上层（v3 GPU 执行体）拿到
    // dx12 上下文后直接绑定（暴露 get_dx12_device()/get_command_queue() 即可）。
    bool bind(ID3D12Device* device, ID3D12CommandQueue* queue) noexcept {
        if (m_bound) return true;
        if (!device || !queue) return false;
        bool ok = false;
        try {
            ok = create_gpu_objects(device, queue);
        } catch (...) {
            ok = false;
        }
        if (!ok) {
            release_gpu_objects();
            m_status.store(status_failed, std::memory_order_release);
            return false;
        }
        m_bound = true;
        m_status.store(status_ready, std::memory_order_release);
        return true;
    }

    bool bound() const noexcept { return m_bound; }

    // 时间戳频率（Hz）；未就绪返回 0（供测试/报告取证）
    std::uint64_t timestamp_frequency() const noexcept { return m_frequency; }

    // ===== perf_timeline =====
    bool available() const noexcept override {
        resolve_lazily();
        return m_bound && m_frequency != 0;
    }

    const char* backend_name() const noexcept override {
        if (m_bound && m_frequency != 0) return "dx12";
        if (m_status.load(std::memory_order_acquire) == status_failed) {
            return "dx12(unavailable: query heap / timestamp frequency init failed)";
        }
        return "dx12(unbound: no D3D12 device/queue)";
    }

    bool begin_frame() noexcept override {
        resolve_lazily();
        if (!m_bound) return false;
        // 上一帧若未 collect 就开新帧：必须收敛，否则 allocator 复用不安全。
        // 判定用提交水位而非一次性布尔位：只要有未被 fence 覆盖的提交就等。
        if (!converge_in_flight()) return false;
        reset_frame_ledger();
        return true;
    }

    std::uint32_t begin_mark(const char* label) noexcept override {
        if (!m_bound) return k_invalid_slot;
        if (m_slot_count >= k_max_slots) return k_invalid_slot;  // 本帧 slot 用尽：如实失败
        const std::uint32_t slot = m_slot_count;
        const std::uint32_t begin_query = slot * 2;
        if (!submit_query(begin_query)) return k_invalid_slot;
        slot_label_[slot] = label;
        slot_state_[slot] = slot_open;
        ++m_slot_count;
        if (m_query_count < begin_query + 1) m_query_count = begin_query + 1;
        return slot;
    }

    void end_mark(std::uint32_t slot) noexcept override {
        if (!m_bound) return;
        if (slot >= m_slot_count) return;
        if (slot_state_[slot] != slot_open) return;
        const std::uint32_t end_query = slot * 2 + 1;
        if (!submit_query(end_query)) return;
        slot_state_[slot] = slot_closed;
        if (m_query_count < end_query + 1) m_query_count = end_query + 1;
    }

    bool end_frame() noexcept override {
        if (!m_bound) return false;
        // 帧终点：只登记完成点，不在帧内阻塞（取回留给 collect）
        return signal();
    }

    void collect(std::vector<debug::timeline_mark>& out) override {
        if (!m_bound || m_query_count == 0) return;
        if (!resolve_and_wait()) return;

        const double to_ms = 1000.0 / static_cast<double>(m_frequency);
        for (std::uint32_t slot = 0; slot < m_slot_count; ++slot) {
            if (slot_state_[slot] != slot_closed) continue;  // 未配对成功的 slot 跳过
            const std::uint64_t t0 = m_timestamps[slot * 2 + 0];
            const std::uint64_t t1 = m_timestamps[slot * 2 + 1];
            const std::uint64_t delta = (t1 >= t0) ? (t1 - t0) : 0ull;  // 防御：不倒挂
            debug::timeline_mark mark{};
            mark.label = slot_label_[slot];
            mark.ms = static_cast<double>(delta) * to_ms;
            out.push_back(mark);
        }
    }

    void reset() override { reset_frame_ledger(); }

    // ===== 惰性解析钩子的进程级安装点（register_backend() 调用；幂等）=====
    static void set_resolver(dx12_timeline_resolver_fn fn) noexcept {
        resolver_slot().store(fn, std::memory_order_release);
    }

    static dx12_timeline_resolver_fn get_resolver() noexcept {
        return resolver_slot().load(std::memory_order_acquire);
    }

    // 进程级单例（函数内 static：零静态初始化顺序问题，首次使用才构造）
    static dx12_perf_timeline& instance() noexcept {
        static dx12_perf_timeline tl;
        return tl;
    }

private:
    enum : int { status_unbound = 0, status_ready = 1, status_failed = 2, status_binding = 3 };
    enum slot_state_t : std::uint8_t { slot_free = 0, slot_open = 1, slot_closed = 2 };

    static std::atomic<dx12_timeline_resolver_fn>& resolver_slot() noexcept {
        static std::atomic<dx12_timeline_resolver_fn> fn{nullptr};
        return fn;
    }

    void reset_frame_ledger() noexcept {
        m_slot_count = 0;
        m_query_count = 0;
        for (auto& st : slot_state_) st = slot_free;
        for (auto& lb : slot_label_) lb = nullptr;
    }

    // 惰性绑定：只尝试一次。并发调用时后者直接放弃（下次再探），不阻塞热路径。
    void resolve_lazily() const noexcept {
        if (m_bound) return;
        int expected = status_unbound;
        if (!m_status.compare_exchange_strong(expected, status_binding,
                                              std::memory_order_acq_rel)) {
            return;  // 正在绑 / 已失败 / 已就绪
        }
        auto* self = const_cast<dx12_perf_timeline*>(this);
        dx12_timeline_resolver_fn fn = get_resolver();
        if (fn) {
            dx12_timeline_target target{};
            if (fn(target) && target.device && target.queue && self->bind(target.device, target.queue)) {
                return;  // bind 已置 ready
            }
        }
        // 没有钩子或解析未果：保持失败态（下次调用重试），但不覆盖 bind 的 failed
        int cur = status_binding;
        self->m_status.compare_exchange_strong(cur, status_unbound, std::memory_order_release);
    }

    bool create_gpu_objects(ID3D12Device* device, ID3D12CommandQueue* queue) {
        D3D12_QUERY_HEAP_DESC heap_desc{};
        heap_desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        heap_desc.Count = k_query_capacity;
        heap_desc.NodeMask = 0;
        if (FAILED(device->CreateQueryHeap(&heap_desc, IID_PPV_ARGS(&m_query_heap))) ||
            !m_query_heap) {
            return false;
        }

        D3D12_HEAP_PROPERTIES rb_heap{};
        rb_heap.Type = D3D12_HEAP_TYPE_READBACK;
        rb_heap.CreationNodeMask = 1;
        rb_heap.VisibleNodeMask = 1;

        D3D12_RESOURCE_DESC rb_desc{};
        rb_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rb_desc.Width = k_readback_bytes;
        rb_desc.Height = 1;
        rb_desc.DepthOrArraySize = 1;
        rb_desc.MipLevels = 1;
        rb_desc.Format = DXGI_FORMAT_UNKNOWN;
        rb_desc.SampleDesc.Count = 1;
        rb_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rb_desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (FAILED(device->CreateCommittedResource(
                &rb_heap, D3D12_HEAP_FLAG_NONE, &rb_desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&m_readback))) || !m_readback) {
            return false;
        }

        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence))) ||
            !m_fence) {
            return false;
        }
        m_wait_event = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!m_wait_event) return false;

        // 每个 query 一个独立 allocator/list（池长 = k_query_capacity）。
        // m_list_seq 记录每个 allocator 上次提交的序号，供 submit_query 在 Reset
        // 之前判断它是否还有在飞命令（见 m_list_seq / m_fenced_seq 声明处）。
        m_allocs.resize(k_query_capacity);
        m_lists.resize(k_query_capacity);
        m_list_seq.assign(k_query_capacity, 0ull);
        m_submit_seq = 0;
        m_signaled_seq = 0;
        m_fenced_seq = 0;
        m_resolve_seq = 0;
        for (std::uint32_t i = 0; i < k_query_capacity; ++i) {
            if (FAILED(device->CreateCommandAllocator(
                    D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_allocs[i])))) {
                return false;
            }
            if (FAILED(device->CreateCommandList(
                    0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_allocs[i].Get(), nullptr,
                    IID_PPV_ARGS(&m_lists[i])))) {
                return false;
            }
            m_lists[i]->Close();  // 建出的列表初始为录制中，立刻收敛以便 Reset 复用
        }

        if (FAILED(device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_resolve_alloc)))) {
            return false;
        }
        if (FAILED(device->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_resolve_alloc.Get(), nullptr,
                IID_PPV_ARGS(&m_resolve_list)))) {
            return false;
        }
        m_resolve_list->Close();

        UINT64 freq = 0;
        if (FAILED(queue->GetTimestampFrequency(&freq)) || freq == 0) return false;
        m_frequency = freq;

        // 设备/队列只在成功路径上保存强引用（失败路径不留半初始化句柄）
        m_device = device;
        m_queue = queue;
        m_timestamps.assign(k_query_capacity, 0ull);
        return true;
    }

    void release_gpu_objects() {
        m_lists.clear();
        m_allocs.clear();
        m_list_seq.clear();
        m_submit_seq = 0;
        m_signaled_seq = 0;
        m_fenced_seq = 0;
        m_resolve_seq = 0;
        m_resolve_list.Reset();
        m_resolve_alloc.Reset();
        m_query_heap.Reset();
        m_readback.Reset();
        m_fence.Reset();
        m_device.Reset();
        m_queue.Reset();
        m_frequency = 0;
        m_bound = false;
    }

    // 收敛在飞提交：只要存在未被 fence 覆盖的提交，就 signal + wait 一次。
    // 用于 begin_frame()（跨帧复用 allocator 前）与析构。无在飞时零代价（不 Signal）。
    bool converge_in_flight() noexcept {
        if (!m_queue || !m_fence) return true;
        if (m_submit_seq <= m_fenced_seq) return true;
        if (!signal()) return false;
        if (!wait_once()) return false;
        return m_submit_seq <= m_fenced_seq;
    }

    // 在本 query 独占的列表上记一次 EndQuery 并立即交给同一 DIRECT 队列。
    // query_index 直接就是池索引（begin: 2*slot，end: 2*slot+1），不整除、不取模：
    // 因此 begin 与 end 各用各的 allocator/list，任意时刻被 Reset 的 allocator
    // 只可能是「本 query 上一次提交用的那个」，绝不与其它 query 的在飞提交别名。
    //
    // 复用前把守（D3D12：不得 Reset 仍被在飞命令引用的 allocator）：
    // m_list_seq[query_index] > m_fenced_seq ⇒ 该 allocator 上次提交尚未被 GPU 确认
    // ⇒ 先 signal+wait 收敛。同队列 FIFO + Signal 排在所有在飞 ExecuteCommandLists
    // 之后 ⇒ fence 达成即代表这些提交已全部执行完，之后 Reset 才是安全的。
    // 用「提交序号」而非「帧序号」做水位：即便调用方漏掉 begin_frame 或在帧中途
    // reset() 重开账本，复用判断依然精确，不依赖调用顺序的礼貌。
    // 正常路径（每帧每个 query 至多一次、且上一帧已在 begin_frame/collect 收敛）
    // 不会触发这里，故不引入热路径等待。
    bool submit_query(std::uint32_t query_index) noexcept {
        if (query_index >= k_query_capacity) return false;
        const std::uint32_t list_index = query_index;  // 一个 query 一个 allocator/list
        if (list_index >= m_allocs.size() || list_index >= m_lists.size()) return false;
        if (list_index >= m_list_seq.size()) return false;
        auto& alloc = m_allocs[list_index];
        auto& list = m_lists[list_index];
        if (!alloc || !list || !m_query_heap || !m_queue) return false;
        // 该 allocator 上次提交若尚未被 fence 确认完成，先收敛再 Reset
        if (m_list_seq[list_index] > m_fenced_seq) {
            if (!signal()) return false;
            if (!wait_once()) return false;
            if (m_list_seq[list_index] > m_fenced_seq) return false;  // 保险：仍未确认
        }
        if (FAILED(alloc->Reset())) return false;
        if (FAILED(list->Reset(alloc.Get(), nullptr))) return false;
        list->EndQuery(m_query_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query_index);
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = { list.Get() };
        m_queue->ExecuteCommandLists(1, lists);
        ++m_submit_seq;                       // 本次提交的序号（Signal 覆盖到它）
        m_list_seq[list_index] = m_submit_seq;
        return true;
    }

    bool signal() noexcept {
        if (!m_queue || !m_fence) return false;
        const UINT64 value = m_fence_value.fetch_add(1, std::memory_order_acq_rel) + 1;
        if (FAILED(m_queue->Signal(m_fence.Get(), value))) return false;
        m_pending_value.store(value, std::memory_order_release);
        // 队列 FIFO：本 Signal 排在「此刻之前所有 ExecuteCommandLists」之后，故该
        // 值达成即代表截至 m_submit_seq 的每次提交都已在 GPU 侧执行完——连同值
        // 记下被覆盖的提交水位，等该值达成时把它并入 m_fenced_seq。
        m_signaled_seq = m_submit_seq;
        return true;
    }

    // 快路径：已完成值直接返回；否则登记事件后等待
    bool wait_once(DWORD timeout_ms = k_default_timeout_ms) noexcept {
        if (!m_fence) return true;
        const UINT64 value = m_pending_value.load(std::memory_order_acquire);
        if (value == 0) {
            return true;
        }
        // 该 pending 值由 signal() 写下，其覆盖的提交水位即 m_signaled_seq
        const bool completed = (m_fence->GetCompletedValue() >= value);
        if (!completed) {
            if (!m_wait_event) return false;
            ::ResetEvent(m_wait_event);
            if (FAILED(m_fence->SetEventOnCompletion(value, m_wait_event))) return false;
            if (::WaitForSingleObject(m_wait_event, timeout_ms) != WAIT_OBJECT_0) return false;
        }
        // fence 值达成 ⇒ 截至 m_signaled_seq 的提交全部执行完，登记为可复用
        if (m_signaled_seq > m_fenced_seq) m_fenced_seq = m_signaled_seq;
        return true;
    }

    bool resolve_and_wait() noexcept {
        if (!m_query_heap || !m_readback || !m_resolve_list || !m_resolve_alloc || !m_queue) {
            return false;
        }
        const std::uint32_t count = m_query_count;
        if (count == 0 || count > k_query_capacity) return false;
        // 同一条铁律：Resolve 用的 allocator 若上次提交尚未被 fence 确认（例如此前
        // collect 在 wait 超时后返回、留下在飞的 Resolve 列表），先收敛再 Reset。
        if (m_resolve_seq > m_fenced_seq) {
            if (!converge_in_flight()) return false;
        }
        if (FAILED(m_resolve_alloc->Reset())) return false;
        if (FAILED(m_resolve_list->Reset(m_resolve_alloc.Get(), nullptr))) return false;
        m_resolve_list->ResolveQueryData(m_query_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                                         0, count, m_readback.Get(), 0);
        if (FAILED(m_resolve_list->Close())) return false;
        ID3D12CommandList* lists[] = { m_resolve_list.Get() };
        m_queue->ExecuteCommandLists(1, lists);
        ++m_submit_seq;
        m_resolve_seq = m_submit_seq;  // Resolve 提交也纳入复用水位
        if (!signal()) return false;
        if (!wait_once()) return false;

        void* mapped = nullptr;
        const D3D12_RANGE read_range{0, static_cast<SIZE_T>(count * sizeof(std::uint64_t))};
        if (FAILED(m_readback->Map(0, &read_range, &mapped)) || !mapped) return false;
        std::memcpy(m_timestamps.data(), mapped, count * sizeof(std::uint64_t));
        const D3D12_RANGE write_range{0, 0};
        m_readback->Unmap(0, &write_range);
        return true;
    }

    // GPU 对象
    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_queue;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_query_heap;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_readback;
    Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
    HANDLE m_wait_event = nullptr;
    std::vector<Microsoft::WRL::ComPtr<ID3D12CommandAllocator>> m_allocs;
    std::vector<Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>> m_lists;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_resolve_alloc;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_resolve_list;

    std::uint64_t m_frequency = 0;
    std::atomic<UINT64> m_fence_value{0};
    std::atomic<UINT64> m_pending_value{0};
    // allocator 复用水位：每次 submit_query 递增 m_submit_seq 并记到该 query 的
    // allocator 上；wait_once() 成功后把 signal 覆盖到的水位并入 m_fenced_seq。
    // m_list_seq[i] > m_fenced_seq ⇒ allocator i 仍有在飞命令，禁止 Reset。
    std::uint64_t m_submit_seq = 0;
    std::uint64_t m_signaled_seq = 0;
    std::uint64_t m_fenced_seq = 0;
    std::uint64_t m_resolve_seq = 0;  // 最近一次 Resolve 列表提交的序号
    std::vector<std::uint64_t> m_list_seq;

    // 帧账本
    std::uint32_t m_slot_count = 0;
    std::uint32_t m_query_count = 0;
    const char* slot_label_[k_max_slots] = {};
    std::uint8_t slot_state_[k_max_slots] = {};
    std::vector<std::uint64_t> m_timestamps;

    // 绑定状态
    mutable std::atomic<int> m_status{status_unbound};
    bool m_bound = false;
};

} // namespace directx12
} // namespace rhi

#endif // DSWY_PERF_TIMELINE

/**
 * @file thread_pool.cpp
 * @brief 线程池实现
 *
 * 提供线程池功能：
 * - 核心线程和临时线程管理
 * - 任务队列调度
 * - 线程动态扩展
 * - 优雅关闭
 * - 计算位图（物理核优先序）与核心线程亲和性绑定（T2）
 */

// Windows API 必须在其它头之前引入，保证 NOMINMAX 先生效
//（message/print.hpp 间接包含 windows.h，min/max 宏会破坏标准库算法）。
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "runtime/thread_pool.hpp"
#include "runtime/device/cpu_topology.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace runtime
{
    namespace
    {
        // 池任务上下文标志（线程级）：worker_loop 执行任务期间置位。
        // 经 in_pool_task() 函数访问——动态库构建下函数体与 TLS 同处本模块，
        // 调用方（其他模块）经导出函数读取，避免 thread_local 变量跨 DLL 双拷贝。
        thread_local bool t_in_pool_task = false;

        // 读取环境变量并归一化（去首尾空白 + 转小写）；未设置返回空串。
        std::string normalized_env(const char *name)
        {
            const char *raw = std::getenv(name);
            if (raw == nullptr)
                return {};

            std::string value(raw);
            const auto not_space = [](unsigned char ch)
            { return std::isspace(ch) == 0; };
            value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
            value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char ch)
                           { return static_cast<char>(std::tolower(ch)); });
            return value;
        }

        // 每任务执行日志开关的取值解析：MYLIB_THREAD_POOL_LOG 为 "1" 或 "true" 时开启，
        // 未设置/其它值一律关闭。
        // 旧版 worker 每执行一个任务打印一条日志，是吞吐基准最大的单线程噪声源；
        // 默认关闭后由 init() 读一次环境变量缓存，worker 热路径不再查环境。
        bool read_task_log_env()
        {
            const std::string value = normalized_env("MYLIB_THREAD_POOL_LOG");
            return value == "1" || value == "true";
        }

        // 跨组全局 LP 键：Windows 处理器组恒 64 LP（与 runtime::device::cpu_topology 同口径）
        constexpr std::uint32_t k_lp_per_group = 64;

        // 物理核索引重编号时的「未映射」哨兵
        constexpr std::uint32_t k_invalid_core = 0xFFFFFFFFu;

        std::uint32_t global_lp(std::uint16_t group, std::uint32_t lp_in_group)
        {
            return static_cast<std::uint32_t>(group) * k_lp_per_group + lp_in_group;
        }
    }

    /**
     * @brief 无参 init() 的默认核心线程数 = 单源逻辑线程数
     *
     * 定义放在 .cpp：默认参数在调用点求值，但依赖只落在本模块，不把
     * runtime/device 头文件带回 thread_pool.hpp。
     */
    std::uint32_t default_core_threads()
    {
        return runtime::device::logical_thread_count();
    }

    bool in_pool_task()
    {
        return t_in_pool_task;
    }

    /**
     * @brief 获取线程池单例实例
     * @return 线程池引用
     */
    thread_pool &thread_pool::get_instance()
    {
        static thread_pool instance;
        return instance;
    }

    /**
     * @brief 默认构造函数
     */
    thread_pool::thread_pool()
        : initialized_(false), allow_expand_(false), core_threads_(0), max_threads_(0), stop_(false)
    {
    }

    /**
     * @brief 构建计算位图并判定本次 init 是否启用亲和性
     *
     * 产出：
     *  - lp_order：物理核优先序（核按最小 LP 升序——query_topology 已排好；
     *    第 r 轮取每个核的第 r 个 LP，16C32T 即 0,2,...,30,1,3,...,31），
     *    截断到本次 init 的核心线程数（核心线程 i 绑定 lp_order[i]）；
     *  - lp_class：按全局键（group*64+lp）升序的每个 LP 的类别，1=大核/可用、
     *    0=小核；异构机整张位图退化，故本期均质机恒为 1；
     *  - affinity_enabled_：仅当 enable_affinity && 拓扑 valid && !heterogeneous
     *    且位图非空时为 true。
     *
     * 退化条件（任一命中即走改造前的共享队列路径，lp_order/lp_class 清空）：
     *  enable_affinity==false、拓扑查询失败、heterogeneous==true、
     *  测试注入 MYLIB_POOL_FORCE_TOPOLOGY=invalid|heterogeneous；
     *  另在 init() 里做二次判定：任一核心线程绑定持久失败（重试 3 次仍失败）
     *  或 2s 启动屏障内汇报不全 → 整机回退（affinity_enabled_=false、位图清零）。
     */
    void thread_pool::build_compute_bitmap(bool enable_affinity)
    {
        bitmap_ = compute_bitmap{};
        lp_physical_core_.clear();
        affinity_enabled_ = false;

        if (!enable_affinity)
        {
            print(MES::_log, "<Thread_pool> enable_affinity=false：不启用亲和性，计算位图不可用");
            return;
        }

        // 受控测试注入（不伪造硬件即可真实走一遍退化分支）：
        //   MYLIB_POOL_FORCE_TOPOLOGY=invalid       → 模拟拓扑查询失败
        //   MYLIB_POOL_FORCE_TOPOLOGY=heterogeneous → 模拟异构核心（大小核）
        const std::string forced = normalized_env("MYLIB_POOL_FORCE_TOPOLOGY");
        if (forced == "invalid" || forced == "heterogeneous")
        {
            print(MES::_war, "<Thread_pool> 测试注入 MYLIB_POOL_FORCE_TOPOLOGY=" + forced +
                                 "：按退化路径运行（不绑定亲和性）");
            return;
        }

        const runtime::device::cpu_topology topo = runtime::device::query_topology();
        if (!topo.valid)
        {
            print(MES::_war, "<Thread_pool> CPU 拓扑查询失败（valid=false）：不绑定亲和性，走共享队列路径");
            return;
        }
        if (topo.heterogeneous)
        {
            print(MES::_war, "<Thread_pool> 检测到异构核心（EfficiencyClass 种类>1）：整机不绑定亲和性");
            return;
        }
        if (topo.cores.empty())
        {
            return;
        }

        // ---- lp_order：物理核优先序 ----
        std::size_t max_lps = 0;
        for (const auto &core : topo.cores)
        {
            if (core.lps.size() > max_lps)
                max_lps = core.lps.size();
        }
        std::vector<compute_bitmap_entry> order;
        order.reserve(topo.logical_threads);
        // 与 lp_order 平行的物理核索引：定向投递需要知道「worker i 属于哪个物理核」
        //（16C32T 下 i 与 i+16 同核；不能假设核在 lp_order 里连续，只能记录）。
        std::vector<std::uint32_t> order_core;
        order_core.reserve(topo.logical_threads);
        for (std::size_t round = 0; round < max_lps; ++round)
        {
            for (std::size_t core_index = 0; core_index < topo.cores.size(); ++core_index)
            {
                const auto &core = topo.cores[core_index];
                if (round < core.lps.size())
                {
                    compute_bitmap_entry entry;
                    entry.group = core.group;
                    entry.lp = core.lps[round];
                    order.push_back(entry);
                    order_core.push_back(static_cast<std::uint32_t>(core_index));
                }
            }
        }
        // 核心线程数可能小于 LP 总数（如 init(4)），只保留能被绑定的前缀
        if (order.size() > core_threads_)
        {
            order.resize(core_threads_);
            order_core.resize(core_threads_);
        }
        if (order.empty())
        {
            return;
        }

        // ---- lp_class：按全局键升序的每 LP 类别 ----
        // 异构机已在上方退化，能走到这里的一定是均质机 → 每个 LP 都是 1（大核/可用）。
        std::vector<std::pair<std::uint32_t, std::uint8_t>> class_by_key;
        class_by_key.reserve(topo.logical_threads);
        for (const auto &core : topo.cores)
        {
            for (std::uint32_t lp : core.lps)
            {
                class_by_key.emplace_back(global_lp(core.group, lp), std::uint8_t{1});
            }
        }
        std::sort(class_by_key.begin(), class_by_key.end(),
                  [](const auto &lhs, const auto &rhs)
                  { return lhs.first < rhs.first; });

        bitmap_.valid = true;
        bitmap_.heterogeneous = false;
        bitmap_.logical_threads = topo.logical_threads;
        bitmap_.physical_cores = topo.physical_cores;
        bitmap_.lp_class.reserve(class_by_key.size());
        for (const auto &item : class_by_key)
        {
            bitmap_.lp_class.push_back(item.second);
        }
        bitmap_.lp_order = std::move(order);
        lp_physical_core_ = std::move(order_core);
        affinity_enabled_ = true;

        print(MES::_log, "<Thread_pool> 计算位图就绪：逻辑线程 " + std::to_string(bitmap_.logical_threads) +
                             "，物理核 " + std::to_string(bitmap_.physical_cores) +
                             "，可绑定核心线程 " + std::to_string(bitmap_.lp_order.size()));
    }

    /**
     * @brief 构建位图分层定向投递状态（槽 / 每物理核负载计数 / worker→物理核 CSR）
     *
     * 只在 affinity 真正启用且位图非空时建立；否则保持空状态（提交端直接走共享队列）。
     * 代价全在一次 init：K 个核的计数、W 个 worker 的槽与私有锁、CSR 重排。
     */
    void thread_pool::build_dispatch_state()
    {
        reset_dispatch_state();
        if (!affinity_enabled_ || bitmap_.lp_order.empty() ||
            lp_physical_core_.size() != bitmap_.lp_order.size())
            return;

        const std::size_t worker_count = bitmap_.lp_order.size();

        // 物理核索引压缩：topo 的 core 下标（lp_physical_core_）按首次出现重编号为 [0, K)，
        // 例如 init(4) 只取到 4 个核的首 LP，压缩后仍是 4 个核。
        std::uint32_t max_core = 0;
        for (const std::uint32_t core : lp_physical_core_)
            max_core = std::max(max_core, core);
        std::vector<std::uint32_t> remap(static_cast<std::size_t>(max_core) + 1, k_invalid_core);
        std::vector<std::uint32_t> worker_core(worker_count, 0u);
        std::uint32_t core_count = 0;
        for (std::size_t worker = 0; worker < worker_count; ++worker)
        {
            std::uint32_t &mapped = remap[lp_physical_core_[worker]];
            if (mapped == k_invalid_core)
                mapped = core_count++;
            worker_core[worker] = mapped;
        }
        if (core_count == 0)
            return;

        dispatch_cores_ = std::make_unique<dispatch_core_state[]>(core_count);
        for (std::uint32_t core = 0; core < core_count; ++core)
            dispatch_cores_[core].load.store(0, std::memory_order_relaxed);
        dispatch_workers_ = std::make_unique<dispatch_worker_state[]>(worker_count);
        for (std::size_t worker = 0; worker < worker_count; ++worker)
        {
            dispatch_workers_[worker].state.store(0, std::memory_order_relaxed);
            dispatch_workers_[worker].overflow_busy.store(false, std::memory_order_relaxed);
        }
        worker_physical_core_ = std::move(worker_core);

        // CSR：每核的 worker 列表（worker 升序），供 tier 扫描按核遍历候选
        core_worker_offsets_.assign(static_cast<std::size_t>(core_count) + 1, 0u);
        for (const std::uint32_t core : worker_physical_core_)
            ++core_worker_offsets_[static_cast<std::size_t>(core) + 1];
        for (std::size_t core = 0; core < core_count; ++core)
            core_worker_offsets_[core + 1] += core_worker_offsets_[core];
        core_worker_indices_.resize(worker_count);
        std::vector<std::uint32_t> fill(core_worker_offsets_.begin(), core_worker_offsets_.end() - 1);
        for (std::size_t worker = 0; worker < worker_count; ++worker)
        {
            const std::uint32_t core = worker_physical_core_[worker];
            core_worker_indices_[fill[core]++] = static_cast<std::uint32_t>(worker);
        }

        directed_worker_count_ = worker_count;
        dispatch_core_count_ = core_count;
        dispatch_cursor_.store(0, std::memory_order_relaxed);
        overflow_pending_.store(0, std::memory_order_relaxed);
    }

    /**
     * @brief affinity 模式的提交总入口（T3 B1 修复）
     *
     * 顺序固定为：dispatch_active_ 登记（seq_cst）→ 查 stop_ → 定向投递 → 失败落
     * 溢出 FIFO。三项都在 in-flight 守卫内：shut_down 的
     * 「等 dispatch_active_ 归零 → 扫槽/清队列 → 释放槽数组」因此能真正覆盖提交体
     * （否则提交方可能在扫槽之后把节点落进槽、或在数组释放后访问它 → 泄漏/UAF）。
     *
     * stop_ 已置位（关闭中）时任务不保证执行：直接丢弃并计入 stats().dropped，
     * 不再入队（否则任务会串到下一次 init 的线程上执行）。
     *
     * P1 兜底：header 里的 initialized_ 检查与进入本函数之间只有 2~3 条指令，
     * 若提交线程正好在此被抢占、直到 shut_down 走完才恢复，就必须在这里再查一次
     * initialized_——池已关闭时按「未初始化」抛异常（与 header 语义一致），绝不入队、
     * 绝不扩容（否则会在已关闭的池上 push_back temp_workers_ 并留下 joinable 线程）。
     */
    void thread_pool::submit_affinity(std::function<void()> &task)
    {
        dispatch_active_.fetch_add(1, std::memory_order_seq_cst);
        struct active_guard
        {
            std::atomic<std::size_t> &value;
            ~active_guard() { value.fetch_sub(1, std::memory_order_seq_cst); }
        } guard{dispatch_active_};

        // P1 兜底：见上。放在守卫内，抛出时 RAII 会正确归还 dispatch_active_。
        if (!initialized_.load(std::memory_order_acquire))
        {
            print(MES::_err, "<Thread_pool> 线程池尚未初始化，任务无法提交");
            throw std::runtime_error("Thread pool not initialized. Call init() first.");
        }

        // 关闭中：丢弃并计数。seq_cst 与 dispatch_active_ 的登记配对，保证
        // 「看到 stop_==false 的提交」先于 shut_down 的归零判定完成。
        if (stop_.load(std::memory_order_seq_cst))
        {
            dropped_tasks_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (!try_directed_dispatch(task))
            enqueue_overflow(task);
    }

    /**
     * @brief 尝试位图分层定向投递
     *
     * 三层候选（每层内按全局 round-robin 起点扫一圈，命中一次即返回）：
     *   ① 目标物理核 core_load==0 且该核有空闲 worker（槽空且未在跑）——物理核优先；
     *   ② 目标物理核 core_load==1 且该核另一 worker 空闲——填 SMT 兄弟；
     *   ③ 全部失败返回 false（调用方落共享溢出 FIFO）。
     *
     * 不做循环等待、不 sleep，也不因失败抛异常/拒绝任务。尝试开销上限：两层各扫
     * 一遍核心列表（每核只在该层 core_load 匹配时才看它的 worker），因此 CAS 尝试
     * 次数 ≤ 2×核心线程数（正常 2 LP/核时 ≤ 2W，W=核心线程数），不是「每个 worker
     * 只试一次」——两层各可能覆盖到同一 worker。round-robin 起点由 dispatch_cursor_
     * 递推，避免总压 0 号核。
     *
     * 计数顺序：先 core_load.fetch_add(1) 再 CAS——CAS 失败立即回滚。
     * 之所以不能「CAS 成功后再 fetch_add」：worker 可能在 add 之前就执行完并
     * fetch_sub，导致计数下溢（用 uint32 会回绕到极大值，彻底破坏分层判据）。
     * 注意并发提交下「先 add 后 CAS」有极短窗口：核的 load 已 +1 但任务尚未落槽，
     * 别的提交方可能把该核看成 load==1（tier1 让位给 tier2）——只影响候选选择，
     * 不影响正确性；「前 N_phys 个任务互异物理核」的严格序列只对单提交线程成立。
     */
    bool thread_pool::try_directed_dispatch(std::function<void()> &task)
    {
        if (!affinity_enabled_ || dispatch_core_count_ == 0 || directed_worker_count_ == 0 ||
            !dispatch_workers_ || !dispatch_cores_)
            return false;
        // 防御：正常路径由 submit_affinity 在守卫内先查 stop_；这里再查一次，
        // 任何提前返回都不碰槽（in-flight 守卫在 submit_affinity 里）。
        if (stop_.load(std::memory_order_seq_cst))
            return false;

        const std::uint32_t core_count = static_cast<std::uint32_t>(dispatch_core_count_);
        const std::uint32_t start = static_cast<std::uint32_t>(
            dispatch_cursor_.fetch_add(1, std::memory_order_relaxed) % core_count);

        for (std::uint32_t tier = 0; tier < 2; ++tier)
        {
            const std::uint32_t want_load = tier; // tier0 → 0（物理核空闲）；tier1 → 1（SMT 兄弟）
            for (std::uint32_t offset = 0; offset < core_count; ++offset)
            {
                const std::uint32_t core = (start + offset) % core_count;
                if (dispatch_cores_[core].load.load(std::memory_order_acquire) != want_load)
                    continue;
                const std::uint32_t begin = core_worker_offsets_[core];
                const std::uint32_t end = core_worker_offsets_[static_cast<std::size_t>(core) + 1];
                for (std::uint32_t index = begin; index < end; ++index)
                {
                    const std::uint32_t worker = core_worker_indices_[index];
                    dispatch_worker_state &state = dispatch_workers_[worker];
                    // 只有 state==0（空闲：槽空且未在跑）的 worker 才是候选；
                    // 1（忙碌）与 >1（槽里有任务）都跳过。
                    if (state.state.load(std::memory_order_acquire) != 0)
                        continue;

                    // 每个候选新建节点（不在候选间复用）：CAS 失败后把任务搬回本地，
                    // 节点随作用域销毁——绝不能让「已搬空任务的节点」再被 CAS 进槽，
                    // 否则 worker 取到空 std::function，任务会被静默吞掉。
                    auto node = std::make_unique<dispatch_slot_node>();
                    node->task = std::move(task);
                    dispatch_cores_[core].load.fetch_add(1, std::memory_order_acq_rel);
                    std::uintptr_t expected = 0;
                    if (state.state.compare_exchange_strong(expected,
                                                            reinterpret_cast<std::uintptr_t>(node.get()),
                                                            std::memory_order_acq_rel,
                                                            std::memory_order_acquire))
                    {
                        node.release();
                        // 持目标 worker 的锁 notify：worker 正在「检查谓词 → 进入等待」
                        // 的窗口里也不会丢唤醒。
                        {
                            std::lock_guard<std::mutex> lock(state.mutex);
                            state.cv.notify_one();
                        }
                        if (tier == 0)
                            tier1_hits_.fetch_add(1, std::memory_order_relaxed);
                        else
                            tier2_hits_.fetch_add(1, std::memory_order_relaxed);
                        return true;
                    }
                    // CAS 失败：计数回滚，把任务搬回本地继续尝试下一个候选
                    dispatch_cores_[core].load.fetch_sub(1, std::memory_order_acq_rel);
                    task = std::move(node->task);
                }
            }
        }
        return false;
    }

    /**
     * @brief 落共享溢出 FIFO（沿用既有 mutex_ 量级），并按「无空闲核心线程」扩容
     *
     * 溢出是 affinity 模式的三层失败出口：任务不丢、不阻塞，由核心线程在
     * 「先取自己槽、再取溢出」的循环里消化；临时线程只吃溢出。
     *
     * 关闭中（stop_ 已置位）不再入队：任务已被接受但不保证执行，丢弃并计入
     * stats().dropped（否则会串到下一次 init 的线程上执行）。
     */
    void thread_pool::enqueue_overflow(std::function<void()> &task)
    {
        if (stop_.load(std::memory_order_acquire))
        {
            dropped_tasks_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        bool first_pending = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            tasks_.emplace(std::move(task));
            first_pending = overflow_pending_.fetch_add(1, std::memory_order_acq_rel) == 0;
        }
        overflow_hits_.fetch_add(1, std::memory_order_relaxed);
        // 临时线程 / 未参与分层的线程在全局 cv_ 上等
        cv_.notify_one();
        // 参与分层的核心线程在各自 cv 上等：只在「溢出队列 0→1」时逐个唤醒，
        // 避免每条任务都做 O(T) 次 notify（任务持续留在溢出队列时 worker 完成
        // 当前任务后会先查溢出，无需再唤醒）。
        if (first_pending)
            notify_directed_waiters();
        if (allow_expand_ && !has_idle_core_thread())
            try_expand_temp_thread();
    }

    /**
     * @brief 是否还有空闲核心线程（用于扩容判据：无空闲核心线程才扩临时线程）
     *
     * affinity 模式：state==0（定向槽空且未在执行定向任务）**且 !overflow_busy**
     * （没有在吃溢出任务）才算空闲；提交方 tier 选择只看 state（吃溢出任务的 worker
     * 仍可被投递一个定向任务，任务在其槽里等待）。
     * 共享队列旧路径：沿用 idle_core_count_。
     */
    bool thread_pool::has_idle_core_thread() const
    {
        if (!affinity_enabled_ || directed_worker_count_ == 0 || !dispatch_workers_)
            return idle_core_count_.load(std::memory_order_relaxed) > 0;
        for (std::size_t worker = 0; worker < directed_worker_count_; ++worker)
        {
            const dispatch_worker_state &state = dispatch_workers_[worker];
            if (state.state.load(std::memory_order_acquire) == 0 &&
                !state.overflow_busy.load(std::memory_order_acquire))
                return true;
        }
        // 理论上不会出现「参与分层的 worker 少于核心线程」，保守起见仍检查旧路径的标志位
        for (std::size_t worker = directed_worker_count_; worker < core_threads_; ++worker)
        {
            if (core_thread_busy_ && !core_thread_busy_[worker].load(std::memory_order_relaxed))
                return true;
        }
        return false;
    }

    /**
     * @brief 扩容一个临时线程（只吃溢出 FIFO、不绑核、空闲自杀）
     *
     * 关闭中（stop_ 已置位）直接返回：绝不创建线程、也不 push_back 到 temp_workers_，
     * 否则会与 shut_down 的 temp_workers_ 清理/join 竞态（T3 B1）。
     * 注意：任务已入队，此后不得向外抛异常——线程创建失败只 warn 并回滚计数。
     */
    void thread_pool::try_expand_temp_thread()
    {
        if (stop_.load(std::memory_order_acquire))
            return;
        try
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_.load(std::memory_order_acquire))
                return;
            if (tasks_.empty())
                return;
            if (core_threads_ + temp_thread_count_.load(std::memory_order_relaxed) >= max_threads_)
                return;
            print(MES::_log, "<Thread_pool> 无空闲核心线程，创建临时线程");
            temp_thread_count_.fetch_add(1, std::memory_order_relaxed);
            active_thread_count_.fetch_add(1, std::memory_order_acq_rel);
            try
            {
                std::thread temp_thread([this]()
                                        {
                    this->worker_loop(false, 0);
                    --temp_thread_count_; });
                temp_workers_.push_back(std::move(temp_thread));
            }
            catch (...)
            {
                --temp_thread_count_;
                --active_thread_count_;
                throw;
            }
        }
        catch (...)
        {
            print(MES::_war, "<Thread_pool> 临时线程扩容失败，任务交由现有线程处理");
        }
    }

    /**
     * @brief 唤醒所有等待定向投递的核心线程（溢出 0→1 时）
     *
     * 必须逐线程持锁 notify：worker 在「谓词为假 → 进入 wait」之间若错过通知，
     * 就会带着非空溢出队列永远睡下去。
     */
    void thread_pool::notify_directed_waiters()
    {
        for (std::size_t worker = 0; worker < directed_worker_count_ && dispatch_workers_; ++worker)
        {
            dispatch_worker_state &state = dispatch_workers_[worker];
            std::lock_guard<std::mutex> lock(state.mutex);
            state.cv.notify_all();
        }
    }

    /**
     * @brief 清空定向投递状态
     *
     * 不负责回收槽里残留的任务（调用方 shut_down 先扫槽计数再 reset）。
     */
    void thread_pool::reset_dispatch_state()
    {
        dispatch_workers_.reset();
        dispatch_cores_.reset();
        worker_physical_core_.clear();
        core_worker_offsets_.clear();
        core_worker_indices_.clear();
        directed_worker_count_ = 0;
        dispatch_core_count_ = 0;
        dispatch_cursor_.store(0, std::memory_order_relaxed);
        overflow_pending_.store(0, std::memory_order_relaxed);
        // 注意：不要在这里 store(0) dispatch_active_ —— 它是「在飞提交」计数，
        // 由 submit_affinity 的 RAII 守卫配对加减；若关闭清理时还有新提交在飞
        // （stop_ 已置位、它们会很快归还），清零会让随后的 -- 下溢成极大值。
    }

    /**
     * @brief 初始化线程池
     * @param core_threads 核心线程数（默认 = 单源逻辑线程数；超过上限时夹紧并 warn）
     * @param allow_expand 是否允许动态扩展
     * @param max_threads 最大线程数（0 表示按「夹紧后的核心线程数」自动计算：
     *                    allow_expand ? core*2 : core；显式值不夹紧）
     * @param enable_affinity 是否允许核心线程绑定 lp_order（默认 true）
     *
     * 核心线程会一直运行，临时线程在空闲时会自动退出；临时线程一律不绑核
     */
    void thread_pool::init(size_t core_threads, bool allow_expand, size_t max_threads, bool enable_affinity)
    {
        if (initialized_.load(std::memory_order_acquire))
        {
            throw std::runtime_error("Thread pool already initialized");
        }

        // 主核心上限与无参 init 的默认值同源：单源逻辑线程数（runtime::device）。
        const std::uint32_t logical_limit = runtime::device::logical_thread_count();

        allow_expand_ = allow_expand;
        core_threads_ = core_threads;

        // 每任务执行日志开关：只在 init() 读取一次环境变量并缓存为成员。
        // 开关只管 worker 的每任务 print；初始化/启动/停机/异常日志不经过它
        //（不存在「关闭日志」的语义：日志模块本身始终可用）。
        // 默认关，避免每任务一次日志成为吞吐基准的主要噪声。
        task_log_.store(read_task_log_env(), std::memory_order_relaxed);

        // 确保至少有一个核心线程
        if (core_threads_ == 0)
            core_threads_ = 1;

        // 主核心上限：core_threads 超过逻辑线程数时夹紧到该值，只 warn 不抛异常。
        if (core_threads_ > static_cast<size_t>(logical_limit))
        {
            print(MES::_war, "<Thread_pool> 核心线程数 " + std::to_string(core_threads_) +
                                 " 超过逻辑线程数上限 " + std::to_string(logical_limit) +
                                 "，已夹紧为 " + std::to_string(logical_limit));
            core_threads_ = static_cast<size_t>(logical_limit);
        }

        // max_threads 按「夹紧后的核心线程数」推导：0 → allow_expand ? core*2 : core；
        // 显式值不夹紧，仅保证不小于核心线程数（与改造前一致的下限规则）。
        max_threads_ = (max_threads == 0) ? (allow_expand ? core_threads_ * 2 : core_threads_) : max_threads;
        if (max_threads_ < core_threads_)
            max_threads_ = core_threads_;
        // stop_ 只在 init 复位（P1 修复后 shut_down 不再把它置回 false）：
        // 关闭清理完成到下一次 init 之间，stop_ 保持 true，任何「过期的」提交线程
        // 重新调度到 submit_affinity 时都会读到 true → 丢弃计 dropped，绝不会入队或
        // 扩容临时线程（否则会在已关闭的池上 push_back 并留下 joinable 线程）。
        stop_.store(false, std::memory_order_release);

        // 计算位图 + 退化判定：必须在创建核心线程之前完成（线程 i 要拿 lp_order[i]）
        build_compute_bitmap(enable_affinity);

        // T3：构建位图分层定向投递状态（每核心线程的原子槽 + 每物理核负载计数 +
        // worker→物理核 CSR）。必须在创建核心线程之前完成——worker 通过启动期
        // 屏障后立即要读；整机回退时 affinity_enabled_=false，worker 自动走旧路径。
        build_dispatch_state();
        tier1_hits_.store(0, std::memory_order_relaxed);
        tier2_hits_.store(0, std::memory_order_relaxed);
        overflow_hits_.store(0, std::memory_order_relaxed);
        dropped_tasks_.store(0, std::memory_order_relaxed);

        // 初始化核心线程状态位图
        core_thread_busy_ = std::make_unique<std::atomic<bool>[]>(core_threads_);
        for (size_t i = 0; i < core_threads_; ++i)
        {
            core_thread_busy_[i] = false;
        }
        idle_core_count_ = core_threads_;
        active_thread_count_ = core_threads_; // 初始化活跃线程计数
        bind_done_.store(0, std::memory_order_relaxed);
        bind_failed_.store(0, std::memory_order_relaxed);
        bind_commit_ready_.store(false, std::memory_order_relaxed);
        bind_commit_keep_.store(false, std::memory_order_relaxed);

        // 创建核心线程：亲和性模式下核心线程 i 在线程内部绑定 lp_order[i]（失败重试 3 次）；
        // 临时线程不绑核（submit 扩容处 worker_loop(false, 0) 用默认参数，不绑）。
        for (size_t i = 0; i < core_threads_; ++i)
        {
            const bool bind = affinity_enabled_ && i < bitmap_.lp_order.size();
            const std::uint16_t bind_group = bind ? bitmap_.lp_order[i].group : std::uint16_t{0};
            const std::uint32_t bind_lp = bind ? bitmap_.lp_order[i].lp : 0u;
            core_workers_.emplace_back(&thread_pool::worker_loop, this, true, i, bind, bind_group, bind_lp);
        }

        // 启动期一次性屏障：等全部核心线程汇报绑定结果，再提交 keep/fallback 决定。
        // 规则（用户裁定）：任一核心线程「重试 3 次仍失败」→ 整机回退：
        //   affinity_enabled_=false、bitmap_ 整体清零（与 build 阶段退化同一口径：
        //   logical_threads/physical_cores 也归零）、已绑定成功的线程复位为该组全核掩码。
        // 有界等待（2 s）避免异常情况下 init 挂死；超时按「汇报不全 = 持久失败」处理。
        if (affinity_enabled_)
        {
            const std::size_t expected = bitmap_.lp_order.size();
            bool all_reported = false;
            {
                std::unique_lock<std::mutex> lock(bind_mutex_);
                all_reported = bind_cv_.wait_for(lock, std::chrono::milliseconds(2000), [this, expected]()
                                                 { return bind_done_.load(std::memory_order_acquire) >= expected; });
            }
            const std::size_t failed = bind_failed_.load(std::memory_order_acquire);
            const bool fallback = !all_reported || failed > 0;

            if (fallback)
            {
                // 先完成状态清理，再提交 commit：worker 被唤醒后读到的
                // affinity_enabled_ 一定是最终值（经 bind_mutex_ 的释放-获取同步）。
                print(MES::_war, "<Thread_pool> 核心线程亲和性绑定失败（持久失败 " + std::to_string(failed) +
                                     "/" + std::to_string(expected) +
                                     (all_reported ? "" : "，汇报超时") +
                                     "），整机回退：不绑定并复位为全核调度");
                bitmap_ = compute_bitmap{};
                affinity_enabled_ = false;
                // 注意（P5）：整机回退只清位图与亲和性开关，dispatch_workers_/
                // dispatch_cores_/CSR **保留不释放**。原因是此时 worker 正停在
                // 启动期 commit 屏障上、尚未读 affinity_enabled_；在这里释放数组
                // 会让它们读到空指针。worker 醒来后按 affinity_enabled_==false 走
                // 旧共享队列路径，这些数组不再被访问，统一在 shut_down 里
                // reset_dispatch_state() 释放。状态看似「位图无效但数组还在」，
                // 属预期的无害过渡态。
            }

            // 提交决定并唤醒等待中的核心线程（keep → 保留绑定；fallback → 线程自行复位全核掩码）
            {
                std::lock_guard<std::mutex> lock(bind_mutex_);
                bind_commit_keep_.store(!fallback, std::memory_order_relaxed);
                bind_commit_ready_.store(true, std::memory_order_relaxed);
            }
            bind_commit_cv_.notify_all();
        }

        initialized_.store(true, std::memory_order_release);

        // 打印初始化信息
        if (allow_expand_)
        {
            print(MES::_inf, "<Thread_pool> 线程池初始化成功，当前核心线程数" + std::to_string(core_workers_.size()) + "，最大线程数" + std::to_string(max_threads_) + (affinity_enabled_ ? "，亲和性已启用" : "，亲和性未启用"));
        }
        else
        {
            print(MES::_inf, "<Thread_pool> 线程池初始化成功，当前核心线程数" + std::to_string(core_workers_.size()) + (affinity_enabled_ ? "，亲和性已启用" : "，亲和性未启用"));
        }
    }

    /**
     * @brief 检查线程池是否已初始化
     * @return 已初始化返回 true
     */
    bool thread_pool::is_initialized() const
    {
        return initialized_.load(std::memory_order_acquire);
    }

    /**
     * @brief 关闭线程池
     *
     * 收敛顺序（T3 B1 修复后的固定顺序）：
     *   置 stop_ → 唤醒所有等待者（全局 cv_ + 每个定向 worker 的私有 cv）
     *   → 等 active_thread_count_ 归零（worker 退出前会先排空自己的槽与溢出 FIFO，
     *     并把该 worker 的槽状态归 0）
     *   → join → 等 in-flight 提交守卫（dispatch_active_）归零
     *   → 扫槽 + 溢出队列回收残留任务并计入 stats().dropped（必须在释放槽数组之前）
     *   → 释放线程/槽/位图/亲和性状态 → initialized_=false → affinity_enabled_=false
     *   → 最后才 stop_=false。
     *
     * stop_ 一直保持 true 直到清理全部完成：整段窗口内新提交都会在 submit_affinity
     * 里被 stop_ 挡下并计入 dropped（不保证执行），绝不会去触碰正在释放/已释放的
     * 槽数组；关闭返回后 initialized_=false，再提交会抛「尚未初始化」。
     */
    void thread_pool::shut_down()
    {
        if (!initialized_.load(std::memory_order_acquire))
        {
            return;
        }

        // 设置停止标志
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_.store(true, std::memory_order_release);
        }
        cv_.notify_all();
        // 参与分层的核心线程在各自私有 cv 上等：逐线程持锁 notify 防丢唤醒
        for (std::size_t worker = 0; worker < directed_worker_count_ && dispatch_workers_; ++worker)
        {
            dispatch_worker_state &state = dispatch_workers_[worker];
            std::lock_guard<std::mutex> lock(state.mutex);
            state.cv.notify_all();
        }

        // 等待所有线程完全退出（worker 在 stop_ 后仍会先排空自己的槽与溢出队列；
        // 使用条件变量确保同步）
        {
            std::unique_lock<std::mutex> lock(mutex_);
            exit_cv_.wait(lock, [this]()
                          { return active_thread_count_ == 0; });
        }

        // 所有线程已退出，现在可以安全地join
        for (auto &t : core_workers_)
        {
            if (t.joinable())
                t.join();
        }
        for (auto &t : temp_workers_)
        {
            if (t.joinable())
                t.join();
        }

        // 等所有在飞提交退出（submit_affinity 的守卫覆盖定向投递 + 溢出入队两段），
        // stop_ 仍为 true：此后再进来的提交会立刻在 submit_affinity 里被丢弃并计数，
        // 不会触碰下面的槽数组/队列。
        while (dispatch_active_.load(std::memory_order_seq_cst) != 0)
            std::this_thread::yield();

        // ---- 记账优先：扫槽 + 溢出队列的残留任务，全部计入 stats().dropped ----
        // 必须在释放 dispatch_workers_/dispatch_cores_（reset_dispatch_state）之前完成。
        for (std::size_t worker = 0; worker < directed_worker_count_ && dispatch_workers_; ++worker)
        {
            const std::uintptr_t raw =
                dispatch_workers_[worker].state.exchange(0, std::memory_order_acq_rel);
            if (raw > 1) // >1 = 槽里有节点；0/1 = 空闲/忙碌且无节点
            {
                delete reinterpret_cast<dispatch_slot_node *>(raw);
                dropped_tasks_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            while (!tasks_.empty())
            {
                tasks_.pop();
                dropped_tasks_.fetch_add(1, std::memory_order_relaxed);
            }
            overflow_pending_.store(0, std::memory_order_relaxed);
        }

        // 回收线程资源（join 已完成；关闭期 stop_ 仍为 true，try_expand_temp_thread
        // 会直接返回，不会有新的 push_back 与这里的 clear 竞态）。
        core_workers_.clear();
        temp_workers_.clear();

        // 重置线程状态位图
        core_thread_busy_.reset();
        idle_core_count_ = 0;
        busy_threads_ = 0;
        temp_thread_count_ = 0;
        active_thread_count_ = 0;

        // 重置计算位图 / 定向投递状态（释放槽/核计数数组）
        bitmap_ = compute_bitmap{};
        lp_physical_core_.clear();
        reset_dispatch_state();
        bind_done_.store(0, std::memory_order_relaxed);
        bind_failed_.store(0, std::memory_order_relaxed);
        bind_commit_ready_.store(false, std::memory_order_relaxed);
        bind_commit_keep_.store(false, std::memory_order_relaxed);

        // 关闭完成的顺序（B1 修复）：先撤 initialized_（新提交改抛「未初始化」），
        // 再撤 affinity_enabled_。stop_ 保持 true 不在这里复位（P1 修复）：它只在
        // 下一次 init 里复位；这样「在 header 检查 initialized_ 之后、进入
        // submit_affinity 之前被抢占、直到关闭走完」的提交线程恢复后会读到
        // stop_==true，在 submit_affinity 里被丢弃计 dropped，绝不会在已关闭的池上
        // 入队 tasks_ 或扩容临时线程（留下 joinable 线程 → 单例析构 std::terminate）。
        initialized_.store(false, std::memory_order_release);
        affinity_enabled_.store(false, std::memory_order_release);
    }

    /**
     * @brief 析构函数：自动关闭线程池
     *
     * 析构期间禁止打印日志：日志模块同为静态对象，退出期其析构顺序
     * 早于本单例时，worker 线程再调 print 会访问已析构对象（0xC0000005）。
     */
    thread_pool::~thread_pool()
    {
        suppress_log_.store(true, std::memory_order_release);
        if (initialized_.load(std::memory_order_acquire))
        {
            shut_down();
        }
    }

    /**
     * @brief 在当前线程内绑定到单个逻辑处理器（单次尝试，重试由 worker_loop 负责）
     * @param group 处理器组号
     * @param lp 组内逻辑处理器下标
     * @param thread_index 核心线程索引（仅测试注入按索引选择失败目标时使用）
     * @return 绑定成功 true；失败（或非 Windows 未实现）false，调用方按重试策略处理
     *
     * Windows：SetThreadGroupAffinity(GetCurrentThread(), GROUP_AFFINITY{Group, 1<<lp})。
     * 非 Windows：本期不实现（拓扑 valid==false 时不会走到这里），留 TODO。
     */
    bool thread_pool::bind_current_thread(std::uint16_t group, std::uint32_t lp, size_t thread_index)
    {
        // 受控测试注入：MYLIB_POOL_FORCE_BIND_FAIL
        //   all / 1（兼容旧写法）→ 所有核心线程的每次尝试都失败（覆盖「全部持久失败」）
        //   first               → 仅 1 号核心线程的每次尝试都失败（覆盖「单线程持久失败 → 整机回退」）
        const std::string forced = normalized_env("MYLIB_POOL_FORCE_BIND_FAIL");
        if (forced == "all" || forced == "1" || (forced == "first" && thread_index == 1))
        {
            return false;
        }

#if defined(_WIN32)
        if (lp >= k_lp_per_group)
        {
            return false;
        }
        GROUP_AFFINITY affinity{};
        affinity.Group = static_cast<WORD>(group);
        affinity.Mask = static_cast<KAFFINITY>(1) << lp;
        if (SetThreadGroupAffinity(GetCurrentThread(), &affinity, nullptr) != FALSE)
        {
            return true;
        }
        const DWORD error = GetLastError();
        if (!suppress_log_.load(std::memory_order_acquire))
        {
            print(MES::_war, "<Thread_pool> 核心线程绑定 (group=" + std::to_string(group) +
                                 ", lp=" + std::to_string(lp) + ") 失败，错误码 " +
                                 std::to_string(static_cast<unsigned long>(error)) +
                                 "；本次尝试失败（worker 会重试，重试仍失败即整机回退）");
        }
        return false;
#else
        // TODO(Linux/macOS)：sched_setaffinity / pthread_setaffinity_np 绑定单个 LP。
        // 本期非 Windows 不实现亲和性（cpu_topology::valid==false，正常不会走到这里）。
        (void)group;
        (void)lp;
        (void)thread_index;
        return false;
#endif
    }

    /**
     * @brief 把当前线程的亲和性复位为该处理器组的全部 LP（整机回退用）
     * @param group 处理器组号
     * @return 复位成功 true；失败 / 非 Windows 返回 false
     *
     * 掩码取该组 LP 数：GetActiveProcessorCount(group) 个 1（组内 LP 数 ≤ 64）。
     */
    bool thread_pool::reset_current_thread_affinity(std::uint16_t group)
    {
#if defined(_WIN32)
        const DWORD lp_count = GetActiveProcessorCount(static_cast<WORD>(group));
        GROUP_AFFINITY affinity{};
        affinity.Group = static_cast<WORD>(group);
        if (lp_count == 0 || lp_count >= k_lp_per_group)
        {
            affinity.Mask = ~static_cast<KAFFINITY>(0);
        }
        else
        {
            affinity.Mask = (static_cast<KAFFINITY>(1) << lp_count) - 1;
        }
        if (SetThreadGroupAffinity(GetCurrentThread(), &affinity, nullptr) != FALSE)
        {
            return true;
        }
        const DWORD error = GetLastError();
        if (!suppress_log_.load(std::memory_order_acquire))
        {
            print(MES::_war, "<Thread_pool> 核心线程复位全核掩码 (group=" + std::to_string(group) +
                                 ") 失败，错误码 " +
                                 std::to_string(static_cast<unsigned long>(error)) + "；保持当前绑定继续运行");
        }
        return false;
#else
        (void)group;
        return false;
#endif
    }

    /**
     * @brief 工作线程主循环
     * @param is_core 是否为核心线程
     * @param thread_index 线程索引（仅核心线程使用）
     * @param bind_affinity 是否在线程内部绑定亲和性（仅核心线程、仅 affinity 模式）
     * @param bind_group 绑定的处理器组号
     * @param bind_lp 绑定的组内逻辑处理器下标
     *
     * 核心线程：一直运行直到线程池关闭；亲和性模式下先在自己线程内绑定 lp_order[thread_index]
     *（失败最多重试 3 次，重试仍失败即持久失败，由 init 决定整机回退并复位全核掩码）。
     * 临时线程：空闲时自动退出，一律不绑核
     */
    void thread_pool::worker_loop(bool is_core, size_t thread_index,
                                  bool bind_affinity, std::uint16_t bind_group, std::uint32_t bind_lp)
    {
        // 亲和性绑定必须在线程内部做（SetThreadGroupAffinity 只影响当前线程）。
        // 单个线程绑定失败最多重试 3 次（立即重试，间隔 yield）；3 次都失败 → 持久失败。
        // 结果汇报给 init()：任一持久失败 → 整机回退（复位全核 + 位图清空）。
        if (is_core && bind_affinity)
        {
            bool bound = false;
            for (int attempt = 1; attempt <= 3 && !bound; ++attempt)
            {
                bound = bind_current_thread(bind_group, bind_lp, thread_index);
                if (!bound && attempt < 3)
                {
                    std::this_thread::yield();
                }
            }
            if (!bound)
            {
                bind_failed_.fetch_add(1, std::memory_order_relaxed);
                if (!suppress_log_.load(std::memory_order_acquire))
                {
                    print(MES::_war, "<Thread_pool> 核心线程" + std::to_string(thread_index) +
                                         " 亲和性绑定失败（已重试 3 次），等待整机回退判定");
                }
            }
            {
                std::lock_guard<std::mutex> lock(bind_mutex_);
                bind_done_.fetch_add(1, std::memory_order_relaxed);
            }
            bind_cv_.notify_one();

            // 启动期一次性屏障：等 init 提交 keep/fallback，再进主循环（不进热路径）。
            // 有界等待（2 s）防 init 异常时不挂死；超时按「整机回退」处理——
            // bind_commit_keep_ 默认 false（复位全核），与 init 侧「汇报不全 = 持久失败」
            // 得到同一结论，避免两侧对超时的判定不一致。
            {
                std::unique_lock<std::mutex> lock(bind_mutex_);
                bind_commit_cv_.wait_for(lock, std::chrono::milliseconds(2000), [this]()
                                         { return bind_commit_ready_.load(std::memory_order_acquire); });
            }
            if (bound && !bind_commit_keep_.load(std::memory_order_acquire))
            {
                // 整机回退：把本线程已绑定的单 LP 复位为该处理器组的全部 LP
                (void)reset_current_thread_affinity(bind_group);
            }
        }

        // 析构期（suppress_log_ 置位）不打印：防日志模块静态析构竞态
        if (!suppress_log_.load(std::memory_order_acquire))
        {
            if (is_core)
            {
                print(MES::_log, "<Thread_pool> 核心线程" + std::to_string(thread_index) + "启动");
            }
            else
            {
                print(MES::_log, "<Thread_pool> 临时线程启动");
            }
        }

        // 定向投递模式：仅核心线程、亲和性真正启用（未被整机回退）、且该线程在位图里。
        // 临时线程 / 退化模式一律走改造前的共享队列路径（语义不变）。
        const bool directed = is_core && affinity_enabled_ && dispatch_workers_ &&
                              thread_index < directed_worker_count_;
        dispatch_worker_state *state = directed ? &dispatch_workers_[thread_index] : nullptr;
        const std::uint32_t directed_core = directed ? worker_physical_core_[thread_index] : 0u;

        while (true)
        {
            std::function<void()> task;
            bool from_slot = false;

            if (directed)
            {
                // 三态原子自取（>1=槽里有节点；0=空闲；1=忙碌）：
                //   · 有节点：CAS(node → 1) 一次完成「取走 + 标记忙碌」，不存在
                //     「已取走但还没标记忙碌」的窗口（否则同一 worker 会被投递第二个任务）；
                //   · 空闲：先 CAS(0 → 1) 认领忙碌，再取溢出 FIFO——避免在
                //     「检查槽为空 → 取溢出」之间被投递，变成手里一个 + 槽里一个。
                const std::uintptr_t raw = state->state.load(std::memory_order_acquire);
                if (raw > 1)
                {
                    std::uintptr_t expected = raw;
                    if (!state->state.compare_exchange_strong(expected, 1,
                                                              std::memory_order_acq_rel,
                                                              std::memory_order_acquire))
                        continue; // >1 时只有本 worker 能改 state，这里只是防御性重试
                    dispatch_slot_node *node = reinterpret_cast<dispatch_slot_node *>(raw);
                    task = std::move(node->task);
                    delete node;
                    from_slot = true;
                    if (!task)
                    {
                        // 不变量：能 CAS 进槽的节点必定带任务。若真出现空任务，说明投递端
                        // 有缺陷——计入 dropped 让测试对账暴露问题，而不是静默吞掉。
                        // 该节点在投递时已把 core_load +1，这里必须配对回滚（N1）。
                        dispatch_cores_[directed_core].load.fetch_sub(1, std::memory_order_acq_rel);
                        dropped_tasks_.fetch_add(1, std::memory_order_relaxed);
                        state->state.store(0, std::memory_order_release);
                        continue;
                    }
                }
                else if (raw == 1)
                {
                    // 防御：出现「标记忙碌但手里没任务」说明状态机被破坏，自愈后重试
                    state->state.store(0, std::memory_order_release);
                    continue;
                }
                else
                {
                    // 空闲（state==0）：先取共享溢出 FIFO。这里**不认领 state**——
                    // 「为了查溢出队列而把 state 临时认领成 1」会与提交方 tier2 的
                    // CAS 撞车，把本核该收的定向任务挤到下一个核（单提交线程下
                    // 「前 N_phys 个互异 + 其后严格同核」会偶发失配）。
                    // 用 overflow_busy 表达「正在吃溢出」，供扩容判据（has_idle_core_thread）用。
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        if (!tasks_.empty())
                        {
                            task = std::move(tasks_.front());
                            tasks_.pop();
                            overflow_pending_.fetch_sub(1, std::memory_order_acq_rel);
                            state->overflow_busy.store(true, std::memory_order_release);
                        }
                    }
                    if (!task)
                    {
                        // 都空：关闭则退出（槽与溢出队列已在上面排空），否则在自己 cv 上等
                        if (stop_.load(std::memory_order_acquire))
                        {
                            // 退出前先 CAS(0→1) 认领：把「已看到空闲」到「真正退出」之间
                            // 可能落进槽的在飞投递挡住（B1-4 的等价实现）。若 CAS 失败说明
                            // 槽里已有节点，回循环取走执行；认领成功后再把 state 标回 0——
                            // 此后即便再有在飞投递落槽，节点也会留在槽里被 shut_down 扫到
                            // 并计入 dropped，绝不会被退出路径覆盖丢失。
                            std::uintptr_t expected = 0;
                            if (!state->state.compare_exchange_strong(expected, 1,
                                                                      std::memory_order_acq_rel,
                                                                      std::memory_order_acquire))
                                continue;
                            state->state.store(0, std::memory_order_release);
                            std::lock_guard<std::mutex> lock(mutex_);
                            --active_thread_count_;
                            exit_cv_.notify_one();
                            return;
                        }
                        std::unique_lock<std::mutex> lock(state->mutex);
                        state->cv.wait(lock, [this, state]()
                                       { return stop_.load(std::memory_order_acquire) ||
                                                state->state.load(std::memory_order_acquire) != 0 ||
                                                overflow_pending_.load(std::memory_order_acquire) != 0; });
                        continue;
                    }
                }
            }
            else
            {
                // ==== 改造前的共享队列路径（非 affinity 模式 / 临时线程 / 未参与分层的核心线程）====
                std::unique_lock<std::mutex> lock(mutex_);

                // 临时线程在空闲时退出
                if (!is_core && tasks_.empty())
                {
                    // 线程退出前，减少活跃计数并通知（不调用print避免析构时访问已析构对象）
                    --active_thread_count_;
                    exit_cv_.notify_one();
                    return;
                }

                // 等待任务或停止信号
                cv_.wait(lock, [this]()
                         { return stop_.load(std::memory_order_acquire) || !tasks_.empty(); });

                // 停止且无任务时退出
                if (stop_.load(std::memory_order_acquire) && tasks_.empty())
                {
                    // 线程退出前，减少活跃计数并通知（不调用print避免析构时访问已析构对象）
                    --active_thread_count_;
                    exit_cv_.notify_one();
                    return;
                }

                // 获取任务
                task = std::move(tasks_.front());
                tasks_.pop();
                // affinity 模式下这些线程吃的是溢出队列：同步原子镜像
                if (affinity_enabled_)
                    overflow_pending_.fetch_sub(1, std::memory_order_acq_rel);
            }

            // 执行任务前：旧路径核心线程维护忙碌位图；定向 worker 的忙碌状态已在
            // 取任务时由 CAS(0/node → 1) 原子标记，这里无需再写。
            if (!directed && is_core)
            {
                core_thread_busy_[thread_index] = true;
                --idle_core_count_;
            }
            ++busy_threads_;

            // 池任务上下文：任务执行期间置位（嵌套防过载的判据）。
            // 置位/复位夹住整个 try/catch——任务抛异常也不残留。
            t_in_pool_task = true;
            try
            {
                // 析构期不打印任务执行日志（同上防静态析构竞态）；
                // 每任务日志开关默认关（MYLIB_THREAD_POOL_LOG=1/true 恢复），
                // 避免每条任务一次日志成为吞吐基准的主要噪声。
                if (task_log_.load(std::memory_order_relaxed) &&
                    !suppress_log_.load(std::memory_order_acquire))
                {
                    if (is_core)
                    {
                        print(MES::_log, "<Thread_pool> 核心线程" + std::to_string(thread_index) + "执行任务");
                    }
                    else
                    {
                        print(MES::_log, "<Thread_pool> 临时线程执行任务");
                    }
                }
                task();
            }
            catch (...)
            {
                // 先尝试在运行前恢复 SIGFPE/SIGSEGV 默认处理，以便获取崩溃堆栈
                // 然后打印异常类型和消息
                try {
                    std::rethrow_exception(std::current_exception());
                }
                catch (const std::exception& e) {
                    if (!suppress_log_.load(std::memory_order_acquire))
                        print(MES::_err, "<Thread_pool> 发生未捕获的异常: what={}", e.what());
                }
                catch (...) {
                    if (!suppress_log_.load(std::memory_order_acquire))
                        print(MES::_err, "<Thread_pool> 发生未捕获的异常(非std::exception)");
                }
            }
            t_in_pool_task = false;

            // 执行任务后：定向槽任务先回滚该核负载再把 state 置回空闲；
            // 溢出任务只清 overflow_busy（state 全程保持 0，它没占定向槽）。
            // 先回滚计数再置空闲：保证提交端读到的负载只会「偏高」。
            --busy_threads_;
            if (directed)
            {
                if (from_slot)
                {
                    dispatch_cores_[directed_core].load.fetch_sub(1, std::memory_order_acq_rel);
                    state->state.store(0, std::memory_order_release);
                }
                else
                {
                    state->overflow_busy.store(false, std::memory_order_release);
                }
            }
            else if (is_core)
            {
                core_thread_busy_[thread_index] = false;
                ++idle_core_count_;
            }
        }
    }

    /**
     * @brief 获取全局线程池实例
     * @return 线程池引用
     */
    thread_pool &get_pool()
    {
        return thread_pool::get_instance();
    }

}

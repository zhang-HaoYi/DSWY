/**
 * @file thread_pool.hpp
 * @brief 线程池类
 *
 * 提供高性能线程池实现，支持：
 * - 核心线程和临时线程
 * - 动态线程扩展
 * - 任务提交和结果获取
 * - 优雅关闭
 */

#pragma once

#include "runtime/task_token.hpp"
#include "message/print.hpp"
#include <mutex>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <queue>
#include <stdexcept>
#include <tuple>
#include <memory>
#include <vector>

namespace runtime {

/**
 * @brief 无参 init() 的默认核心线程数：单源逻辑线程数
 *
 * 取 runtime::device::logical_thread_count()（Windows 为
 * GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)，其它平台回退
 * std::thread::hardware_concurrency()，保证 > 0）。
 *
 * 之所以在头文件只放声明、实现放 .cpp：默认参数要求调用点可见，但又不能让
 * thread_pool.hpp 直接引入 runtime/device/cpu_topology.hpp 并把 device 依赖
 * 扩散到所有包含方（runtime_device 不得反向依赖 runtime）。
 */
DSWY_API std::uint32_t default_core_threads();

/**
 * @brief 计算位图中的单个逻辑处理器项
 *
 * 口径与 runtime::device::cpu_topology 一致：lp 为「组内下标」[0,64)，
 * 跨组全局键 = group * 64 + lp。
 */
struct compute_bitmap_entry {
    std::uint16_t group;  ///< 处理器组号
    std::uint32_t lp;     ///< 组内逻辑处理器下标 [0,64)
};

/**
 * @brief 线程池计算位图（公开只读视图）
 *
 * 仅当「CPU 拓扑有效 + 均质机（!heterogeneous）+ 本次 init 允许亲和性 +
 * 全部核心线程绑定成功」时 valid=true；任何退化条件（拓扑查询失败、
 * 异构、enable_affinity=false、任一核心线程重试 3 次仍绑定失败、测试注入）
 * 都会使整张位图不可用：valid=false、logical_threads/physical_cores=0、
 * lp_order/lp_class 为空，线程池行为与改造前一致。
 *
 * 注意「任一持久失败即整机回退」：不是「全部失败才退化」——部分线程绑定失败
 * 也会整机回退（已绑定的线程在启动期屏障上被复位为该组全核掩码）。
 */
struct compute_bitmap {
    bool valid = false;                 ///< 是否可用于优化（false = 走改造前路径）
    bool heterogeneous = false;         ///< 拓扑存在多种 EfficiencyClass（大小核）
    std::uint32_t logical_threads = 0;  ///< 逻辑处理器总数
    std::uint32_t physical_cores = 0;   ///< 物理核数
    /// 全局 LP 序（按 group*64+lp 升序）每项 1=大核/可用、0=小核。
    /// 异构机整张位图退化，故本期均质机全为 1。
    std::vector<std::uint8_t> lp_class;
    /// 物理核优先序：核按最小 LP 升序，第 r 轮取每个核的第 r 个 LP
    ///（16C32T → 0,2,...,30,1,3,...,31）；截断到本次 init 的核心线程数。
    std::vector<compute_bitmap_entry> lp_order;
};

/**
 * @brief 线程池类
 *
 * 单例模式实现的线程池，支持核心线程和临时线程扩展
 */
class DSWY_API thread_pool {
public:
    // 禁止拷贝和移动
    thread_pool(const thread_pool&) = delete;
    thread_pool& operator=(const thread_pool&) = delete;
    thread_pool(thread_pool&&) = delete;
    thread_pool& operator=(thread_pool&&) = delete;

    /**
     * @brief 获取单例实例
     * @return 线程池实例引用
     */
    static thread_pool& get_instance();

    /**
     * @brief 初始化线程池
     * @param core_threads 核心线程数，默认为单源逻辑线程数（default_core_threads()）；
     *                     超过逻辑线程数时夹紧到该值并打一条 warn（不抛异常）
     * @param allow_expand 是否允许动态扩展临时线程
     * @param max_threads 最大线程数，0 表示按「夹紧后的核心线程数」自动计算
     *                    （allow_expand ? core*2 : core）；显式值不夹紧
     * @param enable_affinity 是否允许把核心线程绑定到计算位图的 LP（默认 true）；
     *        拓扑无效 / 异构机 / 任一核心线程绑定持久失败时自动退化为不绑定
     */
    void init(size_t core_threads = default_core_threads(),
             bool allow_expand = true,
             size_t max_threads = 0,
             bool enable_affinity = true);

    /**
     * @brief 检查线程池是否已初始化
     * @return true 已初始化
     */
    bool is_initialized() const;

    /**
     * @brief 获取核心线程数
     * @return 核心线程数（不含临时线程）
     */
    size_t core_threads() const { return core_threads_; }

    /**
     * @brief 获取最大线程数（本次 init 的有效值）
     * @return 最大线程数（0 入参按「夹紧后的核心线程数」推导：allow_expand ? core*2 : core；
     *         显式值不夹紧，仅保证 >= 核心线程数）
     */
    size_t max_threads() const { return max_threads_; }

    /**
     * @brief 获取本次 init 构建的计算位图（公开只读）
     * @return 计算位图引用；退化时 valid=false 且 lp_order/lp_class 为空
     */
    const compute_bitmap& bitmap() const { return bitmap_; }

    /**
     * @brief 本次 init 是否真正启用了亲和性绑定
     * @return true 表示核心线程按 lp_order 绑核；false 表示走改造前的共享队列路径
     */
    bool affinity_enabled() const { return affinity_enabled_; }

    /**
     * @brief 可用于优化的核心线程数（= lp_order.size()；无位图时为 0）
     * @return lp_order 的项数
     */
    std::uint32_t usable_core_threads() const {
        return static_cast<std::uint32_t>(bitmap_.lp_order.size());
    }

    /**
     * @brief 位图分层定向投递统计快照（只读；每次 init 清零）
     *
     * 用途：测试/基准核对「三层候选分别命中多少、有多少落溢出」，以及
     * shut_down 时未执行任务的对账（dropped）。非 affinity 模式下各层恒为 0
     * （共享队列旧路径不经过定向投递）。
     */
    struct dispatch_stats {
        std::uint64_t tier1 = 0;    ///< 层①命中：目标物理核 core_load==0 且有空闲 worker
        std::uint64_t tier2 = 0;    ///< 层②命中：目标物理核 core_load==1 且 SMT 兄弟空闲
        std::uint64_t overflow = 0; ///< 三层均未命中 → 落共享溢出 FIFO 的提交数
        std::uint64_t dropped = 0;  ///< shut_down 回收的「未执行」任务数（槽 + 溢出队列）
    };

    /**
     * @brief 读取定向投递统计快照
     * @return 各层命中数/溢出数/关闭时丢弃数的快照
     */
    dispatch_stats stats() const {
        dispatch_stats snapshot;
        snapshot.tier1 = tier1_hits_.load(std::memory_order_relaxed);
        snapshot.tier2 = tier2_hits_.load(std::memory_order_relaxed);
        snapshot.overflow = overflow_hits_.load(std::memory_order_relaxed);
        snapshot.dropped = dropped_tasks_.load(std::memory_order_relaxed);
        return snapshot;
    }

    /**
     * @brief 关闭线程池
     *
     * 等待所有任务完成，释放所有线程资源。
     *
     * 关闭期语义（T3 B1/P1 修复后）：
     *  - 定向投递路径（affinity 模式）：stop_ 置位后新提交的任务不再执行，直接计入
     *    stats().dropped（避免任务串到下一次 init 的线程上执行）；stop_ 一直保持
     *    true 到下一次 init，所以「在 header 检查之后、进入提交体之前被抢占」的
     *    提交线程恢复后也会被丢弃，不会在已关闭的池上入队或扩容临时线程。
     *  - 退化路径（enable_affinity=false / 整机回退）：沿用改造前共享队列语义，
     *    关闭窗口内仍可能先把任务放进 tasks_ 再由 shut_down 清空（该窗口未改）。
     *  - shut_down 返回时 initialized_=false，此后再 submit/submit_lightweight
     *    （所有路径）都会抛「Thread pool not initialized」。关闭期间正在执行的
     *    定向提交由 in-flight 守卫覆盖：shut_down 会等它们退出后才清空队列并释放
     *    定向投递状态。
     */
    void shut_down();

    /**
     * @brief 析构函数
     */
    ~thread_pool();

    /**
     * @brief 提交任务到线程池
     *
     * 定向投递路径（affinity 模式）下，若 shut_down 已开始（stop_ 置位），任务会被
     * 直接丢弃并计入 stats().dropped，不保证执行（返回的 token 也不会被兑现）；
     * 退化路径（!affinity）沿用改造前共享队列语义（关闭窗口内可能先入队再被清空）。
     * 池未初始化时抛异常（所有路径）。
     *
     * @tparam Func 任务函数类型
     * @tparam Args 参数类型
     * @param func 任务函数
     * @param args 函数参数
     * @return task_token 用于获取任务结果
     */
    template<typename Func, typename... Args>
    auto submit(Func&& func, Args&&... args)
        -> task_token<std::invoke_result_t<Func, Args...>> {

        // 检查线程池是否已初始化
        if (!initialized_) {
            print(MES::_err, "<Thread_pool> 线程池尚未初始化，任务无法提交");
            throw std::runtime_error("Thread pool not initialized. Call init() first.");
        }

        using ReturnType = std::invoke_result_t<Func, Args...>;

        // 创建 promise 和 future 用于获取结果
        auto promise = std::make_shared<std::promise<ReturnType>>();
        std::future<ReturnType> future = promise->get_future();

        // 生成任务ID
        uint64_t task_id = next_task_id_++;

        // 捕获参数，使用 tuple 存储以支持 C++17
        auto captured_args = std::make_tuple(std::forward<Args>(args)...);
        auto task = [promise,
            func = std::forward<Func>(func),
            captured_args = std::move(captured_args)]() mutable {
            try {
                if constexpr (std::is_void_v<ReturnType>) {
                    std::apply(func, std::move(captured_args));
                    promise->set_value();
                } else {
                    promise->set_value(std::apply(func, std::move(captured_args)));
                }
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
        };

        // T3：affinity 模式下走位图分层定向投递（物理核空闲 → SMT 兄弟空闲 → 溢出 FIFO）；
        // 三层都失败才落共享溢出 FIFO。关闭期丢弃与 in-flight 守卫在 submit_affinity 内。
        std::function<void()> task_fn = std::move(task);
        if (affinity_enabled_) {
            submit_affinity(task_fn);
            return task_token<ReturnType>(task_id, std::move(future));
        }

        // ---- 以下为改造前的共享队列路径（非 affinity 模式，语义与原实现一致）----
        // 将任务加入队列
        {
            std::lock_guard<std::mutex> lock(mutex_);
            tasks_.emplace(std::move(task_fn));
        }
        cv_.notify_one();

        // 检查是否需要创建临时线程
        // 注意：任务已入队，此后不得再向外抛异常——否则调用方按 submitted
        // 计数兜底收割时会遗漏孤儿任务（token 未返回但任务仍会执行）。
        // 扩容失败仅降级：池用现有线程继续消化任务。
        if (allow_expand_) {
            // 优化：仅在所有核心线程都忙碌时才创建临时线程
            if (idle_core_count_ == 0 && busy_threads_ >= core_threads_) {
                try {
                    std::unique_lock<std::mutex> lock(mutex_);
                    // 再次检查任务队列和线程数限制
                    if (!tasks_.empty() && ((core_threads_ + temp_thread_count_) < max_threads_)) {
                        lock.unlock();
                        print(MES::_log, "<Thread_pool> 所有核心线程忙碌,创建临时线程");
                        ++temp_thread_count_;
                        ++active_thread_count_;  // 增加活跃线程计数
                        try {
                            std::thread temp_thread([this]() {
                                this->worker_loop(false, 0);
                                --temp_thread_count_;
                            });
                            temp_workers_.push_back(std::move(temp_thread));
                        } catch (...) {
                            // 线程创建/入列失败：回滚计数（线程未启动，
                            // worker 末尾的 --temp_thread_count_ 不会执行）
                            --temp_thread_count_;
                            --active_thread_count_;
                            throw;
                        }
                    }
                } catch (...) {
                    // 扩容失败不影响本任务：已入队任务由现有核心线程消化
                    print(MES::_war, "<Thread_pool> 临时线程扩容失败，任务交由现有线程处理");
                }
            }
        }

        return task_token<ReturnType>(task_id, std::move(future));
    }

    /**
     * @brief 轻量级任务提交（无promise/future，无同步开销）
     *
     * 适用于不需要返回值的场景，如dag_scheduler的任务分发。
     * 相比submit()，避免了promise/future的创建和管理开销。
     *
     * 定向投递路径（affinity 模式）下，若 shut_down 已开始（stop_ 置位），任务会被
     * 直接丢弃并计入 stats().dropped，不保证执行；退化路径（!affinity）沿用改造前
     * 共享队列语义（关闭窗口内可能先入队再被清空）。池未初始化时抛异常（所有路径）。
     *
     * @param task 要执行的任务（void返回值）
     */
    void submit_lightweight(std::function<void()> task) {
        // 检查线程池是否已初始化
        if (!initialized_) {
            print(MES::_err, "<Thread_pool> 线程池尚未初始化，任务无法提交");
            throw std::runtime_error("Thread pool not initialized. Call init() first.");
        }

        // T3：affinity 模式下走位图分层定向投递（含关闭期丢弃与 in-flight 守卫）；
        // 三层都失败才落共享溢出 FIFO。
        if (affinity_enabled_) {
            submit_affinity(task);
            return;
        }

        // ---- 以下为改造前的共享队列路径（非 affinity 模式，语义与原实现一致）----
        // 将任务加入队列
        {
            std::lock_guard<std::mutex> lock(mutex_);
            tasks_.emplace(std::move(task));
        }
        cv_.notify_one();

        // 检查是否需要创建临时线程
        // 注意：mutex 必须覆盖到 push_back 完成，防止多线程并发 push_back 破坏 vector
        // 注意：任务已入队，此后不得再向外抛异常——扩容失败仅降级继续。
        if (allow_expand_) {
            if (idle_core_count_ == 0 && busy_threads_ >= core_threads_) {
                try {
                    std::unique_lock<std::mutex> lock(mutex_);
                    if (!tasks_.empty() && ((core_threads_ + temp_thread_count_) < max_threads_)) {
                        print(MES::_log, "<Thread_pool> 所有核心线程忙碌,创建临时线程");
                        ++temp_thread_count_;
                        ++active_thread_count_;
                        try {
                            std::thread temp_thread([this]() {
                                this->worker_loop(false, 0);
                                --temp_thread_count_;
                            });
                            temp_workers_.push_back(std::move(temp_thread));
                        } catch (...) {
                            // 线程创建/入列失败：回滚计数（线程未启动，
                            // worker 末尾的 --temp_thread_count_ 不会执行）
                            --temp_thread_count_;
                            --active_thread_count_;
                            throw;
                        }
                        lock.unlock();
                    }
                } catch (...) {
                    // 扩容失败不影响本任务：已入队任务由现有核心线程消化
                    print(MES::_war, "<Thread_pool> 临时线程扩容失败，任务交由现有线程处理");
                }
            }
        }
    }

private:
    /**
     * @brief 私有构造函数（单例模式）
     */
    thread_pool();

    /**
     * @brief 工作线程循环
     * @param is_core 是否为核心线程
     * @param thread_index 线程索引（仅核心线程使用）
     * @param bind_affinity 是否在线程内部执行亲和性绑定（仅核心线程、仅 affinity 模式）
     * @param bind_group 绑定的处理器组号
     * @param bind_lp 绑定的组内逻辑处理器下标
     */
    void worker_loop(bool is_core, size_t thread_index = 0,
                     bool bind_affinity = false,
                     std::uint16_t bind_group = 0,
                     std::uint32_t bind_lp = 0);

    /**
     * @brief 构建计算位图并判定本次 init 是否启用亲和性（退化条件在内部判定）
     * @param enable_affinity 调用方是否允许亲和性（init 的第 4 个参数）
     */
    void build_compute_bitmap(bool enable_affinity);

    /**
     * @brief 在当前线程内绑定到单个逻辑处理器（单次尝试，重试由 worker_loop 负责）
     * @param group 处理器组号
     * @param lp 组内逻辑处理器下标
     * @param thread_index 核心线程索引（仅测试注入按索引选择失败目标时使用）
     * @return 成功 true；失败（或非 Windows 未实现）false，调用方按重试策略处理
     */
    bool bind_current_thread(std::uint16_t group, std::uint32_t lp, size_t thread_index);

    /**
     * @brief 把当前线程的亲和性复位为该处理器组的全部 LP（整机回退用）
     * @param group 处理器组号
     * @return 复位成功 true；失败 / 非 Windows 返回 false
     */
    bool reset_current_thread_affinity(std::uint16_t group);

    // ---- T3：位图分层定向投递 ----

    /**
     * @brief 定向投递任务槽里的节点（堆分配；worker 从槽取走后 delete）
     */
    struct dispatch_slot_node {
        std::function<void()> task;
    };

    /**
     * @brief 每个参与分层核心线程的定向投递状态
     *
     * state 三态（一个原子值，避免「槽」与「忙碌」两个原子之间的竞态窗口）：
     *   0  = 空闲（槽空、未在执行任务）；
     *   1  = 忙碌（正在执行任务，槽空）；
     *   >1 = 槽里有任务，值为 dispatch_slot_node* 指针（堆分配）。
     *
     * 为什么必须合一：若「取走槽任务」与「置忙碌」是两次独立写，worker 在两写之间
     * 会被提交方看成空闲，同一 worker 可能被投递第二个任务（手里一个 + 槽里一个），
     * 而另一个 worker 空转——16C32T 上表现为「某物理核被压两个任务、某 worker 从未
     * 收到任务」。worker 用 CAS(node_ptr → 1) 一次完成「取走 + 标记忙碌」，该窗口
     * 从设计上消失。
     *
     * overflow_busy：worker 正在吃溢出 FIFO 的任务（此时 state 仍为 0，因为它没占
     * 定向槽）。单独用一位表达而不去把 state 认领成 1——否则「空闲 worker 为了查
     * 溢出队列而临时占用 state」会与提交方 tier2 的 CAS 撞车，让本该落到该核的
     * 任务跳到下一个核（单提交线程下「前 N_phys 个互异 + 其后严格同核」会偶发失配）。
     * has_idle_core_thread() 把「state==0 且 !overflow_busy」才算空闲。
     *
     * mutex/cv：该线程私有等待，谓词 = stop_ || state != 0 || 溢出队列非空；
     * alignas(64)：相邻 worker 的 state 不共享缓存行（被高频读写）。
     */
    struct alignas(64) dispatch_worker_state {
        std::atomic<std::uintptr_t> state{0};
        std::atomic<bool> overflow_busy{false};
        std::mutex mutex;
        std::condition_variable cv;
    };
    // state 的低位哨兵：0/1 恒小于任何堆节点指针（堆分配至少 2 字节对齐），
    // 因此 CAS 投递/取走能够无歧义地区分「空闲/忙碌/有任务」。内存序：
    // 提交方 CAS(node) 用 acq_rel（release 发布节点内容，acquire 读 worker 状态）；
    // worker 取走用 CAS(node→1) acq_rel（acquire 读节点内容）；执行完 state=0 用
    // release（保证下一次投递的 acquire 能看到本 worker 已完成任务）。
    static_assert(alignof(dispatch_slot_node) >= 2,
                  "dispatch_slot_node 指针对齐必须 >= 2：0/1 是空闲/忙碌哨兵");

    /// 每个参与分层物理核的定向负载计数（已投递未取 + 正在执行）
    struct alignas(64) dispatch_core_state {
        std::atomic<std::uint32_t> load{0};
    };

    /// 依据 bitmap_.lp_order + lp_physical_core_ 构建定向投递状态（槽/核负载/worker→核 CSR）
    void build_dispatch_state();

    /**
     * @brief affinity 模式的提交总入口（T3 B1 修复）
     *
     * 顺序：dispatch_active_ 登记（seq_cst）→ 查 stop_ → 定向投递 → 失败落溢出 FIFO。
     * 三项都在 in-flight 守卫内，shut_down 的「等 dispatch_active_ 归零后再清空队列/
     * 释放槽数组」才能真正覆盖提交体；stop_ 已置位时任务直接丢弃并计入
     * stats().dropped（不保证执行，见 submit 的公开注释）。
     * @param task 任务；被丢弃或被移入投递结构后为空
     */
    void submit_affinity(std::function<void()> &task);

    /**
     * @brief 尝试位图分层定向投递（三层候选；不等待、尝试次数不超过候选数）
     * @param task 任务；成功时被移出
     * @return true 已放进某个核心线程的槽；false 所有候选失败（调用方落溢出 FIFO）
     */
    bool try_directed_dispatch(std::function<void()> &task);

    /// 落共享溢出 FIFO（沿用 mutex_），并按「无空闲核心线程」判据扩容临时线程
    void enqueue_overflow(std::function<void()> &task);

    /// 是否还有空闲核心线程（affinity 模式 = 槽空且未在跑）
    bool has_idle_core_thread() const;

    /// 扩容一个临时线程（仅溢出路径；失败只 warn，不外抛）
    void try_expand_temp_thread();

    /// 唤醒所有等待定向投递的核心线程（调用方须已释放 mutex_；逐线程持锁 notify 防丢唤醒）
    void notify_directed_waiters();

    /// 清空定向投递状态（shut_down 后；init 重建）
    void reset_dispatch_state();

    std::atomic<bool> initialized_{ false };    ///< 是否已初始化（原子：提交方/关闭方可并发读写；
                                                ///< init 用 release 发布、提交方 acquire 读，配合
                                                ///< 关闭期「提交方不触碰已释放状态」的守卫）
    bool allow_expand_;                         ///< 是否允许扩展
    size_t core_threads_;                       ///< 核心线程数
    size_t max_threads_;                        ///< 最大线程数
    std::atomic<size_t> temp_thread_count_{ 0 };///< 临时线程计数
    std::atomic<size_t> busy_threads_{ 0 };     ///< 忙碌线程计数
    std::atomic<size_t> idle_core_count_{ 0 };  ///< 空闲核心线程计数（仅共享队列旧路径维护）
    std::atomic<size_t> active_thread_count_{ 0 }; ///< 活跃线程计数（用于同步）
    std::unique_ptr<std::atomic<bool>[]> core_thread_busy_; ///< 核心线程忙碌状态位图（旧路径）
    std::queue<std::function<void()>> tasks_;   ///< 共享任务队列（旧路径 + affinity 模式的溢出 FIFO）
    std::mutex mutex_;                          ///< 互斥锁（保护 tasks_ / stop_ 写入）
    std::condition_variable cv_;                ///< 条件变量（旧路径 + 临时线程）
    std::condition_variable exit_cv_;           ///< 线程退出条件变量
    std::atomic<bool> stop_{ false };           ///< 停止标志（原子：worker 私有 cv 的谓词要读）
    std::vector<std::thread> core_workers_;     ///< 核心工作线程
    std::vector<std::thread> temp_workers_;     ///< 临时工作线程
    std::atomic<uint64_t> next_task_id_{ 0 };   ///< 下一个任务ID
    std::atomic<bool> suppress_log_{ false };   ///< 析构期日志抑制（析构线程置位，
                                                 ///< worker 打印前检查；防退出期
                                                 ///< 线程池×日志模块静态析构竞态 0xC0000005）
    std::atomic<bool> task_log_{ false };       ///< 每任务执行日志开关：init() 时读一次环境变量
                                                 ///< DSWY_THREAD_POOL_LOG（=1/true 开启），默认关闭；旧键 MYLIB_THREAD_POOL_LOG 兼容。
                                                 ///< 初始化/启动/关闭/异常日志不受此开关影响。
    compute_bitmap bitmap_;                     ///< 计算位图（init 构建；退化时整体清零）
    std::atomic<bool> affinity_enabled_{ false }; ///< 本次 init 是否真正启用亲和性绑定
    std::atomic<size_t> bind_done_{ 0 };        ///< 已报告绑定结果的核心线程数
    std::atomic<size_t> bind_failed_{ 0 };      ///< 持久失败（重试 3 次仍失败）的核心线程数
    std::atomic<bool> bind_commit_ready_{ false }; ///< init 已提交绑定结果（启动期一次性屏障）
    std::atomic<bool> bind_commit_keep_{ false };  ///< true=保留绑定；false=整机回退（复位全核掩码）
    std::mutex bind_mutex_;                     ///< 绑定结果汇报 + commit 的互斥锁
    std::condition_variable bind_cv_;           ///< 绑定结果汇报条件变量（init 等全部核心线程汇报）
    std::condition_variable bind_commit_cv_;    ///< commit 提交条件变量（核心线程等 init 的 keep/fallback）

    // ---- T3：位图分层定向投递状态 ----
    /// 每个 lp_order 项所属的物理核索引（与 bitmap_.lp_order 平行；build_compute_bitmap 记录）
    std::vector<std::uint32_t> lp_physical_core_;
    std::unique_ptr<dispatch_worker_state[]> dispatch_workers_; ///< [0, directed_worker_count_)
    std::unique_ptr<dispatch_core_state[]> dispatch_cores_;     ///< [0, dispatch_core_count_)
    std::size_t directed_worker_count_ = 0; ///< 参与定向投递的核心线程数（= lp_order.size()）
    std::size_t dispatch_core_count_ = 0;   ///< 参与分层的物理核数
    std::vector<std::uint32_t> worker_physical_core_; ///< worker i → 物理核索引
    std::vector<std::uint32_t> core_worker_offsets_;  ///< 物理核 → core_worker_indices_ 区间（size=核数+1）
    std::vector<std::uint32_t> core_worker_indices_;  ///< 每个物理核的 worker 索引（按 worker 升序）
    std::atomic<std::uint64_t> dispatch_cursor_{ 0 }; ///< 三层扫描的 round-robin 起点
    std::atomic<std::size_t> overflow_pending_{ 0 };  ///< affinity 模式下溢出 FIFO 里的任务数（原子镜像）
    std::atomic<std::size_t> dispatch_active_{ 0 };   ///< 正在定向投递中的提交方数量
                                                      ///< （shut_down 扫槽前必须等它归零，
                                                      ///< 否则可能漏掉一个刚落进槽的节点）
    std::atomic<std::uint64_t> tier1_hits_{ 0 };      ///< 层①命中数（统计用）
    std::atomic<std::uint64_t> tier2_hits_{ 0 };      ///< 层②命中数（统计用）
    std::atomic<std::uint64_t> overflow_hits_{ 0 };   ///< 落溢出 FIFO 的提交数（统计用）
    std::atomic<std::uint64_t> dropped_tasks_{ 0 };   ///< shut_down 回收的未执行任务数（对账用）
};

/**
 * @brief 获取线程池实例的便捷函数
 * @return 线程池实例引用
 */
DSWY_API thread_pool& get_pool();

/**
 * @brief 当前线程是否正在池任务上下文中执行
 *
 * worker_loop 在执行任务期间置位、任务结束后复位（线程级，经函数访问
 * 以保证动态库构建下 TLS 单拷贝语义）。
 *
 * 用途：嵌套防过载——池任务内再向本池「提交 + 同步等待」会过载甚至死锁
 * （worker 占线等待，新任务无人消化）。消费方（如 GEMM 行块并行 gemm_mt）
 * 据此在池任务内强制串行回退。
 */
DSWY_API bool in_pool_task();

}

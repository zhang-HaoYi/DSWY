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
#include <stdexcept>
#include <tuple>
#include <memory>

namespace runtime {

/**
 * @brief 线程池类
 *
 * 单例模式实现的线程池，支持核心线程和临时线程扩展
 */
class MYLIB_API thread_pool {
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
     * @param core_threads 核心线程数，默认为硬件并发数
     * @param allow_expand 是否允许动态扩展临时线程
     * @param max_threads 最大线程数，0表示自动计算
     */
    void init(size_t core_threads = std::thread::hardware_concurrency(),
             bool allow_expand = true,
             size_t max_threads = 0);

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
     * @brief 关闭线程池
     *
     * 等待所有任务完成，释放所有线程资源
     */
    void shut_down();

    /**
     * @brief 析构函数
     */
    ~thread_pool();

    /**
     * @brief 提交任务到线程池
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

        // 将任务加入队列
        {
            std::lock_guard<std::mutex> lock(mutex_);
            tasks_.emplace(std::move(task));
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
     * @param task 要执行的任务（void返回值）
     */
    void submit_lightweight(std::function<void()> task) {
        // 检查线程池是否已初始化
        if (!initialized_) {
            print(MES::_err, "<Thread_pool> 线程池尚未初始化，任务无法提交");
            throw std::runtime_error("Thread pool not initialized. Call init() first.");
        }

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
     */
    void worker_loop(bool is_core, size_t thread_index = 0);

    bool initialized_;                          ///< 是否已初始化
    bool allow_expand_;                         ///< 是否允许扩展
    size_t core_threads_;                       ///< 核心线程数
    size_t max_threads_;                        ///< 最大线程数
    std::atomic<size_t> temp_thread_count_{ 0 };///< 临时线程计数
    std::atomic<size_t> busy_threads_{ 0 };     ///< 忙碌线程计数
    std::atomic<size_t> idle_core_count_{ 0 };  ///< 空闲核心线程计数
    std::atomic<size_t> active_thread_count_{ 0 }; ///< 活跃线程计数（用于同步）
    std::unique_ptr<std::atomic<bool>[]> core_thread_busy_; ///< 核心线程忙碌状态位图
    std::queue<std::function<void()>> tasks_;   ///< 任务队列
    std::mutex mutex_;                          ///< 互斥锁
    std::condition_variable cv_;                ///< 条件变量
    std::condition_variable exit_cv_;           ///< 线程退出条件变量
    bool stop_{ false };                        ///< 停止标志
    std::vector<std::thread> core_workers_;     ///< 核心工作线程
    std::vector<std::thread> temp_workers_;     ///< 临时工作线程
    std::atomic<uint64_t> next_task_id_{ 0 };   ///< 下一个任务ID
    std::atomic<bool> suppress_log_{ false };   ///< 析构期日志抑制（析构线程置位，
                                                 ///< worker 打印前检查；防退出期
                                                 ///< 线程池×日志模块静态析构竞态 0xC0000005）
};

/**
 * @brief 获取线程池实例的便捷函数
 * @return 线程池实例引用
 */
MYLIB_API thread_pool& get_pool();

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
MYLIB_API bool in_pool_task();

}

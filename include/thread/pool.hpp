/**
 * @file pool.hpp
 * @brief 线程池类
 * 
 * 提供高性能线程池实现，支持：
 * - 核心线程和临时线程
 * - 动态线程扩展
 * - 任务提交和结果获取
 * - 优雅关闭
 */

#pragma once

#include "task_token.hpp"
#include "message/print.hpp"
#include <mutex>
#include <atomic>
#include <stdexcept>
#include <tuple>

namespace thread {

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
        if (allow_expand_) {
            std::unique_lock<std::mutex> lock(mutex_);
            if (!tasks_.empty() && ((core_threads_ + temp_thread_count_) < max_threads_)) {
                lock.unlock();
                print(MES::_log, "<Thread_pool> 当前负载上限,创建临时线程");
                ++temp_thread_count_;
                std::thread([this]() {
                    this->worker_loop(false);
                    --temp_thread_count_;
                }).detach();
            }
        }

        return task_token<ReturnType>(task_id, std::move(future));
    }

private:
    /**
     * @brief 私有构造函数（单例模式）
     */
    thread_pool();

    /**
     * @brief 工作线程循环
     * @param is_core 是否为核心线程
     */
    void worker_loop(bool is_core);

    bool initialized_;                          ///< 是否已初始化
    bool allow_expand_;                         ///< 是否允许扩展
    size_t core_threads_;                       ///< 核心线程数
    size_t max_threads_;                        ///< 最大线程数
    std::atomic<size_t> temp_thread_count_{ 0 };///< 临时线程计数
    std::atomic<size_t> busy_threads_{ 0 };     ///< 忙碌线程计数
    std::queue<std::function<void()>> tasks_;   ///< 任务队列
    std::mutex mutex_;                          ///< 互斥锁
    std::condition_variable cv_;                ///< 条件变量
    bool stop_{ false };                        ///< 停止标志
    std::vector<std::thread> core_workers_;     ///< 核心工作线程
    std::atomic<uint64_t> next_task_id_{ 0 };   ///< 下一个任务ID
};

/**
 * @brief 获取线程池实例的便捷函数
 * @return 线程池实例引用
 */
MYLIB_API thread_pool& get_pool();

}

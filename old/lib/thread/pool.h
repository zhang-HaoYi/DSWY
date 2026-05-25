#pragma once

#include"task_token.h"
#include"../message/print.h"
#include <mutex>
#include <atomic>
#include <stdexcept>

namespace thread {
    class thread_pool {
    public:
        // 禁止拷贝和移动
        thread_pool(const thread_pool&) = delete;
        thread_pool& operator=(const thread_pool&) = delete;
        thread_pool(thread_pool&&) = delete;
        thread_pool& operator=(thread_pool&&) = delete;

        /**
         * @brief 获取单例实例
         * @return thread_pool& 单例引用
         */
        static thread_pool& get_instance() {
            static thread_pool instance;
            return instance;
        }

        /**
         * @brief 初始化线程池
         * @param core_threads   核心线程数（默认：CPU核心数）
         * @param allow_expand   是否允许动态扩展（默认：true）
         * @param max_threads    最大线程数（仅当allow_expand=true时有效，默认：core_threads*2）
         */
        void init(size_t core_threads = std::thread::hardware_concurrency(),
                 bool allow_expand = true,
                 size_t max_threads = 0) {
            if (initialized_) {
                throw std::runtime_error("Thread pool already initialized");
            }

            allow_expand_ = allow_expand;
            core_threads_ = core_threads;
            max_threads_ = (max_threads == 0) ? (allow_expand ? core_threads * 2 : core_threads) : max_threads;
            stop_ = false;

            if (core_threads_ == 0) core_threads_ = 1;
            if (max_threads_ < core_threads_) max_threads_ = core_threads_;

            // 启动核心线程
            for (size_t i = 0; i < core_threads_; ++i) {
                core_workers_.emplace_back(&thread_pool::worker_loop, this, true);
            }

            initialized_ = true;

            if (allow_expand_)  print(MES::_inf, "<Thread_pool> 线程池初始化成功，当前核心线程数" + std::to_string(core_workers_.size()) + "，最大线程数" + std::to_string(max_threads_));
            else       print(MES::_inf, "<Thread_pool> 线程池初始化成功，当前核心线程数" + std::to_string(core_workers_.size()));
        }

        /**
         * @brief 检查线程池是否已初始化
         * @return true 已初始化，false 未初始化
         */
        bool is_initialized() const {
            return initialized_;
        }

        /**
         * @brief 关闭线程池并清理资源
         */
        void shut_down() {
            if (!initialized_) {
                print(MES::_war, "<Thread_pool> 线程池尚未初始化，无需关闭");
                return; // 未初始化，无需关闭
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                stop_ = true;
            }
            cv_.notify_all();  // 唤醒所有线程

            // 等待所有核心线程结束
            for (auto& t : core_workers_) {
                if (t.joinable()) t.join();
            }

            // 等待所有临时线程退出（detach的线程计数器归零）
            while (temp_thread_count_ > 0) {
                std::this_thread::yield();
            }

            // 清理资源
            core_workers_.clear();
            while (!tasks_.empty()) {
                tasks_.pop();
            }
            
            initialized_ = false;

            print(MES::_inf, "<Thread_pool> 线程池清理完成");
        }

        ~thread_pool() {
            shut_down();
            print(MES::_inf, "<Thread_pool> 线程池析构");
        }

        /**
         * @brief 提交任务，返回任务令牌
         * @param func 可调用对象
         * @param args 参数
         * @return task_token<返回类型>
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

            // 创建promise和future
            auto promise = std::make_shared<std::promise<ReturnType>>();
            std::future<ReturnType> future = promise->get_future();

            // 生成唯一任务ID
            uint64_t task_id = next_task_id_++;

            // 封装任务：执行用户函数并设置promise值或异常
            auto task = [promise,
                func = std::forward<Func>(func),
                ... args = std::forward<Args>(args)]() mutable {
                try {
                    if constexpr (std::is_void_v<ReturnType>) {
                        std::invoke(std::forward<Func>(func), std::forward<Args>(args)...);
                        promise->set_value();
                    } else {
                        promise->set_value(std::invoke(std::forward<Func>(func), std::forward<Args>(args)...));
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
            cv_.notify_one();  // 唤醒一个工作线程

            // 动态扩展：判断是否需要创建临时线程
            if (allow_expand_) {
                std::unique_lock<std::mutex> lock(mutex_);
                // 队列非空 且 总线程数未达到上限 -> 创建临时线程
                if (!tasks_.empty() && ((core_threads_ + temp_thread_count_) < max_threads_)) {
                    lock.unlock();
                    print(MES::_log, "<Thread_pool> 当前负载上限,创建临时线程");
                    ++temp_thread_count_;
                    // 启动临时线程（detach，自动管理生命周期）
                    std::thread([this]() {
                        this->worker_loop(false);
                        --temp_thread_count_;  // 线程结束，减少计数
                                }).detach();
                }
            }

            return task_token<ReturnType>(task_id, std::move(future));
        }

    private:
        /**
         * @brief 私有构造函数
         */
        thread_pool() : initialized_(false), allow_expand_(false), core_threads_(0), max_threads_(0), stop_(false) {
        }

        /**
         * @brief 工作线程主循环
         * @param is_core true=核心线程，false=临时线程
         */
        void worker_loop(bool is_core) {
            if (is_core) print(MES::_log, "<Thread_pool> 核心线程启动");
            else print(MES::_log, "<Thread_pool> 临时线程启动");
            while (true) {
                std::function<void()> task;
                {
                    std::unique_lock<std::mutex> lock(mutex_);

                    // 临时线程：若队列为空则直接退出
                    if (!is_core && tasks_.empty()) {
                        print(MES::_inf, "<Thread_pool> 临时线程退出");
                        
                        return;
                    }

                    // 等待任务或停止信号
                    cv_.wait(lock, [this]() {
                        return stop_ || !tasks_.empty();
                             });

                    // 停止且无任务时退出
                    if (stop_ && tasks_.empty()) {
                        if (is_core) print(MES::_inf, "<Thread_pool> 核心线程退出");
                        else print(MES::_inf, "<Thread_pool> 临时线程退出");
                        
                        return;
                    }

                    // 取出任务
                    task = std::move(tasks_.front());
                    tasks_.pop();
                }

                // 执行任务（增加忙碌计数，用于统计）
                ++busy_threads_;
                try {
                    if (is_core) print(MES::_log, "<Thread_pool> 核心线程执行任务");
                    else print(MES::_log, "<Thread_pool> 临时线程执行任务");
                    task();  // 任务内部已处理异常
                } catch (...) {
                    // 防止未捕获异常导致线程崩溃（理论上不会发生，因为任务已捕获）
                    print(MES::_err, "<Thread_pool> 发生未捕获的异常");
                }
                --busy_threads_;
            }
        }

    private:
        bool initialized_;                       // 是否已初始化
        bool allow_expand_;                      // 是否允许动态扩展
        size_t core_threads_;                   // 核心线程数（常驻）
        size_t max_threads_;                    // 最大线程数（包括临时线程）
        std::atomic<size_t> temp_thread_count_{ 0 }; // 当前临时线程数量
        std::atomic<size_t> busy_threads_{ 0 };   // 当前正在执行任务的线程数（仅用于统计）
        std::queue<std::function<void()>> tasks_; // 任务队列
        std::mutex mutex_;                       // 保护任务队列的互斥锁
        std::condition_variable cv_;             // 条件变量，用于线程等待
        bool stop_{ false };                       // 停止标志
        std::vector<std::thread> core_workers_;  // 核心线程集合
        std::atomic<uint64_t> next_task_id_{ 0 };  // 下一个任务ID
    };

    //auto& pool = thread_pool.get_instance();  // 获取单例线程池
    inline auto& pool = thread_pool::get_instance();
}
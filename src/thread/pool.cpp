/**
 * @file pool.cpp
 * @brief 线程池实现
 * 
 * 提供线程池功能：
 * - 核心线程和临时线程管理
 * - 任务队列调度
 * - 线程动态扩展
 * - 优雅关闭
 */

#include "thread/pool.hpp"

namespace thread {

/**
 * @brief 获取线程池单例实例
 * @return 线程池引用
 */
thread_pool& thread_pool::get_instance() {
    static thread_pool instance;
    return instance;
}

/**
 * @brief 默认构造函数
 */
thread_pool::thread_pool()
    : initialized_(false)
    , allow_expand_(false)
    , core_threads_(0)
    , max_threads_(0)
    , stop_(false) {
}

/**
 * @brief 初始化线程池
 * @param core_threads 核心线程数
 * @param allow_expand 是否允许动态扩展
 * @param max_threads 最大线程数（0 表示自动计算）
 * 
 * 核心线程会一直运行，临时线程在空闲时会自动退出
 */
void thread_pool::init(size_t core_threads, bool allow_expand, size_t max_threads) {
    if (initialized_) {
        throw std::runtime_error("Thread pool already initialized");
    }

    allow_expand_ = allow_expand;
    core_threads_ = core_threads;
    max_threads_ = (max_threads == 0) ? (allow_expand ? core_threads * 2 : core_threads) : max_threads;
    stop_ = false;

    // 确保至少有一个核心线程
    if (core_threads_ == 0) core_threads_ = 1;
    if (max_threads_ < core_threads_) max_threads_ = core_threads_;

    // 创建核心线程
    for (size_t i = 0; i < core_threads_; ++i) {
        core_workers_.emplace_back(&thread_pool::worker_loop, this, true);
    }

    initialized_ = true;

    // 打印初始化信息
    if (allow_expand_) {
        print(MES::_inf, "<Thread_pool> 线程池初始化成功，当前核心线程数" + std::to_string(core_workers_.size()) + "，最大线程数" + std::to_string(max_threads_));
    } else {
        print(MES::_inf, "<Thread_pool> 线程池初始化成功，当前核心线程数" + std::to_string(core_workers_.size()));
    }
}

/**
 * @brief 检查线程池是否已初始化
 * @return 已初始化返回 true
 */
bool thread_pool::is_initialized() const {
    return initialized_;
}

/**
 * @brief 关闭线程池
 * 
 * 等待所有任务完成，然后停止所有线程
 */
void thread_pool::shut_down() {
    if (!initialized_) {
        print(MES::_war, "<Thread_pool> 线程池尚未初始化，无需关闭");
        return;
    }

    // 设置停止标志
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();

    // 等待核心线程结束
    for (auto& t : core_workers_) {
        if (t.joinable()) t.join();
    }

    // 等待临时线程结束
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

/**
 * @brief 析构函数：自动关闭线程池
 */
thread_pool::~thread_pool() {
    shut_down();
    print(MES::_inf, "<Thread_pool> 线程池析构");
}

/**
 * @brief 工作线程主循环
 * @param is_core 是否为核心线程
 * 
 * 核心线程：一直运行直到线程池关闭
 * 临时线程：空闲时自动退出
 */
void thread_pool::worker_loop(bool is_core) {
    if (is_core) {
        print(MES::_log, "<Thread_pool> 核心线程启动");
    } else {
        print(MES::_log, "<Thread_pool> 临时线程启动");
    }

    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);

            // 临时线程在空闲时退出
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
                if (is_core) {
                    print(MES::_inf, "<Thread_pool> 核心线程退出");
                } else {
                    print(MES::_inf, "<Thread_pool> 临时线程退出");
                }
                return;
            }

            // 获取任务
            task = std::move(tasks_.front());
            tasks_.pop();
        }

        // 执行任务
        ++busy_threads_;
        try {
            if (is_core) {
                print(MES::_log, "<Thread_pool> 核心线程执行任务");
            } else {
                print(MES::_log, "<Thread_pool> 临时线程执行任务");
            }
            task();
        } catch (...) {
            print(MES::_err, "<Thread_pool> 发生未捕获的异常");
        }
        --busy_threads_;
    }
}

/**
 * @brief 获取全局线程池实例
 * @return 线程池引用
 */
thread_pool& get_pool() {
    return thread_pool::get_instance();
}

}

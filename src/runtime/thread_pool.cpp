/**
 * @file thread_pool.cpp
 * @brief 线程池实现
 *
 * 提供线程池功能：
 * - 核心线程和临时线程管理
 * - 任务队列调度
 * - 线程动态扩展
 * - 优雅关闭
 */

#include "runtime/thread_pool.hpp"

namespace runtime
{
    namespace
    {
        // 池任务上下文标志（线程级）：worker_loop 执行任务期间置位。
        // 经 in_pool_task() 函数访问——动态库构建下函数体与 TLS 同处本模块，
        // 调用方（其他模块）经导出函数读取，避免 thread_local 变量跨 DLL 双拷贝。
        thread_local bool t_in_pool_task = false;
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
     * @brief 初始化线程池
     * @param core_threads 核心线程数
     * @param allow_expand 是否允许动态扩展
     * @param max_threads 最大线程数（0 表示自动计算）
     *
     * 核心线程会一直运行，临时线程在空闲时会自动退出
     */
    void thread_pool::init(size_t core_threads, bool allow_expand, size_t max_threads)
    {
        if (initialized_)
        {
            throw std::runtime_error("Thread pool already initialized");
        }

        allow_expand_ = allow_expand;
        core_threads_ = core_threads;
        max_threads_ = (max_threads == 0) ? (allow_expand ? core_threads * 2 : core_threads) : max_threads;
        stop_ = false;

        // 确保至少有一个核心线程
        if (core_threads_ == 0)
            core_threads_ = 1;
        if (max_threads_ < core_threads_)
            max_threads_ = core_threads_;

        // 初始化核心线程状态位图
        core_thread_busy_ = std::make_unique<std::atomic<bool>[]>(core_threads_);
        for (size_t i = 0; i < core_threads_; ++i)
        {
            core_thread_busy_[i] = false;
        }
        idle_core_count_ = core_threads_;
        active_thread_count_ = core_threads_; // 初始化活跃线程计数

        // 创建核心线程
        for (size_t i = 0; i < core_threads_; ++i)
        {
            core_workers_.emplace_back(&thread_pool::worker_loop, this, true, i);
        }

        initialized_ = true;

        // 打印初始化信息
        if (allow_expand_)
        {
            print(MES::_inf, "<Thread_pool> 线程池初始化成功，当前核心线程数" + std::to_string(core_workers_.size()) + "，最大线程数" + std::to_string(max_threads_));
        }
        else
        {
            print(MES::_inf, "<Thread_pool> 线程池初始化成功，当前核心线程数" + std::to_string(core_workers_.size()));
        }
    }

    /**
     * @brief 检查线程池是否已初始化
     * @return 已初始化返回 true
     */
    bool thread_pool::is_initialized() const
    {
        return initialized_;
    }

    /**
     * @brief 关闭线程池
     *
     * 等待所有任务完成，然后停止所有线程
     */
    void thread_pool::shut_down()
    {
        if (!initialized_)
        {
            return;
        }

        // 设置停止标志
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        cv_.notify_all();

        // 等待所有线程完全退出（使用条件变量确保同步）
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

        // 重置停止标志
        stop_ = false;

        // 清理资源
        core_workers_.clear();
        temp_workers_.clear();
        while (!tasks_.empty())
        {
            tasks_.pop();
        }

        // 重置线程状态位图
        core_thread_busy_.reset();
        idle_core_count_ = 0;
        busy_threads_ = 0;
        temp_thread_count_ = 0;
        active_thread_count_ = 0;

        initialized_ = false;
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
        if (initialized_)
        {
            shut_down();
        }
    }

    /**
     * @brief 工作线程主循环
     * @param is_core 是否为核心线程
     * @param thread_index 线程索引（仅核心线程使用）
     *
     * 核心线程：一直运行直到线程池关闭
     * 临时线程：空闲时自动退出
     */
    void thread_pool::worker_loop(bool is_core, size_t thread_index)
    {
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

        while (true)
        {
            std::function<void()> task;
            {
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
                         { return stop_ || !tasks_.empty(); });

                // 停止且无任务时退出
                if (stop_ && tasks_.empty())
                {
                    // 线程退出前，减少活跃计数并通知（不调用print避免析构时访问已析构对象）
                    --active_thread_count_;
                    exit_cv_.notify_one();
                    return;
                }

                // 获取任务
                task = std::move(tasks_.front());
                tasks_.pop();
            }

            // 执行任务前，更新状态位图（仅核心线程）
            if (is_core)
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
                // 析构期不打印任务执行日志（同上防静态析构竞态）
                if (!suppress_log_.load(std::memory_order_acquire))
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

            // 执行任务后，更新状态位图（仅核心线程）
            --busy_threads_;
            if (is_core)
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

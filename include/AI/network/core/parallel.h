#pragma once

#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <functional>
#include <future>
#include <vector>
#include <atomic>
#include <algorithm>

#include "../../../message/print.hpp"

#ifdef min
#undef min
#endif

#ifdef max
#undef max
#endif

namespace AI {
namespace network {
namespace core {
namespace parallel {

class thread_pool {
public:
    explicit thread_pool(size_t num_threads = std::thread::hardware_concurrency())
        : stop_(false), active_tasks_(0) {
        if (num_threads == 0) {
            num_threads = 1;
        }
        
        workers_.reserve(num_threads);
        for (size_t i = 0; i < num_threads; ++i) {
            workers_.emplace_back([this, i]() {
                worker_loop(i);
            });
        }
        
        print(MES::_inf, "<AI_NET_PARALLEL> 线程池已创建，线程数: " + std::to_string(num_threads));
    }
    
    ~thread_pool() {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            stop_ = true;
        }
        cv_.notify_all();
        
        for (auto& worker : workers_) {
            if (worker.joinable()) {
                worker.join();
            }
        }
        
        print(MES::_inf, "<AI_NET_PARALLEL> 线程池已销毁");
    }
    
    thread_pool(const thread_pool&) = delete;
    thread_pool& operator=(const thread_pool&) = delete;
    thread_pool(thread_pool&&) = delete;
    thread_pool& operator=(thread_pool&&) = delete;
    
    template<typename F, typename... Args>
    auto enqueue(F&& f, Args&&... args) -> std::future<decltype(f(args...))> {
        using return_type = decltype(f(args...));
        
        auto task = std::make_shared<std::packaged_task<return_type()>>(
            std::bind(std::forward<F>(f), std::forward<Args>(args)...)
        );
        
        std::future<return_type> result = task->get_future();
        
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (stop_) {
                print(MES::_err, "<AI_NET_PARALLEL> 无法向已停止的线程池添加任务");
                throw std::runtime_error("线程池已停止");
            }
            
            tasks_.emplace([task]() { (*task)(); });
            ++active_tasks_;
        }
        
        cv_.notify_one();
        return result;
    }
    
    void wait_all() {
        std::unique_lock<std::mutex> lock(mutex_);
        done_cv_.wait(lock, [this]() {
            return active_tasks_ == 0 || stop_;
        });
    }
    
    size_t size() const { return workers_.size(); }
    
    bool is_stopped() const { return stop_; }
    
    size_t pending_tasks() const {
        std::unique_lock<std::mutex> lock(mutex_);
        return tasks_.size();
    }

private:
    void worker_loop([[maybe_unused]] size_t thread_id) {
        while (true) {
            std::function<void()> task;
            
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]() {
                    return stop_ || !tasks_.empty();
                });
                
                if (stop_ && tasks_.empty()) {
                    return;
                }
                
                task = std::move(tasks_.front());
                tasks_.pop();
            }
            
            task();
            
            {
                std::unique_lock<std::mutex> lock(mutex_);
                --active_tasks_;
                if (active_tasks_ == 0) {
                    done_cv_.notify_all();
                }
            }
        }
    }
    
    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> tasks_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable done_cv_;
    bool stop_;
    std::atomic<size_t> active_tasks_;
};

inline void parallel_for(size_t start, size_t end, std::function<void(size_t)> func, size_t num_threads = 0) {
    if (start >= end) return;
    
    if (num_threads == 0) {
        num_threads = std::thread::hardware_concurrency();
        if (num_threads == 0) num_threads = 1;
    }
    
    size_t total = end - start;
    size_t chunk_size = (total + num_threads - 1) / num_threads;
    
    std::vector<std::thread> threads;
    threads.reserve(num_threads);
    
    for (size_t t = 0; t < num_threads; ++t) {
        size_t thread_start = start + t * chunk_size;
        size_t thread_end = (std::min)(thread_start + chunk_size, end);
        
        if (thread_start >= end) break;
        
        threads.emplace_back([thread_start, thread_end, &func]() {
            for (size_t i = thread_start; i < thread_end; ++i) {
                func(i);
            }
        });
    }
    
    for (auto& thread : threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
}

template<typename T>
void parallel_for_each(std::vector<T>& data, std::function<void(T&)> func, size_t num_threads = 0) {
    parallel_for(0, data.size(), [&data, &func](size_t i) {
        func(data[i]);
    }, num_threads);
}

template<typename T>
void parallel_for_each(const std::vector<T>& data, std::function<void(const T&)> func, size_t num_threads = 0) {
    parallel_for(0, data.size(), [&data, &func](size_t i) {
        func(data[i]);
    }, num_threads);
}

template<typename In, typename Out>
std::vector<Out> parallel_transform(const std::vector<In>& input, std::function<Out(const In&)> func, size_t num_threads = 0) {
    std::vector<Out> output(input.size());
    
    parallel_for(0, input.size(), [&input, &output, &func](size_t i) {
        output[i] = func(input[i]);
    }, num_threads);
    
    return output;
}

template<typename T>
T parallel_reduce(const std::vector<T>& data, T init, std::function<T(T, T)> reduce_func, size_t num_threads = 0) {
    if (data.empty()) return init;
    
    if (num_threads == 0) {
        num_threads = std::thread::hardware_concurrency();
        if (num_threads == 0) num_threads = 1;
    }
    
    size_t total = data.size();
    size_t chunk_size = (total + num_threads - 1) / num_threads;
    
    std::vector<T> partial_results(num_threads, init);
    std::vector<std::thread> threads;
    threads.reserve(num_threads);
    
    for (size_t t = 0; t < num_threads; ++t) {
        size_t thread_start = t * chunk_size;
        size_t thread_end = (std::min)(thread_start + chunk_size, total);
        
        if (thread_start >= total) {
            partial_results[t] = init;
            continue;
        }
        
        threads.emplace_back([t, thread_start, thread_end, &data, &partial_results, &reduce_func, init]() {
            T result = init;
            for (size_t i = thread_start; i < thread_end; ++i) {
                result = reduce_func(result, data[i]);
            }
            partial_results[t] = result;
        });
    }
    
    for (auto& thread : threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    
    T final_result = init;
    for (const auto& partial : partial_results) {
        final_result = reduce_func(final_result, partial);
    }
    
    return final_result;
}

}
}
}
}

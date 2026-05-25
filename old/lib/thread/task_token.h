#pragma once

#include <iostream>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <functional>
#include <future>
#include <atomic>
#include <vector>
#include <utility>
#include <type_traits>

// 任务令牌：包含任务ID和获取结果的future
template<typename T>
class task_token {
public:
    task_token(uint64_t id, std::future<T> future)
        : id_(id), future_(std::move(future)) {}

    // 获取任务结果（阻塞直到任务完成）
    T get() { return future_.get(); }

    // 等待任务完成（不获取结果）
    void wait() { future_.wait(); }

    // 获取任务ID
    uint64_t id() const { return id_; }

    // 移动构造/赋值
    task_token(task_token&&) = default;
    task_token& operator=(task_token&&) = default;

    // 禁止拷贝
    task_token(const task_token&) = delete;
    task_token& operator=(const task_token&) = delete;

private:
    uint64_t id_;
    std::future<T> future_;
};
/**
 * @file task_token.hpp
 * @brief 任务令牌类
 * 
 * 用于管理异步任务的结果，提供获取任务返回值、等待任务完成等功能
 */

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
#include "config.hpp"

namespace thread {

/**
 * @brief 任务令牌模板类
 * @tparam T 任务返回值类型
 * 
 * 封装 std::future，提供任务ID管理和结果获取功能
 */
template<typename T>
class task_token {
public:
    /**
     * @brief 构造函数
     * @param id 任务ID
     * @param future 任务的 future 对象
     */
    task_token(uint64_t id, std::future<T> future)
        : id_(id), future_(std::move(future)) {}

    /**
     * @brief 获取任务结果（阻塞）
     * @return 任务返回值
     */
    T get() { return future_.get(); }

    /**
     * @brief 等待任务完成
     */
    void wait() { future_.wait(); }

    /**
     * @brief 获取任务ID
     * @return 任务ID
     */
    uint64_t id() const { return id_; }

    // 禁止拷贝
    task_token(task_token&&) = default;
    task_token& operator=(task_token&&) = default;
    task_token(const task_token&) = delete;
    task_token& operator=(const task_token&) = delete;

private:
    uint64_t id_;           ///< 任务ID
    std::future<T> future_; ///< 任务的 future 对象
};

}

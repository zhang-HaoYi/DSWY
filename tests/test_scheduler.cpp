/**
 * @file test_scheduler.cpp
 * @brief AI调度器单元测试
 *
 * 测试内容：
 * - stealing_deque 基本操作
 * - bitmap_manager 初始化和动态调整
 * - ai_scheduler 任务提交和完成
 */

#include "AI/network/core/scheduler.h"
#include "AI/network/core/stealing_deque.h"
#include "AI/network/core/bitmap_manager.h"
#include "thread/pool.hpp"
#include <iostream>
#include <vector>
#include <atomic>
#include <thread>
#include <chrono>
#include <cassert>

using namespace AI::network::core;

// 辅助函数：确保线程池已初始化
void ensure_thread_pool_init() {
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init(4, true, 8);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
}

// ========== stealing_deque 测试 ==========

void test_deque_basic() {
    std::cout << "=== stealing_deque 基本操作测试 ===" << std::endl;

    stealing_deque<int> deque(16);

    assert(deque.empty());
    assert(deque.size() == 0);

    // 推入元素
    deque.push_top(1);
    deque.push_top(2);
    deque.push_top(3);

    assert(!deque.empty());
    assert(deque.size() == 3);

    // 弹出元素（LIFO）
    auto item = deque.pop_top();
    assert(item.has_value());
    assert(item.value() == 3);

    item = deque.pop_top();
    assert(item.has_value());
    assert(item.value() == 2);

    item = deque.pop_top();
    assert(item.has_value());
    assert(item.value() == 1);

    assert(deque.empty());
    std::cout << "  [PASS] 基本推入/弹出" << std::endl;
}

void test_deque_steal() {
    std::cout << "=== stealing_deque 窃取操作测试 ===" << std::endl;

    stealing_deque<int> deque(16);

    // 推入元素
    deque.push_top(1);
    deque.push_top(2);
    deque.push_top(3);

    // 从尾部窃取（FIFO）
    auto item = deque.steal_from_bottom();
    assert(item.has_value());
    assert(item.value() == 1);  // 最先推入的先被窃取

    item = deque.steal_from_bottom();
    assert(item.has_value());
    assert(item.value() == 2);

    item = deque.steal_from_bottom();
    assert(item.has_value());
    assert(item.value() == 3);

    assert(deque.empty());
    std::cout << "  [PASS] 窃取操作" << std::endl;
}

// ========== bitmap_manager 测试 ==========

void test_bitmap_init() {
    std::cout << "=== bitmap_manager 初始化测试 ===" << std::endl;

    bitmap_manager bitmap;
    bitmap.init(8);

    assert(bitmap.core_threads() == 8);
    assert(bitmap.base_inter_count() == 1);  // 8/5 = 1
    assert(bitmap.base_intra_count() == 7);  // 8 - 1 = 7

    std::cout << "  [PASS] 初始化" << std::endl;
}

void test_bitmap_dynamic() {
    std::cout << "=== bitmap_manager 动态调整测试 ===" << std::endl;

    bitmap_manager bitmap;
    bitmap.init(8);

    // 提交Inter-op任务
    bitmap.on_task_submitted(task_tag::INTER_OP);
    bitmap.on_task_submitted(task_tag::INTER_OP);

    assert(bitmap.pending_inter_tasks() == 2);

    // 完成任务
    bitmap.on_task_completed(task_tag::INTER_OP);

    assert(bitmap.pending_inter_tasks() == 1);
    std::cout << "  [PASS] 动态调整" << std::endl;
}

// ========== ai_scheduler 测试 ==========

void test_scheduler_basic() {
    std::cout << "=== ai_scheduler 基本操作测试 ===" << std::endl;

    ensure_thread_pool_init();
    auto& scheduler = ai_scheduler::get_instance();
    scheduler.init(4);

    assert(scheduler.is_initialized());
    assert(scheduler.core_threads() == 4);

    // 提交任务
    std::atomic<int> counter{0};
    auto token = scheduler.submit_intra([&counter]() {
        counter.fetch_add(1);
    });

    token.wait();
    assert(counter.load() == 1);
    std::cout << "  [PASS] 基本提交" << std::endl;
}

void test_scheduler_concurrent() {
    std::cout << "=== ai_scheduler 并发测试 ===" << std::endl;

    ensure_thread_pool_init();
    auto& scheduler = ai_scheduler::get_instance();
    scheduler.init(4);

    const int num_tasks = 100;
    std::atomic<int> counter{0};

    std::vector<ai_task_token<void>> tokens;
    tokens.reserve(num_tasks);

    for (int i = 0; i < num_tasks; ++i) {
        tokens.push_back(scheduler.submit_intra([&counter]() {
            counter.fetch_add(1);
        }));
    }

    // 等待所有任务完成
    for (auto& token : tokens) {
        token.wait();
    }

    assert(counter.load() == num_tasks);
    std::cout << "  [PASS] 并发执行 " << num_tasks << " 个任务" << std::endl;
}

void test_scheduler_inter_intra() {
    std::cout << "=== ai_scheduler Inter-op/Intra-op分离测试 ===" << std::endl;

    ensure_thread_pool_init();
    auto& scheduler = ai_scheduler::get_instance();
    scheduler.init(4);

    std::atomic<int> inter_count{0};
    std::atomic<int> intra_count{0};

    // 提交Inter-op任务
    auto inter_token = scheduler.submit_inter([&inter_count]() {
        inter_count.fetch_add(1);
    });

    // 提交Intra-op任务
    auto intra_token = scheduler.submit_intra([&intra_count]() {
        intra_count.fetch_add(1);
    });

    inter_token.wait();
    intra_token.wait();

    assert(inter_count.load() == 1);
    assert(intra_count.load() == 1);
    std::cout << "  [PASS] Inter-op/Intra-op分离" << std::endl;
}

int main() {
    std::cout << "========================================" << std::endl;
    std::cout << "  AI调度器单元测试" << std::endl;
    std::cout << "========================================" << std::endl;

    // stealing_deque 测试
    test_deque_basic();
    test_deque_steal();

    // bitmap_manager 测试
    test_bitmap_init();
    test_bitmap_dynamic();

    // ai_scheduler 测试
    test_scheduler_basic();
    test_scheduler_concurrent();
    test_scheduler_inter_intra();

    std::cout << "\n========================================" << std::endl;
    std::cout << "  所有测试通过!" << std::endl;
    std::cout << "========================================" << std::endl;

    return 0;
}

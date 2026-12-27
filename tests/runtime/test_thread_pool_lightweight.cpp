/**
 * @file test_thread_pool_lightweight.cpp
 * @brief 线程池轻量级任务提交测试
 * 
 * 测试submit_lightweight()方法：
 * - 基本功能：任务正确执行
 * - 并发执行：多个任务同时运行
 * - 临时线程扩展：高负载时自动扩展
 * - 性能对比：与submit()对比开销
 */

#include "runtime/thread_pool.hpp"
#include "thread/thread.hpp"  // 旧转发头组合包含：同时含 pool.hpp 与 task_token.hpp，兼作编译覆盖
#include <debug/test.hpp>
#include <atomic>
#include <vector>
#include <chrono>
#include <iostream>
#include <thread>
#include <functional>

// ==================== 测试夹具 ====================

class thread_pool_lightweight_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        pool_ = &runtime::thread_pool::get_instance();
        if (!pool_->is_initialized()) {
            pool_->init(4, true, 8);
        }
        counter_.store(0);
    }

    void tear_down() override {
        // 不关闭线程池，其他测试可能还需要使用
    }

    runtime::thread_pool* pool_;
    std::atomic<int> counter_{ 0 };
};

// ==================== 基本功能测试 ====================

DEBUG_TEST_F(thread_pool_lightweight_fixture, basic_execution) {
    std::cout << "\n--- 测试1: 基本任务执行 ---" << std::endl;

    // 提交一个轻量级任务
    pool_->submit_lightweight([this]() {
        counter_.fetch_add(1);
    });

    // 等待任务执行
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // 验证任务已执行
    DEBUG_EXPECT_EQ(counter_.load(), 1);
    std::cout << "  任务执行成功，计数器值: " << counter_.load() << std::endl;
}

// ==================== 并发执行测试 ====================

DEBUG_TEST_F(thread_pool_lightweight_fixture, concurrent_execution) {
    std::cout << "\n--- 测试2: 并发任务执行 ---" << std::endl;

    const int task_count = 100;

    // 提交多个轻量级任务
    for (int i = 0; i < task_count; ++i) {
        pool_->submit_lightweight([this]() {
            counter_.fetch_add(1);
        });
    }

    // 等待所有任务完成
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 验证所有任务都已执行
    DEBUG_EXPECT_EQ(counter_.load(), task_count);
    std::cout << "  提交任务数: " << task_count << ", 执行完成数: " << counter_.load() << std::endl;
}

// ==================== 任务顺序性测试 ====================

DEBUG_TEST_F(thread_pool_lightweight_fixture, task_execution_order) {
    std::cout << "\n--- 测试3: 任务执行顺序 ---" << std::endl;

    std::vector<int> execution_order;
    std::mutex order_mutex;

    // 提交多个任务，记录执行顺序
    for (int i = 0; i < 10; ++i) {
        pool_->submit_lightweight([this, i, &execution_order, &order_mutex]() {
            std::lock_guard<std::mutex> lock(order_mutex);
            execution_order.push_back(i);
        });
    }

    // 等待任务完成
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // 验证所有任务都已执行（顺序可能不同）
    DEBUG_EXPECT_EQ(execution_order.size(), 10u);
    std::cout << "  执行顺序: ";
    for (int idx : execution_order) {
        std::cout << idx << " ";
    }
    std::cout << std::endl;
}

// ==================== 临时线程扩展测试 ====================

DEBUG_TEST_F(thread_pool_lightweight_fixture, temporary_thread_expansion) {
    std::cout << "\n--- 测试4: 临时线程扩展 ---" << std::endl;

    const int task_count = 8;  // 超过核心线程数
    std::atomic<int> max_concurrent{ 0 };
    std::atomic<int> current_concurrent{ 0 };

    // 提交耗时任务，观察并发度
    for (int i = 0; i < task_count; ++i) {
        pool_->submit_lightweight([this, &max_concurrent, &current_concurrent]() {
            int current = current_concurrent.fetch_add(1) + 1;
            // 更新最大并发数
            int expected = max_concurrent.load();
            while (current > expected && !max_concurrent.compare_exchange_weak(expected, current)) {
                expected = max_concurrent.load();
            }
            // 模拟耗时任务
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            current_concurrent.fetch_sub(1);
        });
    }

    // 等待所有任务完成
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    std::cout << "  最大并发数: " << max_concurrent.load() << std::endl;
    std::cout << "  任务总数: " << task_count << std::endl;

    // 验证发生了并发执行（最大并发数应该 > 1）
    DEBUG_EXPECT_GT(max_concurrent.load(), 1);
}

// ==================== 提交开销对比测试 ====================

DEBUG_TEST_F(thread_pool_lightweight_fixture, submission_overhead) {
    std::cout << "\n--- 测试5: 提交开销对比 (submit vs submit_lightweight) ---" << std::endl;

    const int task_count = 1000;

    // 测试submit()提交开销（不等待完成）
    auto start1 = std::chrono::high_resolution_clock::now();
    std::vector<runtime::task_token<void>> tokens;
    for (int i = 0; i < task_count; ++i) {
        tokens.push_back(pool_->submit([]() {
            // 空任务
        }));
    }
    auto end1 = std::chrono::high_resolution_clock::now();
    auto duration1 = std::chrono::duration_cast<std::chrono::microseconds>(end1 - start1).count();

    // 等待所有任务完成
    for (auto& token : tokens) {
        token.wait();
    }

    // 测试submit_lightweight()提交开销
    auto start2 = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < task_count; ++i) {
        pool_->submit_lightweight([]() {
            // 空任务
        });
    }
    auto end2 = std::chrono::high_resolution_clock::now();
    auto duration2 = std::chrono::duration_cast<std::chrono::microseconds>(end2 - start2).count();

    // 等待所有任务完成
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::cout << "  submit() 提交耗时: " << duration1 << " μs (" << (duration1 / task_count) << " μs/任务)" << std::endl;
    std::cout << "  submit_lightweight() 提交耗时: " << duration2 << " μs (" << (duration2 / task_count) << " μs/任务)" << std::endl;
    if (duration2 > 0) {
        std::cout << "  提交开销降低: " << ((1.0 - (double)duration2 / duration1) * 100) << "%" << std::endl;
    }
}

// ==================== 异常安全性测试 ====================

DEBUG_TEST_F(thread_pool_lightweight_fixture, exception_safety) {
    std::cout << "\n--- 测试6: 异常安全性 ---" << std::endl;

    std::atomic<int> success_count{ 0 };

    // 提交一个会抛出异常的任务
    pool_->submit_lightweight([]() {
        throw std::runtime_error("Test exception");
    });

    // 提交一个正常任务
    pool_->submit_lightweight([&success_count]() {
        success_count.fetch_add(1);
    });

    // 等待任务完成
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // 验证正常任务仍然执行
    DEBUG_EXPECT_EQ(success_count.load(), 1);
    std::cout << "  异常任务后正常任务执行成功" << std::endl;
}

// ==================== 主函数 ====================

int main(int argc, char** argv) {
    std::cout << "=== 线程池轻量级任务提交测试 ===" << std::endl;
    
    // 初始化测试框架
    debug::test::init(&argc, argv);
    
    // 运行所有测试
    int result = debug::test::run_all_tests();
    
    std::cout << "\n=== 测试完成 ===" << std::endl;
    
    // 关闭线程池
    auto& pool = runtime::thread_pool::get_instance();
    pool.shut_down();
    
    return result;
}

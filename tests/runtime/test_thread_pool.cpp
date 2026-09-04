/**
 * @file test_thread_pool.cpp
 * @brief 线程池性能测试
 * 
 * 测试线程池优化效果：
 * - 核心线程状态跟踪
 * - 临时线程创建/销毁频率
 * - 任务处理吞吐量
 */

#include <thread/pool.hpp>
#include <chrono>
#include <iostream>
#include <vector>

// 模拟耗时任务
void simulate_task(int task_id, int duration_ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(duration_ms));
}

int main() {
    // 使用单例
    auto& pool = thread::thread_pool::get_instance();
    pool.init(4, true, 8);
    
    std::cout << "=== 线程池性能测试 ===" << std::endl;
    std::cout << "核心线程数: 4, 最大线程数: 8" << std::endl;
    
    // 测试1：短时间高并发任务
    std::cout << "\n--- 测试1: 高并发短任务（20个任务，每个10ms） ---" << std::endl;
    auto start1 = std::chrono::high_resolution_clock::now();
    
    std::vector<thread::task_token<void>> tokens1;
    for (int i = 0; i < 20; ++i) {
        tokens1.push_back(pool.submit([i]() {
            simulate_task(i, 10);
        }));
    }
    
    // 等待所有任务完成
    for (auto& token : tokens1) {
        token.wait();
    }
    
    auto end1 = std::chrono::high_resolution_clock::now();
    auto duration1 = std::chrono::duration_cast<std::chrono::milliseconds>(end1 - start1).count();
    std::cout << "完成时间: " << duration1 << "ms" << std::endl;
    
    // 测试2：长时间任务（观察临时线程行为）
    std::cout << "\n--- 测试2: 长任务（8个任务，每个100ms，触发临时线程） ---" << std::endl;
    auto start2 = std::chrono::high_resolution_clock::now();
    
    // 先提交4个长时间任务，让核心线程全部忙碌
    std::vector<thread::task_token<void>> tokens2a;
    for (int i = 0; i < 4; ++i) {
        tokens2a.push_back(pool.submit([i]() {
            simulate_task(i, 200);  // 200ms任务
        }));
    }
    
    // 等待100ms，确保核心线程都在运行
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    
    // 再提交4个任务，此时核心线程应该都在忙，会创建临时线程
    std::vector<thread::task_token<void>> tokens2b;
    for (int i = 0; i < 4; ++i) {
        tokens2b.push_back(pool.submit([i]() {
            simulate_task(i + 10, 100);
        }));
    }
    
    for (auto& token : tokens2a) {
        token.wait();
    }
    for (auto& token : tokens2b) {
        token.wait();
    }
    
    auto end2 = std::chrono::high_resolution_clock::now();
    auto duration2 = std::chrono::duration_cast<std::chrono::milliseconds>(end2 - start2).count();
    std::cout << "完成时间: " << duration2 << "ms" << std::endl;
    
    // 测试3：任务数等于核心线程数（不应创建临时线程）
    std::cout << "\n--- 测试3: 任务数=核心线程数（4个任务，每个50ms） ---" << std::endl;
    auto start3 = std::chrono::high_resolution_clock::now();
    
    std::vector<thread::task_token<void>> tokens3;
    for (int i = 0; i < 4; ++i) {
        tokens3.push_back(pool.submit([i]() {
            simulate_task(i, 50);
        }));
    }
    
    for (auto& token : tokens3) {
        token.wait();
    }
    
    auto end3 = std::chrono::high_resolution_clock::now();
    auto duration3 = std::chrono::duration_cast<std::chrono::milliseconds>(end3 - start3).count();
    std::cout << "完成时间: " << duration3 << "ms" << std::endl;
    
    std::cout << "\n=== 测试完成 ===" << std::endl;
    
    pool.shut_down();
    
    return 0;
}